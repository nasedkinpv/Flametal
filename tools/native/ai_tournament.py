#!/usr/bin/env python3
"""Computer keepers against each other, many games at once, summed up.

    tools/native/ai_tournament.py                                  # every skirmish map, 3 seeds, 30 min
    tools/native/ai_tournament.py --maps Alcatraz Caverns --seeds 5 --minutes 45
    tools/native/ai_tournament.py --mod fiercer-ai --compare       # the mod against the original AI
    tools/native/ai_tournament.py --list                           # skirmish maps and their keepers

Each game is build/native-game-release/game_ai_match; its last line
(AI_MATCH {json}) is what is summed: who won and when, the first attack,
and per minute each keeper's gold, creatures and land. --out keeps every
game's line (JSON lines) to compare runs later.
"""
import argparse
import json
import os
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_launch as launch  # noqa: E402

MATCH = ROOT / "build/native-game-release/game_ai_match"


def skirmish_maps(game, fan):
    """The skirmish maps; `fan` adds the community maps a GOG copy carries (Whynots ...)."""
    names = sorted(p.name[:-7] for p in (Path(game) / "Data/editor/maps").glob("*Map.kld"))
    skip = ("level", "secret", "mpd", "frontend", "tutorial") + (() if fan else ("whynot",))
    return [n for n in names if not n.lower().startswith(skip)]


def keepers(game, name):
    out = subprocess.run([str(MATCH), game, "--level", name, "--minutes", "0", "--peace"], capture_output=True, text=True)
    for line in out.stdout.splitlines():
        if line.startswith("AI_MATCH "):
            return len(json.loads(line[9:])["keepers"])
    return 0


def play(game, name, seed, minutes, configs, ai_level):
    argv = [str(MATCH), game, "--level", name, "--minutes", str(minutes), "--seed", str(seed)]
    for c in configs:
        argv += ["--game-config", str(c)]
    if ai_level is not None:
        argv += ["--ai-level", str(ai_level)]
    out = subprocess.run(argv, capture_output=True, text=True)
    for line in reversed(out.stdout.splitlines()):
        if line.startswith("AI_MATCH "):
            return json.loads(line[9:])
    return {"level": name, "seed": seed, "error": (out.stderr or out.stdout)[-300:]}


def at(series, minute):
    return series[min(minute, len(series) - 1)] if series else 0


def top(maps, n=2):
    """The biggest keys of summed {key: count} maps, as one short string."""
    total = {}
    for m in maps:
        for k, v in m.items():
            total[k] = total.get(k, 0) + v
    return ",".join(k for k, _ in sorted(total.items(), key=lambda kv: -kv[1])[:n]) or "-"


def never(maps):
    """Room jobs no creature of any keeper started."""
    seen = set(k for m in maps for k in m)
    return ",".join(j for j in ("research", "train", "manufacture", "pray", "gamble", "guard", "torture") if j not in seen) or "-"


def summary(games, minutes):
    ok = [g for g in games if "error" not in g]
    decided = [g for g in ok if g["winner"]]
    keeper_rows = [k for g in ok for k in g["keepers"]]
    attacks = [k["firstAttack"] for k in keeper_rows if k["firstAttack"] >= 0]
    mid = minutes // 2
    by_status = {}
    for k in keeper_rows:
        by_status[k["status"]] = by_status.get(k["status"], 0) + 1
    med = lambda xs: statistics.median(xs) if xs else float("nan")  # noqa: E731
    return {
        "games": len(ok),
        "errors": len(games) - len(ok),
        "decided": len(decided),
        "win_minutes": med([g["minutes"] for g in decided]),
        "attacked": f"{sum(1 for k in keeper_rows if k['firstAttack'] >= 0)}/{len(keeper_rows)}",
        "first_attack": med(attacks),
        f"creatures@{mid}": med([at(k["creatures"], mid) for k in keeper_rows]),
        "creatures_end": med([at(k["creatures"], minutes) for k in keeper_rows]),
        f"gold@{mid}": med([at(k["gold"], mid) for k in keeper_rows]),
        "tiles_end": med([at(k["tiles"], minutes) for k in keeper_rows]),
        "killed": sum(k["killed"] for k in keeper_rows),
        "lost": sum(k["lost"] for k in keeper_rows),
        "beaten_by_heroes": by_status.get(3, 0),
        "beaten_by_keeper": by_status.get(1, 0),
        "researched": med([len(k.get("researched", [])) for k in keeper_rows]),
        "happy_%": med([100 * k["mood"][0] / max(sum(k["mood"]), 1) for k in keeper_rows if "mood" in k]),
        "grumble": top([k.get("grumbled", {}) for k in keeper_rows]),
        "went": top([k.get("went", {}) for k in keeper_rows], 4),
        "never_went": never([k.get("went", {}) for k in keeper_rows]),
    }


def run(args, configs, label):
    jobs = [(m, s) for m in args.maps for s in range(1, args.seeds + 1)]
    print(f"{label}: {len(jobs)} games ({len(args.maps)} maps x {args.seeds} seeds, {args.minutes} min) on {args.jobs} cores", flush=True)
    with ThreadPoolExecutor(args.jobs) as pool:
        games = list(pool.map(lambda j: play(args.game, j[0], j[1], args.minutes, configs, args.ai_level), jobs))
    for g in games:
        if "error" in g:
            print(f"  {g['level']} seed {g['seed']}: {g['error']}")
    if args.out:
        with open(args.out, "a") as f:
            for g in games:
                f.write(json.dumps(dict(g, run=label)) + "\n")
    return games


def table(rows):
    keys = list(next(iter(rows.values())).keys())
    width = max(len(k) for k in keys)
    print(f"{'':{width}}  " + "  ".join(f"{name:>14}" for name in rows))
    for k in keys:
        cells = []
        for r in rows.values():
            v = r[k]
            cells.append(f"{v:>14.1f}" if isinstance(v, float) else f"{v!s:>14.14}")
        print(f"{k:{width}}  " + "  ".join(cells))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", default=str(launch.DEFAULT_GAME))
    ap.add_argument("--maps", nargs="*", help="skirmish maps (default: all of them)")
    ap.add_argument("--seeds", type=int, default=3)
    ap.add_argument("--minutes", type=int, default=30)
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--ai-level", type=int, help="0 Master .. 8 Paranoid (default Conqueror)")
    ap.add_argument("--mod", action="append", default=[], help="a mod whose game.toml applies (repeatable)")
    ap.add_argument("--compare", action="store_true", help="also play without the mods and show both")
    ap.add_argument("--per-map", action="store_true", help="a column per map")
    ap.add_argument("--out", help="append every game as a JSON line here")
    ap.add_argument("--fan-maps", action="store_true", help="the community maps too")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    if not MATCH.is_file():
        sys.exit(f"missing {MATCH}; run tools/native/build.zsh")
    if not args.maps:
        args.maps = [m for m in skirmish_maps(args.game, args.fan_maps) if keepers(args.game, m) >= 2]
    if args.list:
        for m in args.maps:
            print(f"{m}: {keepers(args.game, m)} keepers")
        return 0
    configs = [ROOT / "mods" / m / "game.toml" for m in args.mod]
    for c in configs:
        if not c.is_file():
            sys.exit(f"no {c}")
    label = "+".join(args.mod) or "original"
    games = run(args, configs, label)
    rows = {label: summary(games, args.minutes)}
    if args.per_map:
        for m in args.maps:
            rows[m] = summary([g for g in games if g.get("level") == m], args.minutes)
    if args.compare and configs:
        rows["original"] = summary(run(args, [], "original"), args.minutes)
    print()
    table(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
