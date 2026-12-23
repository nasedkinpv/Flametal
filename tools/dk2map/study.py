#!/usr/bin/env python3
"""What the game's own maps are made of, to draw rules for generated ones.
python3 tools/dk2map/study.py GAME [NAME-GLOB ...]   (dk2map_native dump; read-only)
python3 tools/dk2map/study.py GAME --png LEVEL OUT.png [scale]   (its plan, as preview.py draws ours)"""
from collections import Counter, deque
from pathlib import Path
import fnmatch
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
NATIVE = ROOT / "build/native-game-release/dk2map_native"
ROCK, HARD = "Rock", "Impenetrable Rock"


def load(game, level):
    out = subprocess.run([str(NATIVE), "dump", game, f"{game}/Data/editor/maps", level], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors="replace").stdout.splitlines()
    if not out:
        return None
    w, h = map(int, out[0].split())
    names = {}
    for line in out[1 + h:]:
        if line.startswith("t\t"):
            _, i, n = line.split("\t", 2)
            names[int(i)] = n
    grid = [[(names.get(int(t), t), int(o)) for t, o in (c.split(":") for c in row.split())] for row in out[1:1 + h]]
    things = [l.split("\t")[1:] for l in out[1 + h:] if l.startswith("c\t")]
    return w, h, grid, things


def components(grid, w, h, pred):
    seen, comps = set(), []
    for y in range(h):
        for x in range(w):
            if (x, y) in seen or not pred(grid[y][x]):
                continue
            q, cells = deque([(x, y)]), []
            seen.add((x, y))
            while q:
                a, b = q.popleft(); cells.append((a, b))
                for na, nb in ((a + 1, b), (a - 1, b), (a, b + 1), (a, b - 1)):
                    if 0 <= na < w and 0 <= nb < h and (na, nb) not in seen and pred(grid[nb][na]):
                        seen.add((na, nb)); q.append((na, nb))
            comps.append(cells)
    return comps


def study(game, level):
    m = load(game, level)
    if not m:
        return None
    w, h, g, things = m
    inner = [(x, y) for y in range(1, h - 1) for x in range(1, w - 1)]
    kinds = Counter()
    for x, y in inner:
        n, o = g[y][x]
        k = n if n in (ROCK, HARD, "Gold", "Gems", "Water", "Lava", "Dirt Path", "Claimed Path", "Reinforced Wall", "Mana Vault") else ("room" if o != 0 else n)
        kinds[k] += 1
    total = len(inner)
    hearts = [c for c in components(g, w, h, lambda t: t[0] == "Dungeon Heart")]
    dug = lambda t: t[0] not in (ROCK, HARD, "Gold", "Gems", "Water", "Lava", "Edge of Map")
    # liquids: pieces, the biggest, whether one spans the map (edge to edge or most of a side)
    liquid = {}
    for name in ("Water", "Lava"):
        cs = components(g, w, h, lambda t, n=name: t[0] == n)
        if cs:
            big = max(cs, key=len)
            xs, ys = [c[0] for c in big], [c[1] for c in big]
            span = max(max(xs) - min(xs), max(ys) - min(ys)) / max(w, h)
            liquid[name] = (len(cs), len(big), round(span, 2))
    # islands: dug or rock areas wholly inside water/lava
    # dug areas
    dcs = components(g, w, h, dug)
    # gold near hearts
    near = []
    for hc in hearts:
        cx = sum(c[0] for c in hc) / len(hc); cy = sum(c[1] for c in hc) / len(hc)
        r = 15
        cnt = Counter(g[y][x][0] for y in range(max(0, int(cy) - r), min(h, int(cy) + r)) for x in range(max(0, int(cx) - r), min(w, int(cx) + r)))
        near.append((cnt["Gold"], cnt["Gems"], cnt["Dirt Path"], cnt[HARD]))
    rooms = Counter(n for n, o in (g[y][x] for x, y in inner) if o in (1, 2) and n not in ("Claimed Path", "Dirt Path", ROCK, HARD, "Gold", "Gems", "Water", "Lava"))
    who = Counter(("hero" if t[1] == "1" else "neutral" if t[1] == "2" else "keeper") for t in things)
    return dict(level=level, size=f"{w}x{h}", keepers=len(hearts),
                share={k: round(100 * v / total, 1) for k, v in kinds.most_common(9)},
                liquid=liquid, dug_areas=len(dcs), dug_biggest=max((len(c) for c in dcs), default=0),
                near_hearts=near, neutral_room_tiles=dict(rooms), creatures=dict(who))


def png(game, level, out, k=4):
    import preview
    w, h, g, things = load(game, level)
    px = [[preview.colour(n, o) for n, o in row] for row in g]
    for t in things:
        x, y, o = int(t[2]), int(t[3]), int(t[1])
        px[y][x] = (255, 255, 255) if o in (1, 2) else tuple(min(255, c + 90) for c in preview.OWNER.get(o, (200, 200, 200)))
    preview.write(px, w, h, out, k)


def main():
    game = sys.argv[1]
    if len(sys.argv) > 2 and sys.argv[2] == "--png":
        return png(game, sys.argv[3], sys.argv[4], int(sys.argv[5]) if len(sys.argv) > 5 else 4)
    pats = sys.argv[2:] or ["*"]
    maps = sorted(p.stem for p in Path(game, "Data/editor/maps").glob("*.kwd"))
    for name in maps:
        if any(fnmatch.fnmatch(name, p) for p in pats):
            s = study(game, name)
            if s:
                print(s)


if __name__ == "__main__":
    main()
