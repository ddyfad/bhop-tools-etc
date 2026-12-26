#!/bin/sh
# Builds the plugin for 32- and 64-bit Linux. Needs g++-multilib and Metamod's source, but not Valve's SDK:
#   git clone --depth 1 -b 1.12-dev https://github.com/alliedmodders/metamod-source
#   sh build.sh metamod-source
set -eu
mm=${1:?folder of metamod-source missing}
here=$(dirname "$0")
build() {
	g++ "$@" -std=c++17 -O2 -Wall -fPIC -shared -static-libgcc -static-libstdc++ -DMETA_NO_HL2SDK \
		-I"$mm/core" -I"$mm/core/sourcehook" "$here/gamedata_updater.cpp"
}
build -m32 -o "$here/gamedata_updater_i486.so"
build -m64 -o "$here/gamedata_updater.x64.so"
