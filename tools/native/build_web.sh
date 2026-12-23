#!/bin/sh
# Build the game for the browser (Emscripten: SDL3 and Emdawnwebgpu ports) into build/native-webgpu-web:
# index.html, index.js, index.wasm, index.data (the shipped config and mods). Serve that folder over
# http(s) - no special headers (no threads) - and open index.html in a browser with WebGPU; the page
# asks for the player's Dungeon Keeper 2 folder and keeps a copy in the browser's storage.
#   tools/native/build_web.sh
#   python3 -m http.server -d build/native-webgpu-web 8000
# Needs: Emscripten 4.0.10+ (Arch: pacman -S emscripten; elsewhere emsdk), CMake, Ninja.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
[ -d /usr/lib/emscripten ] && PATH="/usr/lib/emscripten:$PATH"
BUILD="$ROOT/build/native-webgpu-web"
emcmake cmake -S "$ROOT/src/native_host_webgpu" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" --target native_play_webgpu
echo "page: $BUILD/index.html"
