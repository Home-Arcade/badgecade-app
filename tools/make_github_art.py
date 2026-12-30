#!/usr/bin/env python3
"""The icon, banner and (silent) banner sound of the BadgeCade from GitHub: plain shapes and letters of our own.
    python3 tools/make_github_art.py FONT.ttf     (we use M PLUS Rounded 1c Black, SIL Open Font License)"""
import sys, wave
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).resolve().parents[1] / "meta/github"
ORANGE, CREAM, BROWN = (245, 146, 32), (255, 246, 222), (92, 52, 20)


def text(draw, at, words, size, fill):
    draw.text(at, words, font=ImageFont.truetype(sys.argv[1], size), fill=fill, anchor="mm")


OUT.mkdir(parents=True, exist_ok=True)
big = Image.new("RGB", (384, 384), ORANGE)
d = ImageDraw.Draw(big)
d.ellipse((28, 28, 356, 356), fill=CREAM, outline=BROWN, width=14)
text(d, (192, 188), "BC", 168, BROWN)
big.resize((48, 48), Image.LANCZOS).save(OUT / "icon.png")
big = Image.new("RGBA", (1024, 512), (0, 0, 0, 0))
d = ImageDraw.Draw(big)
d.rounded_rectangle((40, 116, 984, 396), 90, fill=ORANGE, outline=BROWN, width=16)
text(d, (512, 250), "BadgeCade", 164, CREAM)
big.resize((256, 128), Image.LANCZOS).save(OUT / "banner.png")
with wave.open(str(OUT / "banner.wav"), "wb") as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(32000); w.writeframes(bytes(32000 * 4 // 2))
