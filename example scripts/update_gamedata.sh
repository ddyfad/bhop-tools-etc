#!/bin/sh
# Updates the SourceMod gamedata of a CS:S server, using https://offsets.bhop.tools
# Does the same as update_gamedata.py. Needs curl, jq (1.6 or newer) and awk.
#
#   sh update_gamedata.sh /path/to/server --from now    once, while everything works
#   sh update_gamedata.sh /path/to/server               after every game update
#
# Other options:
#   --from BUILD     the build these files last worked on
#   --build BUILD    the build to update to, or current; default: the installed one
#   --dry-run        only show what would change
#   --if-updated     stop at once if the game was not updated
#
# Old files and a list of changes go to gamedata/changelog. Only certain values are written.
set -eu
export LC_ALL=C
api=https://offsets.bhop.tools/v2/css
dir=. start='' build='' dry='' quick='' now=''
die() { echo "$*" >&2; exit 1; }

while [ $# -gt 0 ]; do
	case $1 in
		--from) start=${2:?}; shift ;;
		--build) build=${2:?}; shift ;;
		--dry-run) dry=1 ;;
		--if-updated) quick=1 ;;
		-*) die "Unknown option $1" ;;
		*) dir=$1 ;;
	esac
	shift
done
for tool in curl jq awk; do command -v $tool >/dev/null || die "$tool is missing"; done

cd "$dir"
if [ -d cstrike/addons/sourcemod/gamedata ]; then cd cstrike/addons/sourcemod/gamedata; fi
if [ -z "$build" ]; then
	up=$(pwd -P)
	while [ ! -f "$up/steamapps/appmanifest_232330.acf" ]; do
		[ "$up" != / ] || die "steamapps/appmanifest_232330.acf not found. Say which build the server has: --build NUMBER"
		up=$(dirname "$up")
	done
	build=$(awk -F'"' '$2 == "buildid" { print $4; exit }' "$up/steamapps/appmanifest_232330.acf")
elif [ "$build" = current ]; then
	build=$(curl -fsS -m 30 $api/linux32/server/builds | jq -r '.builds[0].buildId')
fi
if [ "$quick" ] && [ "$(cat changelog/build.txt 2>/dev/null)" = "$build" ]; then exit 0; fi
[ "$start" != now ] || start=$build now=1
[ -f changelog/state.tsv ] || [ "$start" ] || die "First run: say which build your gamedata works on, --from now or --from NUMBER"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# state.tsv remembers the build that each value is right for.
if [ -f changelog/state.tsv ]; then cp changelog/state.tsv "$tmp/state"; else : > "$tmp/state"; fi

# SourceMod's own folders have a list that says which of their files are for which game.
is_used() {
	[ -f "$(dirname "$1")/master.games.txt" ] || return 0
	NAME=$(basename "$1") awk '
		index($0, "\"" ENVIRON["NAME"] "\"") { on = 1; next }
		on && /"(engine|game)"/ { some = 1; if (/"(css|orangebox_valve|cstrike)"/) ours = 1 }
		on && /}/ { exit }
		END { exit !(on && (ours || !some)) }' "$(dirname "$1")/master.games.txt"
}

# 1. List the CS:S offsets and signatures of every file, one value per line.
find . -path ./changelog -prune -o -type f -name '*.txt' -print | sed 's|^\./||' | sort > "$tmp/files"
while IFS= read -r file; do
	is_used "$file" || continue
	FILE=$file awk '
		function word(w, at) {
			if (!have) { key = w; have = 1; return }
			have = 0
			if (depth == 3 && path[3] == "#supported") { if (w == "css" || w == "orangebox_valve" || w == "cstrike") skip = 0 }
			else if (depth > 3 && path[3] == "Addresses" && key == "signature") used[w] = 1
			else if (depth == 4 && key == "library") library[entry] = w
			else if (depth == 4 && !skip && (path[3] == "Offsets" || path[3] == "Signatures") && at && w != "" && key ~ /^(linux|windows)(64)?$/) {
				i = (entry, key) in seen ? seen[entry, key] : ++rows # The last one counts, as in SourceMod.
				seen[entry, key] = i
				row[i] = entry "\t" ENVIRON["FILE"] "\t" NR "\t" at "\t" path[2] "\t" path[3] "\t" path[4] "\t" key "\t" w
				of[i] = entry; name[i] = path[4]
			}
		}
		{
			at = 1
			while (at <= length($0)) {
				rest = substr($0, at); two = substr(rest, 1, 2); one = substr(rest, 1, 1)
				if (comment) { end = index(rest, "*/"); if (!end) break; comment = 0; at += end + 1 }
				else if (two == "//" || one == ";") break
				else if (two == "/*") { comment = 1; at += 2 }
				else if (one == "{") {
					path[++depth] = key; have = 0; at++
					if (depth == 2) skip = key != "cstrike" && key != "#default"
					else if (depth == 3 && key == "#supported") skip = 1
					else if (depth == 4) library[++entry] = "server"
				}
				else if (one == "}") { if (!depth--) exit bad = 1; at++ }
				else if (match(rest, /^"([^"\\]|\\.)*"/)) { word(substr(rest, 2, RLENGTH - 2), at + 1); at += RLENGTH }
				else if (match(rest, /^[^ \t\r{}";]+/)) { word(substr(rest, 1, RLENGTH), 0); at += RLENGTH }
				else at++
			}
		}
		END {
			if (bad || depth) exit 1
			for (i = 1; i <= rows; i++) print row[i] "\t" library[of[i]] "\t" (name[i] in used)
		}' "$file" > "$tmp/one" && cat "$tmp/one" >> "$tmp/rows" || echo "SKIPPED $file: { and } do not match"
done < "$tmp/files"
[ -s "$tmp/rows" ] || die "No CS:S gamedata in $(pwd)"

# 2. Ask for every value that is not known to be right for this build.
jq -n --rawfile rows "$tmp/rows" --rawfile state "$tmp/state" --arg build "$build" --arg start "$start" --arg now "$now" '
	def lines: split("\n")[] | select(. != "") | split("\t");
	([$state | lines | {key: (.[:5] | join("\t")), value: .[5:]}] | from_entries) as $old
	| reduce ($rows | lines) as [$n, $file, $line, $at, $game, $section, $name, $platform, $value, $library, $address] ([];
		($old[[$file, $game, $section, $name, $platform] | join("\t")]) as $o
		| {platform: $platform, value: $value, line: $line, at: $at, build: (if $o and $o[0] == $value then $o[1] else $start end)} as $v
		| if length > 0 and .[-1].n == $n and .[-1].file == $file then .[-1].values += [$v]
		  else . + [{n: $n, file: $file, game: $game, section: $section, name: $name, library: $library, address: ($address == "1"), values: [$v]}] end)
	| to_entries | map(.key as $id | .value | .id = ($id | tostring) | .ask = ($now != "" or any(.values[]; .build != $build)))
' > "$tmp/entries"
jq -c --arg build "$build" '
	{linux: "linux32", linux64: "linux64", windows: "win32", windows64: "win64"} as $api
	| [.[] | select(.ask) | {id, name, old: (.values | map({key: $api[.platform], value}) | from_entries),
		from: (.values | map(select(.build != "") | {key: $api[.platform], value: .build}) | from_entries)}
		+ if .section == "Signatures" then {module: .library} else {} end]
	| range(0; length; 100) as $i | {build: $build, items: .[$i:$i + 100]}
' "$tmp/entries" > "$tmp/requests"
: > "$tmp/answers"
while IFS= read -r request; do
	printf '%s' "$request" | curl -fsS -m 60 --retry 2 --data-binary @- $api/lookup >> "$tmp/answers" ||
		die "offsets.bhop.tools did not answer. Nothing was changed."
done < "$tmp/requests"
case $(jq -r '.results[].platforms // {} | .[].reason // empty' "$tmp/answers") in
	*build_not_published*) die "Build $build is not published yet. Nothing was changed, try again in a few minutes." ;;
	*dataset_unavailable*) die "offsets.bhop.tools has a problem right now. Nothing was changed, try again in a few minutes." ;;
esac

# 3. Decide what to do with each answer: C a change, L something to look at, S what to remember.
jq -r --slurpfile answers "$tmp/answers" --arg build "$build" '
	{linux: "linux32", linux64: "linux64", windows: "win32", windows64: "win64"} as $api
	| ([$answers[].results[] | {key: .id, value: .}] | from_entries) as $results
	| .[] | . as $e | .values[] | . as $v | "\($e.file): \($e.name)" as $where
	| $results[$e.id] as $r
	| (if $r == null then null elif $r.platforms then $r.platforms[$api[$v.platform]] else {result: "error", evidence: $r.error} end) as $a
	| ((if $a.kind == "symbol" then "@" else "" end) + ($a.value | tostring)) as $new
	| (($a.kind == "symbol" or $a.kind == "signature") == ($e.section == "Signatures")) as $fits
	| def remember($value; $known): ["S", $e.file, $e.game, $e.section, $e.name, $v.platform, $value, $known];
	if $a == null then remember($v.value; $v.build)
	elif $a.result != "found" or ($fits | not) then
		["L", $where, "\($a.result), \($a.evidence // $a.reason // "not the kind of value this needs")" + if $a.value != null and $a.same != true and $new != $v.value then ", maybe \($new)" else "" end, $v.platform],
		remember($v.value; $v.build)
	else
		# Without a yes or no the value works, but may fit other code too. Leave it if it works on this very build.
		(if $a.same == true or ($a.same == null and $v.build == $build) then $v.value else $new end) as $new
		| (if $new != $v.value then ["C", "\($where) (\($v.platform)): \($v.value) -> \($new)", $e.file, $v.line, $v.at, ($v.value | length | tostring), $new] else empty end),
		(if $a.layoutChanged and $e.address then ["L", $where, "its code changed, check the numbers in \"Addresses\"", $v.platform] else empty end),
		remember($new; $build)
	end | join("\t")
' "$tmp/entries" > "$tmp/plan"

awk -F'\t' -v build="$build" '
	$1 == "C" { c[++changed] = $2 } 
	$1 == "L" { id = $2 FS $3; if (id in on) on[id] = on[id] ", " $4; else { on[id] = $4; l[++look] = id } }
	END {
		printf "Build %s: %d changed, %d to look at\n", build, changed, look
		for (i = 1; i <= changed; i++) print "CHANGED " c[i]
		for (i = 1; i <= look; i++) { split(l[i], f, FS); print "LOOK AT " f[1] " (" on[l[i]] "): " f[2] }
	}' "$tmp/plan" | tee "$tmp/report"
[ -z "$dry" ] || exit 0

# 4. Keep the old files, then write the new values into their places.
mkdir -p changelog
if grep -q '^C' "$tmp/plan"; then
	backup=changelog/$(date +%Y%m%d-%H%M%S)-$build
	mkdir "$backup"
	cp "$tmp/report" "$backup/changes.txt"
	[ ! -f changelog/state.tsv ] || cp changelog/state.tsv "$backup/state.tsv"
	awk -F'\t' '$1 == "C" { print $3 }' "$tmp/plan" | sort -u > "$tmp/changed"
	while IFS= read -r file; do
		mkdir -p "$backup/$(dirname "$file")"
		cp "$file" "$backup/$file"
		last=x; [ "$(tail -c 1 "$file")" ] || last=
		FILE=$file LAST=$last awk '
			FNR == NR { split($0, f, "\t"); if (f[1] == "C" && f[3] == ENVIRON["FILE"]) edit[f[4], ++count[f[4]]] = $0; next }
			{
				for (i = count[FNR]; i > 0; i--) {
					split(edit[FNR, i], f, "\t")
					$0 = substr($0, 1, f[5] - 1) f[7] substr($0, f[5] + f[6])
				}
				printf "%s%s", (FNR > 1 ? "\n" : ""), $0
			}
			END { if (ENVIRON["LAST"] == "") print "" }' "$tmp/plan" "$backup/$file" > "$tmp/new"
		cat "$tmp/new" > "$file"
	done < "$tmp/changed"
	echo "Old files are in $(pwd)/$backup"
fi
sed -n 's/^S	//p' "$tmp/plan" > changelog/state.tsv
echo "$build" > changelog/build.txt
