#!/bin/sh
# Writes a new gamedata file for the functions and members you name. Needs curl and jq.
#   sh make_gamedata.sh CBaseEntity::Teleport CBasePlayer::m_iHealth > myplugin.games.txt
#   sh make_gamedata.sh CCSPlayer::OnTakeDamage=address              a signature instead of an index
# Values that are not certain are left out and listed at the top of the file.
set -eu
[ $# -gt 0 ] || { echo "Give at least one name" >&2; exit 1; }
jq -n --args '{format: "sourcemod", items: [$ARGS.positional[] | if endswith("=address") then {name: .[:-8], kind: "address"} else {name: .} end]}' "$@" |
	curl -fsS -m 30 --data-binary @- https://offsets.bhop.tools/v2/css/lookup
