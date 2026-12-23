#!/usr/bin/env python3
"""Compile a Flametal ASCII/TOML skirmish map and load it with the native engine."""
import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[2]


def require(ok, why):
    if not ok:
        raise ValueError(why)


def integer(n, lo, hi, label):
    require(type(n) is int and lo <= n <= hi, f"{label}: expected {lo}..{hi}, got {n!r}")
    return n


def section(tag, header, data):
    h = struct.pack("<" + "I" * len(header), *header)
    return (struct.pack("<5I", tag, 4, 28 + len(h) + len(data), tag + 1, len(h)) + h
            + struct.pack("<2I", 223 if tag == 220 else tag + 2, len(data)) + data)


def catalog(native, game, mods):
    proc = subprocess.run([native, "banks", game, *mods], check=True, stdout=subprocess.PIPE)
    banks = {"tile": {}, "creature": {}, "room": {}}
    for line in proc.stdout.decode("latin1").splitlines():
        kind, num, derived, flags, name = line.split("\t", 4)
        banks[kind][name.strip()] = (int(num), bool(int(derived)), int(flags))
    return banks


def compile_map(spec, banks):
    allowed = {"format", "name", "keepers", "grid", "legend", "spawns", "pools", "route"}
    require(not (spec.keys() - allowed), f"unsupported fields: {sorted(spec.keys() - allowed)}")
    require(spec["format"] == "flametal-skirmish-1", "unknown map format")
    name = spec["name"]
    require(isinstance(name, str) and re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]{0,47}", name), "unsafe level name")
    keepers = spec["keepers"]
    require(isinstance(keepers, list) and 2 <= len(keepers) <= 4, "a skirmish needs 2..4 keepers")
    last = 2 + len(keepers)
    players = bytearray()
    for owner, (title, gold) in enumerate([["Heroes", 0], ["Neutral", 0], *keepers], 1):
        label = title.encode("ascii")
        require(0 < len(label) <= 31 and label.isascii() and title.isprintable(), "invalid keeper name")
        p = bytearray(205)
        struct.pack_into("<iI", p, 0, integer(gold, 0, 2**31 - 1, "gold"), owner > 3)
        if owner >= 3:
            # Presets tune aggressiveness and size, but keep the map author's room order. Player 3's
            # too: a computer may play that seat (skirmish "all computers", game_ai_match).
            order = ["Lair", "Hatchery", "Treasury", "Training Room", "Library", "Work Shop", "Prison", "Torture Chamber"]
            p[0x23:0x23 + len(order)] = bytes(banks["room"][room][0] for room in order)
        p[0xad:0xad + len(label)] = label
        players += p
    grid = spec["grid"].splitlines()
    height, width = len(grid), len(grid[0]) if grid else 0
    require(7 <= min(width, height) and max(width, height) <= 255, "map dimensions must be 7..255")
    legend = {}
    for symbol, (terrain, owner) in spec["legend"].items():
        require(len(symbol) == 1 and 33 <= ord(symbol) <= 126, f"invalid glyph: {symbol!r}")
        require(terrain in banks["tile"], f"{symbol}: unknown terrain {terrain!r} (check --mod)")
        legend[symbol] = (terrain, integer(owner, 0, last, "owner"), *banks["tile"][terrain])
    # Allocate map-local bytes for derived terrain independently of mod registration order.
    stock = {v[0] for v in banks["tile"].values() if not v[1]}
    custom = sorted({terrain for terrain, _, _, derived, _ in legend.values() if derived})
    free = sorted(set(range(1, 256)) - stock, reverse=True)
    require(len(custom) <= len(free), "no free map-local terrain slots")
    aliases = dict(zip(custom, free))
    bindings = bytearray()
    for terrain, slot in aliases.items():
        raw = terrain.encode("ascii")
        require(0 < len(raw) <= 32, f"terrain name too long: {terrain}")
        bindings += struct.pack("<B32s", slot, raw)
    tiles, walk, hearts = bytearray(), set(), {}
    for y, row in enumerate(grid):
        require(len(row) == width, f"row {y}: expected {width} cells, got {len(row)}")
        for x, glyph in enumerate(row):
            require(glyph in legend, f"({x},{y}): unknown glyph {glyph!r}")
            terrain, owner, num, _, flags = legend[glyph]
            if x in (0, width - 1) or y in (0, height - 1):
                require(terrain == "Edge of Map", f"({x},{y}): perimeter must be Edge of Map")
            if terrain == "Dungeon Heart":
                require(owner >= 3, f"({x},{y}): unowned heart")
                hearts.setdefault(owner, set()).add((x, y))
            if not flags & (1 | 0x80 | 0x100):  # passable dry terrain, for ground spawns / route checks
                walk.add((x, y))
            # Nobody's ground is the neutral player's (2), as in the game's own maps: owner 0 left rock
            # that imps could never reinforce (systems/Workers.cpp canReinforce: neutral solid only).
            tiles += bytes((aliases.get(terrain, num), owner or 2, 0, 0))
    for owner in range(3, last + 1):
        heart = hearts.get(owner, set())
        require(len(heart) == 25 and max(x for x, _ in heart)-min(x for x, _ in heart) == 4
                and max(y for _, y in heart)-min(y for _, y in heart) == 4,
                f"keeper {owner}: expected one 5x5 Dungeon Heart")
    segments = []
    for route in spec.get("route", []):
        points = [tuple(point) for point in route]
        require(len(points) >= 2 and all(p in walk and all(type(n) is int for n in p) for p in points),
                f"invalid dry route: {route}")
        segments.extend((*a, *b) for a, b in zip(points, points[1:]))
    things, workers, occupied = bytearray(), set(), set()
    objectives = {"guard": 22, "explore": 24, "attack": 19}  # a hero's job (systems/Heroes.cpp); 0 would march on a heart
    for spawn in spec["spawns"]:
        require(len(spawn) in (5, 6), f"spawn: [creature, owner, x, y, level, (objective)]: {spawn}")
        creature, owner, x, y, level = spawn[:5]
        objective = spawn[5] if len(spawn) == 6 else "guard"
        require(objective in objectives, f"unknown objective {objective!r}: guard, explore or attack")
        require(creature in banks["creature"], f"unknown stock creature: {creature}")
        integer(owner, 1, last, "spawn owner")
        integer(x, 0, width-1, "spawn x")
        integer(y, 0, height-1, "spawn y")
        require((x,y) in walk and (x,y) not in occupied, f"({x},{y}): blocked or occupied spawn")
        occupied.add((x,y))
        if creature == "Imp":
            workers.add(owner)
        tag, size, health, id_at = {1: (199,32,20,28), 2: (198,24,16,22)}.get(owner, (200,28,16,26))
        rec = bytearray(size)
        struct.pack_into("<ii", rec, 0, x, y)
        rec[14] = integer(level, 1, 10, "creature level")
        rec[health], rec[id_at] = 100, banks["creature"][creature][0]
        if tag == 200:
            rec[27] = owner
        elif tag == 199:
            rec[27] = objectives[objective]  # heroes stand guard unless told otherwise
        things += struct.pack("<II", tag, size) + rec
    require(set(range(3, last+1)) <= workers, "each keeper needs at least one starting Imp")
    variables, pool_keys = bytearray(), set()
    for creature, owner, count in spec.get("pools", []):
        integer(owner, 3, last, "pool owner")
        require(creature in banks["creature"] and (creature, owner) not in pool_keys, f"bad/duplicate pool: {creature}, {owner}")
        pool_keys.add((creature, owner))
        cid = banks["creature"][creature][0]
        variables += struct.pack("<4I", 1, cid, integer(count, 1, 255, "pool count"), owner)
        variables += struct.pack("<4I", 2, owner << 16 | 2, cid, 3)  # creature available
    info = bytearray(0x1184)
    struct.pack_into("<H", info, 0x1182, 4)
    return name, segments, {".kwd": section(220, [0], info),
                  "Map.kld": section(100, [width,height], tiles)
                      + (section(int.from_bytes(b"FTNM", "little"), [len(aliases)], bindings) if aliases else b""),
                  "Players.kld": section(180, [last], players),
                  "Things.kld": section(190, [len(occupied)], things),
                  "Variables.kld": section(230, [len(variables)//16], variables),
                  "Triggers.kld": section(210, [0,0], b"")}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("command", choices=("check", "build"))
    ap.add_argument("source", type=Path)
    ap.add_argument("--game", type=Path, required=True, help="read-only game root")
    ap.add_argument("--mod", type=Path, action="append", default=[], help="mod directory, repeat in play order")
    built = [ROOT/"build/native-game-release/dk2map_native", ROOT/"build/map-tools/dk2map_native"]  # tools/native/build.zsh's, or its own
    ap.add_argument("--native", type=Path, default=next((p for p in built if p.exists()), built[0]))
    ap.add_argument("--out", type=Path, help="build only; a new maps directory in an existing parent")
    ap.add_argument("--ticks", type=int, default=1, help="native simulation ticks after loading (default 1)")
    a = ap.parse_args()
    require((a.command == "build") == (a.out is not None), "use --out only with build")
    integer(a.ticks, 0, 100000, "ticks")
    require(a.native.is_file(), f"missing {a.native}; build the dk2map_native target first")
    with a.source.open("rb") as f:
        name, segments, parts = compile_map(tomllib.load(f), catalog(a.native, a.game, a.mod))
    if a.out:
        require(not a.out.resolve().is_relative_to(a.game.resolve()), "refusing to write into the original game")
        require(not a.out.exists() and not a.out.is_symlink(), f"output already exists: {a.out}")
    scratch = ROOT/".cache/dk2map"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as tmp:
        for suffix, data in parts.items():
            (Path(tmp)/(name + suffix)).write_bytes(data)
        subprocess.run([a.native, "verify", a.game, tmp, name, str(a.ticks), *a.mod, "--routes"],
                       input="".join("%d %d %d %d\n" % seg for seg in segments), text=True, check=True)
        if a.out:
            a.out.mkdir()  # only publish after readback and simulation pass; refuse overwrites
            for suffix, data in parts.items():
                (a.out/(name + suffix)).write_bytes(data)
            print(f"built {len(parts)} files in {a.out}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError, TypeError, AttributeError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f"dk2map: {exc}")
