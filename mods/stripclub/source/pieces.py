#!/usr/bin/env python3
"""The Strip Club mod's pieces, drawn here from nothing: a velvet night club deep in the dungeon.

  python3 mods/stripclub/source/pieces.py <out dir>      writes CLUB0..9.obj, CLUB_POLE.obj, CLUB_BAR.obj, CLUB_TABLE.obj
  mods/stripclub/source/make.zsh                         ... and turns them into Data/Meshes/*.kmf

Laid out as the Lair it is made from (RoomGeometry.cpp normalFloor and roomWalls): quarters 0..3 of
floor at the room's edge, 9 a whole inner tile, walls 4..8 (4, 5 a wall's ends, 6 a short piece, 7 a
whole tile of wall, 8 an alcove). Its centrepiece - the dancers' pole on its round stage - and its bar
counter are objects ([new_objects.*], placed by ritual_object and around_centre), drawn from their
place's floor (z -1). Shared drawing: tools/kmf/meshlib.py. Textures: mods/stripclub/textures.
"""
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "kmf"))
import meshlib  # noqa: E402
from meshlib import Mesh, UP, floor, wall, box, ring, disc  # noqa: E402

meshlib.FLOOR, meshlib.WALL = "Club_Floor", "Club_Wall"
WOOD, BRASS, VELVET = "Club_Wood", "Club_Brass", "Club_Velvet"


def floor_piece(name, half):
    m = Mesh(name)
    floor(m, -half, -half, half, half, slab=1.0)  # the planks: one picture a tile
    return m


def wall_piece(name, x0, x1, y, pilaster=False, alcove=False):
    """A wall along y (the room on the +y side), the floor to the wall's top: velvet over a wainscot,
    a brass rail, a moulded cornice; a brass-capped pilaster or a booth alcove with a lamp."""
    m = Mesh(name)
    n = (0, 1, 0)
    if not alcove:
        wall(m, (x0, y), (x1, y), -2.0, -1.0, n, u0=x0 + 0.5)
    else:  # a shallow booth: the wall stands back, a padded bench in it, a red lamp over it
        w, depth = 0.3, 0.14
        wall(m, (x0, y), (-w, y), -2.0, -1.0, n, u0=x0 + 0.5)
        wall(m, (w, y), (x1, y), -2.0, -1.0, n, u0=w + 0.5)
        wall(m, (-w, y - depth), (w, y - depth), -2.0, -1.0, n, u0=0.5 - w)
        wall(m, (-w, y), (-w, y - depth), -2.0, -1.0, (1, 0, 0), u0=0.0)
        wall(m, (w, y - depth), (w, y), -2.0, -1.0, (-1, 0, 0), u0=0.0)
        floor(m, -w, y - depth, w, y, slab=1.0)
        box(m, -w + 0.02, y - depth, w - 0.02, y - depth + 0.1, -1.0, -1.22, mat=WOOD)          # the bench
        box(m, -w + 0.02, y - depth, w - 0.02, y - depth + 0.04, -1.22, -1.5, mat=VELVET)  # its padded back
        ring(m, 0.0, y - depth + 0.05, [(0.0, -1.80), (0.05, -1.78), (0.06, -1.72), (0.0, -1.70)], 10, BRASS)  # the lamp
    if pilaster:  # a pilaster of dark wood with brass at its foot and head
        w, d = 0.07, 0.045
        box(m, -w - 0.012, y, w + 0.012, y + d + 0.012, -1.0, -1.07, mat=BRASS)
        wall(m, (-w, y + d), (w, y + d), -1.86, -1.07, n, mat=WOOD, u0=0.0, v_top=0.0, v_bottom=0.8, scale=2.0)
        wall(m, (-w, y), (-w, y + d), -1.86, -1.07, (-1, 0, 0), mat=WOOD, v_bottom=0.8, scale=2.0)
        wall(m, (w, y + d), (w, y), -1.86, -1.07, (1, 0, 0), mat=WOOD, v_bottom=0.8, scale=2.0)
        box(m, -w - 0.018, y, w + 0.018, y + d + 0.018, -1.86, -1.93, mat=BRASS)
    box(m, x0, y, x1, y + 0.018, -1.31, -1.335, mat=BRASS)  # the rail along the wainscot's top
    box(m, x0, y, x1, y + 0.03, -1.90, -1.95, mat=WOOD)     # the cornice
    box(m, x0, y, x1, y + 0.05, -1.95, -2.0, mat=WOOD)
    box(m, x0, y, x1, y + 0.014, -1.0, -1.05, mat=WOOD)     # the skirting
    return m


def pole():
    """The centrepiece: a round two-tiered stage of dark wood with a brass edge, a brass pole from it
    to the ceiling, brass collars at its foot and head."""
    m = Mesh("CLUB_POLE")
    ring(m, 0, 0, [(0.46, -1.0), (0.46, -1.05), (0.44, -1.06)], 24, BRASS)       # the lower tier's brass edge
    disc(m, 0.44, -1.06, WOOD, sides=24, uv_scale=1.0)
    ring(m, 0, 0, [(0.30, -1.06), (0.30, -1.11), (0.28, -1.12)], 24, BRASS)      # the upper tier
    disc(m, 0.28, -1.12, "Club_Floor", sides=24, uv_scale=1.2)
    ring(m, 0, 0, [(0.05, -1.12), (0.045, -1.15), (0.022, -1.16)], 12, BRASS)    # the foot's collar
    ring(m, 0, 0, [(0.022, -1.16), (0.022, -1.94)], 12, BRASS, v_scale=1.0)       # the pole
    ring(m, 0, 0, [(0.022, -1.94), (0.045, -1.95), (0.05, -2.0)], 12, BRASS)     # the head's collar
    return m


def bar():
    """The bar counter along a wall (its length along x, its front facing +y, into the room), with
    three stools before it and a shelf of bottles behind it."""
    m = Mesh("CLUB_BAR")
    L, front, back = 0.9, 0.16, -0.06
    box(m, -L, back, L, front, -1.0, -1.06, mat=BRASS)                 # the brass foot rail
    box(m, -L + 0.02, back, L - 0.02, front - 0.02, -1.06, -1.40, mat=WOOD)  # the body
    box(m, -L - 0.03, back - 0.02, L + 0.03, front + 0.04, -1.40, -1.44, mat=WOOD)  # the top, overhanging
    box(m, -L, -0.30, L, -0.18, -1.0, -1.62, mat=WOOD)                 # the back shelf
    box(m, -L, -0.30, L, -0.16, -1.62, -1.64, mat=BRASS)
    for i in range(9):  # bottles on it
        x = -L + 0.12 + i * (2 * L - 0.24) / 8
        h = 0.10 + 0.03 * ((i * 7) % 3)
        ring(m, x, -0.24, [(0.025, -1.64), (0.025, -1.64 - h), (0.01, -1.67 - h), (0.008, -1.72 - h)], 8, "Club_Glass")
    for x in (-0.55, 0.0, 0.55):  # stools
        ring(m, x, 0.34, [(0.07, -1.0), (0.02, -1.02), (0.015, -1.26)], 10, BRASS)
        ring(m, x, 0.34, [(0.09, -1.26), (0.09, -1.31), (0.0, -1.32)], 12, VELVET)
    return m


def armchair(m, cx, cy, facing):
    """A low club armchair of buttoned velvet on a dark wood plinth, its back away from `facing`
    (+1: it faces +x, -1: -x)."""
    w, d = 0.11, 0.12
    box(m, cx - d, cy - w, cx + d, cy + w, -1.0, -1.05, mat=WOOD)              # the plinth
    box(m, cx - d, cy - w, cx + d, cy + w, -1.05, -1.17, mat=VELVET)           # the seat
    bx = cx - facing * d
    box(m, min(bx, bx - facing * 0.05), cy - w, max(bx, bx - facing * 0.05), cy + w, -1.05, -1.36, mat=VELVET)  # the back
    for side in (-1, 1):                                                     # the arms
        box(m, cx - d, cy + side * w - 0.03, cx + d, cy + side * w + 0.03, -1.05, -1.24, mat=VELVET)


def table():
    """A cocktail table for a wall's side: a round dark wood top on a brass pedestal, a candle in a red
    glass on it, an armchair either side (along the wall: x), the wall behind (-y)."""
    m = Mesh("CLUB_TABLE")
    ring(m, 0, 0, [(0.10, -1.0), (0.10, -1.015), (0.03, -1.03), (0.022, -1.30), (0.03, -1.31)], 12, BRASS)  # foot and stem
    ring(m, 0, 0, [(0.17, -1.31), (0.17, -1.34)], 20, WOOD)
    disc(m, 0.17, -1.34, WOOD, sides=20, uv_scale=1.0)
    ring(m, 0.04, 0.02, [(0.025, -1.34), (0.03, -1.40), (0.0, -1.405)], 8, "Club_Glass")   # the candle's glass
    ring(m, -0.06, -0.03, [(0.018, -1.34), (0.015, -1.36), (0.006, -1.38), (0.014, -1.43), (0.0, -1.435)], 8, "Club_Glass")  # a wine glass
    armchair(m, -0.30, 0.0, 1)
    armchair(m, 0.30, 0.0, -1)
    return m


def pieces():
    out = {k: floor_piece("CLUB%d" % k, 0.25) for k in range(4)}
    out[4] = wall_piece("CLUB4", -0.25, 0.25, -0.25)
    out[5] = wall_piece("CLUB5", -0.25, 0.25, -0.25)
    out[6] = wall_piece("CLUB6", -0.25, 0.25, -0.25, pilaster=True)
    out[7] = wall_piece("CLUB7", -0.5, 0.5, -0.5, pilaster=True)
    out[8] = wall_piece("CLUB8", -0.5, 0.5, -0.5, alcove=True)
    out[9] = floor_piece("CLUB9", 0.5)
    out["POLE"] = pole()
    out["BAR"] = bar()
    out["TABLE"] = table()
    return out


if __name__ == "__main__":
    d = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(d, exist_ok=True)
    for k, m in pieces().items():
        m.write(os.path.join(d, ("CLUB%d.obj" % k) if isinstance(k, int) else "CLUB_%s.obj" % k))
    print("wrote 10 pieces, the pole, the bar and the table to", d)
