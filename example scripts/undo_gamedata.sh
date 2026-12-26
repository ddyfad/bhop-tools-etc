#!/bin/sh
# Puts back the gamedata files from before the last update that changed something.
#   sh undo_gamedata.sh /path/to/server
set -eu
cd "${1:-.}"
if [ -d cstrike/addons/sourcemod/gamedata ]; then cd cstrike/addons/sourcemod/gamedata; fi
last=$(find changelog -mindepth 1 -maxdepth 1 -type d ! -name '*.undone' 2>/dev/null | sort | tail -n 1)
[ "$last" ] || { echo "Nothing to undo" >&2; exit 1; }
(cd "$last" && find . -type f ! -path ./changes.txt ! -path ./state.tsv) | while IFS= read -r file; do
	cat "$last/$file" > "$file"
	echo "Put back ${file#./}"
done
if [ -f "$last/state.tsv" ]; then cp "$last/state.tsv" changelog/state.tsv; fi
mv "$last" "$last.undone"
