#!/bin/sh
# Flametal in the desktop's menu, for this user (a Linux release carries this file beside the program):
#   ./desktop-entry.sh           # the entry and the icon, pointing at this folder
#   ./desktop-entry.sh remove    # take both out again
# The entry is dev.native.flametal.desktop - the name the window gives the desktop (its Wayland app id,
# its X11 class), which is how a taskbar or a launcher finds the icon of a running window - and the icon
# goes into the user's hicolor theme under the same name (share/icons here: 16 to 512 pixels).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
DATA=${XDG_DATA_HOME:-$HOME/.local/share}
ID=dev.native.flametal
if [ "${1:-install}" = remove ]; then
  rm -f "$DATA/applications/$ID.desktop"
  [ -d "$DATA/icons/hicolor" ] && find "$DATA/icons/hicolor" -name "$ID.png" -delete
else
  mkdir -p "$DATA/applications" "$DATA/icons"
  cp -R "$HERE/share/icons/hicolor" "$DATA/icons/"
  # Exec is one quoted argument (the folder's name may hold spaces): \ " ` and $ escaped in it, % doubled.
  exe=$(printf '%s' "$HERE/flametal" | sed 's/[\\"`$]/\\&/g; s/%/%%/g')
  cat > "$DATA/applications/$ID.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Dungeon Keeper II (Flametal)
Comment=The native Dungeon Keeper II engine
Exec="$exe"
Path=$HERE
Icon=$ID
Categories=Game;StrategyGame;
Terminal=false
StartupWMClass=$ID
EOF
fi
# The desktops that keep caches of these (neither tool is needed where it is not installed).
if command -v gtk-update-icon-cache >/dev/null 2>&1; then gtk-update-icon-cache -q -t -f "$DATA/icons/hicolor" 2>/dev/null || true; fi
if command -v update-desktop-database >/dev/null 2>&1; then update-desktop-database -q "$DATA/applications" 2>/dev/null || true; fi
