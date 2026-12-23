#!/usr/bin/env python3
"""Finishing a generated picture for the game (no network; numpy + Pillow).

  texture.py seamless <in.png> <out.png> [--size 512] [--axes xy|x|y] [--band 0.2]
        repeats along the axes: the picture rolled by half (its borders continuous), its middle seam
        covered by the picture itself, faded over `band` of the size. For organic textures (stone,
        grime, water, plaster); a strict grid (mosaic, flutes) is better drawn to its period.
  texture.py wrap <png>              the step across its edges against the step inside (about 1: it
        repeats; the game's own read 1.0-1.1, an upscaler's 1.6-2.1)
  texture.py montage <png> <out.png> [--n 3]          n x n, to look at the repeat
  texture.py frame <in.png> <out.png> [--size 128] [--border 9]
        a square icon or a 1:2 portrait in the game's riveted steel frame (drawn, not taken)
  texture.py resize <in.png> <out.png> --size 512
  texture.py card <in.png> <out.png> --kind portrait|icon [--x 0.5] [--zoom 1.0] [--y 0.0] [--size 200]
        a new creature's card: the picture alone, no frame - the game draws every card's steel frame itself.
        A picture made by gen_image.py cut to the card's window, 50:114 (portrait) or 1:1 (icon), and scaled
        to --size across (200x456, 200x200). The icon's emblem (what is lighter than its ground) is
        brightened to white metal and set on a ground drawn here, black with an olive glow from the lower
        left. --x: the middle of the cut across (else the middle of what is not background); --zoom: the
        portrait cut closer (>1), the icon's margin round its emblem; --y: the portrait's cut from that part
        of its height down.

The game takes a mod's picture at any power-of-two-ish size; textures 512, icons 128 have
been enough; a creature's cards are `card`'s. Name it as the game names the texture ('\\' written '_').
"""
import argparse
import numpy as np
from PIL import Image, ImageDraw, ImageFilter


def smooth(t):
    return t * t * (3 - 2 * t)


def seamless(a, axes, band):
    h, w = a.shape[:2]
    r = a.copy()
    m = np.zeros((h, w), np.float32)
    if "y" in axes:
        r = np.roll(r, h // 2, 0)
        m = np.maximum(m, smooth(np.clip(1 - np.abs(np.arange(h) - h / 2) / (h * band), 0, 1))[:, None])
    if "x" in axes:
        r = np.roll(r, w // 2, 1)
        m = np.maximum(m, smooth(np.clip(1 - np.abs(np.arange(w) - w / 2) / (w * band), 0, 1))[None, :])
    return r * (1 - m[..., None]) + a * m[..., None]


def wrapstat(a):
    a = a.astype(float)
    wx = np.abs(a[:, 0] - a[:, -1]).mean() / (np.abs(a[:, 1:] - a[:, :-1]).mean() + 1e-6)
    wy = np.abs(a[0] - a[-1]).mean() / (np.abs(a[1:] - a[:-1]).mean() + 1e-6)
    return wx, wy


def frame(img, t):
    W, H = img.size
    d = ImageDraw.Draw(img)
    for i in range(t):  # a bevelled steel band: lit top-left, dark bottom-right
        f = i / max(t - 1, 1)
        light, dark = int(150 - 90 * f), int(40 + 20 * f)
        d.line([(i, i), (W - 1 - i, i)], fill=(light, light, light + 6))
        d.line([(i, i), (i, H - 1 - i)], fill=(light, light, light + 6))
        d.line([(i, H - 1 - i), (W - 1 - i, H - 1 - i)], fill=(dark, dark, dark + 4))
        d.line([(W - 1 - i, i), (W - 1 - i, H - 1 - i)], fill=(dark, dark, dark + 4))
    d.rectangle([t, t, W - 1 - t, H - 1 - t], outline=(8, 8, 10), width=max(1, t // 6))
    r = max(2, t // 3)
    for x, y in [(t // 2, t // 2), (W - 1 - t // 2, t // 2), (t // 2, H - 1 - t // 2), (W - 1 - t // 2, H - 1 - t // 2),
                 (W // 2, t // 2), (W // 2, H - 1 - t // 2), (t // 2, H // 2), (W - 1 - t // 2, H // 2)]:  # rivets
        d.ellipse([x - r, y - r, x + r, y + r], fill=(70, 70, 76))
        d.ellipse([x - r + 1, y - r + 1, x + r - 2, y + r - 2], fill=(170, 170, 176))
        d.ellipse([x - r + 2, y - r + 2, x + r - 1, y + r - 1], fill=(95, 95, 100))
    return img


def card(im, kind, x=None, zoom=None, y=0.0, size=200):
    # The picture alone: the game draws a card's steel frame itself (src/native_game/HudStyle.h framedCard), round
    # a window of 50:114 (the portrait) or 1:1 (the icon) - the game's own cards' insides, 50x114 and 50x50 of
    # their 64x128 and 64x64. `size` is the picture's width (200: the window of a 256-wide HD card).
    IW, IH = (size, size * 114 // 50) if kind == "portrait" else (size, size)
    im = im.convert("RGB")
    a = np.asarray(im).astype(int)
    bg = np.median(np.concatenate([a[:8].reshape(-1, 3), a[:, :8].reshape(-1, 3), a[:, -8:].reshape(-1, 3)]), axis=0)
    ys, xs = np.nonzero(np.abs(a - bg).sum(2) > 60)
    if kind == "portrait":
        ch = int(im.height / (zoom or 1.0))
        cw = int(round(ch * 50 / 114))
        cx = int(x * im.width) if x is not None else int(np.median(xs))
        x0 = max(0, min(im.width - cw, cx - cw // 2))
        y0 = min(int(y * im.height), im.height - ch)
        crop = im.crop((x0, y0, x0 + cw, y0 + ch))
    else:
        x1, x2, y1, y2 = xs.min(), xs.max(), ys.min(), ys.max()
        side = int(max(x2 - x1, y2 - y1) * (zoom or 1.12))
        cx, cy = (x1 + x2) // 2, (y1 + y2) // 2
        crop = im.crop((cx - side // 2, cy - side // 2, cx - side // 2 + side, cy - side // 2 + side))
        c = np.asarray(crop).astype(float)  # the emblem brightened to white metal, on a ground drawn here
        lum = c.mean(2)
        alpha = np.clip((lum - 60.0) / 60.0, 0, 1)[..., None]
        metal = np.clip((c - 40.0) * 1.35 + 20.0, 0, 255)
        h, w = lum.shape
        yy, xx = np.mgrid[0:h, 0:w] / float(max(h, w))
        glow = np.clip(1.0 - np.hypot(xx - 0.05, yy - 1.0) / 0.95, 0, 1) ** 1.6
        ground = np.stack([4 + 70 * glow, 4 + 74 * glow, 3 + 20 * glow], -1)
        crop = Image.fromarray((metal * alpha + ground * (1 - alpha)).clip(0, 255).astype(np.uint8))
    return crop.resize((IW, IH), Image.LANCZOS)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("cmd", choices=["seamless", "wrap", "montage", "frame", "resize", "card"])
    p.add_argument("inp")
    p.add_argument("out", nargs="?")
    p.add_argument("--size", type=int)  # card: 200, the others: 512
    p.add_argument("--axes", default="xy")
    p.add_argument("--band", type=float, default=0.2)
    p.add_argument("--n", type=int, default=3)
    p.add_argument("--border", type=int, default=9)
    p.add_argument("--kind", default="portrait")
    p.add_argument("--x", type=float)
    p.add_argument("--zoom", type=float)
    p.add_argument("--y", type=float, default=0.0)
    a = p.parse_args()
    if a.size is None: a.size = 200 if a.cmd == "card" else 512
    im = Image.open(a.inp)
    if a.cmd == "wrap":
        print("wrap x/y %.2f %.2f" % wrapstat(np.asarray(im.convert("RGB"))))
        return
    if a.cmd == "seamless":
        rgb = np.asarray(im.convert("RGB")).astype(np.float32)
        out = Image.fromarray(seamless(rgb, a.axes, a.band).clip(0, 255).astype(np.uint8))
        out.resize((a.size, a.size), Image.LANCZOS).save(a.out)
    elif a.cmd == "montage":
        t = im.convert("RGB").resize((200, 200), Image.LANCZOS)
        o = Image.new("RGB", (200 * a.n, 200 * a.n))
        for y in range(a.n):
            for x in range(a.n):
                o.paste(t, (x * 200, y * 200))
        o.save(a.out)
    elif a.cmd == "frame":
        w, h = im.size
        size = (a.size, a.size * h // w)
        frame(im.convert("RGB").resize(size, Image.LANCZOS), a.border).save(a.out)
    elif a.cmd == "card":
        card(im, a.kind, a.x, a.zoom, a.y, a.size).save(a.out)
    elif a.cmd == "resize":
        im.resize((a.size, a.size * im.size[1] // im.size[0]), Image.LANCZOS).save(a.out)


if __name__ == "__main__":
    main()
