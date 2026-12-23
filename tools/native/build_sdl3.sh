#!/bin/sh
# SDL3 from its source, for a distribution without it (the Linux release is built on Ubuntu 24.04 so
# it runs on glibc 2.39 and newer): pinned, sha256-checked, installed into .cache/deps/sdl3-install.
# Then: CMAKE_PREFIX_PATH=.cache/deps/sdl3-install tools/native/build_webgpu.sh
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DEPS="$ROOT/.cache/deps"
V=3.4.20
SUM=f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f
mkdir -p "$DEPS"
[ -f "$DEPS/SDL3-$V.tar.gz" ] || curl -fsSL -o "$DEPS/SDL3-$V.tar.gz" "https://github.com/libsdl-org/SDL/releases/download/release-$V/SDL3-$V.tar.gz"
[ "$(sha256sum "$DEPS/SDL3-$V.tar.gz" | cut -d' ' -f1)" = "$SUM" ] || { echo "sha256 mismatch: SDL3-$V.tar.gz" >&2; rm -f "$DEPS/SDL3-$V.tar.gz"; exit 1; }
[ -f "$DEPS/sdl3-install/lib/cmake/SDL3/SDL3Config.cmake" ] && exit 0
rm -rf "$DEPS/SDL3-$V" && tar -xzf "$DEPS/SDL3-$V.tar.gz" -C "$DEPS"
cmake -S "$DEPS/SDL3-$V" -B "$DEPS/SDL3-$V/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS/sdl3-install" \
      -DCMAKE_INSTALL_LIBDIR=lib -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_STATIC=OFF >/dev/null
cmake --build "$DEPS/SDL3-$V/build" --target install >/dev/null
