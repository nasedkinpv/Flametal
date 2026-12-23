"""Generated skirmish maps: a BSP dungeon layout (dgen_layout, libs/dgen-8dfa5d2) laid out by our rules.

The rules (docs/MAPS.md, "Generated maps"):
- The generator's paths are the only ground dug before play: corridors one tile wide (Dirt Path).
- Each generator room is a *site*. A site holds at most one thing: a keeper's heart (5x5, a tile
  of claimed floor round it), or one room of the map's (5x5; a temple 7x7) at its centre, walls
  tight. The rest of the site stays rock; the site's entrances are carried on to the room.
- Sites are given out by how far they are from each heart along the dug ground: near sites to
  what a keeper should find first, far ones to secrets and strong guards. Every keeper gets its
  own near sites, the enemies' too.
- A secret is a site whose corridor is filled for a few tiles and whose room sits in undiggable
  rock, the filled side the one way in.
- Unused sites are filled back; their corridors end in rock. Details: gold along corridors,
  pools of water or lava in the rock away from everything dug (a corridor crossing water
  becomes a bridge), gems far from every heart.

A map's make.py builds a Map, calls these, and writes its TOML; dk2map.py checks and builds it.
"""
from collections import deque
from pathlib import Path
import json
import random
import subprocess

ROOT = Path(__file__).resolve().parents[2]
TOOL = [ROOT/"build/native-game-release/dgen_layout"]


def dgen(width, height, seed, **params):
    """The generator's rooms, entrances and paths for a width x height area."""
    exe = next((p for p in TOOL if p.exists()), TOOL[0])
    args = [str(exe), str(width), str(height), str(seed)] + [f"{k}={v}" for k, v in params.items()]
    return json.loads(subprocess.run(args, check=True, stdout=subprocess.PIPE, text=True).stdout)


class Site:
    def __init__(self, x, y, w, h):
        self.x, self.y, self.w, self.h = x, y, w, h
        self.entrances = []
        self.used = None   # what it holds
        self.dist = {}     # owner -> tiles along dug ground from that keeper's heart

    @property
    def centre(self):
        return self.x + self.w // 2, self.y + self.h // 2

    def contains(self, x, y):
        return self.x <= x < self.x + self.w and self.y <= y < self.y + self.h


class Map:
    """A grid of legend characters; '#' rock, '.' dug, 'X' the frame."""

    def __init__(self, width, height, seed):
        self.w, self.h = width, height
        self.g = [['#'] * width for _ in range(height)]
        self.rng = random.Random(seed)
        self.seed = seed
        self.sites = []
        self.spawns, self.pools, self.routes = [], [], []
        self.hearts = {}  # owner -> (x, y) of the heart's top-left

    # --- drawing -------------------------------------------------------------------------
    def inside(self, x, y):
        return 0 < x < self.w - 1 and 0 < y < self.h - 1

    def get(self, x, y):
        return self.g[y][x] if 0 <= x < self.w and 0 <= y < self.h else 'X'

    def put(self, x, y, c):
        if self.inside(x, y):
            self.g[y][x] = c

    def rect(self, x0, y0, w, h, c):
        for y in range(y0, y0 + h):
            for x in range(x0, x0 + w):
                self.put(x, y, c)

    def ring(self, x0, y0, w, h, c, keep=''):
        for y in range(y0, y0 + h):
            for x in range(x0, x0 + w):
                if (x in (x0, x0 + w - 1) or y in (y0, y0 + h - 1)) and self.get(x, y) not in keep:
                    self.put(x, y, c)

    def line(self, x0, y0, x1, y1, c='.', over='#%g'):
        """An L of dug ground from one point to another (x first), only through rock."""
        x, y = x0, y0
        while True:
            if self.get(x, y) in over:
                self.put(x, y, c)
            if (x, y) == (x1, y1):
                return
            if x != x1:
                x += 1 if x1 > x else -1
            else:
                y += 1 if y1 > y else -1

    def blob(self, cx, cy, r, c, rough=0.3, only='#'):
        for y in range(cy - r - 1, cy + r + 2):
            for x in range(cx - r - 1, cx + r + 2):
                d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
                if d <= r * (1 - rough * self.rng.random()) and self.get(x, y) in only:
                    self.put(x, y, c)

    # --- the layout ------------------------------------------------------------------------
    def generate(self, x0, y0, w, h, **params):
        """Lay the generator's corridors over (x0, y0, w, h) and record its rooms as sites."""
        d = dgen(w, h, self.seed, **params)
        for px, py, dx, dy in d["paths"]:
            self.line(x0 + px, y0 + py, x0 + px + dx, y0 + py + dy)
        for rx, ry, rw, rh in d["rooms"]:
            self.sites.append(Site(x0 + rx, y0 + ry, rw, rh))
        for ex, ey in d["entrances"]:
            ex, ey = x0 + ex, y0 + ey
            for s in self.sites:
                if s.x - 1 <= ex <= s.x + s.w and s.y - 1 <= ey <= s.y + s.h:
                    s.entrances.append((ex, ey))
                    break

    def site_near(self, x, y, min_size=0, free=True):
        best = None
        for s in self.sites:
            if (free and s.used) or min(s.w, s.h) < min_size:
                continue
            cx, cy = s.centre
            d = (cx - x) ** 2 + (cy - y) ** 2
            if best is None or d < best[0]:
                best = (d, s)
        return best[1] if best else None

    def place(self, site, c, size=5, what=None, owner_ring=None):
        """One room of `size` (or a w x h tuple) at the site's centre, its entrances carried to it."""
        w, h = size if isinstance(size, tuple) else (size, size)
        cx, cy = site.centre
        x0, y0 = cx - w // 2, cy - h // 2
        self.rect(x0, y0, w, h, c)
        if owner_ring:
            self.ring(x0 - 1, y0 - 1, w + 2, h + 2, owner_ring)
        for ex, ey in site.entrances:  # straight on from the entrance to the room's nearest edge
            tx = min(max(ex, x0), x0 + w - 1)
            ty = min(max(ey, y0), y0 + h - 1)
            self.line(ex, ey, tx, ty, '.')
        site.used = what or c
        site.room = (x0, y0, w, h)
        return x0, y0

    def heart(self, owner, site, heart_char, floor_char):
        x0, y0 = self.place(site, heart_char, 5, f"heart {owner}", owner_ring=floor_char)
        self.hearts[owner] = (x0, y0)
        return x0, y0

    def measure(self):
        """Each site's distance from each heart along dug ground (rooms and claimed floor too)."""
        walk = set('.=1234567')
        for owner, (hx, hy) in self.hearts.items():
            dist = {}
            q = deque()
            for x in range(hx - 1, hx + 6):
                for y in range(hy - 1, hy + 6):
                    dist[(x, y)] = 0
                    q.append((x, y))
            while q:
                x, y = q.popleft()
                for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    if (nx, ny) in dist or not self.inside(nx, ny):
                        continue
                    c = self.get(nx, ny)
                    if c in walk or any(s.contains(nx, ny) for s in self.sites if not s.used):
                        dist[(nx, ny)] = dist[(x, y)] + 1
                        q.append((nx, ny))
            for s in self.sites:
                ds = [dist[e] for e in s.entrances if e in dist]
                s.dist[owner] = min(ds) if ds else 10 ** 6

    def nearest(self, owner, lo=0, hi=10 ** 6, min_size=0, pick=0):
        """A free site lo..hi tiles from `owner`'s heart, the `pick`-th nearest."""
        free = sorted((s for s in self.sites if not s.used and lo <= s.dist.get(owner, 10 ** 6) <= hi and min(s.w, s.h) >= min_size),
                      key=lambda s: s.dist[owner])
        return free[min(pick, len(free) - 1)] if free else None

    def secret(self, site, c, size=5, what=None, fill=3):
        """A room walled in undiggable rock with one diggable tile in that wall, on the side
        towards the site's nearest way in (south when it has none): found by digging."""
        x0, y0 = self.place(site, c, size, what or c)
        w, h = (size, size) if not isinstance(size, tuple) else size
        for y in range(site.y - 1, site.y + site.h + 1):  # the ways carried to it are rock again
            for x in range(site.x - 1, site.x + site.w + 1):
                if self.get(x, y) == '.' and not (x0 <= x < x0 + w and y0 <= y < y0 + h):
                    self.put(x, y, '#')
        self.ring(x0 - 1, y0 - 1, w + 2, h + 2, '%')
        cx, cy = x0 + w // 2, y0 + h // 2
        ex, ey = min(site.entrances, key=lambda e: abs(e[0] - cx) + abs(e[1] - cy)) if site.entrances else (cx, y0 + h + 5)
        dx, dy = ex - cx, ey - cy
        if abs(dx) > abs(dy):
            gx, gy, sx, sy = (x0 + w if dx > 0 else x0 - 1), cy, (1 if dx > 0 else -1), 0
        else:
            gx, gy, sx, sy = cx, (y0 + h if dy > 0 else y0 - 1), 0, (1 if dy > 0 else -1)
        for k in range(4):  # the gap, and rock out to the chamber past any undiggable
            t = self.get(gx + sx * k, gy + sy * k)
            if k == 0 or t == '%':
                self.put(gx + sx * k, gy + sy * k, '#')
            elif t != '%':
                break
        return x0, y0

    def eternal_gold(self, site, guards=(), level=5, length=5):
        """The rare seam of gems (gold that never runs out) along a chamber's wall: always reachable
        by digging; with `guards`, heroes on a dug ledge beside it keep it."""
        site.used = "eternal gold"
        self.vein(site, length, '*')
        if guards:
            cx, cy = site.centre
            self.blob(cx, cy, 2, '.', 0.2, only='#g')
            for k, n in enumerate(guards):
                self.spawn(n, 1, cx - 1 + k % 3, cy - 1 + k // 3, level)

    def reachable(self, x, y):
        """Whether (x, y) can be dug or walked to from some heart (after dig_measure)."""
        return any((x, y) in t for t in getattr(self, "tile_dist", {}).values())

    def high_road(self, a, b, plug=12):
        """The main road between two keepers' hearts: the cheapest way by digging (rock and gold
        cost three, dug ground and bridges one, never undiggable or open liquid), dug out but for a
        plug of `plug` rock tiles at each end - homes stay closed, yet a computer keeper finds the
        way short enough to attack (ComputerKeeper's kMaxAttackDig, 40 tiles)."""
        import heapq
        cost = lambda c: 1 if c in '.=12345' else 3 if c in '#g' else 25 if c in '~^' else None  # water, lava: a bridge
        (ax, ay), (bx, by) = self.hearts[a], self.hearts[b]
        start = [(x, y) for x in range(ax - 1, ax + 6) for y in (ay - 1, ay + 5)] + [(x, y) for y in range(ay, ay + 5) for x in (ax - 1, ax + 5)]
        goal = set((x, y) for x in range(bx - 1, bx + 6) for y in (by - 1, by + 5)) | set((x, y) for y in range(by, by + 5) for x in (bx - 1, bx + 5))
        dist, prev, q = {p: 0 for p in start}, {}, [(0, p) for p in start]
        heapq.heapify(q)
        end = None
        while q:
            d, (x, y) = heapq.heappop(q)
            if (x, y) in goal:
                end = (x, y)
                break
            if d > dist[(x, y)]:
                continue
            for n in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                c = cost(self.get(*n)) if self.inside(*n) else None
                if c is not None and d + c < dist.get(n, 1 << 30):
                    dist[n], prev[n] = d + c, (x, y)
                    heapq.heappush(q, (d + c, n))
        if end is None:
            return 0
        path = [end]
        while path[-1] in prev:
            path.append(prev[path[-1]])
        path.reverse()
        for p in path:  # where it crosses water or lava, a stone bridge
            if self.get(*p) in '~^':
                self.put(*p, '=')
        rock = [p for p in path if self.get(*p) in '#g']
        for p in rock[plug:len(rock) - plug]:
            if self.get(*p) == '#':
                self.put(*p, '.')
        return len(path)

    def keep_diggers_away(self, d=80, diggers=("Dwarf",)):
        """No hero that tunnels (a dwarf) within `d` tiles of digging of any heart: it would be at
        a keeper's walls in the first minutes. Call after dig_measure() with every heart placed."""
        near = lambda x, y: any(t.get((x, y), 10 ** 6) < d for t in self.tile_dist.values())
        self.spawns = [sp for sp in self.spawns if not (sp[0] in diggers and sp[1] == 1 and near(sp[2], sp[3]))]

    def too_near(self, site, d):
        """Whether a site lies within `d` tiles of digging of any keeper's heart."""
        return any(v < d for v in site.dist.values())

    def _from(self, ex, ey, x0, y0, w, h, n):
        out, x, y = [], ex, ey
        tx, ty = min(max(ex, x0), x0 + w - 1), min(max(ey, y0), y0 + h - 1)
        while (x, y) != (tx, ty) and len(out) < n:
            out.append((x, y))
            if x != tx:
                x += 1 if tx > x else -1
            else:
                y += 1 if ty > y else -1
        out = [p for p in out if not (x0 <= p[0] < x0 + w and y0 <= p[1] < y0 + h)]
        return out

    def junctions(self):
        """An unused site with two or more ways in becomes a crossing of one-tile corridors, so the
        ways still meet; with one way in it stays rock (a dead end to dig on from)."""
        for s in self.sites:
            if s.used or len(s.entrances) < 2:
                continue
            cx, cy = s.centre
            for ex, ey in s.entrances:
                self.line(ex, ey, cx, cy)
            s.used = "crossing"

    def lake(self, cx, cy, r, char='~', bridge='='):
        """Water (or lava) over rock round (cx, cy); dug ground under it a bridge."""
        for y in range(cy - r - 1, cy + r + 2):
            for x in range(cx - r - 1, cx + r + 2):
                d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
                if d <= r * (1 - 0.3 * self.rng.random()):
                    c = self.get(x, y)
                    if c == '.':
                        self.put(x, y, bridge)
                    elif c in '#g':
                        self.put(x, y, char)

    def details(self, table, share=1.0):
        """The remaining sites, each given one small thing from `table`: (weight, fn(site))."""
        free = [s for s in self.sites if not s.used]
        self.rng.shuffle(free)
        total = sum(w for w, _ in table)
        for s in free[:int(len(free) * share)]:
            r = self.rng.random() * total
            for w, fn in table:
                if r < w:
                    fn(s)
                    break
                r -= w

    def finish(self):
        """The frame."""
        for x in range(self.w):
            for y in (0, self.h - 1):
                self.g[y][x] = 'X'
        for y in range(self.h):
            for x in (0, self.w - 1):
                self.g[y][x] = 'X'

    def veins(self, count, near_dug=True, char='g'):
        """Gold seams in the rock beside corridors: a few tiles each."""
        dug = [(x, y) for y in range(1, self.h - 1) for x in range(1, self.w - 1) if self.g[y][x] == '.']
        for _ in range(count):
            if not dug:
                return
            x, y = self.rng.choice(dug)
            ox, oy = self.rng.choice(((2, 0), (-2, 0), (0, 2), (0, -2)))
            self.blob(x + ox, y + oy, self.rng.choice((1, 1, 2)), char, 0.4, only='#')

    def lakes(self, count, char, radius, min_gap=4, only_rows=None):
        """Pools of water or lava where the rock is deepest, never on dug ground."""
        dug = set((x, y) for y in range(self.h) for x in range(self.w) if self.g[y][x] not in '#%gX')
        dist = {p: 0 for p in dug}
        q = deque(dug)
        while q:
            x, y = q.popleft()
            for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if self.inside(nx, ny) and (nx, ny) not in dist:
                    dist[(nx, ny)] = dist[(x, y)] + 1
                    q.append((nx, ny))
        spots = sorted((d, p) for p, d in dist.items() if d >= radius + min_gap and (only_rows is None or only_rows[0] <= p[1] <= only_rows[1]))
        placed = []
        for d, (x, y) in reversed(spots):
            if len(placed) >= count:
                break
            if all(abs(x - a) + abs(y - b) > 3 * radius for a, b in placed):
                self.blob(x, y, min(radius, d - min_gap), char, 0.35, only='#g')
                placed.append((x, y))
        return placed

    def moat(self, site, char='~', bridge='=', gap=1, width=2):
        """Water (or lava) round a placed room, `gap` tiles out; dug ground crossing it a bridge."""
        x0, y0, w, h = site.room
        for k in range(width):
            o = gap + 1 + k
            for y in range(y0 - o, y0 + h + o):
                for x in range(x0 - o, x0 + w + o):
                    if x in (x0 - o, x0 + w + o - 1) or y in (y0 - o, y0 + h + o - 1):
                        c = self.get(x, y)
                        if c == '.':
                            self.put(x, y, bridge)
                        elif c in '#g':
                            self.put(x, y, char)
        for y in range(y0 - gap, y0 + h + gap):  # the island round the room: dug
            for x in range(x0 - gap, x0 + w + gap):
                if self.get(x, y) in '#g':
                    self.put(x, y, '.')

    def floor_round(self, owner):
        """The claimed tiles round a keeper's heart, for its starting creatures."""
        hx, hy = self.hearts[owner]
        return [(x, y) for y in range(hy - 1, hy + 6) for x in range(hx - 1, hx + 6) if not (hx <= x < hx + 5 and hy <= y < hy + 5)]

    def spawn_near(self, owner, names, level):
        """Creatures on the dug ground nearest a keeper's heart, one a tile, the heart's floor first."""
        hx, hy = self.hearts[owner]
        taken = {(s[2], s[3]) for s in self.spawns}
        seen, q, free = set(), deque([(hx + 2, hy + 2)]), []
        while q and len(free) < len(names):
            x, y = q.popleft()
            for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if (nx, ny) in seen or not self.inside(nx, ny):
                    continue
                seen.add((nx, ny))
                c = self.get(nx, ny)
                inside_heart = hx <= nx < hx + 5 and hy <= ny < hy + 5
                if inside_heart or c in '.=1234567':
                    q.append((nx, ny))
                    if not inside_heart and (nx, ny) not in taken:
                        free.append((nx, ny))
        for (x, y), n in zip(free, names):
            self.spawn(n, owner, x, y, level if isinstance(level, int) else level(n))

    # --- the chambered style (the game's own maps: tools/dk2map/study.py) -----------------------
    def chambers(self, x0, y0, w, h, neck_gold=0.3, neck_dirt=0.1, pad=2, **params):
        """Undiggable rock everywhere; each generator room a rounded chamber of rock (a site), each
        generator path a neck of rock 2-3 tiles wide through the undiggable - gold now and then, a
        short dug run rarely. Little is dug: the chambers are found by digging."""
        d = dgen(w, h, self.seed, **params)
        for y in range(y0, y0 + h):
            for x in range(x0, x0 + w):
                self.put(x, y, '%')
        for rx, ry, rw, rh in d["rooms"]:
            s = Site(x0 + rx - pad, y0 + ry - pad, rw + 2 * pad, rh + 2 * pad)
            s.entrances = []
            self.sites.append(s)
            cx, cy = s.x + s.w / 2, s.y + s.h / 2
            ax, ay = s.w / 2 + 0.5, s.h / 2 + 0.5
            for y in range(s.y - 1, s.y + s.h + 1):
                for x in range(s.x - 1, s.x + s.w + 1):
                    v = ((x + 0.5 - cx) / ax) ** 2 + ((y + 0.5 - cy) / ay) ** 2
                    if v <= 1.0 - 0.25 * self.rng.random() * (v > 0.6):
                        self.put(x, y, '#')
        for px, py, dx, dy in d["paths"]:
            r = self.rng.random()
            c = 'g' if r < neck_gold else '.' if r < neck_gold + neck_dirt else '#'
            wide = self.rng.choice((1, 2, 2, 3))
            ax0, ay0 = x0 + px, y0 + py
            for k in range(abs(dx) + abs(dy) + 1):
                x = ax0 + (k if dx > 0 else -k if dx < 0 else 0)
                y = ay0 + (k if dy > 0 else -k if dy < 0 else 0)
                for o in range(-(wide // 2), wide - wide // 2):
                    tx, ty = (x, y + o) if dx else (x + o, y)
                    if self.get(tx, ty) == '%':
                        self.put(tx, ty, c)
        for ex, ey in d["entrances"]:
            ex, ey = x0 + ex, y0 + ey
            for s in self.sites:
                if s.x <= ex < s.x + s.w and s.y <= ey < s.y + s.h:
                    s.entrances.append((ex, ey))
                    break

    def mirror_x(self, chars=None, owners=None):
        """The left half reflected onto the right (a fair map for two sides): tiles with `chars`
        swapped ({'1': '2', 'H': 'h'}), creatures with `owners` swapped ({3: 4}), sites and hearts."""
        chars, owners = chars or {}, owners or {}
        for y in range(self.h):
            for x in range(self.w // 2):
                c = self.g[y][x]
                self.g[y][self.w - 1 - x] = chars.get(c, c)
        for n, o, x, y, l in list(self.spawns):
            if x < self.w // 2:
                self.spawns.append([n, owners.get(o, o), self.w - 1 - x, y, l])
        for s in list(self.sites):
            m = Site(self.w - s.x - s.w, s.y, s.w, s.h)
            m.entrances = [(self.w - 1 - x, y) for x, y in s.entrances]
            m.used = s.used
            if hasattr(s, "room"):
                x0, y0, w, h = s.room
                m.room = (self.w - x0 - w, y0, w, h)
            self.sites.append(m)
        for o, (hx, hy) in list(self.hearts.items()):
            if o in owners:
                self.hearts[owners[o]] = (self.w - hx - 5, hy)

    def seam_necks(self, ys, width=2, char='#'):
        """Necks of rock across the middle at these rows, from the chambers on one side to the other."""
        mid = self.w // 2
        for y in ys:
            x = mid
            while x > 1 and self.get(x, y) == '%':
                x -= 1
            for tx in range(x, self.w - x):
                for o in range(width):
                    if self.get(tx, y + o) == '%':
                        self.put(tx, y + o, char)

    def chamber(self, cx, cy, rx, ry, char='#'):
        """A rounded chamber of rock (or dug ground) at a given place, recorded as a site."""
        for y in range(cy - ry - 1, cy + ry + 2):
            for x in range(cx - rx - 1, cx + rx + 2):
                v = ((x - cx) / (rx + 0.5)) ** 2 + ((y - cy) / (ry + 0.5)) ** 2
                if v <= 1.0 - 0.2 * self.rng.random() * (v > 0.6) and self.get(x, y) in '%#g':
                    self.put(x, y, char)
        s = Site(cx - rx, cy - ry, 2 * rx + 1, 2 * ry + 1)
        for o in self.sites:  # a generator site inside it is part of it now
            ox, oy = o.centre
            if not o.used and abs(ox - cx) <= rx + 1 and abs(oy - cy) <= ry + 1:
                o.used = "absorbed"
        self.sites.append(s)
        return s

    def neck(self, a, b, width=2, char='#'):
        """A neck of rock between two points, through the undiggable only."""
        (x0, y0), (x1, y1) = a, b
        for o in range(width):
            self.line(x0 + o, y0, x1 + o, y1, char, over='%')

    def dig_measure(self):
        """Each site's distance from each heart through what can be dug or walked (not the undiggable)."""
        open_ = lambda c: c not in '%X~^'
        for owner, (hx, hy) in self.hearts.items():
            dist, q = {}, deque()
            for x in range(hx - 1, hx + 6):
                for y in range(hy - 1, hy + 6):
                    dist[(x, y)] = 0
                    q.append((x, y))
            while q:
                x, y = q.popleft()
                for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    if (nx, ny) not in dist and self.inside(nx, ny) and (open_(self.get(nx, ny)) or self.get(nx, ny) in '=~^'):
                        dist[(nx, ny)] = dist[(x, y)] + (1 if open_(self.get(nx, ny)) else 6)  # water and lava: a bridge to build
                        q.append((nx, ny))
            for s in self.sites:
                s.dist[owner] = dist.get(s.centre, 10 ** 6)
            self.tile_dist = getattr(self, "tile_dist", {})
            self.tile_dist[owner] = dist

    def vein(self, site, length=None, char='g'):
        """A seam of gold (or gems) curving along a chamber's wall."""
        cx, cy = site.centre
        a0 = self.rng.random() * 6.283
        n = length or self.rng.randint(5, 14)
        import math
        for k in range(n):
            a = a0 + k * 0.18
            rx, ry = site.w / 2 - 1.5, site.h / 2 - 1.5
            x, y = int(round(cx + math.cos(a) * rx)), int(round(cy + math.sin(a) * ry))
            for ox, oy in ((0, 0), (1, 0), (0, 1)) if k % 3 else ((0, 0),):
                if self.get(x + ox, y + oy) == '#':
                    self.put(x + ox, y + oy, char)

    def pond(self, site, char='~', ring=True, island=1):
        """Water (or lava) inside a chamber: a ring round an island of dug ground at its centre."""
        cx, cy = site.centre
        r = max(2, min(site.w, site.h) // 2 - 2)
        for y in range(cy - r, cy + r + 1):
            for x in range(cx - r, cx + r + 1):
                d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
                if d <= r - self.rng.random() * 0.8 and (not ring or d > island + 0.5) and self.get(x, y) in '#g.':
                    self.put(x, y, char)
        if ring:
            for y in range(cy - island, cy + island + 1):
                for x in range(cx - island, cx + island + 1):
                    if self.get(x, y) in '#g' + char:
                        self.put(x, y, '.')
        return cx, cy

    def sea(self, cx, cy, r, char='~'):
        """Water (or lava) over the undiggable round (cx, cy): the chambers in it become islands,
        the necks between them causeways."""
        self.blob(cx, cy, r, char, 0.25, only='%')

    def river(self, pts, width, char='~', bridges=('=', 2), keep=''):
        """A winding band of water or lava through the given points (midpoint-displaced), over
        everything but `keep`; where it crosses rock or dirt, now and then a neutral bridge."""
        import math
        path = list(pts)
        for _ in range(4):  # wander
            out = [path[0]]
            for (ax, ay), (bx, by) in zip(path, path[1:]):
                l = math.hypot(bx - ax, by - ay)
                mx, my = (ax + bx) / 2, (ay + by) / 2
                nx, ny = -(by - ay) / (l or 1), (bx - ax) / (l or 1)
                o = (self.rng.random() - 0.5) * l * 0.35
                out += [(mx + nx * o, my + ny * o), (bx, by)]
            path = out
        hw = width / 2
        cells = set()
        for (ax, ay), (bx, by) in zip(path, path[1:]):
            steps = int(math.hypot(bx - ax, by - ay) * 2) + 1
            for k in range(steps + 1):
                x, y = ax + (bx - ax) * k / steps, ay + (by - ay) * k / steps
                for ty in range(int(y - hw - 1), int(y + hw + 2)):
                    for tx in range(int(x - hw - 1), int(x + hw + 2)):
                        if (tx + 0.5 - x) ** 2 + (ty + 0.5 - y) ** 2 <= hw * hw:
                            cells.add((tx, ty))
        before = {p: self.get(*p) for p in cells}
        for tx, ty in cells:
            if before[(tx, ty)] not in keep + 'X':
                self.put(tx, ty, char)
        # bridges where the river runs through a chamber (rock on both banks), `count` spread along it
        bridge, count = bridges
        cands = [i for i, (x, y) in enumerate(path) if before.get((int(x), int(y)), '%') in '#g.']
        for i in [cands[int((k + 0.5) * len(cands) / count)] for k in range(count)] if cands and count else []:
            (ax, ay), (bx, by) = path[max(i - 1, 0)], path[min(i + 1, len(path) - 1)]
            l = math.hypot(bx - ax, by - ay) or 1
            nx, ny = -(by - ay) / l, (bx - ax) / l
            x, y = path[i]
            for t in range(-int(hw) - 2, int(hw) + 3):
                for o in (0, 1):
                    px, py = int(round(x + nx * t + (bx - ax) / l * o)), int(round(y + ny * t + (by - ay) / l * o))
                    if (px, py) in cells and self.get(px, py) == char:
                        self.put(px, py, bridge)
                    elif self.get(px, py) == '%':
                        self.put(px, py, '#')  # the banks: diggable to the bridge
        return cells

    def spawn(self, name, owner, x, y, level=1):
        """A creature on (x, y); none where one stands already or on what is not floor."""
        if any(s[2] == x and s[3] == y for s in self.spawns) or self.get(x, y) in '#%gX~^*':
            return
        self.spawns.append([name, owner, x, y, level])

    def spawn_in(self, site, names, owner, level):
        """Creatures inside a site's room, row by row."""
        x0, y0, w, h = site.room
        cells = [(x, y) for y in range(y0, y0 + h) for x in range(x0, x0 + w)]
        for k, n in enumerate(names):
            x, y = cells[(k * 3 + 1) % len(cells)]
            self.spawn(n, owner, x, y, level)

    # --- output ------------------------------------------------------------------------
    def write(self, path, name, keepers, legend, header=""):
        def q(v):
            return '"' + v + '"' if isinstance(v, str) else str(v)
        # a creature that a later layer (a river, a pond) put under rock or liquid is not there
        self.spawns = [sp for sp in self.spawns if self.get(sp[2], sp[3]) not in '#%gX~^*']
        used = set(''.join(''.join(r) for r in self.g))
        missing = used - set(legend)
        if missing:
            raise ValueError(f"characters without a legend entry: {sorted(missing)}")
        out = [f"# Generated by make.py (tools/dk2map/layout.py, seed {self.seed}) - edit that, not this.", *header.splitlines(),
               'format = "flametal-skirmish-1"', f'name = "{name}"',
               'keepers = [' + ', '.join(f'["{n}", {g}]' for n, g in keepers) + ']']
        if self.routes:
            out.append('route = [' + ', '.join('[' + ', '.join(f'[{x},{y}]' for x, y in r) + ']' for r in self.routes) + ']')
        out += ['spawns = [', *[f'  [{q(n)},{o},{x},{y},{l}],' for n, o, x, y, l in self.spawns], ']']
        if self.pools:
            out += ['pools = [', *[f'  [{q(n)},{o},{c}],' for n, o, c in self.pools], ']']
        out += ["grid = '''", *[''.join(r) for r in self.g], "'''", '', '[legend]',
                *[f'"{k}" = [{q(v[0])},{v[1]}]' for k, v in legend.items() if k in used]]
        Path(path).write_text('\n'.join(out) + '\n')
