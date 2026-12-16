#!/usr/bin/env python3
"""Panels app icon (74x74): three comic panels on a dark tile. Usage: make_icon.py out.png"""
import sys
from PIL import Image, ImageDraw
S = 4 * 74
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
d.rounded_rectangle([0, 0, S - 1, S - 1], radius=64, fill=(28, 30, 42, 255))
ink = (12, 12, 16, 255)
d.rounded_rectangle([40, 40, 132, 256], radius=18, fill=(255, 201, 60, 255), outline=ink, width=8)
d.rounded_rectangle([148, 40, 256, 140], radius=18, fill=(250, 246, 236, 255), outline=ink, width=8)
d.rounded_rectangle([148, 156, 256, 256], radius=18, fill=(255, 96, 88, 255), outline=ink, width=8)
# a speech balloon in the white panel
d.ellipse([166, 62, 238, 108], fill=(255, 255, 255, 255), outline=ink, width=6)
d.polygon([(184, 102), (200, 104), (176, 124)], fill=ink)
# halftone dots in the yellow panel
for y in range(70, 240, 22):
    for x in range(60 + (11 if (y // 22) % 2 else 0), 120, 22):
        d.ellipse([x - 4, y - 4, x + 4, y + 4], fill=(230, 160, 30, 255))
img.resize((74, 74), Image.LANCZOS).save(sys.argv[1])
