#!/usr/bin/env python3
"""The Velvet Aqueduct: writes VelvetAqueduct.toml beside it (tools/dk2map/layout.py, the chambered style).

127x127, mirrored left to right: you (House Velvet) at the top centre, the Brass Foundry
south-west and the Ash Conclave its mirror south-east. Undiggable rock holds chambers of rock (the
BSP generator's rooms) joined by necks of rock or gold. Near every house: a portal, gold seams, a
goblins' den; your baths (5x5) beside your heart; the guard island in its moat at the centre; the
reservoirs west and east, seas whose chambers are islands; the giants' pits by the lava; the old
baths and the lost club walled in; the aqueduct, a river of water with bridges, between the two
enemy houses.
Run: python3 make.py  (then dk2map.py check / build, see the mod's README)."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/dk2map"))
from layout import Map  # noqa: E402

SEED = 2867
W = H = 127
m = Map(W, H, SEED)

# --- the left half: chambers and necks, the Foundry's house -----------------------------------------
m.chambers(1, 1, W // 2, H - 2, min_depth=5, max_depth=6, min_room_size=0.55, max_room_size=0.9, double_room_prob=0.1,
           sparse_area_prob=0.15, sparse_area_dens=0.5, extra_path_count=3, extra_path_depth=3, neck_gold=0.2, neck_dirt=0.05, pad=3)
foundry = m.chamber(24, 100, 8, 7)
m.neck((24, 93), (24, 82)); m.neck((32, 100), (44, 100))
m.heart(4, foundry, 'h', '2')
m.vein(foundry, 16); m.vein(foundry, 12)                     # seams in the home cavern's walls
m.dig_measure()

def room(site, c, size, what, who=(), owner=2, level=3):
    if site is None:
        return
    x0, y0 = m.place(site, c, size, what)
    m.ring(x0 - 1, y0 - 1, size + 2, size + 2, '.', keep=c + '%')
    if who:
        m.spawn_in(site, list(who), owner, level)

room(m.nearest(4, 4, 35), 'e', 3, "portal")
for _ in range(2):
    s = m.nearest(4, 4, 40)
    if s:
        s.used = "seams"; m.vein(s, 12)
room(m.nearest(4, 8, 50), 'n', 3, "den", ["Goblin", "Goblin"], 2, 2)
room(m.nearest(4, 45, 90), 'A', 5, "hero post", ["Guard", "Elven Archer", "Monk"], 1, 3)
pit = m.site_near(12, 30)                                # a giant's pit by the lava
room(pit, 'c', 5, "giant's pit", ["Giant"], 1, 5)
if pit:
    m.sea(8, 18, 7, '^')
for (x, y), c, who, lvl in [((14, 62), 'b', ["Maiden Of The Nest"], 3), ((44, 40), 's', ["Mistress"], 3)]:
    s = m.site_near(x, y)
    if s:
        m.secret(s, c, 5, f"secret {c}"); m.spawn_in(s, who, 2, lvl)

m.eternal_gold(m.nearest(4, 50, 100), ["Knight", "Elven Archer", "Monk"], 5)   # each enemy's rare seam, kept by heroes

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
for s in m.sites:                                        # kept for your house, placed after the mirror
    cx, cy = s.centre
    if not s.used and (cx - 63) ** 2 + (cy - 16) ** 2 < 32 ** 2:
        s.used = "kept"
m.details([(4, seams), (3, pond), (2, lava), (1, cave), (1, mana)], share=1.0)   # landscape first; gems only below

m.sea(10, 50, 14)                                        # the western reservoir: a sea of islands
m.river([(0, 115), (20, 112), (44, 117), (63.5, 113)], 3, '~', bridges=('=', 2), keep='h2')   # the aqueduct

# --- the right half: the Conclave's -------------------------------------------------------------------
m.mirror_x({'2': '3', 'h': 'Q'}, {4: 5})
m.seam_necks([25, 60, 95])

# --- you, at the top centre; the guard island at the centre --------------------------------------------
home = m.chamber(63, 16, 9, 8)
m.neck((63, 24), (63, 36)); m.neck((54, 16), (44, 16)); m.neck((72, 16), (82, 16))
m.heart(3, home, 'H', '1')
m.vein(home, 16); m.vein(home, 12); m.vein(home, 10)                     # seams in the home cavern's walls
for s in m.sites:
    if s.used == "kept":
        s.used = None
m.dig_measure()
room(m.nearest(3, 4, 30), 'B', 5, "your baths")
room(m.nearest(3, 4, 35), 'e', 3, "portal")
room(m.nearest(3, 15, 70), 'e', 3, "second portal")         # as many as an enemy house can take
for _ in range(2):
    s = m.nearest(3, 4, 40)
    if s:
        s.used = "seams"; m.vein(s, 12)
m.eternal_gold(m.nearest(3, 20, 70) or m.nearest(3, 10, 200))   # yours: open, a dig away
m.details([(4, seams), (3, pond), (1, cave), (1, mana)], share=1.0)   # the rest near you
isle = m.chamber(63, 63, 8, 8)
m.pond(isle, '~', island=3)
m.place(isle, 'A', 5, "guard island")
m.spawn_in(isle, ["Knight", "Elven Archer", "Monk", "Guard"], 1, 4)
m.neck((63, 55), (63, 46)); m.neck((63, 71), (63, 80))
m.high_road(3, 4); m.high_road(3, 5); m.high_road(4, 5)   # the ways between the houses, plugged at each end
m.dig_measure()
m.keep_diggers_away(80)                                  # no tunnelling dwarf near any heart
m.finish()

for owner, names in ((3, ["Mistress", "Maiden Of The Nest", "Goblin", "Warlock", "Troll"]),
                     (4, ["Bile Demon", "Troll", "Goblin", "Warlock", "Goblin"]),
                     (5, ["Dark Elf", "Mistress", "Salamander", "Goblin", "Warlock"])):
    ring = m.floor_round(owner)
    for k, n in enumerate(["Imp"] * 5 + names):
        m.spawn(n, owner, *ring[k * 2], 1 if n == "Imp" else 4 if n == names[0] else 2)
    for n, c in (("Goblin", 18), ("Warlock", 9), ("Troll", 7), ("Mistress", 6), ("Dark Elf", 7), ("Maiden Of The Nest", 4), ("Bile Demon", 6)):
        m.pools.append([n, owner, c])
hx, hy = m.hearts[3]
m.routes = [[[hx - 1, hy + 5], [hx + 5, hy + 5]]]

legend = {
    "X": ["Edge of Map", 0], "#": ["Rock", 0], "%": ["Impenetrable Rock", 0], ".": ["Dirt Path", 0],
    "~": ["Water", 0], "^": ["Lava", 0], "g": ["Gold", 0], "*": ["Gems", 0], "v": ["Mana Vault", 0],
    "=": ["Stone Bridge", 2], "e": ["Portal", 2], "n": ["Lair", 2], "b": ["Bathhouse", 2], "s": ["Strip Club", 2],
    "c": ["Combat Pit", 2], "y": ["Library", 2], "A": ["Guard Room", 1],
    "1": ["Claimed Path", 3], "H": ["Dungeon Heart", 3], "B": ["Bathhouse", 3],
    "2": ["Claimed Path", 4], "h": ["Dungeon Heart", 4],
    "3": ["Claimed Path", 5], "Q": ["Dungeon Heart", 5],
}
m.write(Path(__file__).with_name("VelvetAqueduct.toml"), "VelvetAqueduct",
        [("House Velvet", 15000), ("Brass Foundry", 15000), ("Ash Conclave", 15000)], legend)
print("VelvetAqueduct.toml:", len(m.spawns), "creatures")
