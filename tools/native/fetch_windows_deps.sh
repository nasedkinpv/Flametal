#!/bin/sh
# For a Windows build made on Linux (mingw-w64, cmake/toolchain-mingw64.cmake): SDL3's mingw
# development files and wgpu-native's x86_64 GNU build, pinned and sha256-checked, into .cache/deps.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DEPS="$ROOT/.cache/deps"
mkdir -p "$DEPS"
fetch() {  # url file sha256
  [ -f "$DEPS/$2" ] || curl -fsSL -o "$DEPS/$2" "$1"
  got=$( (sha256sum "$DEPS/$2" 2>/dev/null || shasum -a 256 "$DEPS/$2") | cut -d' ' -f1)
  [ "$got" = "$3" ] || { echo "sha256 mismatch: $2 ($got)" >&2; rm -f "$DEPS/$2"; exit 1; }
}
fetch https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-devel-3.4.20-mingw.tar.gz \
  SDL3-devel-3.4.20-mingw.tar.gz d2d3bf3fb97a90b22e908a306d7362631ef1bab229d988fe6669595dc29cd9ed
fetch https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-windows-x86_64-gnu-release.zip \
  wgpu-windows-x86_64-gnu-release-v29.0.1.1.zip d471e3614733c1d4ddd61bfd19868356477d0d37bf531bf8c6cb64a7f579bd2a
[ -d "$DEPS/SDL3-3.4.20" ] || tar -xzf "$DEPS/SDL3-devel-3.4.20-mingw.tar.gz" -C "$DEPS"
w="$DEPS/wgpu-native-v29.0.1.1-windows-x86_64-gnu"
[ -f "$w/include/webgpu/webgpu.h" ] || { rm -rf "$w"; mkdir -p "$w"; (cd "$w" && unzip -q "$DEPS/wgpu-windows-x86_64-gnu-release-v29.0.1.1.zip"); }
echo "$DEPS/SDL3-3.4.20/x86_64-w64-mingw32"
echo "$w"
