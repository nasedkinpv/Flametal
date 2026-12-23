#!/usr/bin/env python3
"""The Bathhouse mod's room pieces, drawn here from nothing: a Roman bath deep in a dungeon.

  python3 mods/bathhouse/source/pieces.py <out dir>    writes BATHHOUSE0..14.obj there
  then, for each:  kmf_tool from-obj <dir>/BATHHOUSE<n>.obj mods/bathhouse/Data/Meshes/BATHHOUSE<n>.kmf
  (mods/bathhouse/source/make.zsh does both.)

The room is built as the Temple it is made from (RoomGeometry.cpp doubleQuadFloor): pieces are
quarters of a tile (x, y in -0.25..0.25), turned by the builder; 0..3 the floor at the room's
edge, 10..12 the ring round the sunken middle, 13 the middle's bottom, 4..8 the walls, 9 and 14
whole tiles. Heights: the floor at z -1, a wall's top at -2, the pool's bottom at POOL_Z (up is -z).
Where the pool meets the ring is where the Temple's pit does - piece 10 along its +y edge, 11
round its (-x, +y) corner, 12 an arc of radius 0.42 about that corner with the pool beyond.

Ours: marble floor slabs, a marble coping along the pool, a mosaic wall down into it, a column
on the coping, warm translucent water over a mosaic bottom, the walls a marble dado under a
red fresco with a niche. Textures (mods/bathhouse/textures): Bath_Floor, Bath_Mosaic, Bath_Wall,
Bath_Column; the water is the game's (Water0), drawn by the engine's water shader.
"""
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "kmf"))
import meshlib  # noqa: E402
from meshlib import Mesh, UP, floor, wall, box, ring, lathe, disc  # noqa: E402

meshlib.FLOOR, meshlib.WALL = "Bath_Floor", "Bath_Wall"

POOL_Z = -0.55    # the pool's bottom: under half a tile deep (the Temple's pit goes down a whole tile, to 0)
WATER_Z = -0.92   # the water's surface (the coping stands at -1.02)
WATER = "Water0"  # the game's water: drawn by the engine's own water shader (CreatureModels: a material on Water0)
COPING = 0.05     # the coping's width on the floor side of the pool's edge


def column(m, cx, cy, base=-1.02, top=-2.0):
    """A Roman (Tuscan) column standing from the coping to the ceiling's height, as stout as the
    game's own room pillars (a Hatchery's is about a quarter of a tile through): a square plinth, a
    base of two tori, a shaft fluted in its geometry and tapering, an astragal, an echinus and a
    square abacus carrying the ceiling."""
    h = top - base  # negative: up
    R = 0.085       # the shaft's radius at its foot
    box(m, cx - 0.12, cy - 0.12, cx + 0.12, cy + 0.12, base, base + h * 0.06)                       # plinth
    z = base + h * 0.06
    ring(m, cx, cy, [(0.115, z), (0.118, z + h * 0.02), (0.110, z + h * 0.04), (0.095, z + h * 0.05),
                     (0.100, z + h * 0.065), (0.092, z + h * 0.08), (R, z + h * 0.085)], 20, "Bath_Floor")  # tori and scotia
    z0 = z + h * 0.085
    z1 = base + h * 0.86
    steps = 6  # the shaft, with entasis: a little fuller a third of the way up, slimmer at the top
    prof = []
    for i in range(steps + 1):
        t = i / steps
        prof.append((R * (1.0 + 0.04 * math.sin(math.pi * min(t / 0.66, 1.0)) - 0.16 * t), z0 + (z1 - z0) * t))
    ring(m, cx, cy, prof, 32, "Bath_Column", flutes=16, depth=0.10, v_scale=1.0)
    r_top = prof[-1][0]
    ring(m, cx, cy, [(r_top, z1), (r_top + 0.012, z1 + h * 0.01), (r_top + 0.012, z1 + h * 0.02), (r_top, z1 + h * 0.025),
                     (r_top + 0.003, z1 + h * 0.04), (0.105, z1 + h * 0.075), (0.11, z1 + h * 0.08)], 20, "Bath_Floor")  # astragal, echinus
    box(m, cx - 0.125, cy - 0.125, cx + 0.125, cy + 0.125, z1 + h * 0.08, top)                          # abacus


def coping_strip(m, a, b, inward):
    """The coping: a marble kerb a little above the floor along the pool's edge from a to b; `inward`
    points from the edge to the floor side."""
    z = -1.02
    a2 = (a[0] + inward[0] * COPING, a[1] + inward[1] * COPING)
    b2 = (b[0] + inward[0] * COPING, b[1] + inward[1] * COPING)
    m.quad("Bath_Floor", [(a[0], a[1], z), (b[0], b[1], z), (b2[0], b2[1], z), (a2[0], a2[1], z)], UP,
           [(0, 0.45), (1, 0.45), (1, 0.55), (0, 0.55)])
    # its inner face, down to the floor
    wall(m, a2, b2, z, -1.0, (inward[0], inward[1], 0), mat="Bath_Floor", v_top=0.5, v_bottom=0.52)


def pool_wall(m, a, b, outward):
    """The pool's side from the coping down to its bottom, mosaic, facing the pool (`outward`)."""
    wall(m, a, b, -1.02, POOL_Z, (outward[0], outward[1], 0), mat="Bath_Mosaic", v_top=0.0, v_bottom=(POOL_Z + 1.02) * 2.0, scale=2.0)


def ring_side():  # piece 10: the pool beyond y = +0.25
    m = Mesh("BATHHOUSE10")
    e = 0.25
    floor(m, -0.25, -0.25, 0.25, e - COPING)
    coping_strip(m, (-0.25, e), (0.25, e), (0, -1))
    pool_wall(m, (0.25, e), (-0.25, e), (0, 1))
    return m  # no column along the straight sides: the colonnade stands at the corners


def ring_corner():  # piece 11: the pool's corner diagonally beyond (-0.25, +0.25)
    m = Mesh("BATHHOUSE11")
    c = (-0.25, 0.25)
    floor(m, -0.25, -0.25, 0.25, 0.25)
    column(m, c[0] + 0.13, c[1] - 0.13)  # on the floor at the pool's corner
    return m


def ring_arc():  # piece 12: the pool beyond an arc of radius 0.42 about (-0.25, +0.25)
    m = Mesh("BATHHOUSE12")
    cx, cy, R = -0.25, 0.25, 0.42
    steps = 10
    pts = []  # the arc from where it leaves the y = -0.25 edge... to where it meets x = +0.25
    a0 = math.atan2(-0.25 - cy, math.sqrt(max(R * R - (-0.25 - cy) ** 2, 0)) + 0.0)  # at y = -0.25 (if reached)
    # the arc runs from angle -90 deg (straight up, -y) to 0 deg (+x) about the centre, clipped to the quarter
    for k in range(steps + 1):
        ang = -math.pi / 2 + (math.pi / 2) * k / steps
        x, y = cx + R * math.cos(ang), cy + R * math.sin(ang)
        pts.append((min(max(x, -0.25), 0.25), min(max(y, -0.25), 0.25)))
    # the floor: a fan from the centre corner to the arc, and the rest of the quarter beyond it is pool
    for k in range(steps):
        p, q = pts[k], pts[k + 1]
        pi_ = (cx + (p[0] - cx) * (1 - COPING / R), cy + (p[1] - cy) * (1 - COPING / R))
        qi = (cx + (q[0] - cx) * (1 - COPING / R), cy + (q[1] - cy) * (1 - COPING / R))
        m.tri("Bath_Floor", (cx, cy, -1.0), (pi_[0], pi_[1], -1.0), (qi[0], qi[1], -1.0), UP,
              ((cx + 0.25) * 2, (cy + 0.25) * 2), ((pi_[0] + 0.25) * 2, (pi_[1] + 0.25) * 2), ((qi[0] + 0.25) * 2, (qi[1] + 0.25) * 2))
        inward = ((cx - (p[0] + q[0]) / 2), (cy - (p[1] + q[1]) / 2))
        ln = math.hypot(*inward)
        inward = (inward[0] / ln, inward[1] / ln)
        coping_strip(m, p, q, inward)
        pool_wall(m, q, p, (-inward[0], -inward[1]))
    # the pool's bottom and water in the corner beyond the arc
    pool = [(0.25, -0.25)] + pts
    for k in range(len(pts) - 1):
        a, b = pts[k], pts[k + 1]
        m.tri("Bath_Mosaic", (0.25, -0.25, POOL_Z), (a[0], a[1], POOL_Z), (b[0], b[1], POOL_Z), UP,
              ((0.25 + 0.25) * 2, 0), ((a[0] + 0.25) * 2, (a[1] + 0.25) * 2), ((b[0] + 0.25) * 2, (b[1] + 0.25) * 2))
        m.tri(WATER, (0.25, -0.25, WATER_Z), (a[0], a[1], WATER_Z), (b[0], b[1], WATER_Z), UP,
              ((0.25 + 0.25), 0), ((a[0] + 0.25), (a[1] + 0.25)), ((b[0] + 0.25), (b[1] + 0.25)))
    ang = -math.pi * 0.25  # one column at the arc's middle, on the floor inside it
    column(m, cx + (R - 0.16) * math.cos(ang), cy + (R - 0.16) * math.sin(ang))
    return m


def pool(name, half):  # 13 (a quarter) and 14 (a whole tile): the bottom and the water over it
    m = Mesh(name)
    floor(m, -half, -half, half, half, z=POOL_Z, mat="Bath_Mosaic", slab=0.5)
    floor(m, -half, -half, half, half, z=WATER_Z, mat=WATER, slab=1.0)
    return m


def wall_piece(name, x0, x1, y, niche=False, pilaster=False):
    """A wall along y (the room on the +y side) from x0 to x1, the floor to the wall's top."""
    m = Mesh(name)
    n = (0, 1, 0)
    if not niche:
        wall(m, (x0, y), (x1, y), -2.0, -1.0, n, u0=x0 + 0.5)
    else:
        # a round-headed niche in the middle: the wall round it, its back and its sides
        w, top, depth = 0.16, -1.62, 0.08
        wall(m, (x0, y), (-w, y), -2.0, -1.0, n, u0=x0 + 0.5)
        wall(m, (w, y), (x1, y), -2.0, -1.0, n, u0=w + 0.5)
        wall(m, (-w, y), (w, y), -2.0, top, n, u0=0.5 - w, v_bottom=(top + 2.0))
        wall(m, (-w, y - depth), (w, y - depth), top, -1.0, n, u0=0.5 - w, v_top=(top + 2.0))
        wall(m, (-w, y), (-w, y - depth), top, -1.0, (1, 0, 0), u0=0.0, v_top=(top + 2.0))
        wall(m, (w, y - depth), (w, y), top, -1.0, (-1, 0, 0), u0=0.0, v_top=(top + 2.0))
        floor(m, -w, y - depth, w, y, z=-1.08, mat="Bath_Floor", slab=0.5)  # its sill
        m.quad("Bath_Floor", [(-w, y - depth, top), (w, y - depth, top), (w, y, top), (-w, y, top)], (0, 0, 1),
               [(0, 0), (1, 0), (1, 0.2), (0, 0.2)])  # its head, seen from below
    if pilaster:  # a pilaster standing out of the wall: a base, a fluted face, a capital
        w, d = 0.075, 0.05
        box(m, -w - 0.015, y, w + 0.015, y + d + 0.015, -1.0, -1.08)                     # its base
        wall(m, (-w, y + d), (w, y + d), -1.86, -1.08, n, mat="Bath_Column", u0=0.0, v_top=0.0, v_bottom=0.8, scale=3.0)
        wall(m, (-w, y), (-w, y + d), -1.86, -1.08, (-1, 0, 0), mat="Bath_Column", u0=0.0, v_top=0.0, v_bottom=0.8, scale=3.0)
        wall(m, (w, y + d), (w, y), -1.86, -1.08, (1, 0, 0), mat="Bath_Column", u0=0.0, v_top=0.0, v_bottom=0.8, scale=3.0)
        box(m, -w - 0.02, y, w + 0.02, y + d + 0.02, -1.86, -1.93)                       # its capital
    # the cornice: a moulded band along the wall's top
    box(m, x0, y, x1, y + 0.035, -1.90, -1.95)
    box(m, x0, y, x1, y + 0.055, -1.95, -2.0)
    # a marble skirting along the foot
    m.quad("Bath_Floor", [(x0, y + 0.012, -1.0), (x1, y + 0.012, -1.0), (x1, y + 0.012, -1.06), (x0, y + 0.012, -1.06)], n,
           [(0, 0.9), (1, 0.9), (1, 1.0), (0, 1.0)])
    floor(m, x0, y, x1, y + 0.012, z=-1.06, mat="Bath_Floor")
    return m


def fountain():
    """The bath's centrepiece where the Temple has its hand (BATH_FOUNTAIN, drawn as the object
    [new_objects."Bath Fountain"]): a Roman fountain standing in the pool, a wide basin on a stepped
    plinth, a baluster and an upper bowl, both bowls holding the engine's water, steam rising from
    its crown ([rooms.Bathhouse] ritual_effect). Its place is the 5x5's centre at the Temple's pit
    floor (z 0): the pool's bottom is POOL_Z."""
    m = Mesh("BATH_FOUNTAIN")
    b = POOL_Z
    # The plinth, two octagonal steps from the pool's bottom out of the water, then the basin's
    # outside flaring up to its rim; inside, the basin's floor holds water.
    lathe(m, [(0.30, b), (0.30, -0.80), (0.27, -0.80), (0.27, -0.97), (0.22, -0.97), (0.22, -1.00),
              (0.42, -1.10), (0.44, -1.14), (0.44, -1.18), (0.40, -1.18), (0.38, -1.12)], sides=8)
    disc(m, 0.38, -1.105, "Bath_Floor", sides=8)  # the basin's floor, under its water
    disc(m, 0.38, -1.12, WATER, sides=8)
    # The baluster from the basin's water up: a swelling shaft between rings.
    lathe(m, [(0.07, -1.12), (0.09, -1.16), (0.06, -1.20), (0.085, -1.30), (0.07, -1.40), (0.05, -1.46),
              (0.06, -1.48)], sides=12)
    # The upper bowl, its underside a cup, its rim, the water in it.
    lathe(m, [(0.06, -1.48), (0.16, -1.54), (0.20, -1.60), (0.20, -1.63), (0.17, -1.63), (0.16, -1.60)], sides=12)
    disc(m, 0.16, -1.585, "Bath_Floor", sides=12)
    disc(m, 0.16, -1.60, WATER, sides=12)
    # The crown: a pine cone the water wells from.
    lathe(m, [(0.0, -1.60), (0.035, -1.62), (0.045, -1.68), (0.03, -1.74), (0.0, -1.79)], sides=10)
    return m


def pieces():
    out = {}
    for k in range(4):
        m = Mesh("BATHHOUSE%d" % k)
        floor(m, -0.25, -0.25, 0.25, 0.25)
        out[k] = m
    out[4] = wall_piece("BATHHOUSE4", -0.25, 0.25, -0.25)
    out[5] = wall_piece("BATHHOUSE5", -0.25, 0.25, -0.25)
    out[6] = wall_piece("BATHHOUSE6", -0.25, 0.25, -0.25, pilaster=True)
    out[7] = wall_piece("BATHHOUSE7", -0.5, 0.5, -0.5, pilaster=True)
    out[8] = wall_piece("BATHHOUSE8", -0.5, 0.5, -0.5, niche=True)
    m = Mesh("BATHHOUSE9")
    floor(m, -0.5, -0.5, 0.5, 0.5)
    out[9] = m
    out[10] = ring_side()
    out[11] = ring_corner()
    out[12] = ring_arc()
    out[13] = pool("BATHHOUSE13", 0.25)
    out[14] = pool("BATHHOUSE14", 0.5)
    out["FOUNTAIN"] = fountain()
    return out


if __name__ == "__main__":
    d = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(d, exist_ok=True)
    for k, m in pieces().items():
        m.write(os.path.join(d, ("BATHHOUSE%d.obj" % k) if isinstance(k, int) else "BATH_%s.obj" % k))
    print("wrote 15 pieces and the fountain to", d)
