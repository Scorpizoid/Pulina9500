"""Draws Pulina's Desk icons from pulina-app's own logo (docs/logo.png): the neon
green "#P" on a night-blue rounded square.

    python tools/make_icon.py path/to/logo.png

Writes icon_64x50.bmp, icon_25x20.bmp and their masks (24-bit BMPs, like the other
projects; SDK convention: mask black = icon, white = transparent). The 25x20 one
gets its "#P" redrawn sharp, since a 512-pixel glow does not survive 20 pixels.
Needs Pillow.
"""

import os
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NIGHT = (6, 13, 33)
NEON = (32, 255, 167)
WHITE = (255, 255, 255)


def square_of(logo):
    """The rounded square without the transparent margin around it."""
    box = logo.getchannel('A').point(lambda a: 255 if a > 128 else 0).getbbox()
    return logo.crop(box)


def from_logo(logo, w, h):
    side = h
    sq = square_of(logo).resize((side, side), Image.LANCZOS)
    img = Image.new('RGB', (w, h), WHITE)
    alpha = sq.getchannel('A').point(lambda a: 255 if a >= 128 else 0)
    x = (w - side) // 2
    img.paste(sq.convert('RGB'), (x, 0), alpha)
    mask = Image.new('L', (w, h), 0)
    mask.paste(alpha, (x, 0))
    return img, mask


def drawn_small(w, h):
    """20x20: a rounded square and a pixel "#P" in the logo's colours."""
    side = h
    img = Image.new('RGB', (w, h), WHITE)
    mask = Image.new('L', (w, h), 0)
    x0 = (w - side) // 2
    d = ImageDraw.Draw(img)
    m = ImageDraw.Draw(mask)
    d.rounded_rectangle((x0, 0, x0 + side - 1, side - 1), radius=4, fill=NIGHT)
    m.rounded_rectangle((x0, 0, x0 + side - 1, side - 1), radius=4, fill=255)
    # "#": two bars across, two down; "P": stem, bowl
    gx, gy = x0 + 3, 6
    for dy in (2, 5):
        d.line((gx, gy + dy, gx + 5, gy + dy), fill=NEON)
    for dx in (1, 4):
        d.line((gx + dx, gy, gx + dx, gy + 7), fill=NEON)
    px = x0 + 11
    d.line((px, gy, px, gy + 7), fill=NEON)
    d.line((px, gy, px + 4, gy), fill=NEON)
    d.line((px + 5, gy + 1, px + 5, gy + 3), fill=NEON)
    d.line((px, gy + 4, px + 4, gy + 4), fill=NEON)
    return img, mask


def save(img, mask, w, h):
    img.save(os.path.join(ROOT, 'icon_%dx%d.bmp' % (w, h)))
    # AIF masks: black = icon, white = transparent
    mask.point(lambda v: 0 if v else 255).convert('RGB').save(os.path.join(ROOT, 'icon_%dx%d_mask.bmp' % (w, h)))


def main():
    logo = Image.open(sys.argv[1]).convert('RGBA')
    img, mask = from_logo(logo, 64, 50)
    save(img, mask, 64, 50)
    img, mask = drawn_small(25, 20)
    save(img, mask, 25, 20)
    print('ok')


if __name__ == '__main__':
    main()
