/* One worker thread decodes pages (current page first, then the next ones) and library covers. */
#define _GNU_SOURCE
#include "cache.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

void (*cache_log)(const char *fmt, ...);
static double ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

const int zoom_levels[ZOOM_N] = { 100, 125, 150, 175, 200, 250, 300 };

#define NSLOT 7
#define NTHUMB 48
#define MAX_WANT 7
#define KEEP_PIC 2      /* the first wanted pages keep their decoded picture for quick zooming */
#define MAX_TWANT 12
/* Pages are kept at most this big after decoding (enough for 3x zoom at fit-width). */
#define PAGE_MAX_W 1920
#define PAGE_MAX_PX (2200 * 1000)
#define VIEW_MAX_PX (6 * 1000 * 1000)

static pthread_mutex_t mu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;   /* recursive: drawing code asks about pages while holding it */
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER, idle_cv = PTHREAD_COND_INITIALIZER;
static pthread_t th;
static bool quit, working;
static unsigned lru_clock, changes;

static Book *book;
static Book *book_to_close;
static Slot slots[NSLOT];
static int want[MAX_WANT], nwant;
static ViewKey key;

static Thumb thumbs[NTHUMB];
static char *twant[MAX_TWANT];
static int ntwant;
static char thumb_dir[512];

void cache_lock(void) { pthread_mutex_lock(&mu); }
void cache_unlock(void) { pthread_mutex_unlock(&mu); }
unsigned cache_changes(void) { return __atomic_load_n(&changes, __ATOMIC_RELAXED); }
static void changed(void) { __atomic_add_fetch(&changes, 1, __ATOMIC_RELAXED); }

static bool key_eq(const ViewKey *a, const ViewKey *b) { return !memcmp(a, b, sizeof *a); }

void view_size(const ViewKey *k, int cw, int ch, int *vw, int *vh)
{
    int bw = k->sw;
    if (k->fit == FIT_BOOK && cw > ch) bw = k->sw * 2 + BOOK_GAP;   /* a two-page spread fills the whole book */
    double s = (double)bw / cw;
    if (k->fit != FIT_WIDTH) { double t = (double)k->sh / ch; if (t < s) s = t; }
    s *= zoom_levels[k->zoom] / 100.0;
    if ((double)cw * ch * s * s > VIEW_MAX_PX) s = __builtin_sqrt((double)VIEW_MAX_PX / ((double)cw * ch));
    *vw = (int)(cw * s + 0.5); *vh = (int)(ch * s + 0.5);
    if (*vw < 1) *vw = 1; if (*vh < 1) *vh = 1;
}

static const int *crop_for(const Slot *s, const ViewKey *k) { return k->trim ? s->trim : s->crop; }

/* Build a view for a decoded page (no lock needed: the picture doesn't change while the slot is wanted). */
static uint16_t *build_view(const Pic *p, const int crop[4], const ViewKey *k, int *vw, int *vh)
{
    view_size(k, crop[2], crop[3], vw, vh);
    uint16_t *v = malloc((size_t)*vw * *vh * 2);
    if (v) pic_scale_565(p, crop, v, *vw, *vh, *vw);
    return v;
}

static void slot_clear(Slot *s)
{
    pic_free(&s->pic); free(s->view);
    memset(s, 0, sizeof *s);
}

Slot *cache_slot(int page)
{
    for (int i = 0; i < NSLOT; i++) if (slots[i].state && slots[i].page == page) { slots[i].lru = ++lru_clock; return &slots[i]; }
    return NULL;
}

static bool wanted(int page) { for (int i = 0; i < nwant; i++) if (want[i] == page) return true; return false; }
static bool keep_pic(int page) { for (int i = 0; i < nwant && i < KEEP_PIC; i++) if (want[i] == page) return true; return false; }

static Slot *free_slot(void)
{
    Slot *best = NULL;
    for (int i = 0; i < NSLOT; i++) {
        Slot *s = &slots[i];
        if (!s->state) return s;
        if (wanted(s->page) || s->busy) continue;
        if (!best || s->lru < best->lru) best = s;
    }
    return best;
}

/* ---------------------------------------------------------------- thumbnails */
static unsigned long hash_str(const char *s) { unsigned long h = 5381; while (*s) h = h * 33 ^ (unsigned char)*s++; return h; }

static void thumb_file(const char *path, char *out, size_t n)
{
    struct stat st; long mt = stat(path, &st) ? 0 : (long)st.st_mtime;
    snprintf(out, n, "%s/%08lx_%lx.thm", thumb_dir, hash_str(path) & 0xffffffffUL, (unsigned long)mt & 0xffffffUL);
}

/* Make (or load from disk) a cover picture. Runs on the worker without the lock. */
static bool make_thumb(const char *path, uint16_t **px, int *w, int *h, int *np)
{
    char tf[700]; thumb_file(path, tf, sizeof tf);
    FILE *f = fopen(tf, "rb");
    if (f) {
        int hd[3];
        if (fread(hd, sizeof hd, 1, f) == 1 && hd[0] > 0 && hd[0] <= THUMB_W && hd[1] > 0 && hd[1] <= THUMB_H) {
            *w = hd[0]; *h = hd[1]; *np = hd[2];
            *px = malloc((size_t)*w * *h * 2);
            if (fread(*px, 2, (size_t)*w * *h, f) == (size_t)*w * *h) { fclose(f); return true; }
            free(*px);
        }
        fclose(f);
    }
    char err[128];
    Book *b = book_open(path, err, sizeof err);
    if (!b) return false;
    *np = b->npages;
    size_t len; unsigned char *data = book_read(b, 0, &len);
    book_close(b);
    if (!data) return false;
    Pic pic;
    bool ok = pic_decode(data, len, 900, 900 * 1300, &pic, err, sizeof err);
    free(data);
    if (!ok) return false;
    double s = (double)THUMB_W / pic.w; if ((double)THUMB_H / pic.h < s) s = (double)THUMB_H / pic.h;
    *w = (int)(pic.w * s + 0.5); *h = (int)(pic.h * s + 0.5);
    if (*w < 1) *w = 1; if (*h < 1) *h = 1;
    *px = malloc((size_t)*w * *h * 2);
    int crop[4] = { 0, 0, pic.w, pic.h };
    pic_scale_565(&pic, crop, *px, *w, *h, *w);
    pic_free(&pic);
    f = fopen(tf, "wb");
    if (f) { int hd[3] = { *w, *h, *np }; fwrite(hd, sizeof hd, 1, f); fwrite(*px, 2, (size_t)*w * *h, f); fclose(f); }
    return true;
}

Thumb *cache_thumb(const char *path)
{
    for (int i = 0; i < NTHUMB; i++)
        if (thumbs[i].state && !strcmp(thumbs[i].path, path)) { thumbs[i].lru = ++lru_clock; return &thumbs[i]; }
    return NULL;
}

void cache_want_thumbs(char **paths, int n)
{
    cache_lock();
    for (int i = 0; i < ntwant; i++) free(twant[i]);
    ntwant = 0;
    for (int i = 0; i < n && ntwant < MAX_TWANT; i++) twant[ntwant++] = strdup(paths[i]);
    pthread_cond_signal(&cv);
    cache_unlock();
}

/* ---------------------------------------------------------------- worker */
static void *worker(void *arg)
{
    (void)arg;
    cache_lock();
    while (!quit) {
        if (book_to_close) { Book *b = book_to_close; book_to_close = NULL; cache_unlock(); book_close(b); cache_lock(); continue; }
        /* 1. pages of the open book, in priority order */
        int job_page = -1; Slot *job_view = NULL;
        if (book) for (int i = 0; i < nwant && job_page < 0 && !job_view; i++) {
            Slot *s = NULL;
            for (int j = 0; j < NSLOT; j++) if (slots[j].state && slots[j].page == want[i]) s = &slots[j];
            if (s && s->state == 1 && !s->busy && !key_eq(&s->vk, &key) && !s->pic.px) { slot_clear(s); s = NULL; }
            if (!s) job_page = want[i];
            else if (s->state == 1 && !s->busy && s->pic.px && !key_eq(&s->vk, &key)) job_view = s;
        }
        /* 2. covers for the library */
        char *tpath = NULL;
        if (job_page < 0 && !job_view)
            for (int i = 0; i < ntwant && !tpath; i++) if (!cache_thumb(twant[i])) tpath = strdup(twant[i]);
        if (job_page < 0 && !job_view && !tpath) { pthread_cond_wait(&cv, &mu); continue; }

        working = true;
        Book *b = book; ViewKey k = key;
        cache_unlock();
        if (job_view) {
            /* key changed (zoom, fit, rotation): rescale an already decoded page */
            int vw, vh; uint16_t *v = build_view(&job_view->pic, crop_for(job_view, &k), &k, &vw, &vh);
            cache_lock();
            if (job_view->state == 1 && !job_view->busy && key_eq(&k, &key) && v) {
                free(job_view->view); job_view->view = v; job_view->vw = vw; job_view->vh = vh; job_view->vk = k; changed();
            } else free(v);
        } else if (job_page >= 0) {
            Slot tmp; memset(&tmp, 0, sizeof tmp);
            tmp.page = job_page;
            double t0 = ms_now();
            size_t len = 0; unsigned char *data = book_read(b, job_page, &len);
            double t1 = ms_now(), t2 = t1;
            if (!data) { tmp.state = 2; snprintf(tmp.err, sizeof tmp.err, "Can't read this page from the file"); }
            else {
                if (pic_decode(data, len, PAGE_MAX_W, PAGE_MAX_PX, &tmp.pic, tmp.err, sizeof tmp.err)) {
                    tmp.state = 1; t2 = ms_now();
                    tmp.crop[2] = tmp.pic.w; tmp.crop[3] = tmp.pic.h;
                    pic_trim_rect(&tmp.pic, tmp.trim);
                    tmp.view = build_view(&tmp.pic, crop_for(&tmp, &k), &k, &tmp.vw, &tmp.vh);
                    tmp.vk = k;
                } else tmp.state = 2;
                free(data);
            }
            if (cache_log) cache_log("page %d: %zu KB, read %.0f ms, decode %.0f ms (%dx%d), view %.0f ms (%dx%d)", job_page + 1, len / 1024,
                                     t1 - t0, t2 - t1, tmp.pic.w, tmp.pic.h, ms_now() - t2, tmp.vw, tmp.vh);
            cache_lock();
            Slot *s = book == b && wanted(job_page) && !cache_slot(job_page) ? free_slot() : NULL;
            if (s) {
                slot_clear(s); *s = tmp; s->lru = ++lru_clock;
                s->pw = s->pic.w; s->ph = s->pic.h;
                if (!keep_pic(job_page)) pic_free(&s->pic);
                changed();
            } else slot_clear(&tmp);
        } else {
            uint16_t *px = NULL; int w = 0, h = 0, np = 0;
            bool ok = make_thumb(tpath, &px, &w, &h, &np);
            cache_lock();
            Thumb *t = NULL;
            for (int i = 0; i < NTHUMB; i++) if (!thumbs[i].state) { t = &thumbs[i]; break; }
            if (!t) { t = &thumbs[0]; for (int i = 1; i < NTHUMB; i++) if (thumbs[i].lru < t->lru) t = &thumbs[i]; }
            free(t->px);
            memset(t, 0, sizeof *t);
            snprintf(t->path, sizeof t->path, "%s", tpath);
            t->state = ok ? 1 : 2; t->px = px; t->w = w; t->h = h; t->npages = np; t->lru = ++lru_clock;
            changed();
            free(tpath);
        }
        working = false;
        pthread_cond_broadcast(&idle_cv);
    }
    cache_unlock();
    return NULL;
}

void cache_init(const char *tdir)
{
    snprintf(thumb_dir, sizeof thumb_dir, "%s", tdir);
    mkdir(thumb_dir, 0755);
    pthread_create(&th, NULL, worker, NULL);
}

void cache_shutdown(void)
{
    cache_lock(); quit = true; pthread_cond_signal(&cv); cache_unlock();
    pthread_join(th, NULL);
    for (int i = 0; i < NSLOT; i++) slot_clear(&slots[i]);
    book_close(book); book = NULL;
    book_close(book_to_close); book_to_close = NULL;
}

void cache_set_book(Book *b)
{
    cache_lock();
    while (working) pthread_cond_wait(&idle_cv, &mu);   /* the worker may be reading the old book */
    for (int i = 0; i < NSLOT; i++) slot_clear(&slots[i]);
    if (book) { if (book_to_close) book_close(book_to_close); book_to_close = book; }
    book = b; nwant = 0;
    pthread_cond_signal(&cv);
    cache_unlock();
}

void cache_want(const int *pages, int n, ViewKey k)
{
    cache_lock();
    nwant = 0;
    for (int i = 0; i < n && nwant < MAX_WANT; i++) if (book && pages[i] >= 0 && pages[i] < book->npages) want[nwant++] = pages[i];
    key = k;
    pthread_cond_signal(&cv);
    cache_unlock();
}

bool cache_view_now(int page)
{
    cache_lock();
    Slot *s = cache_slot(page);
    if (!s || s->state != 1 || s->busy || !s->pic.px || key_eq(&s->vk, &key)) { cache_unlock(); return false; }
    s->busy = true;
    ViewKey k = key;
    cache_unlock();
    int vw, vh; uint16_t *v = build_view(&s->pic, crop_for(s, &k), &k, &vw, &vh);
    cache_lock();
    s->busy = false;
    if (v) { free(s->view); s->view = v; s->vw = vw; s->vh = vh; s->vk = k; }
    changed();
    pthread_cond_signal(&cv);
    cache_unlock();
    return true;
}
