# A mod creature's cards, step 2: the renders of creature_cards_render.py framed in our own iron, in the game's
# manner - the portrait (256x512) a bust on deep blue, the icon (256x256) the head as a sign: pale metal cut by
# its own shadows, on dark moss. Written as textures/gui_creatures_evil_<name>-bg.png and gui_creatures_evil_<name>.png,
# with a sheet of both, and both at the panel's own sizes, in the render dir to look at.
#   python3 tools/models/creature_cards_compose.py <render dir> <mod>/textures <name>   (needs Pillow)
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageOps, ImageEnhance

S, out, name = sys.argv[1], sys.argv[2], sys.argv[3]

def frame(w, h, inset):
    f = Image.new('RGBA', (w, h), (0, 0, 0, 0)); d = ImageDraw.Draw(f)
    for i in range(inset):  # iron: dark, a lighter bevel between its edges
        t = i / max(inset - 1, 1)
        g = int(46 + 34 * (1 - abs(t - 0.5) * 2))
        d.rectangle([i, i, w - 1 - i, h - 1 - i], outline=(g, g, g + 4, 255))
    d.rectangle([0, 0, w - 1, h - 1], outline=(12, 12, 14, 255), width=2)
    d.rectangle([inset - 2, inset - 2, w - inset + 1, h - inset + 1], outline=(10, 10, 12, 255), width=2)
    r = max(inset // 4, 3)
    for x, y in ((inset // 2, inset // 2), (w - inset // 2, inset // 2), (inset // 2, h - inset // 2), (w - inset // 2, h - inset // 2)):
        d.ellipse([x - r, y - r, x + r, y + r], fill=(120, 116, 110, 255), outline=(20, 20, 20, 255))
    return f

def gradient(w, h, top, bottom):
    g = Image.new('RGBA', (w, h)); d = ImageDraw.Draw(g)
    for y in range(h):
        t = y / (h - 1); d.line([(0, y), (w, y)], fill=tuple(int(top[k] + (bottom[k] - top[k]) * t) for k in range(3)) + (255,))
    return g

def vignette(img, strength):
    w, h = img.size
    m = Image.new('L', (w, h), 0); ImageDraw.Draw(m).ellipse([-w * 0.25, -h * 0.1, w * 1.25, h * 1.1], fill=255)
    m = m.filter(ImageFilter.GaussianBlur(w / 5))
    dark = Image.new('RGBA', (w, h), (0, 0, 0, 255))
    return Image.composite(img, Image.blend(img, dark, strength), m)

# The portrait 256x512: the bust on deep blue, lit warm, in iron.
W, H, I = 256, 512, 18
p = gradient(W, H, (34, 46, 120), (8, 12, 46))
bust = Image.open(S + '/portrait_raw.png').convert('RGBA').resize((W - 2 * I, H - 2 * I), Image.LANCZOS)
rgb = ImageEnhance.Contrast(ImageEnhance.Color(bust.convert('RGB')).enhance(1.25)).enhance(1.15)
bust = Image.merge('RGBA', (*rgb.split(), bust.split()[-1]))
p.alpha_composite(bust, (I, I))
p = vignette(p, 0.45)
p.alpha_composite(frame(W, H, I))
p.save(out + '/gui_creatures_evil_' + name + '-bg.png')

# The icon 256x256: the head's shape in pale metal, its own darks cut into it, on dark moss.
W, I = 256, 22
ic = gradient(W, W, (22, 28, 20), (54, 64, 26))
head = Image.open(S + '/icon_raw.png').convert('RGBA')
head = head.crop(head.getbbox())                    # fitted to the sign's own shape
side = W - 2 * I - 16
k = side / max(head.size); head = head.resize((max(1, int(head.size[0] * k)), max(1, int(head.size[1] * k))), Image.LANCZOS)
alpha = head.split()[-1].point(lambda v: 255 if v > 100 else 0)
lum = ImageOps.autocontrast(head.convert('L'), cutoff=2)
metal = lum.point(lambda v: 30 if v < 70 else 170 if v < 140 else 235)   # three steps: cut, worn, bright
metal = metal.filter(ImageFilter.SMOOTH)
sign = Image.merge('RGBA', (metal, metal, metal.point(lambda v: min(255, v + 8)), alpha))
glow = Image.new('RGBA', sign.size, (0, 0, 0, 0)); glow.putalpha(alpha.filter(ImageFilter.GaussianBlur(6)).point(lambda v: v * 3 // 4))
x, y = (W - sign.size[0]) // 2, (W - sign.size[1]) // 2
ic.alpha_composite(glow, (x + 4, y + 6)); ic.alpha_composite(sign, (x, y))
ic.alpha_composite(frame(W, W, I))
ic.save(out + '/gui_creatures_evil_' + name + '.png')

# To look at: both, and both as small as the panel draws them.
sheet = Image.new('RGBA', (520 + 160, 512), (60, 60, 60, 255))
sheet.alpha_composite(p, (0, 0)); sheet.alpha_composite(ic, (264, 0))
sheet.alpha_composite(p.resize((48, 96), Image.LANCZOS), (530, 0)); sheet.alpha_composite(ic.resize((48, 48), Image.LANCZOS), (590, 0))
sheet.save(S + '/cards.png')
