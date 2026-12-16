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
