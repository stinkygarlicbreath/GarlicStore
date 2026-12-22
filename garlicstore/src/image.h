#ifndef IMAGE_H
#define IMAGE_H
#include "app.h"

typedef struct { int w, h; uint16_t *px; unsigned char *a; } Img;

Img *img_load(const char *path, int tw, int th);
void img_free(Img *im);
void img_draw(Canvas *c, const Img *im, int x, int y);
Img *img_load_cover(const char *path, int tw, int th, int soft, int dim, uint32_t bg);
void img_round(Img *im, int r);

#endif
