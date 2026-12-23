#!/usr/bin/env python3
"""The project's palette as CSS: writes the colour tokens of src/shared/dk2_ui/Palette.h into the
start page (src/native_host_webgpu/web/shell.html), between its `palette:begin` and `palette:end`
lines, as custom properties (emberLit -> --ember-lit). Palette.h is the one place a colour is named;
run this after changing it.

  tools/ui/palette_css.py            rewrite the page's block
  tools/ui/palette_css.py --check    exit 1 if the page's block is not what Palette.h says
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
HEADER = ROOT / "src/shared/dk2_ui/Palette.h"
PAGE = ROOT / "src/native_host_webgpu/web/shell.html"


def tokens():
    text = HEADER.read_text()
    text = text[: text.index("struct Metal")]  # the plain colours; the metal ramps are the drawn interface's
    out = []
    for name, r, g, b, a in re.findall(r"\b([a-z][A-Za-z]*) = rgba\((\w+), (\w+), (\w+)(?:, (\w+))?\)", text):
        r, g, b = (int(v, 0) for v in (r, g, b))
        css = "--" + re.sub(r"([A-Z])", lambda m: "-" + m.group(1).lower(), name)
        value = "#%02x%02x%02x" % (r, g, b) if a is None or a == "" else "rgba(%d, %d, %d, %.2f)" % (r, g, b, int(a, 0) / 255)
        out.append((css, value))
    return out


def block():
    lines = ["  /* palette:begin - written by tools/ui/palette_css.py from src/shared/dk2_ui/Palette.h; do not edit here */", "  :root {"]
    row = "   "
    for css, value in tokens():
        item = " %s: %s;" % (css, value)
        if len(row) + len(item) > 118:
            lines.append(row)
            row = "   "
        row += item
    lines += [row, "  }", "  /* palette:end */"]
    return "\n".join(lines)


def main():
    page = PAGE.read_text()
    new = re.sub(r"  /\* palette:begin.*?palette:end \*/", lambda m: block(), page, flags=re.S)
    if "palette:begin" not in page:
        sys.exit("no palette:begin block in " + str(PAGE))
    if "--check" in sys.argv:
        sys.exit(0 if new == page else "shell.html's palette is not Palette.h's: run tools/ui/palette_css.py")
    PAGE.write_text(new)
    print("wrote", len(tokens()), "tokens")


main()
