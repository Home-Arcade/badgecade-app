#!/usr/bin/env python3
# The 2.2 look's pictures (gfx/): the orange top with the big faint badge, the white striped lower screen,
# Bunny's red sign (like Badge Arcade's Free Play Giveaway sign) and its "Info!" sticker (like "Daily!").
#   python3 tools/make_redesign_art.py /var/www/html/badge.png
import math, os, sys
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
GFX = os.path.join(HERE, '..', 'gfx')
BADGE = sys.argv[1] if len(sys.argv) > 1 else '/var/www/html/badge.png'
BOLD = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
K = 4  # drawn 4x bigger, then shrunk: smooth edges


def vgrad(w, h, c0, c1):
    im = Image.new('RGBA', (w, h)); d = ImageDraw.Draw(im)
    for y in range(h):
        t = y / max(1, h - 1)
        d.line((0, y, w, y), fill=tuple(int(c0[i] + (c1[i] - c0[i]) * t) for i in range(3)) + (255,))
    return im


def top():
    im = vgrad(400, 240, (255, 150, 48), (238, 100, 12))
    b = Image.open(BADGE).convert('RGBA').resize((260, 258), Image.LANCZOS)
    b.putalpha(b.split()[3].point(lambda v: int(v * 0.12)))
    im.alpha_composite(b, (220, 20))
    return im


def bottom():
    im = vgrad(320, 240, (252, 250, 247), (236, 232, 227)); d = ImageDraw.Draw(im)
    for x in range(-240, 320, 14):
        d.line((x, 0, x + 240, 240), fill=(244, 240, 235, 255), width=5)
    return im


def star(cx, cy, r, rot):
    return [(cx + (r if i % 2 == 0 else r * 0.45) * math.cos(math.radians(rot - 90 + i * 36)),
             cy + (r if i % 2 == 0 else r * 0.45) * math.sin(math.radians(rot - 90 + i * 36))) for i in range(10)]


def board(w=236, h=160):
    lay = Image.new('RGBA', (w * K, h * K), (0, 0, 0, 0)); d = ImageDraw.Draw(lay)
    d.rounded_rectangle((0, 0, w * K - 1, h * K - 1), 12 * K, fill=(248, 150, 150, 255))   # light rim, like the game's
    face = Image.new('RGBA', lay.size, (212, 34, 44, 255)); fd = ImageDraw.Draw(face)
    for k in range(-60, 120):                                                               # fine diagonal stripes
        xx = k * 5 * K
        fd.line([(xx, 0), (xx - h * K, h * K)], fill=(228, 62, 70, 255), width=2 * K)
    for sx, sy, sr, rot in ((30, 100, 26, 8), (128, 70, 20, -12), (205, 30, 24, 14), (196, 128, 18, 0), (70, 22, 14, 20)):
        fd.polygon([(px * K, py * K) for px, py in star(sx, sy, sr, rot)], fill=(240, 110, 116, 255))  # faint big stars
    m = Image.new('L', lay.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((3 * K, 3 * K, (w - 3) * K, (h - 3) * K), 10 * K, fill=255)
    lay.paste(face, (0, 0), m)
    return lay.resize((w, h), Image.LANCZOS)


def sticker(word='Info!'):
    S = 100; c = S * K / 2
    im = Image.new('RGBA', (S * K, S * K), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    tips = [1.0, 0.86, 1.08, 0.92, 1.0, 0.95, 1.1, 0.88, 1.02, 0.9, 1.06]
    def burst(g):
        n = len(tips); pts = []
        for i in range(n * 2):
            a = 2 * math.pi * i / (n * 2) - 0.2
            r = tips[i // 2] if i % 2 == 0 else 0.70
            pts.append((c + (36 * r + g) * K * math.cos(a), c + (20 * r + g) * K * math.sin(a)))
        return pts
    d.polygon([(x + 1 * K, y + 2 * K) for x, y in burst(3)], fill=(60, 10, 10, 110))
    d.polygon(burst(3), fill=(36, 150, 225, 255))
    d.polygon(burst(0), fill=(255, 255, 255, 255))
    d.text((c, c), word, font=ImageFont.truetype(BOLD, 13 * K), fill=(255, 236, 60, 255),
           stroke_width=int(1.6 * K), stroke_fill=(30, 15, 10, 255), anchor='mm')
    im = im.rotate(6, center=(c, c), resample=Image.BICUBIC)
    im = im.crop(im.getbbox())
    return im.resize((im.width // K, im.height // K), Image.LANCZOS)


top().convert('RGB').save(os.path.join(GFX, 'bg_top.png'))
bottom().convert('RGB').save(os.path.join(GFX, 'bg_bottom.png'))
board().save(os.path.join(GFX, 'board.png'))
s = sticker(); s.save(os.path.join(GFX, 'sticker.png'))
print('sticker', s.size)
