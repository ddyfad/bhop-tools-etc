// Metamod:Source plugin that updates all SourceMod gamedata of a CS:S server after a game update,
// using https://offsets.bhop.tools. It needs no other programs. examples/update_gamedata.py does the same by hand.
#include <ISmmPlugin.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>
#include <json.hpp>

#ifndef API_HOST
#define API_HOST "offsets.bhop.tools"
#define API_PORT "443"
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;
using std::string;

// ---- HTTPS ----

// The certificate authorities that browsers trust, so that the server does not need its own list.
asm(".pushsection .rodata\n.globl ca_start\n.hidden ca_start\nca_start:\n.incbin \"cacert.pem\"\n.byte 0\n"
	".globl ca_end\n.hidden ca_end\nca_end:\n.popsection");
extern "C" __attribute__((visibility("hidden"))) const unsigned char ca_start[], ca_end[];

struct Connection
{
	int fd = -1;
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config config;
	mbedtls_x509_crt ca;
	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context random;

	Connection()
	{
		mbedtls_ssl_init(&ssl);
		mbedtls_ssl_config_init(&config);
		mbedtls_x509_crt_init(&ca);
		mbedtls_entropy_init(&entropy);
		mbedtls_ctr_drbg_init(&random);
	}
	~Connection()
	{
		mbedtls_ssl_free(&ssl);
		mbedtls_ssl_config_free(&config);
		mbedtls_x509_crt_free(&ca);
		mbedtls_ctr_drbg_free(&random);
		mbedtls_entropy_free(&entropy);
		if (fd >= 0)
			close(fd);
	}
};

static void Check(bool ok, const char *what)
{
	if (!ok)
		throw std::runtime_error(string(API_HOST " did not answer (") + what + "). Nothing was changed.");
}

static string Post(const string &path, const string &body, int seconds)
{
	Connection c;
	addrinfo hints = {}, *addresses = nullptr;
	hints.ai_socktype = SOCK_STREAM;
	Check(!getaddrinfo(API_HOST, API_PORT, &hints, &addresses), "name not found");
	for (addrinfo *a = addresses; a && c.fd < 0; a = a->ai_next)
	{
		c.fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
		timeval wait = {5, 0};
		setsockopt(c.fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait)); // also limits connect
		wait.tv_sec = seconds;
		setsockopt(c.fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
		if (c.fd >= 0 && connect(c.fd, a->ai_addr, a->ai_addrlen))
		{
			close(c.fd);
			c.fd = -1;
		}
	}
	freeaddrinfo(addresses);
	Check(c.fd >= 0, "no connection");

	Check(psa_crypto_init() == PSA_SUCCESS &&
		!mbedtls_ctr_drbg_seed(&c.random, mbedtls_entropy_func, &c.entropy, nullptr, 0) &&
		mbedtls_x509_crt_parse(&c.ca, ca_start, ca_end - ca_start) >= 0 &&
		!mbedtls_ssl_config_defaults(&c.config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT), "TLS setup");
	mbedtls_ssl_conf_authmode(&c.config, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_ca_chain(&c.config, &c.ca, nullptr);
	mbedtls_ssl_conf_rng(&c.config, mbedtls_ctr_drbg_random, &c.random);
	Check(!mbedtls_ssl_setup(&c.ssl, &c.config) && !mbedtls_ssl_set_hostname(&c.ssl, API_HOST), "TLS setup");
	mbedtls_ssl_set_bio(&c.ssl, &c.fd,
		[](void *fd, const unsigned char *data, size_t size) { return (int)send(*(int *)fd, data, size, MSG_NOSIGNAL); },
		[](void *fd, unsigned char *data, size_t size) { return (int)recv(*(int *)fd, data, size, 0); }, nullptr);
	Check(!mbedtls_ssl_handshake(&c.ssl), "no safe connection");

	string out = "POST " + path + " HTTP/1.0\r\nHost: " API_HOST "\r\nUser-Agent: autoupdater\r\nContent-Type: application/json\r\nContent-Length: " +
		std::to_string(body.size()) + "\r\n\r\n" + body, in;
	for (size_t sent = 0; sent < out.size();)
	{
		int n = mbedtls_ssl_write(&c.ssl, (const unsigned char *)out.data() + sent, out.size() - sent);
		Check(n > 0, "sending failed");
		sent += n;
	}
	for (unsigned char part[16384];;)
	{
		int n = mbedtls_ssl_read(&c.ssl, part, sizeof(part));
		if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
			continue;
		if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n == MBEDTLS_ERR_SSL_CONN_EOF)
			break;
		Check(n > 0, "reading failed");
		in.append((char *)part, n);
	}
	size_t head = in.find("\r\n\r\n");
	Check(head != string::npos && in.compare(8, 5, " 200 ") == 0, in.substr(0, in.find('\r')).c_str());
	return in.substr(head + 4);
}

// ---- Gamedata files ----

struct Value
{
	string platform, text;
	size_t at;    // where the text is in the file
	string known; // the build it is right for, or nothing
};

struct Entry
{
	string file, game, section, name, library = "server";
	bool address = false; // "Addresses" uses it
	std::vector<Value> values;
};

static const std::map<string, string> platforms = {{"linux", "linux32"}, {"linux64", "linux64"}, {"windows", "win32"}, {"windows64", "win64"}};

static string Read(const fs::path &path)
{
	std::ifstream file(path, std::ios::binary);
	return string(std::istreambuf_iterator<char>(file), {});
}

static void Write(const fs::path &path, const string &text)
{
	std::ofstream file(path, std::ios::binary);
	if (!(file << text) || !file.flush())
		throw std::runtime_error("Could not write " + path.string());
}

// What SourceMod calls this engine and game.
static bool IsCss(const string &word)
{
	return word == "css" || word == "orangebox_valve" || word == "cstrike";
}

// SourceMod's own folders have a list that says which of their files are for which game.
static bool IsUsed(const fs::path &file)
{
	fs::path master = file.parent_path() / "master.games.txt";
	if (!fs::exists(master))
		return true;
	string text = Read(master);
	size_t at = text.find('"' + file.filename().string() + '"');
	if (at == string::npos || (at = text.find('{', at)) == string::npos)
		return false;
	string block = text.substr(at, text.find('}', at) - at);
	return block.find('"') == string::npos || block.find("\"css\"") != string::npos ||
		block.find("\"orangebox_valve\"") != string::npos || block.find("\"cstrike\"") != string::npos;
}

// The CS:S offsets and signatures of one file. Returns false if { and } do not match.
static bool Parse(const string &name, const string &text, std::vector<Entry> &all)
{
	std::vector<string> path;
	std::vector<Entry> found;
	std::set<string> addresses;
	string key;
	bool have = false, skip = false;
	auto word = [&](const string &w, size_t at, bool quoted) {
		if (!have)
		{
			key = w;
			have = true;
			return;
		}
		have = false;
		if (path.size() == 3 && path[2] == "#supported" && IsCss(w))
			skip = false;
		else if (path.size() > 3 && path[2] == "Addresses" && key == "signature")
			addresses.insert(w);
		else if (path.size() == 4 && key == "library")
			found.back().library = w;
		else if (path.size() == 4 && !skip && quoted && !w.empty() && platforms.count(key) && (path[2] == "Offsets" || path[2] == "Signatures"))
		{
			auto &values = found.back().values;
			auto old = std::find_if(values.begin(), values.end(), [&](const Value &v) { return v.platform == key; });
			if (old == values.end())
				values.push_back({key, w, at});
			else
				*old = {key, w, at}; // the last one counts, as in SourceMod
		}
	};
	for (size_t i = 0; i < text.size();)
	{
		char c = text[i];
		if (c == ';' || !text.compare(i, 2, "//"))
			i = std::min(text.find('\n', i), text.size());
		else if (!text.compare(i, 2, "/*"))
			i = std::min(text.find("*/", i + 2), text.size() - 2) + 2;
		else if (c == '{')
		{
			path.push_back(key);
			have = false;
			i++;
			if (path.size() == 2)
				skip = key != "cstrike" && key != "#default";
			else if (path.size() == 3 && key == "#supported")
				skip = true; // until it names CS:S
			else if (path.size() == 4)
			{
				found.emplace_back();
				found.back().file = name;
				found.back().game = path[1];
				found.back().section = path[2];
				found.back().name = path[3];
			}
		}
		else if (c == '}')
		{
			if (path.empty())
				return false;
			path.pop_back();
			i++;
		}
		else if (c == '"')
		{
			size_t end = i + 1;
			while (end < text.size() && text[end] != '"' && text[end] != '\n')
				end += text[end] == '\\' ? 2 : 1;
			if (end < text.size() && text[end] == '"')
				word(text.substr(i + 1, end - i - 1), i + 1, true);
			i = end + 1;
		}
		else if (isspace((unsigned char)c))
			i++;
		else
		{
			size_t end = text.find_first_of(" \t\r\n{}\";", i);
			word(text.substr(i, end - i), i, false);
			i = std::min(end, text.size());
		}
	}
	for (Entry &e : found)
	{
		e.address = addresses.count(e.name);
		if (!e.values.empty())
			all.push_back(e);
	}
	return path.empty();
}

// ---- The update ----

using Print = std::function<void(const string &)>;

static string InstalledBuild(fs::path folder)
{
	for (folder = fs::canonical(folder);; folder = folder.parent_path())
	{
		string text = Read(folder / "steamapps/appmanifest_232330.acf");
		size_t at = text.find("\"buildid\"");
		if (at != string::npos)
		{
			size_t start = text.find_first_of("0123456789", at), end = text.find('"', start);
			return text.substr(start, end - start);
		}
		if (folder == folder.parent_path())
			throw std::runtime_error("steamapps/appmanifest_232330.acf not found, so the game's build is not known.");
	}
}

// Asks for everything that is not known to be right for this build, and returns {result, value, ...} for each value.
static std::vector<std::vector<json>> Ask(const std::vector<Entry *> &entries, const string &build, bool patient)
{
	std::vector<std::vector<json>> answers;
	for (size_t at = 0; at < entries.size(); at += 100)
	{
		size_t end = std::min(at + 100, entries.size());
		json items = json::array();
		for (size_t i = at; i < end; i++)
		{
			const Entry &e = *entries[i];
			json item = {{"id", std::to_string(i)}, {"name", e.name}, {"from", json::object()}};
			for (const Value &v : e.values)
			{
				item["old"][platforms.at(v.platform)] = v.text;
				if (!v.known.empty())
					item["from"][platforms.at(v.platform)] = v.known;
			}
			if (e.section == "Signatures")
				item["module"] = e.library;
			items.push_back(item);
		}
		string body = json({{"build", build}, {"items", items}}).dump(-1, ' ', false, json::error_handler_t::replace), text;
		try
		{
			text = Post("/v2/css/lookup", body, patient ? 60 : 10);
		}
		catch (const std::runtime_error &)
		{
			if (!patient)
				throw;
			text = Post("/v2/css/lookup", body, 60);
		}
		json results = json::parse(text).at("results");
		for (size_t i = at; i < end; i++)
		{
			const json &result = results.at(i - at);
			answers.emplace_back();
			for (const Value &v : entries[i]->values)
			{
				json a = result.contains("error") ? json{{"result", "error"}, {"evidence", result["error"]}} : result.at("platforms").at(platforms.at(v.platform));
				string reason = a.value("reason", "");
				if (reason == "build_not_published")
					throw std::runtime_error("Build " + build + " is not published yet. Nothing was changed.");
				if (reason == "dataset_unavailable")
					throw std::runtime_error(API_HOST " has a problem right now. Nothing was changed.");
				answers.back().push_back(a);
			}
		}
	}
	return answers;
}

// Returns whether any file was changed. With patient it may take its time: nobody is playing yet.
static bool Update(const fs::path &game, const Print &print, bool patient)
{
	fs::path folder = game / "addons/sourcemod/gamedata", log = folder / "changelog";
	string build = InstalledBuild(game), last = Read(log / "build.txt");
	last = last.substr(0, last.find_first_of("\r\n"));

	std::vector<string> names;
	for (auto &file : fs::recursive_directory_iterator(folder))
		if (file.is_regular_file() && file.path().extension() == ".txt")
			names.push_back(file.path().lexically_relative(folder).generic_string());
	std::sort(names.begin(), names.end());
	std::map<string, string> texts;
	std::vector<Entry> entries;
	for (const string &name : names)
	{
		if (!name.compare(0, 10, "changelog/") || !IsUsed(folder / name))
			continue;
		if (!Parse(name, texts[name] = Read(folder / name), entries))
		{
			print("SKIPPED " + name + ": { and } do not match");
			entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry &e) { return e.file == name; }), entries.end());
		}
	}

	// state.tsv remembers the build that each value is right for.
	std::map<string, std::pair<string, string>> state, remember;
	string saved = Read(log / "state.tsv");
	for (size_t at = 0, end; (end = saved.find('\n', at)) != string::npos; at = end + 1)
	{
		string line = saved.substr(at, end - at);
		size_t known = line.rfind('\t'), value = known ? line.rfind('\t', known - 1) : 0;
		if (known != string::npos && value != string::npos)
			state[line.substr(0, value)] = {line.substr(value + 1, known - value - 1), line.substr(known + 1)};
	}
	auto id = [](const Entry &e, const Value &v) { return e.file + '\t' + e.game + '\t' + e.section + '\t' + e.name + '\t' + v.platform; };
	auto save = [&] {
		string text;
		for (auto &[key, v] : remember)
			text += key + '\t' + v.first + '\t' + v.second + '\n';
		if (text != saved)
			Write(log / "state.tsv", text);
		Write(log / "build.txt", build + "\n");
	};

	// Without a game update, gamedata that is new here is taken to be right for the installed build.
	bool updated = !saved.empty() && last != build;
	std::vector<Entry *> asked;
	for (Entry &e : entries)
	{
		bool ask = false;
		for (Value &v : e.values)
		{
			auto old = state.find(id(e, v));
			v.known = old != state.end() && old->second.first == v.text ? old->second.second : updated ? "" : build;
			remember[id(e, v)] = {v.text, v.known};
			ask |= v.known != build;
		}
		if (ask)
			asked.push_back(&e);
	}
	if (!updated)
	{
		fs::create_directories(log);
		if (saved.empty())
			print("First start: your gamedata is taken to be right for the installed build " + build + ".");
		save();
		return false;
	}

	print("The game was updated to build " + build + ", updating gamedata...");
	struct Edit { size_t at, size; string text; };
	std::map<string, std::vector<Edit>> edits;
	std::vector<string> changes;
	std::vector<std::pair<string, string>> look; // "value\twhy" and its platforms
	auto note = [&](const string &what, const string &platform) {
		auto same = std::find_if(look.begin(), look.end(), [&](auto &l) { return l.first == what; });
		if (same == look.end())
			look.push_back({what, platform});
		else
			same->second += ", " + platform;
	};
	auto answers = Ask(asked, build, patient);
	for (size_t i = 0; i < asked.size(); i++)
		for (size_t j = 0; j < asked[i]->values.size(); j++)
		{
			const Entry &e = *asked[i];
			const Value &v = e.values[j];
			const json &a = answers[i][j];
			string where = e.file + ": " + e.name, kind = a.value("kind", ""), result = a.at("result"), fresh;
			bool hasValue = a.contains("value") && !a["value"].is_null(), same = a.contains("same") && a["same"] == true;
			if (hasValue)
				fresh = (kind == "symbol" ? "@" : "") + (a["value"].is_string() ? a["value"].get<string>() : a["value"].dump());
			if (result != "found" || !hasValue || (kind == "symbol" || kind == "signature") != (e.section == "Signatures"))
			{
				string why = a.value("evidence", a.value("reason", "not the kind of value this needs"));
				note(where + '\t' + result + ", " + why + (hasValue && !same && fresh != v.text ? ", maybe " + fresh : ""), v.platform);
				continue;
			}
			// Without a yes or no the value works, but may fit other code too. Leave it if it works on this very build.
			if (same || (v.known == build && (!a.contains("same") || a["same"].is_null())))
				fresh = v.text;
			if (fresh != v.text)
			{
				edits[e.file].push_back({v.at, v.text.size(), fresh});
				changes.push_back(where + " (" + v.platform + "): " + v.text + " -> " + fresh);
			}
			if (a.value("layoutChanged", false) && e.address)
				note(where + "\tits code changed, check the numbers in \"Addresses\"", v.platform);
			remember[id(e, v)] = {fresh, build};
		}

	std::vector<string> report = {"Build " + build + ": " + std::to_string(changes.size()) + " changed, " + std::to_string(look.size()) + " to look at"};
	for (const string &line : changes)
		report.push_back("CHANGED " + line);
	for (auto &[what, on] : look)
		report.push_back("LOOK AT " + what.substr(0, what.find('\t')) + " (" + on + "): " + what.substr(what.find('\t') + 1));
	string all;
	for (const string &line : report)
	{
		print(line);
		all += line + '\n';
	}
	if (!changes.empty())
	{
		char now[32];
		time_t t = time(nullptr);
		strftime(now, sizeof(now), "%Y%m%d-%H%M%S-", localtime(&t));
		fs::path backup = log / (now + build);
		fs::create_directories(backup);
		Write(backup / "changes.txt", all);
		Write(backup / "state.tsv", saved);
		for (auto &[name, list] : edits)
		{
			fs::create_directories((backup / name).parent_path());
			Write(backup / name, texts[name]);
		}
		for (auto &[name, list] : edits)
		{
			std::sort(list.begin(), list.end(), [](const Edit &a, const Edit &b) { return a.at > b.at; });
			for (const Edit &edit : list)
				texts[name].replace(edit.at, edit.size, edit.text);
			Write(folder / name, texts[name]);
		}
		print("Old files are in " + backup.string());
	}
	save();
	return !changes.empty();
}

// ---- The plugin ----

PLUGIN_GLOBALVARS();

class AutoUpdater : public ISmmPlugin, public IMetamodListener
{
public:
	bool Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late)
	{
		PLUGIN_SAVEVARS();
		ismm->AddListener(this, this);
		Run(!late);
		return true;
	}

	// Again at every map start, for when the new data was not published yet.
	void OnLevelInit(char const *map, char const *entities, char const *oldLevel, char const *landmark, bool loadGame, bool background)
	{
		if (Run(false))
			g_SMAPI->ConPrintf("[autoupdater] Restart the server to use the new gamedata.\n");
	}

	const char *GetAuthor() { return "bhop.tools"; }
	const char *GetName() { return "Gamedata autoupdater"; }
	const char *GetDescription() { return "Updates gamedata after a game update"; }
	const char *GetURL() { return "https://github.com/ddyfad/bhop-tools-etc"; }
	const char *GetLicense() { return "See the repository"; }
	const char *GetVersion() { return "1.0"; }
	const char *GetDate() { return "2026-12-26"; }
	const char *GetLogTag() { return "AUTOUPDATER"; }

private:
	bool Run(bool patient)
	{
		auto print = [](const string &line) {
			g_SMAPI->ConPrintf("[autoupdater] %s%s\n", line.substr(0, 400).c_str(), line.size() > 400 ? "..." : "");
		};
		try
		{
			return Update(g_SMAPI->GetBaseDir(), print, patient);
		}
		catch (const std::exception &problem)
		{
			print(problem.what());
			return false;
		}
	}
};

AutoUpdater g_AutoUpdater;
PLUGIN_EXPOSE(AutoUpdater, g_AutoUpdater);
