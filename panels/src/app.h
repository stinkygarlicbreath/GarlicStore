#ifndef APP_H
#define APP_H
#include <stdint.h>
#include <stdbool.h>

#define SCREEN_W 640
#define SCREEN_H 480

typedef struct { uint16_t *px; int w, h; } Canvas;
typedef struct { unsigned char w, h; signed char xoff, yoff; unsigned char adv; unsigned int off; } FontGlyph;
typedef struct { const FontGlyph *g; const unsigned char *alpha; int line_h, ascent; } Font;
extern const Font *F_SM, *F_UI, *F_BIG, *F_HUGE;   /* Nunito 16px, 19px, 26px, 36px */

static inline uint16_t rgb565(int r, int g, int b) { return (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); }
void draw_fill(Canvas *c, int x, int y, int w, int h, uint16_t col);
void draw_blend_rect(Canvas *c, int x, int y, int w, int h, uint16_t col, int alpha);
void draw_round_rect(Canvas *c, int x, int y, int w, int h, int r, uint16_t col);
void draw_round_frame(Canvas *c, int x, int y, int w, int h, int r, int t, uint16_t col, uint16_t inner);
void draw_round_blend(Canvas *c, int x, int y, int w, int h, int r, uint16_t col, int alpha /*0..256*/);
void draw_circle(Canvas *c, int cx, int cy, int r, uint16_t col);
void draw_shadow(Canvas *c, int x, int y, int w, int h, int r, int spread, int alpha);
void draw_hgrad(Canvas *c, int x, int y, int w, int h, int r, uint16_t c0, uint16_t c1);
int  text_w(const Font *f, const char *s);
int  text(Canvas *c, const Font *f, int x, int y, const char *s, uint16_t col); /* y = top of line */
void text_right(Canvas *c, const Font *f, int xr, int y, const char *s, uint16_t col);
void text_center(Canvas *c, const Font *f, int cx, int y, const char *s, uint16_t col);
void text_right_clip(Canvas *c, const Font *f, int xr, int y, const char *s, uint16_t col, int maxw);
void text_clip(Canvas *c, const Font *f, int x, int y, const char *s, uint16_t col, int maxw);

#endif
