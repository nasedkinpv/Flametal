#!/bin/zsh
# The Bathhouse mod's pieces: source/pieces.py -> OBJ -> kmf_tool -> Data/Meshes of this mod.
#   mods/bathhouse/source/make.zsh [kmf_tool path]
set -e
mod=${0:A:h:h}
root=${mod:h:h}
tool=${1:-$root/build/native-game-release/kmf_tool}
tmp=$(mktemp -d)
python3 "$mod/source/pieces.py" "$tmp"
mkdir -p "$mod/Data/Meshes"
for n in {0..14}; do
  "$tool" from-obj "$tmp/BATHHOUSE$n.obj" "$mod/Data/Meshes/BATHHOUSE$n.kmf" >/dev/null
done
"$tool" from-obj "$tmp/BATH_FOUNTAIN.obj" "$mod/Data/Meshes/BATH_FOUNTAIN.kmf" >/dev/null
rm -rf "$tmp"
echo "15 pieces and the fountain in $mod/Data/Meshes"
