# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws Crest's app icon: the logo (launcher/icon/logo-source.png, a white C with wings) on a deep teal tile, the launcher's
colours. Also writes docs/assets/logo.png. Needs Pillow.

    python launcher/icon/make_icon.py [--out-png PATH] [--no-ico] [--no-sizes]

Writes launcher/icon/icon.png (1024 px), the sizes the launcher is built with (launcher/public/icon.png and
launcher/src-tauri/icons/*, the same set `npx tauri icon` makes for this project) and game-build/fefw/res/fefw.ico (16 to 256 px).
"""
import argparse
import math
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
S = 2048
ICO_SIZES = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]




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


def logo():
    """The owner's logo (logo-source.png: a white C with wings on transparency), trimmed to what it covers and made square."""
    im = Image.open(os.path.join(HERE, 'logo-source.png')).convert('RGBA')
    l, t, r, b = im.getchannel('A').point(lambda v: 255 if v > 8 else 0).getbbox()
    side = max(r - l, b - t)
    out = Image.new('RGBA', (side, side), (0, 0, 0, 0))
    out.paste(im.crop((l, t, r, b)), ((side - (r - l)) // 2, (side - (b - t)) // 2))
    return out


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

    # the logo, centred, inside the frame
    side = int(S * 0.7)
    mark = logo().resize((side, side), Image.LANCZOS)
    img.alpha_composite(mark, ((S - side) // 2, (S - side) // 2))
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
    size(512).save(os.path.join(ROOT, 'docs', 'assets', 'logo.png'))
    print('wrote', a.out_png)


if __name__ == '__main__':
    main()
