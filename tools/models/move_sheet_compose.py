# Step 2 of a look at a model's moves: the renders of move_sheet_render.py as one sheet - a row a move, its
# points of time across, the game's view then the side view.
#   python3 tools/models/move_sheet_compose.py <render dir> <sheet.png> [move,move,...]   (needs Pillow)
import sys, glob, os
from PIL import Image, ImageDraw

d, out = sys.argv[1], sys.argv[2]
names = sorted({os.path.basename(f)[:-8] for f in glob.glob(d + "/*_0_0.png")})
if len(sys.argv) > 3: names = [n for n in sys.argv[3].split(",") if n in names]
cols = len(glob.glob("%s/%s_0_*.png" % (d, names[0])))
views = len({os.path.basename(f).rsplit("_", 2)[1] for f in glob.glob("%s/%s_*_0.png" % (d, names[0]))})
S = Image.open("%s/%s_0_0.png" % (d, names[0])).size[0]
sheet = Image.new("RGB", (S * cols * views + 120, S * len(names)), (40, 40, 40))
draw = ImageDraw.Draw(sheet)
for r, n in enumerate(names):
    draw.text((4, r * S + 4), n, fill=(255, 255, 0))
    for j in range(views):
        for i in range(cols):
            p = "%s/%s_%d_%d.png" % (d, n, j, i)
            if os.path.exists(p): sheet.paste(Image.open(p).convert("RGB"), (120 + (j * cols + i) * S, r * S))
sheet.save(out)
print(out, sheet.size)
