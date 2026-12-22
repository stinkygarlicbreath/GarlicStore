/* PNG/JPEG loading (stb_image) and scaling into RGB565 + alpha for drawing. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO_FAILURE_STRINGS
#define STBI_NO_SIMD
#include "../third_party/stb_image.h"
#include "image.h"
#include <stdlib.h>
#include <string.h>

/* Load an image file and fit it into tw x th (keeping its shape, area-averaged when shrinking).
 * Returns NULL if the file is missing or not an image. */
Img *img_load(const char *path, int tw, int th)
{
    int w, h, n;
    unsigned char *rgba = stbi_load(path, &w, &h, &n, 4);
    if (!rgba) return NULL;
    double s = (double)tw / w < (double)th / h ? (double)tw / w : (double)th / h;
    int ow = (int)(w * s + 0.5), oh = (int)(h * s + 0.5);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    Img *im = malloc(sizeof *im);
    if (!im) { stbi_image_free(rgba); return NULL; }
    im->w = ow; im->h = oh;
    im->px = malloc(ow * oh * 2);
    im->a = malloc(ow * oh);
    if (!im->px || !im->a) { img_free(im); stbi_image_free(rgba); return NULL; }
    for (int y = 0; y < oh; y++) {
        int y0 = y * h / oh, y1 = (y + 1) * h / oh;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < ow; x++) {
            int x0 = x * w / ow, x1 = (x + 1) * w / ow;
            if (x1 <= x0) x1 = x0 + 1;
            unsigned r = 0, g = 0, b = 0, a = 0, cnt = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    const unsigned char *p = rgba + (yy * w + xx) * 4;
                    /* premultiply so transparent pixels don't bleed their colour into edges */
                    r += p[0] * p[3]; g += p[1] * p[3]; b += p[2] * p[3]; a += p[3]; cnt++;
                }
            unsigned char A = (unsigned char)(a / cnt);
            unsigned R = a ? r / a : 0, G = a ? g / a : 0, B = a ? b / a : 0;
            im->px[y * ow + x] = (uint16_t)(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3));
            im->a[y * ow + x] = A;
        }
    }
    stbi_image_free(rgba);
    return im;
}

void img_free(Img *im)
{
    if (!im) return;
    free(im->px); free(im->a); free(im);
}

static inline uint16_t blend565(uint16_t d, uint16_t s, int a /*0..256*/)
{
    uint32_t dd = (d | ((uint32_t)d << 16)) & 0x07E0F81F;
    uint32_t ss = (s | ((uint32_t)s << 16)) & 0x07E0F81F;
    int a5 = a >> 3;
    uint32_t r = (dd + (((ss - dd) * a5) >> 5)) & 0x07E0F81F;
    return (uint16_t)(r | (r >> 16));
}

void img_draw(Canvas *c, const Img *im, int x, int y)
{
    if (!im) return;
    for (int j = 0; j < im->h; j++) {
        int py = y + j;
        if (py < 0 || py >= c->h) continue;
        uint16_t *row = c->px + py * c->w;
        for (int i = 0; i < im->w; i++) {
            int px = x + i;
            if (px < 0 || px >= c->w) continue;
            int a = im->a[j * im->w + i];
            if (a >= 250) row[px] = im->px[j * im->w + i];
            else if (a) row[px] = blend565(row[px], im->px[j * im->w + i], a + 1);
        }
    }
}

/* One box blur pass along n pixels (3 channels each, `step` apart), edges repeated. */
static void box_line(uint16_t *p, int n, int step, int r, uint16_t *tmp)
{
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < n; i++) tmp[i] = p[i * step + k];
        unsigned sum = 0, d = 2 * r + 1;
        for (int i = -r; i <= r; i++) sum += tmp[i < 0 ? 0 : i >= n ? n - 1 : i];
        for (int i = 0; i < n; i++) {
            p[i * step + k] = (uint16_t)((sum + d / 2) / d);
            int out = i - r, in = i + r + 1;
            sum += tmp[in >= n ? n - 1 : in];
            sum -= tmp[out < 0 ? 0 : out];
        }
    }
}

/* Three box passes each way are close to a Gaussian blur, with no visible blocks. */
static void blur3(uint16_t *px, int w, int h, int r)
{
    uint16_t *tmp = malloc((w > h ? w : h) * sizeof *tmp);
    if (!tmp) return;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) box_line(px + y * w * 3, w, 3, r, tmp);
        for (int x = 0; x < w; x++) box_line(px + x * 3, h, w * 3, r, tmp);
    }
    free(tmp);
}

/* Scale an image to cover tw x th exactly (cropping the overflow). With soft > 1 the picture is blurred
 * (about soft pixels wide). dim (0..256) darkens it towards black for use behind text. The top is shaded
 * for the status pills and the bottom fades into bg (0xRRGGBB). All of this is done with 8+ bits per
 * channel and dithered once, at the end, so the dark gradients don't band on the 16-bit screen. */
Img *img_load_cover(const char *path, int tw, int th, int soft, int dim, uint32_t bg)
{
    int w, h, n;
    unsigned char *rgba = stbi_load(path, &w, &h, &n, 4);
    if (!rgba) return NULL;
    /* blur a quarter-size copy: cheap, and fine enough to enlarge smoothly */
    int div = soft > 1 ? 4 : 1;
    int sw = tw / div, sh = th / div;
    if (sw < 2) sw = 2;
    if (sh < 2) sh = 2;
    /* source window with the target's shape */
    double ta = (double)tw / th, sa = (double)w / h;
    double cw = sa > ta ? h * ta : w, ch = sa > ta ? h : w / ta;
    double ox = (w - cw) / 2, oy = (h - ch) / 2;
    uint16_t *small = malloc(sw * sh * 3 * sizeof *small);   /* 8.8 fixed point */
    if (!small) { stbi_image_free(rgba); return NULL; }
    for (int y = 0; y < sh; y++) {
        int y0 = (int)(oy + ch * y / sh), y1 = (int)(oy + ch * (y + 1) / sh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < sw; x++) {
            int x0 = (int)(ox + cw * x / sw), x1 = (int)(ox + cw * (x + 1) / sw);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned r = 0, g = 0, b = 0, cnt = 0;
            for (int yy = y0; yy < y1 && yy < h; yy++)
                for (int xx = x0; xx < x1 && xx < w; xx++) {
                    const unsigned char *p = rgba + (yy * w + xx) * 4;
                    r += p[0]; g += p[1]; b += p[2]; cnt++;
                }
            if (!cnt) cnt = 1;
            uint16_t *o = small + (y * sw + x) * 3;
            o[0] = (r << 8) / cnt; o[1] = (g << 8) / cnt; o[2] = (b << 8) / cnt;
        }
    }
    stbi_image_free(rgba);
    if (soft > 1) blur3(small, sw, sh, soft / div);
    Img *im = malloc(sizeof *im);
    if (!im) { free(small); return NULL; }
    im->w = tw; im->h = th;
    im->px = malloc(tw * th * 2);
    im->a = malloc(tw * th);
    if (!im->px || !im->a) { free(small); img_free(im); return NULL; }
    memset(im->a, 255, tw * th);
    /* bilinear enlargement in 16.16 fixed point (the Miyoo's CPU is slow with doubles) */
    int sx_step = (int)(((long long)sw << 16) / tw), sy_step = (int)(((long long)sh << 16) / th);
    int keep = 256 - dim;
    int bgc[3] = { (bg >> 16) & 255, (bg >> 8) & 255, bg & 255 };
    static const unsigned char bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    int f0 = th - 110;
    for (int y = 0; y < th; y++) {
        int fy = y * sy_step + sy_step / 2 - 32768; if (fy < 0) fy = 0;
        int y0 = fy >> 16, y1 = y0 + 1 < sh ? y0 + 1 : y0, ty = (fy >> 8) & 255;
        const uint16_t *r0 = small + y0 * sw * 3, *r1 = small + y1 * sw * 3;
        uint16_t *out = im->px + y * tw;
        int top = y < 64 ? (64 - y) * 2 : 0;                        /* shade, 0..128 of 256 */
        int fa = y > f0 ? (y - f0) * 256 / (th - f0) : 0;
        fa = fa * fa / 256;                                         /* fade into bg */
        for (int x = 0; x < tw; x++) {
            int fx = x * sx_step + sx_step / 2 - 32768; if (fx < 0) fx = 0;
            int x0 = fx >> 16, x1 = x0 + 1 < sw ? x0 + 1 : x0, tx = (fx >> 8) & 255;
            int c[3], d = bayer[y & 3][x & 3];
            for (int k = 0; k < 3; k++) {
                int up = (r0[x0 * 3 + k] * (256 - tx) + r0[x1 * 3 + k] * tx) >> 8;
                int dn = (r1[x0 * 3 + k] * (256 - tx) + r1[x1 * 3 + k] * tx) >> 8;
                int v = ((up * (256 - ty) + dn * ty) >> 8) * keep >> 8;   /* 8.8 */
                v = v * (256 - top) >> 8;
                v = (v * (256 - fa) + (bgc[k] << 8) * fa) >> 8;
                /* ordered dither down to 5 or 6 bits */
                int bits = k == 1 ? 6 : 5, max = (1 << bits) - 1;
                int q = (v * max / 255 + d * 16 + 8) >> 8;
                c[k] = q > max ? max : q;
            }
            out[x] = (uint16_t)((c[0] << 11) | (c[1] << 5) | c[2]);
        }
    }
    free(small);
    return im;
}

/* Make the corners of an image transparent (anti-aliased), for rounded screenshots and icons. */
void img_round(Img *im, int r)
{
    if (!im) return;
    for (int y = 0; y < im->h; y++)
        for (int x = 0; x < im->w; x++) {
            int dx = x < r ? r - x : (x >= im->w - r ? x - (im->w - r - 1) : 0);
            int dy = y < r ? r - y : (y >= im->h - r ? y - (im->h - r - 1) : 0);
            if (!dx || !dy) continue;
            float d = __builtin_sqrtf((dx - 0.5f) * (dx - 0.5f) + (dy - 0.5f) * (dy - 0.5f)) - r;
            int a = d >= 0.5f ? 0 : d <= -0.5f ? 255 : (int)((0.5f - d) * 255);
            unsigned char *p = &im->a[y * im->w + x];
            *p = (unsigned char)(*p * a / 255);
        }
}
