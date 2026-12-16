/* RGB565 software drawing for Pocket Change. Everything is clipped to the canvas. */
#include "app.h"
#include "font_data.h"
#include "font_big.h"
#include "font_huge.h"

static const Font fonts[3] = {
    { font_glyphs, font_alpha, FONT_LINE_H, FONT_ASCENT },
    { big_font_glyphs, big_font_alpha, BIG_FONT_LINE_H, BIG_FONT_ASCENT },
    { huge_font_glyphs, huge_font_alpha, HUGE_FONT_LINE_H, HUGE_FONT_ASCENT },
};
const Font *F_UI = &fonts[0], *F_BIG = &fonts[1], *F_HUGE = &fonts[2];

static inline uint16_t blend565(uint16_t d, uint16_t s, int a /*0..256*/)
{
    uint32_t dd = (d | ((uint32_t)d << 16)) & 0x07E0F81F;
    uint32_t ss = (s | ((uint32_t)s << 16)) & 0x07E0F81F;
    int a5 = a >> 3;
    uint32_t r = (dd + (((ss - dd) * a5) >> 5)) & 0x07E0F81F;
    return (uint16_t)(r | (r >> 16));
}

void draw_fill(Canvas *c, int x, int y, int w, int h, uint16_t col)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        uint16_t *p = c->px + (y + j) * c->w + x;
        for (int i = 0; i < w; i++) p[i] = col;
    }
}

void draw_blend_rect(Canvas *c, int x, int y, int w, int h, uint16_t col, int alpha)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        uint16_t *p = c->px + (y + j) * c->w + x;
        for (int i = 0; i < w; i++) p[i] = blend565(p[i], col, alpha);
    }
}

/* Filled rectangle with rounded corners (anti-aliased edge). */
void draw_round_rect(Canvas *c, int x, int y, int w, int h, int r, uint16_t col)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= c->h) continue;
        int inset = 0, edge_a = 0;
        int dy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
        if (dy) {
            /* horizontal inset where the corner circle starts */
            float fy = dy - 0.5f, rr = (float)r;
            float fx = rr * rr - fy * fy;
            float ix = fx > 0 ? rr - __builtin_sqrtf(fx) : rr;
            inset = (int)ix;
            edge_a = (int)((1.0f - (ix - inset)) * 256);
        }
        uint16_t *row = c->px + py * c->w;
        int x0 = x + inset, x1 = x + w - inset;
        for (int px = x0; px < x1; px++) {
            if (px < 0 || px >= c->w) continue;
            if (dy && (px == x0 || px == x1 - 1)) row[px] = blend565(row[px], col, edge_a);
            else row[px] = col;
        }
    }
}

void draw_round_frame(Canvas *c, int x, int y, int w, int h, int r, int t, uint16_t col, uint16_t inner)
{
    draw_round_rect(c, x, y, w, h, r, col);
    draw_round_rect(c, x + t, y + t, w - 2 * t, h - 2 * t, r > t ? r - t : 0, inner);
}

static int glyph(Canvas *c, const Font *f, int x, int y, unsigned ch, uint16_t col)
{
    if (ch < 32 || ch > 126) ch = '?';
    const FontGlyph *g = &f->g[ch - 32];
    const unsigned char *a = f->alpha + g->off;
    for (int j = 0; j < g->h; j++) {
        int py = y + g->yoff + j;
        if (py < 0 || py >= c->h) continue;
        uint16_t *row = c->px + py * c->w;
        for (int i = 0; i < g->w; i++) {
            int px = x + g->xoff + i, al = a[j * g->w + i];
            if (px < 0 || px >= c->w || !al) continue;
            row[px] = al > 250 ? col : blend565(row[px], col, al + 1);
        }
    }
    return g->adv;
}

int text_w(const Font *f, const char *s)
{
    int w = 0;
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        w += f->g[ch - 32].adv;
    }
    return w;
}

int text(Canvas *c, const Font *f, int x, int y, const char *s, uint16_t col)
{
    for (; *s; s++) x += glyph(c, f, x, y, (unsigned char)*s, col);
    return x;
}

void text_right(Canvas *c, const Font *f, int xr, int y, const char *s, uint16_t col)
{
    text(c, f, xr - text_w(f, s), y, s, col);
}

void text_center(Canvas *c, const Font *f, int cx, int y, const char *s, uint16_t col)
{
    text(c, f, cx - text_w(f, s) / 2, y, s, col);
}

/* Draw right-aligned, dropping characters from the left (with "...") when too wide. */
void text_right_clip(Canvas *c, const Font *f, int xr, int y, const char *s, uint16_t col, int maxw)
{
    int w = text_w(f, s);
    if (w <= maxw) { text(c, f, xr - w, y, s, col); return; }
    int ell = text_w(f, "...");
    while (*s && text_w(f, s) + ell > maxw) s++;
    int x = text(c, f, xr - text_w(f, s) - ell, y, "...", col);
    text(c, f, x, y, s, col);
}
