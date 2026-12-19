/* Background page loader: decodes the pages around the one being read and covers for the library. */
#ifndef CACHE_H
#define CACHE_H
#include "book.h"

enum { FIT_WIDTH, FIT_PAGE, FIT_BOOK };   /* FIT_BOOK: one page of an open book (sw x sh is one page) */
typedef struct { int sw, sh, fit, zoom, trim; } ViewKey;   /* zoom: index into zoom_levels */
extern const int zoom_levels[];     /* percent */
#define ZOOM_N 7
#define BOOK_GAP 22   /* space between the two pages of the open book */

typedef struct {
    int page, state;                /* state: 0 free, 1 ready, 2 error */
    Pic pic; int crop[4], trim[4];   /* pic.px is freed for pages further away (decoded again if needed) */
    int pw, ph;                      /* decoded size (kept when the picture is freed) */
    uint16_t *view; int vw, vh; ViewKey vk;
    bool busy;                      /* view being rebuilt by the main thread */
    unsigned lru;
    char err[96];
} Slot;

#define THUMB_W 200
#define THUMB_H 290
typedef struct {
    char path[1024];
    int state;                      /* 0 wanted, 1 ready, 2 error */
    int w, h, npages;
    uint16_t *px;
    unsigned lru;
} Thumb;

extern void (*cache_log)(const char *fmt, ...);   /* optional timing log */
void cache_init(const char *thumb_dir);
void cache_shutdown(void);
void cache_lock(void);
void cache_unlock(void);

/* Reader. The cache takes ownership of the book (NULL closes the current one). */
void cache_set_book(Book *b);
void cache_want(const int *pages, int n, ViewKey key);   /* pages in priority order */
Slot *cache_slot(int page);                               /* call with the lock held */
bool cache_view_now(int page);                            /* rebuild this page's view on the calling thread */
void view_size(const ViewKey *k, int cw, int ch, int *vw, int *vh);

/* Library covers. */
void cache_want_thumbs(char **paths, int n);
Thumb *cache_thumb(const char *path);                     /* call with the lock held; NULL if not loaded */
unsigned cache_changes(void);                             /* bumps whenever something new is ready */

#endif
