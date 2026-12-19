#!/usr/bin/env python3
"""Make small original sample comics for testing Panels (no copyrighted pages).

Usage: python3 tools/make_samples.py OUT_DIR
Writes:
  OUT_DIR/The Garlic Knight/The Garlic Knight 01.cbz   colour comic, left to right, one two-page spread
  OUT_DIR/The Garlic Knight/The Garlic Knight 02.cbz
  OUT_DIR/Manga/Moonlit Ramen/Moonlit Ramen ch01.cbr   greyscale manga, right to left (ComicInfo.xml)
  OUT_DIR/Manga/Moonlit Ramen/Moonlit Ramen ch02.cbr
  OUT_DIR/Pocket Garden zine/                          folder of WebP + PNG pages
"""
import io, os, random, subprocess, sys, zipfile, shutil, tempfile
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(HERE, "..", "third_party", "fonts", "nunito800.ttf")
FONT_B = os.path.join(HERE, "..", "third_party", "fonts", "nunito900.ttf")
W, H = 1200, 1800
M, G = 50, 26          # page margin, gutter


def font(sz, bold=False):
    return ImageFont.truetype(FONT_B if bold else FONT, sz)


def wrap(d, text, f, maxw):
    lines, cur = [], ""
    for w in text.split():
        t = (cur + " " + w).strip()
        if d.textlength(t, font=f) <= maxw: cur = t
        else: lines.append(cur); cur = w
    if cur: lines.append(cur)
    return lines


def balloon(d, x, y, text, tail, size=38, maxw=330, col=(255, 255, 255)):
    f = font(size)
    lines = wrap(d, text, f, maxw)
    lh = int(size * 1.22)
    tw = max(d.textlength(l, font=f) for l in lines)
    bw, bh = tw + 56, lh * len(lines) + 40
    d.polygon([(x + bw * 0.35, y + bh - 8), (x + bw * 0.55, y + bh - 8), tail], fill=col, outline=(0, 0, 0))
    d.ellipse([x, y, x + bw, y + bh], fill=col, outline=(0, 0, 0), width=5)
    d.polygon([(x + bw * 0.37, y + bh - 14), (x + bw * 0.53, y + bh - 14), (tail[0], tail[1] - 6)], fill=col)
    for i, l in enumerate(lines):
        lw = d.textlength(l, font=f)
        d.text((x + (bw - lw) / 2, y + 20 + i * lh), l, font=f, fill=(0, 0, 0))


def caption(d, x, y, text, size=32, col=(255, 228, 120)):
    f = font(size, True)
    w = d.textlength(text, font=f)
    d.rectangle([x, y, x + w + 30, y + size + 22], fill=col, outline=(0, 0, 0), width=4)
    d.text((x + 15, y + 8), text, font=f, fill=(0, 0, 0))


def garlic(d, cx, cy, s, mood="happy", grey=False):
    """The Garlic Knight: a garlic bulb with a little helmet plume."""
    body = (250, 246, 232) if not grey else (245, 245, 245)
    d.ellipse([cx - 70 * s, cy - 60 * s, cx + 70 * s, cy + 70 * s], fill=body, outline=(0, 0, 0), width=max(3, int(5 * s)))
    for k in (-35, 0, 35):
        d.arc([cx + k * s - 30 * s, cy - 55 * s, cx + k * s + 30 * s, cy + 68 * s], 250, 290, fill=(150, 140, 120), width=max(2, int(3 * s)))
    d.polygon([(cx - 14 * s, cy - 58 * s), (cx + 14 * s, cy - 58 * s), (cx, cy - 110 * s)], fill=body, outline=(0, 0, 0))
    plume = (220, 60, 50) if not grey else (90, 90, 90)
    d.ellipse([cx - 10 * s, cy - 135 * s, cx + 30 * s, cy - 100 * s], fill=plume, outline=(0, 0, 0), width=3)
    ey = cy - 5 * s
    for ex in (-24, 24):
        d.ellipse([cx + ex * s - 9 * s, ey - 12 * s, cx + ex * s + 9 * s, ey + 12 * s], fill=(0, 0, 0))
        d.ellipse([cx + ex * s - 3 * s, ey - 8 * s, cx + ex * s + 3 * s, ey - 2 * s], fill=(255, 255, 255))
    if mood == "happy":
        d.arc([cx - 22 * s, cy + 2 * s, cx + 22 * s, cy + 36 * s], 20, 160, fill=(0, 0, 0), width=max(3, int(4 * s)))
    elif mood == "shock":
        d.ellipse([cx - 10 * s, cy + 18 * s, cx + 10 * s, cy + 40 * s], fill=(60, 0, 0))
    else:
        d.line([cx - 16 * s, cy + 26 * s, cx + 16 * s, cy + 26 * s], fill=(0, 0, 0), width=max(3, int(4 * s)))
    # sword
    d.line([cx + 70 * s, cy + 30 * s, cx + 150 * s, cy - 60 * s], fill=(170, 180, 195) if not grey else (150, 150, 150), width=max(4, int(9 * s)))
    d.line([cx + 60 * s, cy + 10 * s, cx + 90 * s, cy + 45 * s], fill=(120, 80, 40) if not grey else (60, 60, 60), width=max(4, int(8 * s)))


def vampire(d, cx, cy, s):
    d.polygon([(cx - 90 * s, cy + 150 * s), (cx + 90 * s, cy + 150 * s), (cx + 40 * s, cy - 10 * s), (cx - 40 * s, cy - 10 * s)], fill=(40, 20, 60), outline=(0, 0, 0))
    d.ellipse([cx - 45 * s, cy - 90 * s, cx + 45 * s, cy + 10 * s], fill=(200, 215, 200), outline=(0, 0, 0), width=4)
    d.polygon([(cx - 45 * s, cy - 60 * s), (cx, cy - 30 * s), (cx + 45 * s, cy - 60 * s), (cx, cy - 100 * s)], fill=(20, 10, 30))
    for ex in (-16, 16):
        d.ellipse([cx + ex * s - 7 * s, cy - 40 * s, cx + ex * s + 7 * s, cy - 28 * s], fill=(220, 30, 30))
    d.polygon([(cx - 10 * s, cy - 8 * s), (cx - 4 * s, cy + 6 * s), (cx + 2 * s, cy - 8 * s)], fill=(255, 255, 255))


def sky(img, box, top, bottom):
    x0, y0, x1, y1 = box
    d = ImageDraw.Draw(img)
    for y in range(y0, y1):
        t = (y - y0) / max(1, y1 - y0)
        d.line([x0, y, x1, y], fill=tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)))


def panel(img, box, scene, grey=False):
    x0, y0, x1, y1 = box
    sub = Image.new("RGB", (x1 - x0, y1 - y0), (255, 255, 255))
    scene(sub)
    if grey: sub = sub.convert("L").convert("RGB")
    img.paste(sub, (x0, y0))
    ImageDraw.Draw(img).rectangle(box, outline=(0, 0, 0), width=7)


def hills(sub, night=False):
    w, h = sub.size
    sky(sub, (0, 0, w, h), (20, 24, 70) if night else (120, 190, 255), (90, 60, 120) if night else (220, 240, 255))
    d = ImageDraw.Draw(sub)
    random.seed(w * 7 + h)
    if night:
        for _ in range(40): x, y = random.randrange(w), random.randrange(h // 2); d.ellipse([x, y, x + 4, y + 4], fill=(255, 255, 230))
        d.ellipse([w - 220, 40, w - 100, 160], fill=(255, 245, 200))
    else:
        d.ellipse([w - 200, 40, w - 90, 150], fill=(255, 230, 90))
    d.ellipse([-200, h * 0.65, w * 0.7, h * 1.6], fill=(70, 150, 70) if not night else (30, 60, 50), outline=(0, 0, 0), width=4)
    d.ellipse([w * 0.3, h * 0.72, w + 300, h * 1.7], fill=(90, 175, 80) if not night else (40, 80, 60), outline=(0, 0, 0), width=4)
    return d


def garlic_knight(issue):
    pages = []
    # cover
    img = Image.new("RGB", (W, H), (255, 255, 255))
    sky(img, (0, 0, W, H), (255, 120, 60), (255, 220, 120))
    d = ImageDraw.Draw(img)
    for r in range(0, 1400, 70):
        d.ellipse([W / 2 - r, H * 0.62 - r, W / 2 + r, H * 0.62 + r], outline=(255, 200, 110), width=6)
    garlic(d, W // 2 - 60, int(H * 0.62), 4.2, "happy")
    d.rectangle([0, 0, W, 330], fill=(25, 25, 40))
    d.text((60, 40), "THE GARLIC", font=font(140, True), fill=(255, 210, 60))
    d.text((60, 175), "KNIGHT", font=font(140, True), fill=(255, 255, 255))
    d.text((W - 260, 70), "#%02d" % issue, font=font(110, True), fill=(255, 90, 80))
    caption(d, 60, H - 150, "A Panels sample comic - free to share" if issue == 1 else "Issue 2: Night of the Count", 40)
    pages.append(img)

    def page(layout, scenes, grey=False):
        img = Image.new("RGB", (W, H), (255, 255, 255))
        for box, sc in zip(layout, scenes): panel(img, box, sc, grey)
        d = ImageDraw.Draw(img)
        d.text((W / 2 - 15, H - 40), str(len(pages)), font=font(26), fill=(120, 120, 120))
        return img

    full = W - 2 * M
    half = (full - G) // 2
    third = (H - 2 * M - 2 * G) // 3

    def s1(sub):
        d = hills(sub); garlic(d, 300, 330, 1.6); caption(d, 30, 30, "Long ago, in the Kingdom of Clove...")
        balloon(d, 520, 70, "Another quiet day on patrol!", (430, 260))
    def s2(sub):
        d = hills(sub); garlic(d, 200, 360, 1.3, "flat"); balloon(d, 30, 40, "Hmm. That smell...", (200, 230), maxw=230)
    def s3(sub):
        d = hills(sub, night=True); vampire(d, 330, 250, 1.6); balloon(d, 30, 30, "Ha ha! The moon is mine!", (260, 170), maxw=250)
    def s4(sub):
        d = hills(sub); garlic(d, 260, 330, 2.0, "shock"); caption(d, 30, 30, "Then the sky went dark.")
        balloon(d, 600, 60, "The Count is back?! To the castle!", (430, 260), maxw=380)
    pages.append(page([(M, M, W - M, M + third), (M, M + third + G, M + half, M + 2 * third + G),
                       (M + half + G, M + third + G, W - M, M + 2 * third + G), (M, M + 2 * third + 2 * G, W - M, H - M)], [s1, s2, s3, s4]))

    def s5(sub):
        d = hills(sub); garlic(d, 260, 520, 2.4); balloon(d, 40, 40, "Every knight needs a plan.", (300, 330), maxw=300)
    def s6(sub):
        w, h = sub.size; d = ImageDraw.Draw(sub); sky(sub, (0, 0, w, h), (240, 230, 210), (200, 180, 150))
        d.rectangle([60, 120, w - 60, h - 80], fill=(255, 250, 235), outline=(0, 0, 0), width=5)
        for i, t in enumerate(["1. Find the castle", "2. Climb the tower", "3. Smell VERY strong", "4. Win"]):
            d.text((100, 170 + i * 90), t, font=font(44), fill=(60, 40, 30))
    def s7(sub):
        d = hills(sub); garlic(d, 500, 300, 1.4, "happy"); caption(d, 30, 30, "Step one went well.")
    pages.append(page([(M, M, M + half, H - M - third - G), (M + half + G, M, W - M, H - M - third - G), (M, H - M - third, W - M, H - M)], [s5, s6, s7]))

    # two-page spread (one wide picture)
    sp = Image.new("RGB", (W * 2, H), (255, 255, 255))
    def spread(sub):
        w, h = sub.size
        d = hills(sub, night=True)
        d.rectangle([w * 0.55, h * 0.25, w * 0.8, h * 0.75], fill=(60, 50, 80), outline=(0, 0, 0), width=6)
        for k in range(5): d.rectangle([w * 0.55 + k * w * 0.05, h * 0.2, w * 0.55 + k * w * 0.05 + w * 0.03, h * 0.25], fill=(60, 50, 80), outline=(0, 0, 0), width=4)
        d.rectangle([w * 0.65, h * 0.55, w * 0.7, h * 0.75], fill=(255, 220, 120))
        garlic(d, int(w * 0.18), int(h * 0.7), 3.2, "flat"); vampire(d, int(w * 0.67), int(h * 0.42), 1.8)
        caption(d, 40, 40, "The Count's castle. Two pages wide, because castles are big.", 44)
        balloon(d, int(w * 0.25), int(h * 0.38), "I can smell you from here, Count!", (int(w * 0.2), int(h * 0.58)), size=46, maxw=420)
        balloon(d, int(w * 0.72), int(h * 0.12), "Who dares?!", (int(w * 0.68), int(h * 0.3)), size=46)
    panel(sp, (M, M, 2 * W - M, H - M), spread)
    pages.append(sp)

    def s8(sub):
        d = hills(sub, night=True); vampire(d, 250, 280, 1.4); balloon(d, 380, 50, "Ugh! What is that SMELL?", (300, 200), maxw=280)
    def s9(sub):
        d = hills(sub, night=True); garlic(d, 300, 300, 1.8, "happy"); balloon(d, 470, 40, "It's called courage.", (380, 210), maxw=260)
    def s10(sub):
        d = hills(sub); garlic(d, 320, 330, 2.2, "happy"); caption(d, 30, 30, "And the moon was saved. For now...")
        d.text((620, 250), "THE END?", font=font(90, True), fill=(220, 50, 40), stroke_width=4, stroke_fill=(0, 0, 0))
    pages.append(page([(M, M, M + half, M + third), (M + half + G, M, W - M, M + third), (M, M + third + G, W - M, H - M)], [s8, s9, s10]))
    return pages


def manga_page(n, ch):
    """Greyscale page with right-to-left panel order (numbers show the reading order)."""
    img = Image.new("L", (W, H), 255)
    d = ImageDraw.Draw(img)
    third = (H - 2 * M - 2 * G) // 3
    half = (W - 2 * M - G) // 2
    boxes = [(M + half + G, M, W - M, M + third), (M, M, M + half, M + third),   # right first
             (M, M + third + G, W - M, M + 2 * third + G),
             (M + half + G, M + 2 * third + 2 * G, W - M, H - M), (M, M + 2 * third + 2 * G, M + half, H - M)]
    random.seed(n * 31 + ch)
    lines = [["Ramen shop, midnight.", "One more bowl, please.", "The moon is a noodle bowl.", "...", "Slurp!"],
             ["The owner nods.", "Extra garlic?", "ALWAYS extra garlic.", "Steam rises.", "Delicious."],
             ["A stranger enters.", "Is this seat free?", "It is now.", "They eat in silence.", "To be continued"]]
    for i, b in enumerate(boxes):
        x0, y0, x1, y1 = b
        # screentone
        for yy in range(y0, y1, 14):
            for xx in range(x0 + (7 if (yy // 14) % 2 else 0), x1, 14):
                if (xx + yy + i * 40) % 3 == 0: d.ellipse([xx, yy, xx + 4, yy + 4], fill=200)
        # speed lines
        cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
        for k in range(24):
            ang = k / 24 * 6.283
            import math
            d.line([cx + math.cos(ang) * 90, cy + math.sin(ang) * 90, cx + math.cos(ang) * 700, cy + math.sin(ang) * 700], fill=170, width=2)
        # bowl
        d.ellipse([cx - 120, cy - 20, cx + 120, cy + 40], fill=255, outline=0, width=5)
        d.chord([cx - 120, cy - 100, cx + 120, cy + 110], 0, 180, fill=235, outline=0, width=5)
        for k in range(4): d.arc([cx - 60 + k * 25, cy - 120, cx - 30 + k * 25, cy - 20], 200, 340, fill=120, width=3)
        img_rgb = None
        ImageDraw.Draw(img).rectangle(b, outline=0, width=7)
        t = lines[(n + ch) % 3][i]
        f = font(38)
        tw = d.textlength(t, font=f)
        bx = x1 - tw - 70 if i % 2 == 0 else x0 + 20
        d.ellipse([bx, y0 + 20, bx + tw + 50, y0 + 100], fill=255, outline=0, width=4)
        d.text((bx + 25, y0 + 38), t, font=f, fill=0)
        d.ellipse([x1 - 58, y1 - 58, x1 - 14, y1 - 14], fill=0)
        d.text((x1 - 44, y1 - 56), str(i + 1), font=font(30, True), fill=255)
    d.text((W / 2 - 60, H - 42), "ch.%d p.%d" % (ch, n), font=font(24), fill=120)
    return img


def save_cbz(path, pages, comicinfo=None, fmt="JPEG"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED if fmt == "PNG" else zipfile.ZIP_STORED) as z:
        for i, p in enumerate(pages):
            b = io.BytesIO(); p.save(b, fmt, quality=88)
            z.writestr("page_%03d.%s" % (i + 1, "jpg" if fmt == "JPEG" else "png"), b.getvalue())
        if comicinfo: z.writestr("ComicInfo.xml", comicinfo)


def save_cbr(path, pages, comicinfo=None, rar4=False):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = tempfile.mkdtemp()
    for i, p in enumerate(pages): p.save(os.path.join(tmp, "%02d.jpg" % (i + 1)), quality=88)
    if comicinfo: open(os.path.join(tmp, "ComicInfo.xml"), "w").write(comicinfo)
    if os.path.exists(path): os.remove(path)
    subprocess.check_call(["rar", "a", "-ep", "-idq"] + (["-ma4"] if rar4 else []) + [os.path.abspath(path)] + sorted(os.path.join(tmp, f) for f in os.listdir(tmp)))
    shutil.rmtree(tmp)


def main():
    out = sys.argv[1]
    gk = os.path.join(out, "The Garlic Knight")
    save_cbz(os.path.join(gk, "The Garlic Knight 01.cbz"), garlic_knight(1))
    save_cbz(os.path.join(gk, "The Garlic Knight 02.cbz"), garlic_knight(2)[:3], fmt="PNG")
    ci = '<?xml version="1.0"?>\n<ComicInfo><Series>Moonlit Ramen</Series><Manga>YesAndRightToLeft</Manga></ComicInfo>\n'
    mr = os.path.join(out, "Manga", "Moonlit Ramen")
    try:
        save_cbr(os.path.join(mr, "Moonlit Ramen ch01.cbr"), [manga_page(i, 1) for i in range(1, 5)], ci)
        save_cbr(os.path.join(mr, "Moonlit Ramen ch02.cbr"), [manga_page(i, 2) for i in range(1, 4)], ci)
    except (OSError, subprocess.CalledProcessError):
        save_cbz(os.path.join(mr, "Moonlit Ramen ch01.cbz"), [manga_page(i, 1) for i in range(1, 5)], ci)
    zine = os.path.join(out, "Pocket Garden zine")
    os.makedirs(zine, exist_ok=True)
    for i in range(1, 5):
        img = Image.new("RGB", (1000, 1400), (250, 244, 228))
        d = ImageDraw.Draw(img)
        random.seed(i)
        for _ in range(14):
            x, y, r = random.randrange(100, 900), random.randrange(300, 1300), random.randrange(30, 90)
            d.line([x, y, x, y + 200], fill=(60, 120, 60), width=8)
            d.ellipse([x - r, y - r, x + r, y + r], fill=random.choice([(240, 90, 90), (250, 200, 60), (180, 120, 220), (255, 150, 60)]), outline=(40, 30, 30), width=4)
            d.ellipse([x - r // 3, y - r // 3, x + r // 3, y + r // 3], fill=(255, 230, 120))
        d.text((70, 60), "POCKET GARDEN", font=font(90, True), fill=(40, 30, 30))
        d.text((70, 170), "a tiny zine, page %d of 4" % i, font=font(44), fill=(110, 90, 80))
        img.save(os.path.join(zine, "%02d.%s" % (i, "webp" if i % 2 else "png")), **({"quality": 85} if i % 2 else {}))


if __name__ == "__main__":
    main()
