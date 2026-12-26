#!/bin/sh
# Shows one offset or signature on every platform. Needs curl and jq.
#   sh lookup.sh CBaseEntity::Teleport
#   sh lookup.sh CBasePlayer::m_iHealth
#   sh lookup.sh CCSPlayer::OnTakeDamage address    how to find the function itself
set -eu
: "${1:?name missing}"
jq -n --arg name "$1" --arg kind "${2:-}" '{items: [{$name} + if $kind == "" then {} else {$kind} end]}' |
	curl -fsS -m 30 --data-binary @- https://offsets.bhop.tools/v2/css/lookup |
	jq -r '.results[0] | if .error then .error else .platforms | to_entries[] | "\(.key)\t\(.value.result)\t\(.value.value // .value.reason // "")" + ([.value.candidates[]?.name] | if length > 0 then "\tdid you mean: " + (.[:5] | join(", ")) else "" end) end'
