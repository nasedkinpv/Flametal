#!/bin/sh
# Build the SDL3 + WebGPU player (Linux; macOS for development): wgpu-native fetched once into
# .cache/deps, the game and the host built into build/native-webgpu-<kind>.
#   tools/native/build_webgpu.sh [Release|Debug]
#   build/native-webgpu-release/native_play_webgpu --game "$GAME" --render-config config/native-render.toml [--fullscreen] [--no-vsync]
# Needs: CMake 3.25+, Ninja, clang (or gcc), SDL3 (Arch: pacman -S sdl3; Debian/Ubuntu: libsdl3-dev).
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
KIND=${1:-Release}
kind=$(printf '%s' "$KIND" | tr '[:upper:]' '[:lower:]')
"$ROOT/tools/native/fetch_wgpu.sh" >/dev/null
BUILD="$ROOT/build/native-webgpu-$kind"
GENERATOR=Ninja
command -v ninja >/dev/null 2>&1 || { GENERATOR="Unix Makefiles"; BUILD="$BUILD-make"; }  # (a Mac without Ninja)
CC=${CC:-clang} CXX=${CXX:-clang++} cmake -S "$ROOT/src/native_host_webgpu" -B "$BUILD" -G "$GENERATOR" -DCMAKE_BUILD_TYPE="$KIND" >/dev/null
cmake --build "$BUILD" --target native_play_webgpu -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
echo "game: $BUILD/native_play_webgpu"
