/* Books (a folder of images, a CBZ/ZIP or a CBR/RAR), page decoding and scaling. */
#ifndef BOOK_H
#define BOOK_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum { BOOK_DIR, BOOK_ZIP, BOOK_RAR };

typedef struct {
    char *name;          /* path inside the archive, or file name in the folder */
    uint64_t off;        /* zip: local header offset; rar: entry index */
    uint32_t csize, usize;
    int method;          /* zip: 0 stored, 8 deflate */
} PageEntry;

typedef struct Book {
    int type;
    char path[1024];
    PageEntry *pages;
    int npages;
    bool rtl_hint;       /* ComicInfo.xml says the book reads right to left (manga) */
    void *rar;           /* dmc_unrar_archive* */
    void *fp;            /* FILE* for zip */
} Book;

bool is_image_name(const char *n);
int  book_kind_of_path(const char *path, bool is_dir);   /* -1 when not a book */
bool dir_has_images(const char *path);
Book *book_open(const char *path, char *err, size_t errn);
void book_close(Book *b);
unsigned char *book_read(Book *b, int page, size_t *len);  /* malloc'd file bytes */
int  natcmp(const char *a, const char *b);                  /* natural, case-insensitive */

/* A decoded picture: 1 (grey) or 3 (RGB) bytes per pixel. */
typedef struct { unsigned char *px; int w, h, n; } Pic;
/* Decode an image file. The result is shrunk (area filter) so that w <= max_w and w*h <= max_px. */
bool pic_decode(const unsigned char *data, size_t len, int max_w, int max_px, Pic *out, char *err, size_t errn);
void pic_free(Pic *p);
/* Find plain margins (a uniform border colour) to trim. rect = x, y, w, h. */
void pic_trim_rect(const Pic *p, int rect[4]);
/* Scale the crop rectangle of a picture to dw x dh RGB565 (area filter when shrinking, bilinear when
 * enlarging, ordered dither). */
void pic_scale_565(const Pic *p, const int crop[4], uint16_t *dst, int dw, int dh, int dstride);
/* Same, into a dw x dh picture with p->n channels (used to shrink big pages after decoding). */
void pic_scale_pic(const Pic *p, Pic *out, int dw, int dh);

#endif
