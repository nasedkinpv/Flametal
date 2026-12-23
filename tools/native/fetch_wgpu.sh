#!/bin/sh
# wgpu-native (Apache-2.0 / MIT), the webgpu.h implementation the SDL3 + WebGPU host links on Linux,
# Windows and (for development) macOS - docs/BUILDING.md. A pinned release from
# github.com/gfx-rs/wgpu-native, its sha256 checked, unpacked into .cache/deps (never the repo).
# Usage: tools/native/fetch_wgpu.sh [linux-x86_64|linux-aarch64|macos-aarch64|windows-x86_64-msvc]
set -eu
VERSION=v29.0.1.1
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
if [ $# -ge 1 ]; then platform=$1; else
  case "$(uname -s)-$(uname -m)" in
    Linux-x86_64) platform=linux-x86_64 ;;
    Linux-aarch64) platform=linux-aarch64 ;;
    Darwin-arm64) platform=macos-aarch64 ;;
    *) echo "fetch_wgpu: no release for $(uname -s)-$(uname -m)" >&2; exit 2 ;;
  esac
fi
case "$platform" in
  linux-x86_64) sum=95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a ;;
  linux-aarch64) sum=015fcdf1dbae82e614a783cc38017e5399ae0927a889fe9b69c9b664bc61b47a ;;
  macos-aarch64) sum=a5797a37b1adf720bcd5dcffb291edbbd5b7b14be0a3874c28e6393a655a7a3e ;;
  windows-x86_64-msvc) sum=7e67d7445c42aeb85e30f88930fd8d7d83ee769e3390aeb1ada75ebf3cf78132 ;;
  *) echo "fetch_wgpu: unknown platform $platform" >&2; exit 2 ;;
esac
dest="$ROOT/.cache/deps/wgpu-native-$VERSION-$platform"
[ -f "$dest/include/webgpu/webgpu.h" ] && { echo "$dest"; exit 0; }
zip="$ROOT/.cache/deps/wgpu-$platform-release-$VERSION.zip"
mkdir -p "$ROOT/.cache/deps"
curl -fsSL -o "$zip" "https://github.com/gfx-rs/wgpu-native/releases/download/$VERSION/wgpu-$platform-release.zip"
if [ -n "$sum" ]; then
  got=$( (sha256sum "$zip" 2>/dev/null || shasum -a 256 "$zip") | cut -d' ' -f1)
  [ "$got" = "$sum" ] || { echo "fetch_wgpu: sha256 mismatch for $zip ($got)" >&2; rm -f "$zip"; exit 1; }
fi
rm -rf "$dest"; mkdir -p "$dest"
(cd "$dest" && unzip -q "$zip")
echo "$dest"
