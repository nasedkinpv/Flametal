#!/bin/sh
# Pack a release from a finished build into dist/:
#   tools/native/package.sh linux   <version>   # build/native-webgpu-release  -> flametal-<v>-linux-<x86_64|aarch64>.tar.gz
#   tools/native/package.sh windows <version>   # build/native-webgpu-windows  -> flametal-<v>-windows-x86_64.zip
#   tools/native/package.sh web     <version>   # build/native-webgpu-web      -> flametal-<v>-web.zip
#   tools/native/package.sh macos   <version>   # build/native-host-release    -> flametal-<v>-macos.zip (Flametal.app)
# Each carries the shipped config and mods (without their sources and without the files in
# release-exclusions.txt), LICENSE, NOTICE and the third-party licenses (licenses/).
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
[ $# -eq 2 ] || { echo "usage: $0 linux|windows|web|macos <version>" >&2; exit 2; }
P=$1 V=$2
case $V in
  ''|*[!A-Za-z0-9._+-]*) echo "invalid package version" >&2; exit 2 ;;
esac
case $P in
  linux) NAME="flametal-$V-linux-$(uname -m)" ;;
  windows) NAME="flametal-$V-windows-x86_64" ;;
  web) NAME="flametal-$V-web" ;;
  macos) NAME="flametal-$V-macos" ;;
  *) echo "unknown platform $P" >&2; exit 2 ;;
esac
OUT="$ROOT/dist"
STAGE="$OUT/$NAME"
rm -rf "$STAGE" "$OUT/$NAME.zip" "$OUT/$NAME.tar.gz"
mkdir -p "$STAGE"

shipped() {  # the game's own files beside the program: config/, mods/
  mkdir -p "$1/config"
  cp "$ROOT/config/native-render.toml" "$1/config/"
  cp -R "$ROOT/mods" "$1/mods"
  find "$1/mods" -type d -name source -prune -exec rm -rf {} +
  find "$1/mods" -name .DS_Store -delete
  grep -v '^#' "$ROOT/tools/native/release-exclusions.txt" | while read -r f; do
    [ -n "$f" ] && rm -f "$1/$f"
  done
}
notices() {
  cp "$ROOT/LICENSE" "$ROOT/NOTICE" "$STAGE/"
  cp -R "$ROOT/licenses" "$STAGE/licenses"
}
readme() {  # how to start it, for this platform
  cat > "$STAGE/README.txt" <<EOF
Flametal $V - a native engine for Dungeon Keeper II
https://github.com/nasedkinpv/Flametal

You need your own copy of Dungeon Keeper 2 (GOG 1.7 recommended); no game files are included.
On the first start Flametal looks for it (GOG, Steam, Wine/CrossOver/Lutris installs) or asks for
its folder - the one with Data in it - and remembers it. The game's files are only read.

$1

Your settings, saves and own mods: $2
Another copy of the game later: start it with --choose-game.
EOF
}
zipup() {  # a portable zip (no zip tool needed)
  (cd "$OUT" && cmake -E tar cf "$NAME.zip" --format=zip "$NAME")
}

case $P in
  linux)
    B="$ROOT/build/native-webgpu-release"
    cp "$B/native_play_webgpu" "$STAGE/flametal"
    cp "$ROOT/.cache/deps/wgpu-native-v29.0.1.1-linux-$(uname -m)/lib/libwgpu_native.so" "$STAGE/"
    sdl=$(ldd "$B/native_play_webgpu" | awk '/libSDL3/ {print $3}')
    cp -L "$sdl" "$STAGE/"  # SDL3 travels along: not every distribution has it yet
    shipped "$STAGE"
    # The icon as a freedesktop theme's (hicolor, 16 to 512 pixels) and the script that puts it and a menu
    # entry in the player's desktop; the window carries the same icon itself where a window has one.
    mkdir -p "$STAGE/share/icons"
    cp -R "$ROOT/src/icon/linux/hicolor" "$STAGE/share/icons/"
    cp "$ROOT/tools/native/desktop-entry.sh" "$STAGE/"
    readme "Start: ./flametal  (Vulkan drivers needed; F11 or Alt+Enter: full screen)
In the desktop's menu, with its icon: ./desktop-entry.sh  (out again: ./desktop-entry.sh remove)" "~/.local/share/Dungeon Keeper II"
    notices
    tar -C "$OUT" -czf "$OUT/$NAME.tar.gz" "$NAME"
    ;;
  windows)
    B="$ROOT/build/native-webgpu-windows"
    cp "$B/native_play_webgpu.exe" "$STAGE/Flametal.exe"
    cp "$B/SDL3.dll" "$B/wgpu_native.dll" "$STAGE/"
    shipped "$STAGE"
    readme "Start: Flametal.exe. Windows may warn about an unrecognised app: More info, then Run anyway." "%APPDATA%\\Dungeon Keeper II"
    notices
    zipup
    ;;
  web)
    cp "$ROOT"/build/native-webgpu-web/index.* "$STAGE/"
    cp "$ROOT"/src/icon/web/* "$ROOT/src/native_host_webgpu/web/manifest.webmanifest" "$STAGE/"  # the page's icons
    readme "Serve this folder over http(s) (python3 -m http.server) and open index.html in a browser with WebGPU (Chrome, Edge)." "the browser's storage for this page"
    notices
    zipup
    ;;
  macos)
    APP="$STAGE/Flametal.app"
    mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
    cp "$ROOT/build/native-host-release/native_play" "$APP/Contents/MacOS/Flametal"
    # The icon (src/icon/macos, made from dk2.icon by tools/icon/make_icons.py): Assets.car is the layered icon
    # macOS 26 draws (CFBundleIconName), AppIcon.icns its flat pictures (CFBundleIconFile).
    cp "$ROOT/src/icon/macos/Assets.car" "$ROOT/src/icon/macos/AppIcon.icns" "$APP/Contents/Resources/"
    shipped "$APP/Contents/Resources"
    cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>Flametal</string>
  <key>CFBundleDisplayName</key><string>Dungeon Keeper II</string>
  <key>CFBundleIdentifier</key><string>dev.native.flametal</string>
  <key>CFBundleExecutable</key><string>Flametal</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundleIconName</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>${V#v}</string>
  <key>CFBundleVersion</key><string>${V#v}</string>
  <key>LSMinimumSystemVersion</key><string>26.0</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.strategy-games</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
EOF
    codesign --force --sign - "$APP"  # ad hoc: Apple silicon runs nothing unsigned
    readme "Start: Flametal.app (macOS 26, Apple silicon). It is not notarized: on the first start macOS
refuses it - open System Settings, Privacy & Security, and choose Open Anyway." "~/Library/Application Support/Dungeon Keeper II"
    notices
    (cd "$OUT" && ditto -c -k --norsrc --noextattr --keepParent "$NAME" "$NAME.zip")
    ;;
esac
rm -rf "$STAGE"
ls -l "$OUT/$NAME".*
