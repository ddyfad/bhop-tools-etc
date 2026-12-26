# bhop-tools-etc

Examples that keep the SourceMod gamedata of a CS:S server up to date with [offsets.bhop.tools](https://offsets.bhop.tools). Use one of them.

| File | What it is |
|---|---|
| `examples/autoupdater.so` | Metamod:Source plugin. Needs nothing else. `autoupdater.x64.so` is for 64-bit servers |
| `examples/update_gamedata.py` | The same as a script. Needs Python 3 |
| `examples/update_gamedata.sh` | The same again. Needs `curl`, `jq` and `awk` |

## Plugin (Linux)

Install it while your gamedata works:

1. Copy both `.so` files to `cstrike/addons/`.
2. Add this line to `cstrike/addons/metamod/metaplugins.ini`:

       addons/autoupdater

Do not use a `.vdf` file instead: plugins in `metaplugins.ini` load before SourceMod, so it reads the new gamedata at once.

On the first start it only remembers the installed build. When the game was updated, it updates all gamedata at the next start. If the new data is not published yet, it tries again at every map start and then asks for a restart.

Tested with Metamod 1.12 and SourceMod 1.12, 32- and 64-bit. To build it yourself: `sh src/build.sh`.

## Scripts

Once, while everything works:

    python3 update_gamedata.py /path/to/server --from now

Then after every game update, before the server starts:

    python3 update_gamedata.py /path/to/server

Already broken? Name the last build it worked on, from the [build list](https://offsets.bhop.tools/v2/css/linux32/server/builds): `--from 25338297`. `--dry-run` only shows the changes.

## What it writes

Old files and `changes.txt` go to `cstrike/addons/sourcemod/gamedata/changelog`. To undo an update, copy the old files back.

Only certain values are written. **Read the `LOOK AT` lines** for the rest. Most still work, but the API cannot know:

- numbers that count bytes inside a function, such as `ClanTagOffset` and `CTTeamScoreOffset` in SourceMod's own `sm-cstrike.games`. They changed in December 2026 and crash the server when wrong. Update SourceMod for those;
- `Keys`, `Addresses` and byte patches;
- names that only the plugin's author understands.

The plugin contains [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache 2.0), [JSON for Modern C++](https://github.com/nlohmann/json) (MIT) and Mozilla's [certificate list](https://curl.se/docs/caextract.html) (MPL 2.0).
