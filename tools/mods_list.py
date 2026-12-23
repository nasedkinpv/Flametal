#!/usr/bin/env python3
"""Generate the source catalog from the mods present, even outside a Git checkout."""
import pathlib
import re
import sys
import tomllib

ROOT = pathlib.Path(__file__).resolve().parents[1]
KINDS = [("graphics", "Look and models"), ("content", "New creatures, rooms and sides"), ("gameplay", "Rules"),
         ("ai", "Computer keepers"), ("maps", "Maps"), ("fix", "The original's bugs")]  # the Mods tab's order


def brief(text):  # the first sentence, and of a long one what stands before its first colon or dash
    line = re.split(r"(?<=[a-z0-9)])\.(?: |$)", text.strip())[0]
    model = re.match(r"The game's own (.+?) drawn by a modern skinned model of our own, the ([^,:]+)", line)
    if model:  # the modern creatures say the same words: the creature and what its model is called
        return f"The {model[1]} as the {model[2]}, a modern model"
    return line if len(line) <= 110 else re.split(r": | - ", line)[0]


def block():
    mods = []
    for path in sorted((ROOT / "mods").glob("*/mod.toml")):
        d = tomllib.loads(path.read_text(encoding="utf-8"))
        mods.append((d["kind"], d["title"], brief(d["description"]), path.parent.name))
    unknown = {m[0] for m in mods} - {k for k, _ in KINDS}
    if unknown:
        sys.exit("mods_list.py: a kind it has no heading for: " + ", ".join(sorted(unknown)))
    out = ["# Mod catalog", "", "Examples in this checkout. Download packages may include a different selection.",
           "See the [mod guide](README.md) to enable one or make your own.", ""]
    for kind, heading in KINDS:
        rows = sorted((m for m in mods if m[0] == kind), key=lambda m: m[1].lower())
        if rows:
            out += [f"## {heading}", "", "| Mod | What it does |", "|---|---|"]
            for _, title, desc, name in rows:
                clean = desc.replace("|", "\\|").replace("\n", " ").rstrip(".")
                out.append(f"| [{title}]({name}/) | {clean}. |")
            out.append("")
    return "\n".join(out)


if __name__ == "__main__":
    catalog = ROOT / "mods" / "CATALOG.md"
    if sys.argv[1:] == ["--check"]:
        if not catalog.exists() or catalog.read_text(encoding="utf-8") != block():
            sys.exit("Stale mod catalog: run python3 tools/mods_list.py")
    elif len(sys.argv) == 1:
        catalog.write_text(block(), encoding="utf-8")
    else:
        sys.exit("usage: mods_list.py [--check]")
