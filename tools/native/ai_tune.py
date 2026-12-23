#!/usr/bin/env python3
"""Tune a computer keeper's game.toml by self-play: candidates against the
original AI, the better ones mutated again.

    tools/native/ai_tune.py --generations 6 --population 8 --out mods/tuned-ai
    tools/native/ai_tune.py --start mods/fiercer-ai/game.toml ...

Each candidate plays keeper 3 against the original on 2-keeper maps, then
keeper 4 (sides swapped), for every seed (game_ai_match --game-config-for:
only its [ai*] keys). A game scores +3 won, -3 lost, else the difference of
creatures, land/40 and kills-losses/5 at the end, clipped to +-3. Some maps
are held out: the best is scored on them too, so it is not fitted to its
training maps alone. Writes <out>/game.toml with the best keys and a note of
its scores.
"""
import argparse
import json
import os
import random
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_launch as launch  # noqa: E402

MATCH = ROOT / "build/native-game-release/game_ai_match"

# key: (table, name, field, default, low, high) - the original's defaults
# for processes and needs; [ai."*"] keys start from the preset (None).
SPACE = {
    "attack": ("ai_processes", "attack", "weight", 400, 0, 800),
    "capture": ("ai_processes", "capture", "weight", 300, 0, 800),
    "gold": ("ai_processes", "gold", "weight", 200, 0, 800),
    "build": ("ai_processes", "build", "weight", 100, 0, 800),
    "beds": ("ai_needs", "beds", "weight", 20, 0, 60),
    "treasury": ("ai_needs", "treasury", "weight", 15, 0, 60),
    "food": ("ai_needs", "food", "weight", 10, 0, 60),
    "min_creatures_to_attack": ("ai", "*", "min_creatures_to_attack", None, 2, 20),
    "attack_skill_level": ("ai", "*", "attack_skill_level", None, 1, 10),
    "attack_cooldown": ("ai", "*", "attack_cooldown", None, 0, 255),
    "attack_superiority": ("ai", "*", "attack_superiority", None, 40, 200),
    "max_imps": ("ai", "*", "max_imps", None, 2, 30),
    "tiles_per_imp": ("ai", "*", "tiles_per_imp", None, 8, 60),
    "dig_gold_below": ("ai", "*", "dig_gold_below", None, 0, 20000),
}


def toml(genes):
    """A game.toml with the genes that are set."""
    tables = {}
    for key, value in genes.items():
        table, name, field, *_ = SPACE[key]
        tables.setdefault((table, name), []).append(f"{field} = {int(value)}")
    out = []
    for (table, name), fields in sorted(tables.items()):
        out.append(f'[{table}."{name}"]' if name == "*" else f"[{table}.{name}]")
        out += fields
        out.append("")
    return "\n".join(out)


def mutate(genes, rng, rate=0.35):
    child = dict(genes)
    for key, (_, _, _, default, low, high) in SPACE.items():
        if rng.random() > rate:
            continue
        base = child.get(key, default if default is not None else (low + high) // 2)
        span = (high - low) * 0.25
        child[key] = int(min(high, max(low, base + rng.gauss(0, span))))
    return child


def play(game, level, seed, minutes, side, config):
    argv = [str(MATCH), game, "--level", level, "--minutes", str(minutes), "--seed", str(seed), "--players", "3,4",
            "--game-config-for", str(side), str(config)]
    out = subprocess.run(argv, capture_output=True, text=True)
    for line in reversed(out.stdout.splitlines()):
        if line.startswith("AI_MATCH "):
            return json.loads(line[9:])
    return None


def score(game, side):
    """+3 won, -3 lost, else the end's difference, clipped."""
    if game is None:
        return 0.0
    mine = next((k for k in game["keepers"] if k["id"] == side), None)
    theirs = next((k for k in game["keepers"] if k["id"] != side), None)
    if mine is None or theirs is None:
        return 0.0
    if game["winner"] == side:
        return 3.0
    if game["winner"] and game["winner"] != side:
        return -3.0
    value = lambda k: k["creatures"][-1] + k["tiles"][-1] / 40 + (k["killed"] - k["lost"]) / 5  # noqa: E731
    return max(-3.0, min(3.0, (value(mine) - value(theirs)) / 5))


def evaluate(args, genes, maps, tag, workdir):
    config = workdir / f"{tag}.toml"
    config.write_text(toml(genes))
    jobs = [(m, s, side) for m in maps for s in range(1, args.seeds + 1) for side in (3, 4)]
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda j: score(play(args.game, j[0], j[1], args.minutes, j[2], config), j[2]), jobs))
    return sum(results) / max(len(results), 1)


def two_keeper_maps(game):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import ai_tournament  # noqa: E402
    return [m for m in ai_tournament.skirmish_maps(game, False) if ai_tournament.keepers(game, m) == 2]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", default=str(launch.DEFAULT_GAME))
    ap.add_argument("--generations", type=int, default=5)
    ap.add_argument("--population", type=int, default=6, help="candidates a generation")
    ap.add_argument("--seeds", type=int, default=1)
    ap.add_argument("--minutes", type=int, default=25)
    ap.add_argument("--holdout", type=int, default=3, help="maps kept out of the search, scored at the end")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--start", help="a game.toml to start from (its keys in SPACE)")
    ap.add_argument("--random-seed", type=int, default=1)
    ap.add_argument("--out", required=True, help="a mod folder: <out>/game.toml is written")
    args = ap.parse_args()
    if not MATCH.is_file():
        sys.exit(f"missing {MATCH}; run tools/native/build.zsh")
    rng = random.Random(args.random_seed)
    maps = two_keeper_maps(args.game)
    rng.shuffle(maps)
    holdout, train = maps[:args.holdout], maps[args.holdout:]
    print(f"training on {len(train)} maps, holding out {', '.join(holdout)}", flush=True)
    out = ROOT / args.out if not Path(args.out).is_absolute() else Path(args.out)
    work = ROOT / ".cache/rea/ai/tune"
    work.mkdir(parents=True, exist_ok=True)
    best = {}
    if args.start:
        import tomllib
        start = tomllib.loads(Path(args.start).read_text())
        for key, (table, name, field, *_rest) in SPACE.items():
            value = start.get(table, {}).get(name, {}).get(field)
            if value is not None:
                best[key] = value
    best_score = evaluate(args, best, train, "gen0-parent", work)
    print(f"start: {best_score:+.2f}  {best}", flush=True)
    for gen in range(1, args.generations + 1):
        children = [mutate(best, rng) for _ in range(args.population)]
        scored = [(evaluate(args, c, train, f"gen{gen}-{i}", work), c) for i, c in enumerate(children)]
        top_score, top = max(scored, key=lambda x: x[0])
        print(f"generation {gen}: best child {top_score:+.2f} (parent {best_score:+.2f})", flush=True)
        if top_score > best_score:
            best_score, best = top_score, top
            print(f"  new best: {best}", flush=True)
    held = evaluate(args, best, holdout, "best-holdout", work) if holdout else float("nan")
    out.mkdir(parents=True, exist_ok=True)
    (out / "game.toml").write_text(
        f"# Tuned by tools/native/ai_tune.py: {args.generations} generations x {args.population}, {args.minutes} min games\n"
        f"# against the original AI on {len(train)} maps (score {best_score:+.2f}; held-out maps {', '.join(holdout)}: {held:+.2f}).\n"
        f"# +3 a win, -3 a loss, else the end's difference in creatures, land and kills.\n\n" + toml(best))
    print(f"wrote {out / 'game.toml'}: training {best_score:+.2f}, held out {held:+.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
