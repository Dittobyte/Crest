# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws Crest's app icon: a faceted gold diamond between two swept wings over a gold bar, on a deep teal tile (the launcher's
colours, the motifs of docs/assets/logo.png). No outside artwork and no font is used: every shape is drawn here. Needs Pillow.

    python launcher/icon/make_icon.py [--out-png PATH] [--no-ico] [--no-sizes]

Writes launcher/icon/icon.png (1024 px), the sizes the launcher is built with (launcher/public/icon.png and
launcher/src-tauri/icons/*, the same set `npx tauri icon` makes for this project) and game-build/fefw/res/fefw.ico (16 to 256 px).
"""
import argparse
import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
S = 2048
ICO_SIZES = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]

GOLD_LIGHT = (255, 236, 170)
GOLD = (233, 184, 58)
GOLD_DARK = (150, 98, 22)
WING_LIGHT = (248, 244, 230)
WING_SHADE = (196, 186, 156)

# the wing feathers: (angle from the horizontal at the root in radians, length, width), as shares of the tile
FEATHERS = [(0.85, 0.34, 0.07), (0.55, 0.37, 0.07), (0.27, 0.35, 0.063), (0.02, 0.29, 0.056)]


def radial(size, inner, outer, center=(0.5, 0.42), radius=0.8):
    """A radial gradient from inner (at center) to outer."""
    small = 256
    g = Image.new('RGB', (small, small))
    px = g.load()
    cx, cy = center[0] * small, center[1] * small
    for y in range(small):
        for x in range(small):
            t = min(1.0, math.hypot(x - cx, y - cy) / (radius * small))
            t = t * t * (3 - 2 * t)
            px[x, y] = tuple(int(inner[i] + (outer[i] - inner[i]) * t) for i in range(3))
    return g.resize((size, size), Image.BICUBIC)


def vertical(size, top, bottom):
    g = Image.new('RGB', (1, 256))
    for y in range(256):
        t = y / 255
        g.putpixel((0, y), tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)))
    return g.resize((size, size), Image.BICUBIC)


def feather(cx, cy, ang, length, width, side):
    """One curved blade from its root (cx, cy) outward (side -1 left, +1 right), curling upward toward a thin tip."""
    upper, lower = [], []
    n = 32
    for i in range(n + 1):
        t = i / n
        a = ang + 0.30 * t * t
        r = length * t
        x, y = cx + side * r * math.cos(a), cy - r * math.sin(a)
        w = width * (0.25 + 0.75 * math.sin(math.pi * min(1.0, 0.15 + t * 0.85))) * (1 - 0.75 * t)
        upper.append((x, y - w))
        lower.append((x, y + w * 0.6))
    return upper + lower[::-1]


def mask_of(polys):
    m = Image.new('L', (S, S), 0)
    d = ImageDraw.Draw(m)
    for p in polys:
        d.polygon(p, fill=255)
    return m


def draw_icon():
    radius = int(S * 0.225)
    tile_mask = Image.new('L', (S, S), 0)
    ImageDraw.Draw(tile_mask).rounded_rectangle((0, 0, S - 1, S - 1), radius=radius, fill=255)
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    img.paste(radial(S, (34, 86, 94), (6, 20, 24)), (0, 0), tile_mask)

    # a fine pale frame inside the tile, as the launcher's panels have
    frame = Image.new('L', (S, S), 0)
    inset = int(S * 0.055)
    ImageDraw.Draw(frame).rounded_rectangle((inset, inset, S - 1 - inset, S - 1 - inset), radius=radius - inset, outline=255, width=max(2, S // 170))
    img.paste(Image.new('RGBA', (S, S), (190, 196, 160, 255)), (0, 0), frame.point(lambda v: v * 130 // 255))

    # the wings, rooted just beside the diamond
    wings = []
    for side in (-1, 1):
        cx, cy = S * 0.5 + side * S * 0.06, S * 0.52
        wings.append(mask_of([feather(cx, cy, a, S * ln, S * wd, side) for a, ln, wd in FEATHERS]))

    # the diamond (two facets, the light from the upper left) and the bar with its small diamond, as under the logo
    c = (S * 0.5, S * 0.53)
    hw, hh = S * 0.11, S * 0.19
    facet_l = mask_of([[(c[0], c[1] - hh), (c[0] - hw, c[1]), (c[0], c[1] + hh)]])
    facet_r = mask_of([[(c[0], c[1] - hh), (c[0] + hw, c[1]), (c[0], c[1] + hh)]])
    bar = Image.new('L', (S, S), 0)
    ImageDraw.Draw(bar).rectangle((S * 0.2, S * 0.774, S * 0.8, S * 0.791), fill=255)
    b, bd = (S * 0.5, S * 0.7825), S * 0.032
    bar_mark = mask_of([[(b[0], b[1] - bd), (b[0] + bd, b[1]), (b[0], b[1] + bd), (b[0] - bd, b[1])]])

    whole = Image.new('L', (S, S), 0)
    for m in wings + [facet_l, facet_r, bar, bar_mark]:
        whole = ImageChops.lighter(whole, m)

    # a soft glow and a drop shadow so it lifts off the tile
    glow = Image.new('RGBA', (S, S), (240, 190, 70, 0))
    glow.putalpha(whole.filter(ImageFilter.GaussianBlur(S * 0.05)).point(lambda v: v * 70 // 255))
    img = Image.alpha_composite(img, glow)
    shadow = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    shadow.putalpha(whole.filter(ImageFilter.GaussianBlur(S * 0.01)).point(lambda v: v * 190 // 255))
    img = Image.alpha_composite(img, ImageChops.offset(shadow, int(S * 0.005), int(S * 0.012)))

    def fill(mask, top_colour, bottom_colour):
        layer = vertical(S, top_colour, bottom_colour).convert('RGBA')
        layer.putalpha(mask)
        return layer

    for w in wings:
        img = Image.alpha_composite(img, fill(w, WING_LIGHT, WING_SHADE))
    img = Image.alpha_composite(img, fill(facet_l, GOLD_LIGHT, GOLD))
    img = Image.alpha_composite(img, fill(facet_r, GOLD, GOLD_DARK))
    img = Image.alpha_composite(img, fill(bar, GOLD, GOLD))
    img = Image.alpha_composite(img, fill(bar_mark, GOLD, GOLD_DARK))

    out = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    out.paste(img, (0, 0), tile_mask)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out-png', default=os.path.join(HERE, 'icon.png'))
    ap.add_argument('--no-ico', action='store_true', help='leave game-build/fefw/res/fefw.ico alone')
    ap.add_argument('--no-sizes', action='store_true', help='leave launcher/public and launcher/src-tauri/icons alone')
    a = ap.parse_args()
    big = draw_icon()
    size = lambda n: big.resize((n, n), Image.LANCZOS)
    size(1024).save(a.out_png)
    if not a.no_sizes:
        launcher = os.path.dirname(HERE)
        icons = os.path.join(launcher, 'src-tauri', 'icons')
        size(1024).save(os.path.join(launcher, 'public', 'icon.png'))
        size(32).save(os.path.join(icons, '32x32.png'))
        size(128).save(os.path.join(icons, '128x128.png'))
        size(256).save(os.path.join(icons, '128x128@2x.png'))
        size(512).save(os.path.join(icons, 'icon.png'))
        size(256).save(os.path.join(icons, 'icon.ico'), sizes=[s for s in ICO_SIZES if s != (128, 128)])
    if not a.no_ico:
        ico = os.path.join(ROOT, 'game-build', 'fefw', 'res', 'fefw.ico')
        os.makedirs(os.path.dirname(ico), exist_ok=True)
        size(256).save(ico, sizes=ICO_SIZES)
    print('wrote', a.out_png)


if __name__ == '__main__':
    main()
