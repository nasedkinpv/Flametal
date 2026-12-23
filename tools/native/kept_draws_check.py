#!/usr/bin/env python3
"""The kept draws through a dungeon that grows: frames of a level being dug, drawn by a player, must be the frames
the same player draws with its buffers made anew every frame (DK2_BUFFER_CHURN=1: everything a grown buffer needs
written again, every frame) - and no frame may lose its ground. It needs a GPU; no window is opened.

  tools/native/kept_draws_check.py --player build/native-webgpu-release/native_play_webgpu --game "$GAME"

What it caught when written (2026-12-02): the WebGPU host told a regrown buffer by its handle, and a new buffer at
the old one's address - common - was taken for the old: the kept terrain was not written into it and most of the map
went black as a dungeon grew, until each piece was kept again. (Pillow and numpy.)"""
import argparse, os, subprocess, sys, tempfile
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--player", required=True, help="native_play_webgpu")
    ap.add_argument("--game", required=True, help="the Dungeon Keeper 2 folder")
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[2]), help="the repository (config/, mods/)")
    ap.add_argument("--frames", type=int, default=16)
    ap.add_argument("--keep", help="keep the frames in this folder")
    ap.add_argument("extra", nargs="*", help="more arguments for the player (--no-wall-shadows ...)")
    a = ap.parse_args()
    try:
        import numpy as np
        from PIL import Image
    except ImportError:
        print("kept draws check: needs Pillow and numpy", file=sys.stderr)
        return 2
    out = Path(a.keep) if a.keep else Path(tempfile.mkdtemp(prefix="kept-draws-"))
    out.mkdir(parents=True, exist_ok=True)
    script = out / "hide.txt"
    script.write_text("0.5 0.98 0.02 0 35\n")  # H: the interface hidden
    # Level1, its imps set to dig the ground round the heart: 16 frames, 30 apart, as the dungeon grows.
    args = [a.player, "--game", a.game, "--render-config", f"{a.root}/config/native-render.toml", "--mods-root", f"{a.root}/mods",
            "--no-settings", "--no-mods", "--no-sound", "--no-music", "--input-script", str(script), "--level", "Level1", "--seed", "3",
            "--hold-camera", "--look", "16", "28", "--camera-height", "14", "--speed", "8",
            "--capture-after", "60", "--capture-frames", str(a.frames), "--capture-step", "30"]
    for x in range(8, 27):
        for y in range(21, 36):
            args += ["--dig", str(x), str(y)]
    args += a.extra

    def run(name: str, churn: bool):
        env = dict(os.environ, DK2_FIXED_FRAME_MS="16")
        if churn:
            env["DK2_BUFFER_CHURN"] = "1"
        r = subprocess.run(args + ["--capture", str(out / f"{name}.png")], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        frames = sorted(out.glob(f"{name}_*.png"))
        if r.returncode != 0 or len(frames) != a.frames:
            print(f"kept draws check: the player failed ({r.returncode}, {len(frames)} frames)\n{r.stderr[-800:]}", file=sys.stderr)
            sys.exit(1)
        return [np.asarray(Image.open(f).convert("RGB")).astype(np.int32) for f in frames]

    plain, churned = run("plain", False), run("churn", True)
    failed = False
    for i, (p, c) in enumerate(zip(plain, churned)):
        differ = float((np.abs(p - c).max(axis=2) > 8).mean())  # (the liquids run by the clock: a little differs)
        dark = float((p.max(axis=2) < 6).mean())                 # the ground gone: black where it stood
        mean, was = float(p.mean()), float(plain[0].mean())
        bad = differ > 0.02 or mean < 0.7 * was
        failed = failed or bad
        print(f"frame {i:2d}: brightness {mean:5.1f}, black {dark * 100:4.1f} %, unlike the churned {differ * 100:5.2f} %{'  FAIL' if bad else ''}")
    print("kept draws check:", "FAILED" if failed else "ok", f"({out})" if a.keep or failed else "")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
