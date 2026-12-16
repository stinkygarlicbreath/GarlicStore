/* RGB565 software drawing for Pocket Change. Everything is clipped to the canvas. */
#include "app.h"
#include "font_sm.h"
#include "font_ui.h"
#include "font_big.h"
#include "font_huge.h"

static const Font fonts[4] = {
    { sm_font_glyphs, sm_font_alpha, SM_FONT_LINE_H, SM_FONT_ASCENT },
    { ui_font_glyphs, ui_font_alpha, UI_FONT_LINE_H, UI_FONT_ASCENT },
    { big_font_glyphs, big_font_alpha, BIG_FONT_LINE_H, BIG_FONT_ASCENT },
    { huge_font_glyphs, huge_font_alpha, HUGE_FONT_LINE_H, HUGE_FONT_ASCENT },
};
const Font *F_SM = &fonts[0], *F_UI = &fonts[1], *F_BIG = &fonts[2], *F_HUGE = &fonts[3];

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

/* Rounded rectangle blended over what is already drawn (glass panels, soft fills). */
void draw_round_blend(Canvas *c, int x, int y, int w, int h, int r, uint16_t col, int alpha)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= c->h) continue;
        int inset = 0, edge_a = 256;
        int dy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
        if (dy) {
            float fy = dy - 0.5f, rr = (float)r, fx = rr * rr - fy * fy;
            float ix = fx > 0 ? rr - __builtin_sqrtf(fx) : rr;
            inset = (int)ix; edge_a = (int)((1.0f - (ix - inset)) * 256);
        }
        uint16_t *row = c->px + py * c->w;
        int x0 = x + inset, x1 = x + w - inset;
        for (int px = x0; px < x1; px++) {
            if (px < 0 || px >= c->w) continue;
            int a = (dy && (px == x0 || px == x1 - 1)) ? alpha * edge_a >> 8 : alpha;
            row[px] = blend565(row[px], col, a);
        }
    }
}

/* Anti-aliased filled circle. */
void draw_circle(Canvas *c, int cx, int cy, int r, uint16_t col)
{
    for (int y = -r - 1; y <= r + 1; y++) {
        int py = cy + y;
        if (py < 0 || py >= c->h) continue;
        for (int x = -r - 1; x <= r + 1; x++) {
            int px = cx + x;
            if (px < 0 || px >= c->w) continue;
            float d = __builtin_sqrtf((x + 0.5f) * (x + 0.5f) + (y + 0.5f) * (y + 0.5f)) - r;
            if (d >= 1) continue;
            int a = d <= 0 ? 256 : (int)((1 - d) * 256);
            uint16_t *p = c->px + py * c->w + px;
            *p = a >= 256 ? col : blend565(*p, col, a);
        }
    }
}

/* Soft drop shadow: stacked translucent rounded rectangles growing outwards. */
void draw_shadow(Canvas *c, int x, int y, int w, int h, int r, int spread, int alpha)
{
    /* three soft layers are enough on this small screen, and much cheaper than one per pixel of spread */
    int step = spread / 3 > 2 ? spread / 3 : 2, layers = (spread + step - 1) / step;
    for (int i = spread; i > 0; i -= step)
        draw_round_blend(c, x - i, y - i + spread / 2, w + 2 * i, h + 2 * i, r + i, 0, alpha / (layers + 1));
}

/* Horizontal two-colour gradient in a rounded rectangle (accent buttons). */
void draw_hgrad(Canvas *c, int x, int y, int w, int h, int r, uint16_t c0, uint16_t c1)
{
    for (int i = 0; i < w; i++) {
        int a = w > 1 ? i * 256 / (w - 1) : 0;
        uint16_t col = blend565(c0, c1, a);
        /* column inside the rounded shape */
        int top = 0;
        if (i < r || i >= w - r) {
            int dx = i < r ? r - i : i - (w - r - 1);
            float fx = dx - 0.5f, rr = (float)r, fy = rr * rr - fx * fx;
            top = fy > 0 ? (int)(rr - __builtin_sqrtf(fy) + 0.5f) : r;
        }
        for (int j = top; j < h - top; j++) {
            int px = x + i, py = y + j;
            if (px >= 0 && px < c->w && py >= 0 && py < c->h) c->px[py * c->w + px] = col;
        }
    }
}
