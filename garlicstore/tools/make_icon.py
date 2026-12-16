"""Garlic Store icon: an original cartoon garlic bulb on a warm orange rounded square.
Usage: python3 tools/make_icon.py OUT.png [SIZE]   (74 for the Apps menu, 128/256 for the website)"""
import sys
from PIL import Image, ImageDraw, ImageFilter
out = sys.argv[1]; size = int(sys.argv[2]) if len(sys.argv) > 2 else 74
S = 512
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
mask = Image.new("L", (S, S), 0); ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=112, fill=255)
grad = Image.new("RGBA", (S, S)); gd = ImageDraw.Draw(grad)
top, bot = (255, 214, 90), (255, 140, 40)
for y in range(S):
    t = y / (S - 1); gd.line([(0, y), (S, y)], fill=tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3)) + (255,))
img.paste(grad, (0, 0), mask)

# bulb shape: a wide round body with a pointed top that runs into the stem
bulb = Image.new("L", (S, S), 0); bd = ImageDraw.Draw(bulb)
bd.ellipse([86, 196, 426, 456], fill=255)                      # body
bd.polygon([(150, 250), (256, 92), (362, 250)], fill=255)      # pointed shoulders
bulb = bulb.filter(ImageFilter.GaussianBlur(14)).point(lambda v: 255 if v > 128 else 0)
# shadow
sh = Image.new("RGBA", (S, S), (150, 60, 0, 0)); sh.putalpha(bulb.filter(ImageFilter.GaussianBlur(10)).point(lambda v: v * 90 // 255))
img.alpha_composite(sh, (8, 14))
# cream body with a soft purple blush at the bottom
body = Image.new("RGBA", (S, S)); bdd = ImageDraw.Draw(body)
for y in range(S):
    t = max(0.0, (y - 330) / 130)
    c0, c1 = (255, 248, 232), (226, 196, 232)
    bdd.line([(0, y), (S, y)], fill=tuple(int(c0[i] + (c1[i] - c0[i]) * min(1, t)) for i in range(3)) + (255,))
img.paste(body, (0, 0), bulb)
# clove ridges, kept inside the bulb
rid = Image.new("RGBA", (S, S), (0, 0, 0, 0)); rd = ImageDraw.Draw(rid)
for cx, w in [(150, 120), (206, 90), (306, 90), (362, 120)]:
    rd.arc([cx - w, 130, cx + w, 470], 200 if cx < 256 else -20, 340 if cx < 256 else 160, fill=(226, 204, 182), width=7)
rid.putalpha(Image.composite(rid.getchannel("A"), Image.new("L", (S, S), 0), bulb.filter(ImageFilter.MinFilter(9))))
img.alpha_composite(rid)
d = ImageDraw.Draw(img)
# stem, tapering into the bulb tip
d.polygon([(240, 122), (248, 40), (274, 36), (276, 122)], fill=(214, 180, 130))
d.line([(260, 44), (260, 116)], fill=(188, 148, 98), width=5)
# face: friendly eyes, cheeks and a smile
for ex in (206, 306):
    d.ellipse([ex - 22, 300, ex + 22, 348], fill=(40, 30, 30))
    d.ellipse([ex - 10, 308, ex + 4, 322], fill=(255, 255, 255))
for cx in (168, 344):
    d.ellipse([cx - 22, 352, cx + 22, 376], fill=(255, 160, 170))
d.arc([216, 330, 296, 400], 20, 160, fill=(40, 30, 30), width=9)
img.resize((size, size), Image.LANCZOS).save(out)
