#!/usr/bin/env python3
"""A map's plan as a picture: python3 tools/dk2map/preview.py MAP.toml OUT.png [scale]

Colours by terrain: rock brown, undiggable dark, dug ground tan, water blue, lava orange, gold
yellow, gems cyan, each keeper's ground in its colour, rooms brighter; creatures as dots."""
import struct
import sys
import tomllib
import zlib

OWNER = {0: (150, 130, 110), 1: (230, 230, 240), 2: (170, 170, 170), 3: (220, 50, 50), 4: (50, 80, 230), 5: (50, 210, 60), 6: (225, 225, 50)}
TERRAIN = {"Rock": (88, 64, 44), "Impenetrable Rock": (36, 30, 28), "Edge of Map": (0, 0, 0), "Dirt Path": (196, 168, 120),
           "Water": (40, 90, 200), "Lava": (240, 100, 20), "Gold": (240, 200, 40), "Gems": (60, 230, 230), "Mana Vault": (180, 80, 240),
           "Claimed Path": None, "Reinforced Wall": (120, 110, 100)}


def colour(name, owner):
    if name in TERRAIN and TERRAIN[name]:
        return TERRAIN[name]
    base = OWNER.get(owner, (200, 200, 200))
    if name == "Claimed Path":
        return tuple(int(c * 0.6) for c in base)
    return tuple(min(255, int(c * 1.0 + 40)) for c in base)  # a room


def main():
    src, out = sys.argv[1], sys.argv[2]
    k = int(sys.argv[3]) if len(sys.argv) > 3 else 4
    spec = tomllib.load(open(src, "rb"))
    rows = [r for r in spec["grid"].split("\n") if r]
    legend = spec["legend"]
    h, w = len(rows), len(rows[0])
    px = [[colour(*legend[c]) for c in r] for r in rows]
    for name, owner, x, y, _ in spec.get("spawns", []):
        px[y][x] = (255, 255, 255) if owner in (1, 2) else tuple(min(255, c + 90) for c in OWNER[owner])
    write(px, w, h, out, k)


def write(px, w, h, out, k):
    raw = b"".join(b"\0" + b"".join(bytes(px[y // k][x // k]) for x in range(w * k)) for y in range(h * k))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w * k, h * k, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    open(out, "wb").write(png)


if __name__ == "__main__":
    main()
