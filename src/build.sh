#!/bin/sh
# Builds examples/autoupdater.so (32-bit) and examples/autoupdater.x64.so. Needs git, curl, tar, bzip2 and zig 0.16
# (https://ziglang.org/download), which can build for older Linux versions than the one it runs on.
set -eu
cd "$(dirname "$0")"
mkdir -p build
[ -d build/metamod ] || git clone -q --depth 1 -b 1.12-dev https://github.com/alliedmodders/metamod-source build/metamod
[ -d build/mbedtls-3.6.8 ] || curl -fsSL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2 | tar -xj -C build
[ -f build/json.hpp ] || curl -fsSL -o build/json.hpp https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp
[ -f build/cacert.pem ] || curl -fsSL -o build/cacert.pem https://curl.se/ca/cacert.pem
echo '{ global: CreateInterface; local: *; };' > build/exports

# nodelete: Metamod unloads plugins before the server exits, but this one's cleanup runs at the exit.
build() { # target, output
	mkdir -p "build/$1"
	# shellcheck disable=SC2046
	(cd "build/$1" && zig cc -target "$1" -c -Os -fPIC -fvisibility=hidden -ffunction-sections -I../mbedtls-3.6.8/include $(ls ../mbedtls-3.6.8/library/*.c))
	zig c++ -target "$1" -shared -s -Os -std=c++17 -fPIC -fvisibility=hidden -ffunction-sections -Wl,--gc-sections -Wl,-z,nodelete -Wl,--version-script=build/exports \
		-w -DMETA_NO_HL2SDK -Ibuild -Ibuild/metamod/core -Ibuild/metamod/core/sourcehook -Ibuild/mbedtls-3.6.8/include -Wa,-Ibuild \
		autoupdater.cpp "build/$1"/*.o -o "$2"
}
build x86-linux-gnu.2.28 ../examples/autoupdater.so
build x86_64-linux-gnu.2.28 ../examples/autoupdater.x64.so
