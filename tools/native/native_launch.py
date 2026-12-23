"""Launch helpers shared by the native tools: the game directory, render
config and mod layering, and the merged resource pack. No game logic."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_GAME = Path.home() / "Library/Application Support/Dungeon Keeper II/prefix/drive_c/GOG Games/Dungeon Keeper 2"
USER_PACK = Path.home() / "Library/Application Support/Dungeon Keeper II/resource-pack/textures"


def render_configs(mods):
    """--render-config flags: the base config, then each mod's render.toml."""
    argv = ["--render-config", str(ROOT / "config" / "native-render.toml")]
    for name in mods:
        mod = ROOT / "mods" / name
        if not mod.is_dir():
            sys.exit(f"unknown mod {name}: {mod} does not exist")
        if (mod / "render.toml").is_file():
            argv += ["--render-config", str(mod / "render.toml")]
    return argv
