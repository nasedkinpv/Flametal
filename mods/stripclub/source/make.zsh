#!/bin/zsh
# The Strip Club mod's pieces: source/pieces.py -> OBJ -> kmf_tool -> Data/Meshes of this mod.
#   mods/stripclub/source/make.zsh [kmf_tool path]
set -e
mod=${0:A:h:h}
root=${mod:h:h}
tool=${1:-$root/build/native-game-release/kmf_tool}
tmp=$(mktemp -d)
python3 "$mod/source/pieces.py" "$tmp"
mkdir -p "$mod/Data/Meshes"
for f in "$tmp"/*.obj; do
  "$tool" from-obj "$f" "$mod/Data/Meshes/${f:t:r}.kmf" >/dev/null
done
rm -rf "$tmp"
echo "pieces in $mod/Data/Meshes"
