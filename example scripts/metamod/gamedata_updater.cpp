// Metamod:Source plugin that updates all gamedata after a game update.
// It runs the update script when the server starts, before SourceMod loads, and again at every map start.
// The script stops at once if the game was not updated.
#include <stdio.h>
#include <string.h>
#include <ISmmPlugin.h>

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#define COMMAND "\"py \"%s\\addons\\gamedata_updater\\update_gamedata.py\" \"%s\\addons\\sourcemod\\gamedata\" --if-updated 2>&1\""
#else
// The game's own libraries must not get into the script's programs.
#define COMMAND "LD_LIBRARY_PATH= LD_PRELOAD= sh '%s/addons/gamedata_updater/update_gamedata.sh' '%s/addons/sourcemod/gamedata' --if-updated 2>&1"
#endif

PLUGIN_GLOBALVARS();

class GamedataUpdater : public ISmmPlugin, public IMetamodListener
{
public:
	bool Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late)
	{
		PLUGIN_SAVEVARS();
		ismm->AddListener(this, this);
		Update();
		return true;
	}

	void OnLevelInit(char const *map, char const *entities, char const *oldLevel, char const *landmark, bool loadGame, bool background)
	{
		if (Update())
			g_SMAPI->ConPrintf("[gamedata] Restart the server to use the new gamedata.\n");
	}

	const char *GetAuthor() { return "bhop.tools"; }
	const char *GetName() { return "Gamedata updater"; }
	const char *GetDescription() { return "Updates gamedata after a game update"; }
	const char *GetURL() { return "https://offsets.bhop.tools"; }
	const char *GetLicense() { return "See the repository"; }
	const char *GetVersion() { return "1.0"; }
	const char *GetDate() { return __DATE__; }
	const char *GetLogTag() { return "GAMEDATA"; }

private:
	// Returns whether any file was changed.
	bool Update()
	{
		const char *game = g_SMAPI->GetBaseDir();
		char command[2048], line[1024];
		bool changed = false;
		snprintf(command, sizeof(command), COMMAND, game, game);
		FILE *output = popen(command, "r");
		if (!output)
			return false;
		while (fgets(line, sizeof(line), output))
		{
			changed |= !strncmp(line, "CHANGED ", 8);
			g_SMAPI->ConPrintf("[gamedata] %s", line);
		}
		pclose(output);
		return changed;
	}
};

GamedataUpdater g_GamedataUpdater;
PLUGIN_EXPOSE(GamedataUpdater, g_GamedataUpdater);
