"""Height or gloss maps for relief, by an image model: each <name>.png of SRC edited into its
grayscale map in OUT (skipped when there). Needs OPENAI_API_KEY and `openai` in a venv:

    python3 -m venv .venv && .venv/bin/pip install openai
    .venv/bin/python -I tools/relief/height_maps.py SRC OUT [--kind height|gloss] [--quality high]

Height: tools/relief/height_to_relief then turns each into <name>_n.png. Gloss: written as
<name>_s.png, the relief's gloss mask as it is (mods/README.md). The maps derive from the
textures given: they go to the player's pack, never into this repository."""
import argparse, base64, pathlib
from openai import OpenAI

PROMPT = ("Turn this tileable dungeon texture into its grayscale HEIGHT MAP for normal mapping: white = raised, "
          "black = recessed. Keep every feature exactly where it is, at the same size and alignment, pixel for pixel - "
          "the same stones, bricks, mortar joints, cracks, veins, crystals and tiles; do not move, add, remove or redraw "
          "any feature. Remove all colour, painted lighting, shadows and highlights: only the surface relief. Joints, "
          "cracks and gaps dark; faces of stones, bricks, crystals and tiles light with fine surface grain; rounded edges "
          "fall off smoothly. Keep it seamlessly tileable at all four edges. Output only the grayscale height map.")

GLOSS = ("Turn this tileable dungeon texture into its grayscale GLOSS MASK for specular highlights: white = polished, "
         "metallic or glassy (gold nuggets and veins, gems and crystals, metal, glaze, wet sheen), black = matte (rock, "
         "earth, dirt, mortar, wood, cloth), greys between for partly worn or rough shine. Keep every feature exactly "
         "where it is, at the same size and alignment, pixel for pixel; do not move, add, remove or redraw anything. "
         "No colour, no painted lighting or shadows: only how shiny each spot is. Keep it seamlessly tileable at all "
         "four edges. Output only the grayscale gloss mask.")

ap = argparse.ArgumentParser()
ap.add_argument("src"); ap.add_argument("out")
ap.add_argument("--model", default="gpt-image-2.6-sunburst")
ap.add_argument("--kind", default="height", choices=["height", "gloss"])
ap.add_argument("--quality", default="high", choices=["low", "medium", "high"])
a = ap.parse_args()
out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
client = OpenAI()
for p in sorted(pathlib.Path(a.src).glob("*.png")):
    dst = out / (p.stem + "_s.png" if a.kind == "gloss" else p.name)
    if dst.exists():
        continue
    with open(p, "rb") as f:
        r = client.images.edit(model=a.model, image=f, prompt=GLOSS if a.kind == "gloss" else PROMPT, size="1024x1024",
                               quality=a.quality)
    dst.write_bytes(base64.b64decode(r.data[0].b64_json))
    print("done", p.name, flush=True)
