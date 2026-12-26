# bhop-tools-etc

Small tools for CS:S servers. The [example scripts](example%20scripts) use the public API of [offsets.bhop.tools](https://offsets.bhop.tools).

| File | What it does |
|---|---|
| `update_gamedata.sh`, `update_gamedata.py` | Update all SourceMod gamedata after a game update. Both do the same: the first needs `curl`, `jq` and `awk`, the second only Python 3 |
| `undo_gamedata.sh` | Puts back the files from before the last update |
| `lookup.sh` | Shows one offset or signature on every platform |
| `make_gamedata.sh` | Writes a new gamedata file for the functions you name |
| `metamod/` | Metamod:Source plugin that runs the updater when the server starts |

## Update gamedata

Run it once while everything works, so it knows which build your values are right for:

    sh update_gamedata.sh /path/to/server --from now

Then after every game update, before the server starts:

    sh update_gamedata.sh /path/to/server

Already broken? Name the last build it worked on. Known builds are in the [build list](https://offsets.bhop.tools/v2/css/linux32/server/builds):

    sh update_gamedata.sh /path/to/server --from 25338297

`--dry-run` shows the changes without making them. For a plugin's own repository, give its gamedata folder and `--build current`.

Old files, `changes.txt` and what the script remembers are in `cstrike/addons/sourcemod/gamedata/changelog`.

**Read the `LOOK AT` lines.** Only certain values are written; these are the rest. Most still work, but the API cannot know:

- numbers that count bytes inside a function, such as `ClanTagOffset` and `CTTeamScoreOffset` in SourceMod's own `sm-cstrike.games`. They changed in December 2026 and crash the server when wrong. Update SourceMod for those;
- `Keys`, `Addresses` and byte patches;
- names that only the plugin's author understands.

## Metamod plugin

    git clone --depth 1 -b 1.12-dev https://github.com/alliedmodders/metamod-source
    sh metamod/build.sh metamod-source

1. Copy `gamedata_updater_i486.so`, `gamedata_updater.x64.so` and `update_gamedata.sh` to `cstrike/addons/gamedata_updater/`.
2. Add this line to `cstrike/addons/metamod/metaplugins.ini`. Do not use a `.vdf` file: plugins in `metaplugins.ini` load before SourceMod, so it reads the new files.

       addons/gamedata_updater/gamedata_updater

3. Run the script once by hand with `--from now`.

If the new data was not published yet when the server started, it tries again at every map start and then asks for a restart.

Tested on Linux with Metamod 1.12 and SourceMod 1.12, 32- and 64-bit. The Windows part of the plugin has not been built or tried.
