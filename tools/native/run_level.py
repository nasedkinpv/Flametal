#!/usr/bin/env python3
"""Play any original level in the native game (native_play: no Wine, no original runtime).

    tools/native/run_level.py --level Level1 --out .cache/rea/runs/lvl-1
    tools/native/run_level.py --level Level1 --snapshot --out ...   # capture one frame, exit
    tools/native/run_level.py --list                                  # level names

Camera: WASD/arrows move, Q/E turn, wheel or +/- zoom, R reset. Close the
window to end. Bloom, ray-traced shadows and HD textures are on by default.
"""
import argparse
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_launch as launch  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--level")
    ap.add_argument("--possess", action="store_true", help="cast Possession on the keeper's first creature (not an imp) at start")
    ap.add_argument("--all-levels", action="store_true", help="every campaign level open in the menu")
    ap.add_argument("--menu", action="store_true", help="start in the level menu (and come back to it after skirmish games)")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--out", help="directory for the log and the snapshot (default .cache/rea/runs/level-<time>)")
    ap.add_argument("--game", default=str(launch.DEFAULT_GAME))
    ap.add_argument("--mod", action="append", default=[])
    ap.add_argument("--no-hd", action="store_true")
    ap.add_argument("--no-bloom", action="store_true")
    ap.add_argument("--no-rt-shadows", dest="rt_shadows", action="store_false",
                    help="no ray-traced shadows (on by default; the host suspends them when they cost too much)")
    ap.add_argument("--shadows", type=int,
                    help="the original's dynamic shadows: 0 off, 3 per light (drawn whenever the host is not tracing)")
    ap.add_argument("--hud", action="store_true", help="Metal performance HUD in the window (FPS, GPU time)")
    ap.add_argument("--rt-budget-ms", type=float, help="GPU ms per frame RT may push a frame to before the host suspends it (default 16.7)")
    ap.add_argument("--rt-lights", type=int, help="lights traced per draw, 1..8 (host default 8)")
    ap.add_argument("--rt-strength", type=float,
                    help="ray-traced shadow strength (render policy: 1 = physical share of the light)")
    ap.add_argument("--snapshot", action="store_true")
    ap.add_argument("--snapshot-after", type=int, default=60)
    ap.add_argument("--dig", nargs=2, type=int, action="append", default=[], metavar=("X", "Y"),
                    help="order tile X Y dug at start (repeatable)")
    ap.add_argument("--computer", type=int, action="append", default=[], metavar="PLAYER",
                    help="that keeper plays itself (repeatable; 3 is you)")
    ap.add_argument("--no-fog", action="store_true", help="no fog of war")
    ap.add_argument("--input-script", help="scripted pointer: lines 'seconds x y buttons' (x, y 0..1 from the top)")
    ap.add_argument("--no-sound", action="store_true")
    ap.add_argument("--skirmish", action="store_true", help="everything available, the last keeper standing wins")
    ap.add_argument("--teams", help="allies, e.g. 3+4,5+6 (the last side standing wins)")
    ap.add_argument("--ai-level", type=int, help="skirmish computer difficulty: 0 Master .. 8 Paranoid (default 1 Conqueror), -1 the level's own")
    ap.add_argument("--all-rooms", action="store_true", help="sandbox: every room can be built")
    ap.add_argument("--build", nargs=3, action="append", default=[], metavar=("ROOM", "X", "Y"),
                    help="place a room tile at start (Rooms.kwd name)")
    ap.add_argument("--look", nargs=2, type=int, metavar=("X", "Y"), help="camera starts over tile X Y")
    ap.add_argument("--camera-height", type=float, help="and this high (2..64)")
    ap.add_argument("--hold-camera", action="store_true", help="the level's script moves no camera (its opening flight, zooms)")
    ap.add_argument("--gold", type=int, default=0, help="gold added to the player's stores at start")
    ap.add_argument("--mana", type=int, default=0, help="mana added at start (sandbox)")
    ap.add_argument("--spawn", nargs=4, action="append", default=[], metavar=("CREATURE", "PLAYER", "X", "Y"),
                    help="extra creature at start (player 1 = heroes)")
    ap.add_argument("--speed", type=float, default=1.0, help="simulation time scale")
    ap.add_argument("--seed", type=int, help="the game's random seed (default: a new one each game)")
    a = ap.parse_args()
    maps = Path(a.game) / "Data/editor/maps"
    if a.list:
        print("\n".join(sorted(p.name[:-7] for p in maps.glob("*Map.kld"))))
        return 0
    if not (a.level or a.menu):
        ap.error("--level or --menu is required")
    binary = ROOT / "build/native-host-release/native_play"
    if not binary.is_file():
        sys.exit(f"missing {binary}; run tools/native/build.zsh")
    out = Path(a.out or ROOT / f".cache/rea/runs/level-{int(time.time())}").resolve()
    out.mkdir(parents=True, exist_ok=False)

    play = [str(binary), "--game", a.game] + (["--level", a.level] if a.level else []) + (["--menu"] if a.menu else [])
    for x, y in a.dig:
        play += ["--dig", str(x), str(y)]
    for player in a.computer:
        play += ["--computer", str(player)]
    if a.no_fog:
        play += ["--no-fog"]
    if a.input_script:
        play += ["--input-script", str(Path(a.input_script).resolve())]
    if a.no_sound:
        play += ["--no-sound"]
    if a.skirmish:
        play += ["--skirmish"]
    if a.teams:
        play += ["--teams", a.teams]
    if a.all_levels:
        play += ["--all-levels"]
    if a.possess:
        play += ["--possess"]
    if a.ai_level is not None:
        play += ["--ai-level", str(a.ai_level)]
    if a.all_rooms:
        play += ["--all-rooms"]
    for room, x, y in a.build:
        play += ["--build", room, x, y]
    for creature, player, x, y in a.spawn:
        play += ["--spawn", creature, player, x, y]
    if a.gold:
        play += ["--gold", str(a.gold)]
    if a.mana > 0:
        play += ["--mana", str(a.mana)]
    if a.look:
        play += ["--look", str(a.look[0]), str(a.look[1])]
    if a.camera_height:
        play += ["--camera-height", str(a.camera_height)]
    if a.hold_camera:
        play += ["--hold-camera"]
    if a.speed != 1.0:
        play += ["--speed", str(a.speed)]
    if a.seed:
        play += ["--seed", str(a.seed)]
    play += launch.render_configs([])  # the base config; the game layers the mods' own (src/native_game/Mods.h)
    play += ["--mods-root", str(ROOT / "mods")]
    for name in a.mod:  # these for this run; none given: the player's settings say which are on
        if not (ROOT / "mods" / name).is_dir():
            sys.exit(f"unknown mod {name}")
        play += ["--mod", name]
    if a.shadows is not None:  # else the player's setting (the game drops them while the host traces)
        play += ["--shadows", str(a.shadows)]
    if (ROOT / "config" / "game.toml").is_file():
        play += ["--game-config", str(ROOT / "config" / "game.toml")]
    if a.no_bloom:
        play += ["--no-bloom"]
    if not a.rt_shadows:
        play += ["--no-rt-shadows"]
    if a.rt_strength is not None:
        play += ["--rt-strength", str(a.rt_strength)]
    if a.rt_budget_ms:
        play += ["--rt-budget-ms", str(a.rt_budget_ms)]
    if a.rt_lights:
        play += ["--rt-lights", str(a.rt_lights)]
    if a.no_hd:
        play += ["--no-hd"]
    if a.hud:
        play += ["--hud"]
    shot = out / "capture" / "snapshot.png"
    if a.snapshot:
        shot.parent.mkdir()
        play += ["--capture", str(shot), "--capture-after", str(a.snapshot_after)]
    with open(out / "play.log", "w") as log:
        rc = subprocess.call(play, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT)
    print(f"native_play exit {rc}: {shot if a.snapshot and shot.is_file() else out / 'play.log'}")
    return 1 if a.snapshot and not shot.is_file() else rc

if __name__ == "__main__":
    sys.exit(main())
