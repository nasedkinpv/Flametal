#!/usr/bin/env python3
"""Kingsdeep: writes Kingsdeep.toml beside it (tools/dk2map/layout.py, the chambered style).

192x192, mirrored left to right: you (3) in the south-west, your ally (4) its mirror in the
south-east, the Crown (5) - King Reginald's court round a bare heart - in a great cavern at the top
centre. Undiggable rock holds rounded chambers of rock (the BSP generator's rooms) joined by necks
of rock or gold; little is dug. Near you: a portal, gold seams, a goblins' den; further: a library,
a hero post, training; across the middle a river of lava with bridges; ponds with islands, gem and
mana pockets, walled secrets far out.
Run: python3 make.py  (then dk2map.py check / build, see the mod's README)."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/dk2map"))
from layout import Map  # noqa: E402

SEED = 1704
W = H = 192
m = Map(W, H, SEED)

# --- the left half: chambers and necks, your heart ------------------------------------------------
m.chambers(1, 1, W // 2 - 1, H - 2, min_depth=6, max_depth=7, min_room_size=0.55, max_room_size=0.9, double_room_prob=0.1,
           sparse_area_prob=0.15, sparse_area_dens=0.5, extra_path_count=3, extra_path_depth=3, neck_gold=0.2, neck_dirt=0.05, pad=3)
home = m.chamber(58, 172, 9, 8)                          # your home cavern
m.neck((58, 163), (58, 150)); m.neck((49, 172), (36, 172))
m.heart(3, home, 'H', '1')
m.vein(home, 16); m.vein(home, 12)                     # seams in the home cavern's walls
m.dig_measure()

def room(site, c, size, what, who=(), owner=2, level=3):
    """A room (5x5 or smaller) in its chamber, a tile of dug ground round it."""
    if site is None:
        return
    x0, y0 = m.place(site, c, size, what)
    w = size if isinstance(size, int) else size[0]
    m.ring(x0 - 1, y0 - 1, w + 2, w + 2, '.', keep=c + '%')
    if who:
        m.spawn_in(site, list(who), owner, level)

# near you
room(m.nearest(3, 4, 40), 'e', 3, "portal")
for _ in range(3):
    s = m.nearest(3, 4, 45)
    if s:
        s.used = "seams"; m.vein(s, 12)
room(m.nearest(3, 8, 55), 'n', 3, "den", ["Goblin", "Goblin"], 2, 2)
# further
room(m.nearest(3, 35, 90), 'y', 5, "library", ["Warlock"], 2, 3)
room(m.nearest(3, 50, 110), 'A', 5, "hero post", ["Guard", "Elven Archer", "Monk"], 1, 3)
# the Crown's approaches (from your side; mirrored for your ally's)
room(m.site_near(70, 60), 'M', 5, "the Crown's fort", ["Knight", "Guard", "Elven Archer", "Monk", "Wizard"], 5, 5)   # its garrison:
room(m.site_near(40, 45), 'M', 5, "the Crown's fort", ["Giant", "Guard", "Fairy"], 5, 5)                            # heroes fight for it
# eternal gold (gems): one seam a side, far enough, kept by heroes - and always dug to
m.eternal_gold(m.nearest(3, 70, 130), ["Knight", "Elven Archer", "Monk", "Guard"], 5)
# far out: secrets in undiggable rock
for (x, y), c, who, lvl, size in [((14, 90), 'G', ["Vampire", "Skeleton", "Skeleton"], 6, 5), ((80, 128), 'u', ["Dark Angel"], 6, 7),
                                  ((15, 135), 'b', ["Maiden Of The Nest"], 4, 5), ((80, 95), 's', ["Mistress"], 5, 5)]:
    s = m.site_near(x, y)
    if s:
        m.secret(s, c, size, f"secret {c}")
        m.spawn_in(s, who, 2, lvl)

# --- every other chamber: the details --------------------------------------------------------------
def seams(s):
    s.used = "seams"; m.vein(s, m.rng.randint(6, 12))
def gems(s):
    s.used = "gems"; m.vein(s, 3, '*')
def pond(s):
    s.used = "pond"; x, y = m.pond(s, '~', island=1)
    if m.rng.random() < 0.5:
        m.spawn(m.rng.choice(["Troll", "Dark Elf", "Warlock", "Firefly"]), 2, x, y, 3)
    else:
        m.put(x, y, 'g')
def lava(s):
    s.used = "lava"; m.pond(s, '^', ring=False)
def cave(s):
    s.used = "cave"; cx, cy = s.centre
    m.blob(cx, cy, 2, '.', 0.3, only='#g')
    if m.too_near(s, 40):                                # near a heart: a neutral to win, never a hero
        m.spawn(m.rng.choice(["Goblin", "Skeleton", "Salamander", "Troll", "Firefly"]), 2, cx, cy, 2)
    else:                                                # further: a hero; a digging dwarf only far away
        heroes = ["Thief", "Elven Archer", "Guard", "Monk"] + ([] if m.too_near(s, 80) else ["Dwarf"])
        m.spawn(m.rng.choice(heroes), 1, cx, cy, m.rng.choice((2, 3)))
    if m.rng.random() < 0.4:
        m.vein(s, 5)
def mana(s):
    s.used = "mana"; cx, cy = s.centre; m.put(cx, cy, 'v')
m.details([(4, seams), (3, pond), (2, lava), (1, cave), (1, mana)], share=1.0)   # landscape first; gems only below

# --- the drowned west: a sea of islands (its mirror the drowned east) --------------------------------
m.sea(24, 62, 26)
m.sea(70, 150, 12)
m.sea(14, 22, 11, '^')                                    # a lava field in the north-west corner (and north-east)

# --- the lava river across the middle, left half (the mirror finishes it) ---------------------------
m.river([(0, 112), (30, 104), (60, 118), (95.5, 110)], 4, '^', bridges=('=', 2), keep='H1')

# --- the right half: your ally's ---------------------------------------------------------------------
m.mirror_x({'1': '2', 'H': 'h'}, {3: 4})
m.seam_necks([30, 75, 128, 172])

# --- the Crown: a great cavern at the top centre, a bare heart, its court -----------------------------
m.chamber(96, 22, 16, 14, '#')                           # its rock to dig and build in
crown = m.chamber(96, 22, 9, 7, '.')
m.heart(5, crown, 'K', '5')
cx, cy = m.hearts[5]                                     # what the court lives on - the AI builds the rest
m.rect(cx - 8, cy - 1, 5, 5, 'c'); m.rect(cx + 8, cy - 1, 5, 5, 'o'); m.rect(cx, cy + 7, 5, 5, 'C')
# (no eternal gold of its own: what it has is what it starts with and digs)
m.neck((96, 36), (96, 50)); m.neck((80, 22), (66, 22)); m.neck((112, 22), (126, 22))
m.vein(m.sites[-2], 18); m.vein(m.sites[-2], 14)
m.spawn_near(5, ["Imp"] * 6, 1)
levels = {"King Reginald": 10, "Lord Of The Land": 8, "Prince Felix": 7, "Prince Tristran": 7, "Prince Balder": 7,   # strong, beatable
          "Royal Guard": 6, "Stone Knight": 6, "Knight": 5, "Wizard": 5, "Monk": 5, "Giant": 5, "Elven Archer": 4, "Fairy": 4}
m.spawn_near(5, ["King Reginald", "Lord Of The Land", "Prince Felix", "Prince Tristran", "Prince Balder"]
             + ["Royal Guard"] * 4 + ["Stone Knight"] * 2 + ["Wizard", "Monk"] * 2 + ["Giant", "Fairy"]
             + ["Knight"] * 4 + ["Elven Archer"] * 4, lambda n: levels[n])
m.high_road(3, 5); m.high_road(4, 5)                     # the ways to the Crown, plugged at each end
m.dig_measure()
m.keep_diggers_away(80)                                  # no tunnelling dwarf near any heart
m.finish()
for owner in (3, 4):  # yours and your ally's, on the floor round each heart
    ring = m.floor_round(owner)
    for k, n in enumerate(["Imp"] * 6 + ["Goblin", "Goblin", "Warlock", "Troll"]):
        m.spawn(n, owner, *ring[k * 2], 1 if n == "Imp" else 2)
    for n, c in (("Goblin", 20), ("Warlock", 10), ("Troll", 8), ("Dark Elf", 8), ("Bile Demon", 6), ("Mistress", 6), ("Salamander", 6),
                 ("Rogue", 6), ("Maiden Of The Nest", 4), ("Black Knight", 4), ("Dark Angel", 2)):
        m.pools.append([n, owner, c])


legend = {
    "X": ["Edge of Map", 0], "#": ["Rock", 0], "%": ["Impenetrable Rock", 0], ".": ["Dirt Path", 0],
    "~": ["Water", 0], "^": ["Lava", 0], "g": ["Gold", 0], "*": ["Gems", 0], "v": ["Mana Vault", 0],
    "=": ["Stone Bridge", 2], "e": ["Portal", 2], "y": ["Library", 2], "z": ["Work Shop", 2], "G": ["Graveyard", 2],
    "u": ["Temple", 2], "j": ["Casino", 2], "b": ["Bathhouse", 2], "s": ["Strip Club", 2], "Z": ["Training Room", 2],
    "J": ["Combat Pit", 2], "n": ["Lair", 2], "q": ["Hatchery", 2],
    "A": ["Guard Room", 1], "E": ["Hero Lair", 1],
    "1": ["Claimed Path", 3], "H": ["Dungeon Heart", 3],
    "2": ["Claimed Path", 4], "h": ["Dungeon Heart", 4],
    "M": ["Guard Room", 5], "5": ["Claimed Path", 5], "K": ["Dungeon Heart", 5], "c": ["Lair", 5], "o": ["Hatchery", 5], "C": ["Treasury", 5],
}
m.write(Path(__file__).with_name("Kingsdeep.toml"), "Kingsdeep", [("House Ember", 20000), ("House Ashen", 20000), ("The Crown", 20000)], legend)
print("Kingsdeep.toml:", len(m.spawns), "creatures")
