"""Garlic Store icon from wariobro's artwork (art/garlic_icon_source.jpg): square crop around the garlic,
rounded corners. Usage: python3 tools/make_icon_from_art.py OUT.png SIZE"""
import sys
from PIL import Image, ImageDraw
out, size = sys.argv[1], int(sys.argv[2])
src = Image.open("art/garlic_icon_source.jpg").convert("RGB")
w, h = src.size
box = (int(w * 0.12), int(h * 0.11), int(w * 0.88), int(h * 0.87))   # garlic fills most of the icon
img = src.crop(box).resize((size * 4, size * 4), Image.LANCZOS).convert("RGBA")
mask = Image.new("L", img.size, 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, img.size[0] - 1, img.size[1] - 1], radius=int(img.size[0] * 0.22), fill=255)
img.putalpha(mask)
img.resize((size, size), Image.LANCZOS).save(out)
