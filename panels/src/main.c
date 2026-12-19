/* Panels: comic, zine and manga reader for the Miyoo Mini (Plus), OnionOS / RedOnion.
 * SDL2 (bundled), 640x480, RGB565 software drawing. Reads CBZ/ZIP, CBR/RAR and folders of pictures
 * (JPEG, PNG, GIF, BMP, WebP) from /mnt/SDCARD/Comics.
 *
 * Shelf:   Left/Right browse, A open, B up a folder, Y sort (name / recent), MENU quit.
 * Reader:  Left/Right turn pages (swapped in manga mode; pan first when zoomed in), Up/Down scroll,
 *          A next (screen by screen, then page), B shelf, X fit width / whole page / open book, Y manga mode,
 *          L1/R1 zoom, L2/R2 previous/next book, SELECT page bar, START settings, MENU quit.
 */
#define _GNU_SOURCE
#include "app.h"
#include "book.h"
#include "cache.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <linux/input.h>

#define CFG_FILE "panels.cfg"
#define PROG_FILE "progress.tsv"
#define LOG_FILE "log.txt"
#define DEFAULT_ROOT "/mnt/SDCARD/Comics"

/* ---------------------------------------------------------------- util */
static FILE *g_log;
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static void logf_(const char *fmt, ...)
{
    if (!g_log) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log); fflush(g_log);
}
static volatile sig_atomic_t g_quit;
static void on_signal(int s) { (void)s; g_quit = 1; }
static bool exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static bool is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

/* "My_Comic_v01.cbz" -> "My Comic v01" */
static void pretty_title(const char *path, char *out, size_t n)
{
    snprintf(out, n, "%s", base_name(path));
    char *d = strrchr(out, '.');
    if (d && d != out && book_kind_of_path(out, false) >= 0) *d = 0;
    for (char *p = out; *p; p++) if (*p == '_') *p = ' ';
}

/* ---------------------------------------------------------------- colors */
static uint16_t C_CREAM, C_SHADE, C_PAPER, C_INK, C_ORANGE, C_ORANGE_D, C_BLUE, C_YELLOW, C_DIM, C_GREEN, C_WHITE;

/* ---------------------------------------------------------------- input */
enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_X, B_Y, B_L1, B_R1, B_L2, B_R2, B_SELECT, B_START, B_MENU, B_COUNT };
static const char *btn_names[B_COUNT] = { "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L1", "R1", "L2", "R2", "SELECT", "START", "MENU" };

typedef struct {
    bool held[B_COUNT], pressed[B_COUNT], released[B_COUNT];
    double since[B_COUNT], next_rep[B_COUNT];
    bool other_since_menu;
    int evfd;
    double t;
} Input;

static int evdev_to_btn(int code)
{
    switch (code) {
    case KEY_UP: return B_UP; case KEY_DOWN: return B_DOWN; case KEY_LEFT: return B_LEFT; case KEY_RIGHT: return B_RIGHT;
    case KEY_SPACE: return B_A; case KEY_LEFTCTRL: return B_B; case KEY_LEFTSHIFT: return B_X; case KEY_LEFTALT: return B_Y;
    case KEY_E: return B_L1; case KEY_T: return B_R1; case KEY_TAB: return B_L2; case KEY_BACKSPACE: return B_R2;
    case KEY_RIGHTCTRL: return B_SELECT; case KEY_ENTER: return B_START; case KEY_ESC: return B_MENU;
    }
    return -1;
}

static int sdl_to_btn(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP: return B_UP; case SDLK_DOWN: return B_DOWN; case SDLK_LEFT: return B_LEFT; case SDLK_RIGHT: return B_RIGHT;
    case SDLK_SPACE: return B_A; case SDLK_LCTRL: return B_B; case SDLK_LSHIFT: return B_X; case SDLK_LALT: return B_Y;
    case SDLK_e: return B_L1; case SDLK_t: return B_R1; case SDLK_TAB: return B_L2; case SDLK_BACKSPACE: return B_R2;
    case SDLK_RCTRL: return B_SELECT; case SDLK_RETURN: return B_START; case SDLK_ESCAPE: return B_MENU;
    }
    return -1;
}

static void btn_set(Input *in, int b, bool down)
{
    if (b < 0) return;
    if (down && !in->held[b]) {
        in->held[b] = in->pressed[b] = true; in->since[b] = in->t; in->next_rep[b] = in->t + 0.32;
        if (b == B_MENU) in->other_since_menu = false; else if (in->held[B_MENU]) in->other_since_menu = true;
    } else if (!down && in->held[b]) {
        in->held[b] = false; in->released[b] = true;
    }
}

/* Pressed now, or held long enough to auto-repeat (speeds up the longer it is held). */
static bool rep(Input *in, int b)
{
    if (in->pressed[b]) return true;
    if (in->held[b] && in->t >= in->next_rep[b]) {
        double held = in->t - in->since[b];
        in->next_rep[b] = in->t + (held > 1.5 ? 0.04 : 0.09);
        return true;
    }
    return false;
}

/* With the screen turned, the D-pad follows the picture. */
static void remap_dpad(Input *in, int rot)
{
    if (!rot) return;
    static const int map1[4] = { B_LEFT, B_RIGHT, B_DOWN, B_UP };   /* physical UP,DOWN,LEFT,RIGHT -> logical */
    static const int map3[4] = { B_RIGHT, B_LEFT, B_UP, B_DOWN };
    const int *m = rot == 1 ? map1 : map3;
    Input o = *in;
    for (int i = 0; i < 4; i++) {
        int d = m[i];
        in->held[d] = o.held[i]; in->pressed[d] = o.pressed[i]; in->released[d] = o.released[i];
        in->since[d] = o.since[i]; in->next_rep[d] = o.next_rep[i];
    }
}
static void unmap_dpad(Input *in, const Input *logical, int rot)
{
    /* keep auto-repeat timers that rep() moved on the logical copy */
    if (!rot) { memcpy(in->next_rep, logical->next_rep, sizeof in->next_rep); return; }
    const int map1[4] = { B_LEFT, B_RIGHT, B_DOWN, B_UP }, map3[4] = { B_RIGHT, B_LEFT, B_UP, B_DOWN };
    const int *m = rot == 1 ? map1 : map3;
    for (int b = 4; b < B_COUNT; b++) in->next_rep[b] = logical->next_rep[b];
    for (int i = 0; i < 4; i++) in->next_rep[i] = logical->next_rep[m[i]];
}

/* ---------------------------------------------------------------- settings and reading progress */
typedef struct {
    int fit, zoom, rot, trim, sort;    /* sort: 0 name, 1 recent */
    char root[512];
    char last_book[1024];
} Settings;
static Settings S = { FIT_WIDTH, 0, 0, 1, 0, DEFAULT_ROOT, "" };

typedef struct { char *path; int page, npages, rtl; long t; } Prog;   /* rtl: -1 not chosen yet */
static Prog *progs; static int nprog, capprog;

static Prog *prog_find(const char *path)
{
    for (int i = 0; i < nprog; i++) if (!strcmp(progs[i].path, path)) return &progs[i];
    return NULL;
}
static Prog *prog_get(const char *path)
{
    Prog *p = prog_find(path);
    if (p) return p;
    if (nprog == capprog) { capprog = capprog ? capprog * 2 : 64; progs = realloc(progs, capprog * sizeof *progs); }
    p = &progs[nprog++];
    p->path = strdup(path); p->page = 0; p->npages = 0; p->rtl = -1; p->t = 0;
    return p;
}

static void cfg_save(void)
{
    FILE *f = fopen(CFG_FILE ".tmp", "w");
    if (!f) return;
    fprintf(f, "fit=%d\nzoom=%d\nrot=%d\ntrim=%d\nsort=%d\nroot=%s\nlast=%s\n", S.fit, S.zoom, S.rot, S.trim, S.sort, S.root, S.last_book);
    fclose(f);
    rename(CFG_FILE ".tmp", CFG_FILE);
}

static void cfg_load(void)
{
    FILE *f = fopen(CFG_FILE, "r");
    if (!f) return;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '='); if (!v) continue; *v++ = 0;
        if (!strcmp(line, "fit")) S.fit = clampi(atoi(v), 0, 1);
        else if (!strcmp(line, "zoom")) S.zoom = clampi(atoi(v), 0, ZOOM_N - 1);
        else if (!strcmp(line, "rot")) S.rot = atoi(v) == 1 ? 1 : atoi(v) == 3 ? 3 : 0;
        else if (!strcmp(line, "trim")) S.trim = !!atoi(v);
        else if (!strcmp(line, "sort")) S.sort = !!atoi(v);
        else if (!strcmp(line, "root") && *v) snprintf(S.root, sizeof S.root, "%s", v);
        else if (!strcmp(line, "last")) snprintf(S.last_book, sizeof S.last_book, "%s", v);
    }
    fclose(f);
}

static void prog_save(void)
{
    FILE *f = fopen(PROG_FILE ".tmp", "w");
    if (!f) return;
    for (int i = 0; i < nprog; i++)
        fprintf(f, "%d\t%d\t%d\t%ld\t%s\n", progs[i].page, progs[i].npages, progs[i].rtl, progs[i].t, progs[i].path);
    fclose(f);
    rename(PROG_FILE ".tmp", PROG_FILE);
}

static void prog_load(void)
{
    FILE *f = fopen(PROG_FILE, "r");
    if (!f) return;
    char line[1300];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        int page, np, rtl; long t; int off = 0;
        if (sscanf(line, "%d\t%d\t%d\t%ld\t%n", &page, &np, &rtl, &t, &off) < 4 || !off) continue;
        Prog *p = prog_get(line + off);
        p->page = page; p->npages = np; p->rtl = rtl; p->t = t;
    }
    fclose(f);
}

/* ---------------------------------------------------------------- library */
enum { K_FOLDER = -2, K_CONTINUE = -3 };
typedef struct {
    char *name, *path;
    int kind;            /* K_FOLDER, K_CONTINUE or BOOK_* */
    int nitems;          /* folders: books + folders inside */
    char *cover;         /* book whose first page is the cover (folders: their first book) */
    bool cover_looked;
} Entry;

typedef struct {
    char dir[1024];
    Entry *e; int n;
    int sel, top;
    double pos;          /* shelf position, slides towards sel */
    char msg[160];
} Library;

static int sort_mode_for_cmp;
static int entry_cmp(const void *x, const void *y)
{
    const Entry *a = x, *b = y;
    if (a->kind == K_CONTINUE) return -1;
    if (b->kind == K_CONTINUE) return 1;
    if ((a->kind == K_FOLDER) != (b->kind == K_FOLDER)) return a->kind == K_FOLDER ? -1 : 1;
    if (sort_mode_for_cmp == 1) {
        Prog *pa = prog_find(a->path), *pb = prog_find(b->path);
        long ta = pa ? pa->t : 0, tb = pb ? pb->t : 0;
        if (ta != tb) return ta > tb ? -1 : 1;
    }
    return natcmp(a->name, b->name);
}

static void lib_free(Library *L)
{
    for (int i = 0; i < L->n; i++) { free(L->e[i].name); free(L->e[i].path); free(L->e[i].cover); }
    free(L->e); L->e = NULL; L->n = 0;
}

static int count_items(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0; struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char p[1400]; snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        if (is_dir(p) || book_kind_of_path(p, false) >= 0) n++;
    }
    closedir(d);
    return n;
}

/* First book in a folder (by name), searching one level down too: used as the folder's cover. */
static char *first_book(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d) return NULL;
    char *best = NULL, *best_name = NULL, *best_dir = NULL;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char p[1400]; snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        bool dir_ = is_dir(p);
        if (book_kind_of_path(p, dir_) >= 0) {
            if (!best_name || natcmp(de->d_name, best_name) < 0) { free(best); free(best_name); best = strdup(p); best_name = strdup(de->d_name); }
        } else if (dir_ && depth > 0) {
            if (!best_dir || natcmp(p, best_dir) < 0) { free(best_dir); best_dir = strdup(p); }
        }
    }
    closedir(d);
    if (!best && best_dir) best = first_book(best_dir, depth - 1);
    free(best_name); free(best_dir);
    return best;
}

static void lib_load(Library *L, const char *dir_in, const char *select_in)
{
    char dir[1024], select_buf[300]; const char *select_name = NULL;
    snprintf(dir, sizeof dir, "%s", dir_in);    /* dir_in may be L->dir itself */
    if (select_in) { snprintf(select_buf, sizeof select_buf, "%s", select_in); select_name = select_buf; }
    lib_free(L);
    snprintf(L->dir, sizeof L->dir, "%s", dir);
    L->msg[0] = 0;
    int cap = 0;
    #define ADD() (L->n == cap ? (cap = cap ? cap * 2 : 32, L->e = realloc(L->e, cap * sizeof *L->e)) : 0, memset(&L->e[L->n], 0, sizeof *L->e), &L->e[L->n++])
    if (!strcmp(dir, S.root) && S.last_book[0] && exists(S.last_book)) {
        Entry *e = ADD();
        char t[300]; pretty_title(S.last_book, t, sizeof t);
        e->name = strdup(t); e->path = strdup(S.last_book); e->kind = K_CONTINUE; e->cover = strdup(S.last_book);
    }
    DIR *d = opendir(dir);
    if (!d) { snprintf(L->msg, sizeof L->msg, "Can't open %s", dir); return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.' || !strcmp(de->d_name, "__MACOSX")) continue;
        char p[1400]; snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        bool dir_ = is_dir(p);
        int kind = book_kind_of_path(p, dir_);
        if (kind < 0 && !dir_) continue;
        Entry *e = ADD();
        e->path = strdup(p);
        if (kind >= 0) { char t[300]; pretty_title(p, t, sizeof t); e->name = strdup(t); e->kind = kind; e->cover = strdup(p); }
        else { e->name = strdup(de->d_name); e->kind = K_FOLDER; e->nitems = count_items(p); }
    }
    closedir(d);
    #undef ADD
    sort_mode_for_cmp = S.sort;
    qsort(L->e, L->n, sizeof *L->e, entry_cmp);
    L->sel = 0; L->top = 0;
    if (select_name) for (int i = 0; i < L->n; i++) if (L->e[i].kind != K_CONTINUE && !strcmp(base_name(L->e[i].path), select_name)) L->sel = i;
}


static void lib_request_covers(Library *L)
{
    char *paths[12]; int n = 0;
    int order[] = { 0, 1, -1, 2, 3, -2, 4, 5, -3, 6 };
    for (size_t k = 0; k < sizeof order / sizeof order[0] && n < 12; k++) {
        int i = L->sel + order[k];
        if (i < 0 || i >= L->n) continue;
        Entry *e = &L->e[i];
        if (e->kind == K_FOLDER && !e->cover_looked) { e->cover_looked = true; e->cover = first_book(e->path, 2); }
        if (e->cover) paths[n++] = e->cover;
    }
    cache_want_thumbs(paths, n);
}

/* Back from a book: show the folder it is in (inside the Comics folder), with the book selected. */
static void lib_show_book(Library *L, const char *book_path)
{
    char d[1024]; snprintf(d, sizeof d, "%s", book_path);
    char *sl = strrchr(d, '/');
    if (sl) *sl = 0;
    if (!sl || strncmp(d, S.root, strlen(S.root)) || !is_dir(d)) snprintf(d, sizeof d, "%s", S.root);
    lib_load(L, d, base_name(book_path));
    lib_request_covers(L);
}

/* ---------------------------------------------------------------- reader */
typedef struct {
    bool open;
    char path[1024], title[300];
    int npages, page;               /* in book view: the first page of the spread, in reading order */
    bool rtl;
    Prog *prog;
    double ox, oy, tx, ty;          /* top-left of the screen inside the page view (target = tx/ty) */
    int vw, vh;                     /* size of the view the position belongs to */
    int enter;                      /* position to take when the page appears: 0 start, 1 end, -1 placed */
    double vel;                     /* held up/down scroll speed */
    bool end_card, hud, menu, help;
    double hud_until;               /* the controls bar shows by itself for a moment after opening */
    int menu_sel, goto_page;
    char next_path[1024], next_title[300];
    char toast[160]; double toast_until;
    double pagenum_until;
    double last_save;
    /* page-turn animation in the book view */
    double flip_t0; int flip_from, flip_dir;
    /* opening animation: the book flies to the middle and its cover swings open */
    double open_t0; int from_x, from_y, from_w, from_h;
    uint16_t *cover; int cover_w, cover_h;
} Reader;

#define BOOK_SW 272
#define BOOK_SH 408
#define FLIP_TIME 0.34
#define OPEN_TIME 0.75

static int eff_rot(void) { return S.fit == FIT_BOOK ? 0 : S.rot; }
static int lw(void) { return eff_rot() ? SCREEN_H : SCREEN_W; }
static int lh(void) { return eff_rot() ? SCREEN_W : SCREEN_H; }
static ViewKey cur_key(void)
{
    if (S.fit == FIT_BOOK) { ViewKey k = { BOOK_SW, BOOK_SH, FIT_BOOK, 0, S.trim }; return k; }
    ViewKey k = { lw(), lh(), S.fit, S.zoom, S.trim }; return k;
}

static void toast(Reader *R, double t, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(R->toast, sizeof R->toast, fmt, ap); va_end(ap);
    R->toast_until = t + 1.6;
}

static void reader_request(Reader *R)
{
    int p = R->page;
    if (S.fit == FIT_BOOK) { int want[7] = { p, p + 1, p + 2, p + 3, p - 1, p - 2, p + 4 }; cache_want(want, 7, cur_key()); }
    else { int want[5] = { p, p + 1, p + 2, p - 1, p + 3 }; cache_want(want, 5, cur_key()); }
}

static void reader_save(Reader *R)
{
    if (!R->open) return;
    R->prog->page = R->page; R->prog->npages = R->npages; R->prog->rtl = R->rtl; R->prog->t = (long)time(NULL);
    prog_save();
}

/* Books next to this one in its folder (name order), for "read next". */
static bool sibling_book(const char *path, int dirn, char *out, size_t n)
{
    char dir[1024]; snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/'); if (!sl) return false; *sl = 0;
    const char *me = base_name(path);
    DIR *d = opendir(dir);
    if (!d) return false;
    char best[512] = ""; struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char p[1600]; snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        if (book_kind_of_path(p, is_dir(p)) < 0) continue;
        int c = natcmp(de->d_name, me);
        if ((dirn > 0 && c > 0 && (!best[0] || natcmp(de->d_name, best) < 0)) ||
            (dirn < 0 && c < 0 && (!best[0] || natcmp(de->d_name, best) > 0)))
            snprintf(best, sizeof best, "%s", de->d_name);
    }
    closedir(d);
    if (!best[0]) return false;
    snprintf(out, n, "%s/%s", dir, best);
    return true;
}

static int spread_start(int p) { return p <= 0 ? 0 : (p % 2 ? p : p - 1); }

static bool reader_open(Reader *R, const char *path, char *err, size_t errn)
{
    Book *b = book_open(path, err, errn);
    if (!b) { logf_("open %s: %s", path, err); return false; }
    if (R->open) reader_save(R);
    free(R->cover);
    memset(R, 0, sizeof *R);
    R->open = true;
    snprintf(R->path, sizeof R->path, "%s", path);
    pretty_title(path, R->title, sizeof R->title);
    R->npages = b->npages;
    R->prog = prog_get(path);
    R->page = clampi(R->prog->page, 0, b->npages - 1);
    if (S.fit == FIT_BOOK) R->page = spread_start(R->page);
    if (R->prog->rtl >= 0) R->rtl = R->prog->rtl;
    else R->rtl = b->rtl_hint || strcasestr(path, "manga") != NULL;
    R->enter = 0;
    snprintf(S.last_book, sizeof S.last_book, "%s", path);
    cfg_save();
    logf_("open %s: %d pages (%s)%s", path, b->npages, b->type == BOOK_ZIP ? "zip" : b->type == BOOK_RAR ? "rar" : "folder", R->rtl ? " rtl" : "");
    cache_set_book(b);
    reader_request(R);
    reader_save(R);
    R->pagenum_until = now_s() + 1.5;
    R->hud_until = now_s() + 2.5;
    return true;
}

static void reader_close(Reader *R)
{
    reader_save(R);
    cfg_save();
    cache_set_book(NULL);
    free(R->cover); R->cover = NULL;
    R->open = false;
}

/* ---------------------------------------------------------------- book view (two pages side by side) */
static bool page_is_wide(int p)
{
    cache_lock(); Slot *s = cache_slot(p);
    bool w = s && s->state == 1 && (s->trim[2] ? s->trim[2] > s->trim[3] : s->pw > s->ph);
    cache_unlock();
    return w;
}

/* Pages on each side of the open book for the spread starting at a (-1: none). wide: one picture over both pages. */
static void spread_pages(const Reader *R, int a, int *left, int *right, int *wide, int *count)
{
    *left = *right = *wide = -1; *count = 1;
    if (a < 0 || a >= R->npages) return;
    if (page_is_wide(a)) { *wide = a; return; }
    int first = a, second = -1;
    if (a > 0 && a + 1 < R->npages && !page_is_wide(a + 1)) { second = a + 1; *count = 2; }
    if (a == 0) {   /* the cover sits on its own, facing the inside of the front board */
        if (R->rtl) *left = 0; else *right = 0;
        return;
    }
    if (R->rtl) { *right = first; *left = second; } else { *left = first; *right = second; }
}

static void book_turn(Reader *R, int dir, double t)
{
    int l, r, w, n;
    spread_pages(R, R->page, &l, &r, &w, &n);
    int to;
    if (dir > 0) {
        to = R->page + n;
        if (to >= R->npages) { R->end_card = true; R->next_path[0] = 0;
            if (sibling_book(R->path, 1, R->next_path, sizeof R->next_path)) pretty_title(R->next_path, R->next_title, sizeof R->next_title);
            return; }
    } else {
        if (R->page == 0) { toast(R, t, "First page"); return; }
        to = spread_start(R->page - 1);
        if (page_is_wide(R->page - 1)) to = R->page - 1;
    }
    R->flip_from = R->page; R->flip_dir = dir; R->flip_t0 = t;
    R->page = to;
    R->pagenum_until = t + 1.4;
    reader_request(R);
    if (t - R->last_save > 2) { reader_save(R); R->last_save = t; }
}

/* ---------------------------------------------------------------- single page views */
static void go_page(Reader *R, int p, int enter, double t)
{
    p = clampi(p, 0, R->npages - 1);
    if (S.fit == FIT_BOOK) p = spread_start(p);
    if (p == R->page) return;
    R->page = p; R->enter = enter; R->vel = 0;
    R->pagenum_until = t + 1.4;
    reader_request(R);
    if (t - R->last_save > 2) { reader_save(R); R->last_save = t; }
}

static void show_end_card(Reader *R)
{
    R->end_card = true;
    R->next_path[0] = 0;
    if (sibling_book(R->path, 1, R->next_path, sizeof R->next_path)) pretty_title(R->next_path, R->next_title, sizeof R->next_title);
}

static void next_page(Reader *R, double t)
{
    if (S.fit == FIT_BOOK) { book_turn(R, 1, t); return; }
    if (R->page + 1 >= R->npages) { show_end_card(R); return; }
    go_page(R, R->page + 1, 0, t);
}
static void prev_page(Reader *R, int enter, double t)
{
    if (S.fit == FIT_BOOK) { book_turn(R, -1, t); return; }
    if (R->page == 0) { toast(R, t, "First page"); return; }
    go_page(R, R->page - 1, enter, t);
}

/* Clamp a position: centred when the page is smaller than the screen. */
static double clamp_pos(double v, int view, int scr) { if (view <= scr) return -(scr - view) / 2.0; return v < 0 ? 0 : v > view - scr ? view - scr : v; }

static void place(Reader *R, int vw, int vh)
{
    int sw = lw(), sh = lh();
    if (R->enter >= 0) {
        bool end = R->enter == 1;
        R->ty = end ? vh - sh : 0;
        R->tx = (R->rtl != end) ? vw - sw : 0;
        R->enter = -1;
    } else if (R->vw && (vw != R->vw || vh != R->vh)) {
        /* zoom or fit changed: keep the same spot in the middle of the screen */
        R->tx = (R->tx + sw / 2.0) * vw / R->vw - sw / 2.0;
        R->ty = (R->ty + sh / 2.0) * vh / R->vh - sh / 2.0;
    }
    R->vw = vw; R->vh = vh;
    R->tx = clamp_pos(R->tx, vw, sw); R->ty = clamp_pos(R->ty, vh, sh);
    R->ox = R->tx; R->oy = R->ty;
}

/* A: move on by one screen, reading across (right to left in manga mode) and then down, then turn the page. */
static void advance(Reader *R, double t)
{
    if (S.fit == FIT_BOOK) { book_turn(R, 1, t); return; }
    int sw = lw(), sh = lh();
    if (!R->vw) return;
    int ncol = R->vw > sw ? (int)ceil((R->vw - sw) / (sw * 0.9)) + 1 : 1;
    int nrow = R->vh > sh ? (int)ceil((R->vh - sh) / (sh * 0.85)) + 1 : 1;
    double colstep = ncol > 1 ? (double)(R->vw - sw) / (ncol - 1) : 0, rowstep = nrow > 1 ? (double)(R->vh - sh) / (nrow - 1) : 0;
    int col = ncol > 1 ? (int)floor(R->tx / colstep + 0.5) : 0, row = nrow > 1 ? (int)floor(R->ty / rowstep + 0.5) : 0;
    if (R->rtl) col = ncol - 1 - col;
    if (nrow > 1 && R->ty > row * rowstep + 4) row++;
    if (col + 1 < ncol) col++;
    else if (row + 1 < nrow) { row++; col = 0; }
    else { next_page(R, t); return; }
    if (R->rtl) col = ncol - 1 - col;
    R->tx = col * colstep; R->ty = row * rowstep;
    R->tx = clamp_pos(R->tx, R->vw, sw); R->ty = clamp_pos(R->ty, R->vh, sh);
}

static void set_fit(Reader *R, int fit, double t)
{
    S.fit = fit; cfg_save();
    if (fit == FIT_BOOK) R->page = spread_start(R->page);
    R->vw = R->vh = 0; R->enter = 0; R->flip_t0 = 0;
    reader_request(R);
    toast(R, t, "%s", fit == FIT_WIDTH ? "Fit width" : fit == FIT_PAGE ? "Whole page" : "Open book");
}

/* ---------------------------------------------------------------- menu */
enum { M_DIR, M_FIT, M_ZOOM, M_ROT, M_TRIM, M_GOTO, M_HELP, M_LIBRARY, M_N };

static void menu_value(Reader *R, int i, char *out, size_t n)
{
    switch (i) {
    case M_DIR: snprintf(out, n, "%s", R->rtl ? "Right to left" : "Left to right"); break;
    case M_FIT: snprintf(out, n, "%s", S.fit == FIT_WIDTH ? "Fit width" : S.fit == FIT_PAGE ? "Whole page" : "Open book"); break;
    case M_ZOOM: snprintf(out, n, "%d%%", zoom_levels[S.zoom]); break;
    case M_ROT: snprintf(out, n, "%s", S.rot == 0 ? "Off" : S.rot == 1 ? "D-pad down" : "D-pad up"); break;
    case M_TRIM: snprintf(out, n, "%s", S.trim ? "On" : "Off"); break;
    case M_GOTO: snprintf(out, n, "%d / %d", R->goto_page + 1, R->npages); break;
    default: out[0] = 0;
    }
}
static const char *menu_label[M_N] = { "Direction", "View", "Zoom", "Turn screen", "Trim margins", "Go to page", "Controls", "Close book" };

/* returns: 0 stay, 1 close menu, 2 back to library */
static int menu_input(Reader *R, Input *in, double t)
{
    if (in->pressed[B_B] || in->pressed[B_START]) return 1;
    if (rep(in, B_UP)) R->menu_sel = (R->menu_sel + M_N - 1) % M_N;
    if (rep(in, B_DOWN)) R->menu_sel = (R->menu_sel + 1) % M_N;
    int d = rep(in, B_RIGHT) ? 1 : rep(in, B_LEFT) ? -1 : 0;
    if (in->pressed[B_A] && R->menu_sel != M_GOTO && R->menu_sel != M_HELP && R->menu_sel != M_LIBRARY) d = 1;
    if (d) switch (R->menu_sel) {
        case M_DIR: R->rtl = !R->rtl; reader_save(R); break;
        case M_FIT: set_fit(R, (S.fit + 3 + d) % 3, t); R->toast_until = 0; break;
        case M_ZOOM: S.zoom = clampi(S.zoom + d, 0, ZOOM_N - 1); break;
        case M_ROT: { static const int order[3] = { 0, 1, 3 }; int k = S.rot == 0 ? 0 : S.rot == 1 ? 1 : 2; S.rot = order[(k + d + 3) % 3]; R->enter = 0; break; }
        case M_TRIM: S.trim = !S.trim; break;
        case M_GOTO: R->goto_page = clampi(R->goto_page + d, 0, R->npages - 1); break;
    }
    if (R->menu_sel == M_GOTO) {
        if (rep(in, B_R1)) R->goto_page = clampi(R->goto_page + 10, 0, R->npages - 1);
        if (rep(in, B_L1)) R->goto_page = clampi(R->goto_page - 10, 0, R->npages - 1);
    }
    if (in->pressed[B_A]) {
        if (R->menu_sel == M_GOTO) { go_page(R, R->goto_page, 0, t); return 1; }
        if (R->menu_sel == M_HELP) { R->help = true; return 0; }
        if (R->menu_sel == M_LIBRARY) return 2;
    }
    if (d) { cfg_save(); reader_request(R); }
    return 0;
}

/* ---------------------------------------------------------------- retro window drawing */
static void frame(Canvas *c, int x, int y, int w, int h, int t, uint16_t col)
{
    draw_fill(c, x, y, w, t, col); draw_fill(c, x, y + h - t, w, t, col);
    draw_fill(c, x, y, t, h, col); draw_fill(c, x + w - t, y, t, h, col);
}

/* The little minimise / maximise / close boxes of the title bars. */
static void win_buttons(Canvas *c, int xr, int y)
{
    for (int i = 0; i < 3; i++) {
        int x = xr - (3 - i) * 22;
        draw_fill(c, x, y, 18, 18, C_CREAM); frame(c, x, y, 18, 18, 2, C_INK);
        if (i == 0) draw_fill(c, x + 5, y + 11, 8, 2, C_INK);
        else if (i == 1) frame(c, x + 5, y + 5, 8, 8, 2, C_INK);
        else for (int k = 0; k < 8; k++) { draw_fill(c, x + 5 + k, y + 5 + k, 2, 2, C_INK); draw_fill(c, x + 11 - k, y + 5 + k, 2, 2, C_INK); }
    }
}

/* A window: ink border, orange title bar, cream body. Returns the y where the body starts. */
static int window(Canvas *c, int x, int y, int w, int h, const char *title, bool buttons)
{
    draw_blend_rect(c, x + 6, y + 6, w, h, C_INK, 90);                 /* hard pixel shadow */
    draw_fill(c, x, y, w, h, C_CREAM);
    frame(c, x, y, w, h, 3, C_INK);
    draw_fill(c, x + 3, y + 3, w - 6, 30, C_ORANGE);
    draw_fill(c, x + 3, y + 33, w - 6, 3, C_INK);
    if (title) text_clip(c, F_UI, x + 14, y + 7, title, C_PAPER, w - 28 - (buttons ? 70 : 0));
    if (buttons) win_buttons(c, x + w - 8, y + 9);
    return y + 36;
}

/* A button label like the ones printed on the Miyoo: ink square with cream letters. */
static int key_chip(Canvas *c, int x, int y, const char *k)
{
    int w = text_w(F_SM, k) + 12; if (w < 24) w = 24;
    draw_fill(c, x, y, w, 24, C_INK);
    text(c, F_SM, x + (w - text_w(F_SM, k)) / 2, y + 2, k, C_PAPER);
    return w;
}

static void hint_row(Canvas *c, int x, int y, const char *const *h, int n, uint16_t col)
{
    for (int i = 0; i + 1 < n; i += 2) {
        x += key_chip(c, x, y, h[i]) + 7;
        x = text(c, F_SM, x, y + 2, h[i + 1], col) + 16;
    }
}

/* Segmented pixel progress bar. */
static void seg_bar(Canvas *c, int x, int y, int w, int h, double frac, bool rtl)
{
    draw_fill(c, x, y, w, h, C_PAPER); frame(c, x, y, w, h, 2, C_INK);
    int inner = w - 8, n = inner / 8, fill = (int)(n * frac + 0.5);
    for (int i = 0; i < fill; i++) {
        int k = rtl ? n - 1 - i : i;
        draw_fill(c, x + 4 + k * 8, y + 4, 6, h - 8, C_ORANGE);
    }
}

static void blit_565(Canvas *c, const uint16_t *px, int w, int h, int x, int y)
{
    for (int j = 0; j < h; j++) {
        int py = y + j; if (py < 0 || py >= c->h) continue;
        int x0 = x < 0 ? -x : 0, x1 = x + w > c->w ? c->w - x : w;
        if (x1 > x0) memcpy(c->px + py * c->w + x + x0, px + j * w + x0, (x1 - x0) * 2);
    }
}

static inline uint16_t avg565(uint16_t a, uint16_t b) { return (uint16_t)(((a ^ b) & 0xF7DE) >> 1) + (a & b); }

/* Scaled copy of the source rectangle (sx,sy,sw,sh) of an image into (dx,dy,dw,dh). Shrinking averages 2x2. */
static void blit_scaled(Canvas *c, const uint16_t *src, int stride, int srch, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh)
{
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    bool shrink = sw > dw * 3 / 2;
    for (int j = 0; j < dh; j++) {
        int py = dy + j; if (py < 0 || py >= c->h) continue;
        int yy = sy + (int)((j + 0.5) * sh / dh); if (yy >= srch) yy = srch - 1;
        int yy2 = yy + 1 < srch ? yy + 1 : yy;
        const uint16_t *r1 = src + (size_t)yy * stride, *r2 = src + (size_t)yy2 * stride;
        uint16_t *d = c->px + py * c->w;
        for (int i = 0; i < dw; i++) {
            int px = dx + i; if (px < 0 || px >= c->w) continue;
            int xx = sx + (int)((i + 0.5) * sw / dw);
            if (shrink) { int x2 = xx + 1 < stride ? xx + 1 : xx; d[px] = avg565(avg565(r1[xx], r1[x2]), avg565(r2[xx], r2[x2])); }
            else d[px] = r1[xx];
        }
    }
}

/* ---------------------------------------------------------------- books on the shelf */
static uint16_t hue_color(const char *s)
{
    static const uint8_t pal[][3] = { { 238, 92, 44 }, { 32, 80, 164 }, { 250, 202, 72 }, { 60, 150, 96 }, { 150, 70, 150 } };
    unsigned h = 7; while (*s) h = h * 31 + (unsigned char)*s++;
    const uint8_t *p = pal[h % 5];
    return rgb565(p[0], p[1], p[2]);
}

/* A closed book: pages peeking out on the right, a darker spine, a shine stripe and a hard shadow. */
static void draw_book(Canvas *c, int x, int y, int w, int h, const Thumb *th, const char *title, int kind, bool focus)
{
    uint16_t base = hue_color(title);
    if (kind == K_FOLDER) {   /* a little stack: two more books behind */
        draw_blend_rect(c, x + 2, y - 10, w, h, C_INK, 60);
        draw_fill(c, x - 10, y - 12, w, h, C_BLUE); frame(c, x - 10, y - 12, w, h, 3, C_INK);
        draw_fill(c, x - 5, y - 6, w, h, C_ORANGE); frame(c, x - 5, y - 6, w, h, 3, C_INK);
    }
    draw_blend_rect(c, x + 8, y + 8, w + 6, h, C_INK, 110);
    /* page block */
    draw_fill(c, x + 4, y + 4, w + 4, h - 6, C_PAPER); frame(c, x + 4, y + 4, w + 4, h - 6, 2, C_INK);
    for (int k = y + 9; k < y + h - 6; k += 4) draw_fill(c, x + w + 1, k, 5, 1, C_SHADE);
    /* cover */
    if (th && th->state == 1 && th->px) {
        /* fill the cover, cropping the picture's longer side */
        double ar = (double)w / h, tar = (double)th->w / th->h;
        int sx = 0, sy = 0, sw = th->w, sh = th->h;
        if (tar > ar) { sw = (int)(th->h * ar); sx = (th->w - sw) / 2; } else { sh = (int)(th->w / ar); sy = (th->h - sh) / 2; }
        blit_scaled(c, th->px, th->w, th->h, sx, sy, sw, sh, x, y, w, h);
    } else {
        draw_fill(c, x, y, w, h, base);
        /* a friendly face and the title, like a booklet */
        int ex = x + w / 2, ey = y + h / 4;
        draw_fill(c, ex - w / 6, ey, w / 18 + 2, h / 12, C_INK); draw_fill(c, ex + w / 6 - w / 18, ey, w / 18 + 2, h / 12, C_INK);
        for (int k = -w / 8; k <= w / 8; k++) { int dy = (k * k) / (w / 6 + 1); draw_fill(c, ex + k, ey + h / 8 + w / 10 - dy / 2 + dy, 3, 3, C_INK); }
        const Font *f = w > 120 ? F_UI : F_SM;
        char line[64]; const char *p = title; int ly = y + h / 2;
        while (*p && ly < y + h - f->line_h) {
            int n = 0, last_space = -1;
            while (p[n] && n < 60) { char tmp[64]; memcpy(tmp, p, n + 1); tmp[n + 1] = 0; if (text_w(f, tmp) > w - 24) break; if (p[n] == ' ') last_space = n; n++; }
            if (p[n] && last_space > 0) n = last_space;
            memcpy(line, p, n); line[n] = 0;
            text_center(c, f, x + w / 2 + 4, ly, line, C_INK);
            p += n; while (*p == ' ') p++;
            ly += f->line_h;
        }
    }
    draw_blend_rect(c, x, y, 10, h, C_INK, 90);                       /* spine */
    draw_fill(c, x + 10, y, 2, h, C_INK);
    for (int j = 0; j < h; j++) {                                      /* shine */
        int sx = x + w * 55 / 100 - j * w / (2 * h);
        draw_blend_rect(c, sx, y + j, w / 9, 1, C_WHITE, 46);
    }
    frame(c, x, y, w, h, 3, C_INK);
    if (kind == K_CONTINUE) {                                          /* bookmark ribbon */
        int rx = x + w - 30;
        draw_fill(c, rx, y - 6, 18, h / 4, C_ORANGE); frame(c, rx, y - 6, 18, h / 4, 2, C_INK);
        for (int k = 0; k < 9; k++) draw_fill(c, rx + 2 + k, y - 6 + h / 4 - 2 - (9 - k), 1, 9 - k + 2, k % 2 ? C_INK : C_CREAM);
    }
    if (!focus) draw_blend_rect(c, x - 12, y - 14, w + 30, h + 30, C_CREAM, 110);
}

static void entry_status(const Entry *e, char *out, size_t n, double *frac, bool *manga)
{
    *frac = -1; *manga = false;
    if (e->kind == K_FOLDER) { snprintf(out, n, "Folder - %d item%s", e->nitems, e->nitems == 1 ? "" : "s"); return; }
    Prog *p = prog_find(e->path);
    const char *fmt = e->kind == BOOK_ZIP ? "CBZ" : e->kind == BOOK_RAR ? "CBR" : "Pictures";
    if (p) *manga = p->rtl == 1;
    if (!p || p->rtl < 0) *manga = strcasestr(e->path, "manga") != NULL;
    if (p && p->npages > 0 && p->t) {
        if (p->page >= p->npages - 1) { snprintf(out, n, "Finished - %d pages", p->npages); *frac = 1; }
        else { snprintf(out, n, "%sPage %d of %d", e->kind == K_CONTINUE ? "Continue - " : "", p->page + 1, p->npages); *frac = (p->page + 1.0) / p->npages; }
    } else {
        cache_lock(); Thumb *th = cache_thumb(e->path); int np = th && th->state == 1 ? th->npages : 0; cache_unlock();
        if (np) snprintf(out, n, "New - %d pages - %s", np, fmt); else snprintf(out, n, "New - %s", fmt);
    }
}

#define SHELF_Y 300
#define COVER_W 160
#define COVER_H 232

/* Where a shelf item is drawn: d = distance from the selection (can be fractional while sliding). */
static void shelf_rect(double d, int *x, int *y, int *w, int *h)
{
    double a = fabs(d); if (a > 2.2) a = 2.2;
    double s = 1.0 - a * 0.25;
    *w = (int)(COVER_W * s); *h = (int)(COVER_H * s);
    double cx = 320 + (d < 0 ? -1 : 1) * (a < 1 ? a * 172 : 172 + (a - 1) * 118);
    *x = (int)(cx - *w / 2.0); *y = SHELF_Y - *h;
}

static void draw_top_bar(Canvas *c, const char *title, const char *right)
{
    draw_fill(c, 10, 10, 620, 36, C_ORANGE); frame(c, 10, 10, 620, 36, 3, C_INK);
    /* logo: three tiny panels */
    draw_fill(c, 22, 18, 8, 20, C_YELLOW); frame(c, 22, 18, 8, 20, 2, C_INK);
    draw_fill(c, 32, 18, 10, 9, C_PAPER); frame(c, 32, 18, 10, 9, 2, C_INK);
    draw_fill(c, 32, 29, 10, 9, C_BLUE); frame(c, 32, 29, 10, 9, 2, C_INK);
    int x = text(c, F_UI, 52, 15, title, C_PAPER);
    if (right && right[0]) text_clip(c, F_SM, x + 14, 18, right, C_INK, 470 - x);
    win_buttons(c, 622, 19);
}

static void draw_library(Library *L, Canvas *c)
{
    draw_fill(c, 0, 0, c->w, c->h, C_CREAM);
    for (int y = 60; y < SHELF_Y + 10; y += 12) for (int x = (y / 12) % 2 * 6; x < c->w; x += 12) draw_fill(c, x, y, 2, 2, C_SHADE);
    char crumb[300] = "";
    if (strcmp(L->dir, S.root)) snprintf(crumb, sizeof crumb, "/ %s", L->dir + (strncmp(L->dir, S.root, strlen(S.root)) ? 0 : strlen(S.root) + 1));
    draw_top_bar(c, "PANELS", crumb);

    /* shelf plank */
    draw_fill(c, 0, SHELF_Y + 2, c->w, 4, C_INK);
    draw_fill(c, 0, SHELF_Y + 6, c->w, 10, C_BLUE);
    draw_fill(c, 0, SHELF_Y + 16, c->w, 3, C_INK);

    if (L->n == 0) {
        int y = window(c, 120, 90, 400, 180, "EMPTY SHELF", true);
        text_center(c, F_BIG, 320, y + 18, "No comics yet", C_INK);
        text_center(c, F_SM, 320, y + 70, "Copy CBZ, CBR or folders of pictures", C_INK);
        text_center(c, F_SM, 320, y + 94, "to the Comics folder on the SD card.", C_INK);
        int wy = window(c, 10, 334, 620, 136, "COMICS", false);
        const char *h[] = { "B", "Back", "MENU", "Quit" };
        hint_row(c, 24, wy + 58, h, 4, C_INK);
        return;
    }
    /* books, far ones first */
    int order[7] = { -3, 3, -2, 2, -1, 1, 0 };
    int base = (int)floor(L->pos + 0.5);
    cache_lock();
    for (int k = 0; k < 7; k++) {
        int i = base + order[k];
        if (i < 0 || i >= L->n) continue;
        double d = i - L->pos;
        if (fabs(d) > 2.6) continue;
        int x, y, w, h; shelf_rect(d, &x, &y, &w, &h);
        Entry *e = &L->e[i];
        Thumb *th = e->cover ? cache_thumb(e->cover) : NULL;
        draw_book(c, x, y, w, h, th, e->name, e->kind, fabs(d) < 0.5);
    }
    cache_unlock();
    /* selection marker on the shelf */
    for (int k = 0; k < 7; k++) draw_fill(c, 320 - 7 + k, SHELF_Y + 22 + k, 14 - 2 * k, 1, C_INK);

    Entry *e = &L->e[L->sel];
    char title[300];
    snprintf(title, sizeof title, "%s", e->kind == K_CONTINUE ? "CONTINUE READING" : e->kind == K_FOLDER ? "FOLDER" : "BOOK");
    int wy = window(c, 10, 334, 620, 136, title, true);
    char st[160]; double frac; bool manga;
    entry_status(e, st, sizeof st, &frac, &manga);
    text_clip(c, F_UI, 24, wy + 8, e->name, C_INK, manga ? 470 : 590);
    if (manga) { int mw = text_w(F_SM, "MANGA") + 14; draw_fill(c, 616 - mw, wy + 9, mw, 22, C_ORANGE); frame(c, 616 - mw, wy + 9, mw, 22, 2, C_INK); text(c, F_SM, 623 - mw, wy + 9, "MANGA", C_PAPER); }
    int sx = text(c, F_SM, 24, wy + 36, st, frac >= 1 ? C_GREEN : C_DIM);
    if (frac >= 0 && frac < 1) seg_bar(c, sx + 14, wy + 38, 616 - sx - 14 > 260 ? 260 : 616 - sx - 14, 18, frac, false);
    char pos[32]; snprintf(pos, sizeof pos, "%d / %d", L->sel + 1, L->n);
    text_right(c, F_SM, 616, wy + 36, pos, C_DIM);
    const char *h[] = { "<>", "Browse", "A", "Open", "B", "Back", "Y", S.sort ? "Recent" : "A-Z", "MENU", "Quit" };
    hint_row(c, 24, wy + 66, h, 10, C_INK);
    if (L->msg[0]) {
        int w = text_w(F_UI, L->msg) + 40;
        int y = window(c, (640 - w) / 2, 120, w, 80, "OOPS", false);
        text_center(c, F_UI, 320, y + 10, L->msg, C_INK);
    }
}

/* ---------------------------------------------------------------- reader drawing */
static void draw_help(Canvas *c)
{
    draw_blend_rect(c, 0, 0, c->w, c->h, C_INK, 140);
    bool narrow = c->w < 600;
    int w = c->w - 40, h = c->h - 40, x = 20, y = 20;
    int by = window(c, x, y, w, h, "CONTROLS", true);
    static const char *rows[][2] = {
        { "< >", "Turn page" }, { "^ v", "Scroll" }, { "A", "Next screen / page" }, { "B", "Close book" },
        { "X", "View: width, page, book" }, { "Y", "Manga: right to left" }, { "L1 R1", "Zoom" }, { "L2 R2", "Previous / next book" },
        { "SELECT", "Controls bar" }, { "START", "Settings" }, { "MENU", "Quit" },
    };
    int n = sizeof rows / sizeof rows[0];
    int col2 = narrow ? 120 : 130, rowh = narrow ? 46 : 33;
    for (int i = 0; i < n; i++) {
        int ry = by + 12 + i * rowh;
        key_chip(c, x + 16, ry, rows[i][0]);
        text_clip(c, F_SM, x + col2, ry + 2, rows[i][1], C_INK, w - col2 - 16);
    }
}

static void draw_menu(Reader *R, Canvas *c)
{
    draw_blend_rect(c, 0, 0, c->w, c->h, C_INK, 120);
    int w = c->w < 600 ? c->w - 24 : 460, rowh = 40, h = 36 + 14 + M_N * rowh + 10;
    int x = (c->w - w) / 2, y = (c->h - h) / 2;
    int by = window(c, x, y, w, h, "SETTINGS", true);
    for (int i = 0; i < M_N; i++) {
        int ry = by + 10 + i * rowh;
        bool sel = i == R->menu_sel;
        if (sel) { draw_fill(c, x + 10, ry, w - 20, rowh - 4, C_INK); }
        text(c, F_UI, x + 22, ry + 6, menu_label[i], sel ? C_PAPER : C_INK);
        char v[64]; menu_value(R, i, v, sizeof v);
        if (v[0]) {
            int vx = x + w - 34 - text_w(F_UI, v);
            text(c, F_UI, vx, ry + 6, v, sel ? C_YELLOW : C_ORANGE_D);
            if (sel) { text(c, F_UI, vx - 18, ry + 6, "<", C_YELLOW); text(c, F_UI, x + w - 28, ry + 6, ">", C_YELLOW); }
        }
    }
}

/* One page of the open book, squeezed sideways between dx0 and dx1 (for page turns). */
static void draw_book_page(Canvas *c, int page, int bx, int by, int bw, int bh, int dx0, int dx1, int shade)
{
    if (dx1 - dx0 < 1) return;
    int px0 = bx - 7, pw = bw + 14;          /* paper is a bit wider than the picture box */
    int sx0 = dx0 + (px0 - bx) * (dx1 - dx0) / bw, sx1 = dx1 + (px0 + pw - bx - bw) * (dx1 - dx0) / bw;
    draw_fill(c, sx0, by - 10, sx1 - sx0, bh + 20, C_PAPER);
    if (page >= 0) {
        Slot *s = cache_slot(page);
        if (s && s->state == 1 && s->view) {
            int ox = (bw - s->vw) / 2, oy = (bh - s->vh) / 2;
            int w = dx1 - dx0;
            for (int y = 0; y < s->vh; y++) {
                int py = by + oy + y; if (py < 0 || py >= c->h) continue;
                const uint16_t *src = s->view + (size_t)y * s->vw; uint16_t *d = c->px + py * c->w;
                if (w == bw) { int x0 = bx + ox; if (x0 >= 0 && x0 + s->vw <= c->w) memcpy(d + x0, src, s->vw * 2); continue; }
                for (int i = 0; i < w; i++) {
                    int u = i * bw / w - ox;
                    if (u >= 0 && u < s->vw) { int px = dx0 + i; if (px >= 0 && px < c->w) d[px] = src[u]; }
                }
            }
        } else {
            int cx = (dx0 + dx1) / 2;
            if (dx1 - dx0 > 60) { char m[32]; snprintf(m, sizeof m, "%d", page + 1); text_center(c, F_BIG, cx, by + bh / 2 - 20, m, C_SHADE); }
        }
    }
    if (shade) draw_blend_rect(c, sx0, by - 10, sx1 - sx0, bh + 20, C_INK, shade);
}

#define BOOK_LX 37
#define BOOK_RX (BOOK_LX + BOOK_SW + BOOK_GAP)
#define BOOK_TOP 36
#define SPINE_X (BOOK_LX + BOOK_SW + BOOK_GAP / 2)

static void draw_spread(Canvas *c, const Reader *R, int a, int which /* 1 left, 2 right, 3 both */)
{
    int l, r, w, n; spread_pages(R, a, &l, &r, &w, &n);
    if (w >= 0) {   /* one wide picture over both pages */
        if (which != 3) {
            Slot *s = cache_slot(w);
            if (s && s->state == 1 && s->view) {
                int full = 2 * BOOK_SW + BOOK_GAP, ox = (full - s->vw) / 2, oy = (BOOK_SH - s->vh) / 2;
                int x0 = which == 1 ? BOOK_LX - 7 : SPINE_X, x1 = which == 1 ? SPINE_X : BOOK_RX + BOOK_SW + 7;
                draw_fill(c, x0, BOOK_TOP - 10, x1 - x0, BOOK_SH + 20, C_PAPER);
                for (int y = 0; y < s->vh; y++) {
                    int py = BOOK_TOP + oy + y;
                    for (int px = x0; px < x1; px++) { int u = px - BOOK_LX - ox; if (u >= 0 && u < s->vw) c->px[py * c->w + px] = s->view[(size_t)y * s->vw + u]; }
                }
                return;
            }
        }
        draw_fill(c, BOOK_LX - 7, BOOK_TOP - 10, 2 * BOOK_SW + BOOK_GAP + 14, BOOK_SH + 20, C_PAPER);
        Slot *s = cache_slot(w);
        if (s && s->state == 1 && s->view) {
            int full = 2 * BOOK_SW + BOOK_GAP;
            blit_565(c, s->view, s->vw, s->vh, BOOK_LX + (full - s->vw) / 2, BOOK_TOP + (BOOK_SH - s->vh) / 2);
        }
        return;
    }
    if (which & 1) {
        if (l < 0 && a == 0 && !R->rtl) {   /* inside of the front board */
            draw_fill(c, BOOK_LX - 7, BOOK_TOP - 10, BOOK_SW + 14, BOOK_SH + 20, C_SHADE);
            text_center(c, F_SM, BOOK_LX + BOOK_SW / 2, BOOK_TOP + BOOK_SH - 30, "PANELS", C_DIM);
        } else draw_book_page(c, l, BOOK_LX, BOOK_TOP, BOOK_SW, BOOK_SH, BOOK_LX, BOOK_LX + BOOK_SW, 0);
    }
    if (which & 2) {
        if (r < 0 && a == 0 && R->rtl) {
            draw_fill(c, BOOK_RX - 7, BOOK_TOP - 10, BOOK_SW + 14, BOOK_SH + 20, C_SHADE);
            text_center(c, F_SM, BOOK_RX + BOOK_SW / 2, BOOK_TOP + BOOK_SH - 30, "PANELS", C_DIM);
        } else draw_book_page(c, r, BOOK_RX, BOOK_TOP, BOOK_SW, BOOK_SH, BOOK_RX, BOOK_RX + BOOK_SW, 0);
    }
}

static void draw_book_frame(Canvas *c)
{
    draw_fill(c, 0, 0, c->w, c->h, C_CREAM);
    for (int y = 6; y < c->h; y += 12) for (int x = (y / 12) % 2 * 6; x < c->w; x += 12) draw_fill(c, x, y, 2, 2, C_SHADE);
    /* boards */
    int bx = BOOK_LX - 19, by = BOOK_TOP - 22, bw = 2 * BOOK_SW + BOOK_GAP + 38, bh = BOOK_SH + 44;
    draw_blend_rect(c, bx + 8, by + 8, bw, bh, C_INK, 110);
    draw_fill(c, bx, by, bw, bh, C_ORANGE); frame(c, bx, by, bw, bh, 3, C_INK);
    /* page stacks peeking under the pages */
    for (int k = 0; k < 3; k++) {
        draw_fill(c, BOOK_LX - 11 + k * 2, BOOK_TOP - 12 + k, 4, BOOK_SH + 24 - 2 * k, k % 2 ? C_SHADE : C_PAPER);
        draw_fill(c, BOOK_RX + BOOK_SW + 7 + (2 - k) * 2, BOOK_TOP - 12 + k, 4, BOOK_SH + 24 - 2 * k, k % 2 ? C_SHADE : C_PAPER);
    }
    frame(c, BOOK_LX - 12, BOOK_TOP - 13, 2 * BOOK_SW + BOOK_GAP + 24, BOOK_SH + 26, 2, C_INK);
}

static void draw_spine(Canvas *c)
{
    for (int k = -10; k <= 10; k++) {
        int a = 90 - abs(k) * 8; if (a < 0) a = 0;
        draw_blend_rect(c, SPINE_X + k, BOOK_TOP - 10, 1, BOOK_SH + 20, C_INK, a);
    }
    draw_fill(c, SPINE_X - 1, BOOK_TOP - 11, 2, BOOK_SH + 22, C_INK);
}

static void draw_book_view(Reader *R, Canvas *c, double t)
{
    draw_book_frame(c);
    double ft = R->flip_t0 > 0 ? (t - R->flip_t0) / FLIP_TIME : 1;
    if (ft >= 1) { R->flip_t0 = 0; draw_spread(c, R, R->page, 3); draw_spine(c); return; }
    /* page turn: the leaving page folds onto the spine, then the new page unfolds from it */
    bool lead_right = (R->flip_dir > 0) != R->rtl;   /* side the turning page leaves from */
    int from = R->flip_from, to = R->page;
    draw_spread(c, R, lead_right ? to : from, 1);
    draw_spread(c, R, lead_right ? from : to, 2);
    double e = ft * ft * (3 - 2 * ft);
    double cs = cos(e * M_PI);
    int lf, rf, wf, nf, lt, rt, wt, nt;
    spread_pages(R, from, &lf, &rf, &wf, &nf); spread_pages(R, to, &lt, &rt, &wt, &nt);
    if (cs > 0) {   /* first half: old page folding */
        int pg = lead_right ? (wf >= 0 ? wf : rf) : (wf >= 0 ? wf : lf);
        int sh = (int)((1 - cs) * 120);
        if (lead_right) {
            draw_spread(c, R, to, 2);
            draw_book_page(c, wf >= 0 ? -1 : pg, BOOK_RX, BOOK_TOP, BOOK_SW, BOOK_SH, SPINE_X, SPINE_X + (int)(BOOK_SW * cs), sh);
        } else {
            draw_spread(c, R, to, 1);
            draw_book_page(c, wf >= 0 ? -1 : pg, BOOK_LX, BOOK_TOP, BOOK_SW, BOOK_SH, SPINE_X - (int)(BOOK_SW * cs), SPINE_X, sh);
        }
    } else {        /* second half: new page opening on the other side */
        double k = -cs; int sh = (int)((1 - k) * 120);
        if (lead_right) {
            draw_spread(c, R, to, 2);
            int pg = wt >= 0 ? -1 : lt;
            draw_book_page(c, pg, BOOK_LX, BOOK_TOP, BOOK_SW, BOOK_SH, SPINE_X - (int)(BOOK_SW * k), SPINE_X, sh);
        } else {
            draw_spread(c, R, to, 1);
            int pg = wt >= 0 ? -1 : rt;
            draw_book_page(c, pg, BOOK_RX, BOOK_TOP, BOOK_SW, BOOK_SH, SPINE_X, SPINE_X + (int)(BOOK_SW * k), sh);
        }
    }
    draw_spine(c);
}

/* Opening: the book flies from the shelf to the middle, then the cover swings open on its spine. */
static bool draw_opening(Reader *R, Canvas *c, double t)
{
    double u = (t - R->open_t0) / OPEN_TIME;
    if (u >= 1 || !R->cover) return false;
    draw_book_frame(c);
    draw_fill(c, 0, 0, c->w, c->h, C_CREAM);
    for (int y = 6; y < c->h; y += 12) for (int x = (y / 12) % 2 * 6; x < c->w; x += 12) draw_fill(c, x, y, 2, 2, C_SHADE);
    double m = u < 0.45 ? u / 0.45 : 1; m = m * m * (3 - 2 * m);
    /* closed book target: the right half of the open book */
    int tx = BOOK_RX - 7, ty = BOOK_TOP - 10, tw = BOOK_SW + 14, th = BOOK_SH + 20;
    if (R->rtl) tx = BOOK_LX - 7;
    int x = (int)(R->from_x + (tx - R->from_x) * m), y = (int)(R->from_y + (ty - R->from_y) * m);
    int w = (int)(R->from_w + (tw - R->from_w) * m), h = (int)(R->from_h + (th - R->from_h) * m);
    double o = u < 0.45 ? 0 : (u - 0.45) / 0.55; o = o * o * (3 - 2 * o);
    if (o > 0) {
        /* boards and the first page appear under the cover */
        int bx = BOOK_LX - 19, by = BOOK_TOP - 22, bw = 2 * BOOK_SW + BOOK_GAP + 38, bh = BOOK_SH + 44;
        draw_blend_rect(c, bx + 8, by + 8, bw, bh, C_INK, 110);
        draw_fill(c, bx, by, bw, bh, C_ORANGE); frame(c, bx, by, bw, bh, 3, C_INK);
        cache_lock();
        Slot *s = cache_slot(R->page);
        int px = R->rtl ? BOOK_LX : BOOK_RX;
        draw_fill(c, px - 7, BOOK_TOP - 10, BOOK_SW + 14, BOOK_SH + 20, C_PAPER);
        if (s && s->state == 1 && s->view) {
            /* the page, shrunk to fit the right-hand page of the book (the top of it when it scrolls) */
            int sh = s->vh, sw = s->vw;
            if ((double)sh / sw > (double)BOOK_SH / BOOK_SW * 1.6) sh = (int)(sw * (double)BOOK_SH / BOOK_SW * 1.6);
            double k = fmin((double)BOOK_SW / sw, (double)BOOK_SH / sh);
            int dw = (int)(sw * k), dh = (int)(sh * k);
            blit_scaled(c, s->view, s->vw, s->vh, 0, 0, sw, sh, px + (BOOK_SW - dw) / 2, BOOK_TOP + (BOOK_SH - dh) / 2, dw, dh);
        }
        cache_unlock();
        double cs = cos(o * M_PI);
        int hinge = R->rtl ? tx + tw : tx;      /* the spine side of the cover */
        if (cs > 0) {
            int cw = (int)(tw * cs);
            int cx0 = R->rtl ? hinge - cw : hinge;
            blit_scaled(c, R->cover, R->cover_w, R->cover_h, 0, 0, R->cover_w, R->cover_h, cx0, ty, cw, th);
            draw_blend_rect(c, cx0, ty, cw, th, C_INK, (int)((1 - cs) * 140));
            frame(c, cx0, ty, cw > 3 ? cw : 3, th, 3, C_INK);
        } else {
            int cw = (int)(tw * -cs);
            int cx0 = R->rtl ? hinge : hinge - cw;
            draw_fill(c, cx0, ty, cw, th, C_SHADE);
            draw_blend_rect(c, cx0, ty, cw, th, C_INK, (int)((1 + cs) * 120));
            frame(c, cx0, ty, cw > 3 ? cw : 3, th, 3, C_INK);
        }
        draw_spine(c);
    } else {
        draw_blend_rect(c, x + 8, y + 8, w, h, C_INK, 110);
        blit_scaled(c, R->cover, R->cover_w, R->cover_h, 0, 0, R->cover_w, R->cover_h, x, y, w, h);
        draw_blend_rect(c, x, y, 10, h, C_INK, 90);
        frame(c, x, y, w, h, 3, C_INK);
    }
    return true;
}

static void draw_arrow(Canvas *c, int cx, int cy, int dir)
{
    draw_circle(c, cx, cy, 22, C_INK);
    for (int k = 0; k < 11; k++) draw_fill(c, cx - dir * (k - 5) - (dir < 0 ? 1 : 0), cy - k, 3, 2 * k + 1, C_PAPER);
}

static void draw_reader(Reader *R, Canvas *c, double t)
{
    char buf[200];
    if (draw_opening(R, c, t)) return;
    bool book = S.fit == FIT_BOOK;
    if (book) {
        cache_lock(); draw_book_view(R, c, t); cache_unlock();
    } else {
        draw_fill(c, 0, 0, c->w, c->h, C_INK);
        cache_lock();
        Slot *s = cache_slot(R->page);
        if (s && s->state == 1 && s->view) {
            if (s->vw != R->vw || s->vh != R->vh || R->enter >= 0) place(R, s->vw, s->vh);
            int x0 = (int)floor(R->ox + 0.5), y0 = (int)floor(R->oy + 0.5);
            for (int y = 0; y < c->h; y++) {
                int sy = y0 + y; if (sy < 0 || sy >= s->vh) continue;
                int dx = 0, sx = x0, n = c->w;
                if (sx < 0) { dx = -sx; n -= dx; sx = 0; }
                if (sx + n > s->vw) n = s->vw - sx;
                if (n > 0) memcpy(c->px + y * c->w + dx, s->view + (size_t)sy * s->vw + sx, n * 2);
            }
            if (s->vh > c->h + 8) {   /* how far down the page we are */
                int track = c->h - 16, th = track * c->h / s->vh, ty = 8 + (int)((track - th) * (R->oy / (s->vh - c->h)));
                draw_fill(c, c->w - 8, ty, 5, th, C_ORANGE); frame(c, c->w - 9, ty - 1, 7, th + 2, 1, C_INK);
            }
        } else if (s && s->state == 2) {
            char m[64]; snprintf(m, sizeof m, "Can't show page %d", R->page + 1);
            int y = window(c, 40, c->h / 2 - 70, c->w - 80, 130, "OOPS", true);
            text_center(c, F_UI, c->w / 2, y + 16, m, C_INK);
            text_center(c, F_SM, c->w / 2, y + 50, s->err, C_DIM);
        } else {
            char m[64]; snprintf(m, sizeof m, "Loading page %d", R->page + 1);
            text_center(c, F_UI, c->w / 2, c->h / 2 - 26, m, C_CREAM);
            for (int i = 0; i < 3; i++) draw_fill(c, c->w / 2 - 26 + i * 20, c->h / 2 + 12, 12, 12, i == (int)(t * 6) % 3 ? C_ORANGE : C_DIM);
        }
        cache_unlock();
    }

    bool hud = R->hud || t < R->hud_until;
    if (hud && !R->menu && !R->help && !R->end_card) {
        /* title bar */
        draw_fill(c, 0, 0, c->w, 34, C_ORANGE); draw_fill(c, 0, 34, c->w, 3, C_INK);
        if (book) { int l, r, w, n; spread_pages(R, R->page, &l, &r, &w, &n); if (n == 2) snprintf(buf, sizeof buf, "%d-%d / %d", R->page + 1, R->page + 2, R->npages); else snprintf(buf, sizeof buf, "%d / %d", R->page + 1, R->npages); }
        else snprintf(buf, sizeof buf, "%d / %d", R->page + 1, R->npages);
        int pw = text_w(F_UI, buf);
        text_clip(c, F_UI, 12, 6, R->title, C_PAPER, c->w - pw - 50 - (R->rtl ? 80 : 0));
        text_right(c, F_UI, c->w - 12, 6, buf, C_INK);
        if (R->rtl) { int mw = text_w(F_SM, "MANGA") + 12; int mx = c->w - 24 - pw - mw; draw_fill(c, mx, 6, mw, 22, C_INK); text(c, F_SM, mx + 6, 6, "MANGA", C_YELLOW); }
        /* side arrows */
        draw_arrow(c, 30, c->h / 2, -1);
        draw_arrow(c, c->w - 30, c->h / 2, 1);
        /* bottom bar */
        int by = c->h - 46;
        draw_fill(c, 0, by, c->w, 46, C_CREAM); draw_fill(c, 0, by, c->w, 3, C_INK);
        double frac = R->npages > 1 ? (double)R->page / (R->npages - 1) : 1;
        if (c->w >= 600) {
            const char *h[] = { "<", R->rtl ? "Next" : "Prev", ">", R->rtl ? "Prev" : "Next", "X", book ? "Book" : S.fit == FIT_WIDTH ? "Width" : "Page", "B", "Close" };
            hint_row(c, 12, by + 12, h, 8, C_INK);
            seg_bar(c, c->w - 150, by + 14, 138, 20, frac, R->rtl);
        } else {
            const char *h[] = { "A", "Next", "X", "View", "B", "Close" };
            hint_row(c, 12, by + 12, h, 6, C_INK);
        }
    } else if (t < R->pagenum_until && !book) {
        snprintf(buf, sizeof buf, "%d / %d", R->page + 1, R->npages);
        int w = text_w(F_SM, buf) + 16;
        draw_fill(c, c->w - w - 10, c->h - 34, w, 24, C_CREAM); frame(c, c->w - w - 10, c->h - 34, w, 24, 2, C_INK);
        text(c, F_SM, c->w - w - 2, c->h - 33, buf, C_INK);
    }
    if (R->end_card) {
        draw_blend_rect(c, 0, 0, c->w, c->h, C_INK, 120);
        int w = c->w - 60, h = R->next_path[0] ? 230 : 180, x = 30, y = (c->h - h) / 2;
        int by = window(c, x, y, w, h, "THE END", true);
        text_center(c, F_SM, c->w / 2, by + 12, "You finished", C_DIM);
        if (text_w(F_BIG, R->title) > w - 30) text_clip(c, F_BIG, x + 15, by + 34, R->title, C_INK, w - 30);
        else text_center(c, F_BIG, c->w / 2, by + 34, R->title, C_INK);
        if (R->next_path[0]) {
            draw_fill(c, x + 16, by + 90, w - 32, 76, C_PAPER); frame(c, x + 16, by + 90, w - 32, 76, 2, C_INK);
            int kx = x + 28; kx += key_chip(c, kx, by + 100, "A") + 8; text(c, F_SM, kx, by + 102, "Read next", C_ORANGE_D);
            int bx2 = x + w - 28 - text_w(F_SM, "Stay") - 32; bx2 += key_chip(c, bx2, by + 100, "B") + 8; text(c, F_SM, bx2, by + 102, "Stay", C_DIM);
            text_clip(c, F_UI, x + 28, by + 132, R->next_title, C_INK, w - 56);
        } else {
            int kx = c->w / 2 - 80; kx += key_chip(c, kx, by + 100, "B") + 8; text(c, F_SM, kx, by + 102, "Back to the shelf", C_INK);
        }
    }
    if (R->menu) draw_menu(R, c);
    if (R->help) draw_help(c);
    if (t < R->toast_until) {
        int w = text_w(F_UI, R->toast) + 40; if (w < 160) w = 160;
        int ty = hud ? 48 : 16;
        draw_blend_rect(c, (c->w - w) / 2 + 5, ty + 5, w, 40, C_INK, 90);
        draw_fill(c, (c->w - w) / 2, ty, w, 40, C_CREAM); frame(c, (c->w - w) / 2, ty, w, 40, 3, C_INK);
        draw_fill(c, (c->w - w) / 2 + 3, ty + 3, 8, 34, C_ORANGE);
        text_center(c, F_UI, c->w / 2 + 4, ty + 8, R->toast, C_INK);
    }
}

/* ---------------------------------------------------------------- test script (desktop only) */
typedef struct { char cmd[16]; char arg[512]; } ScriptLine;
static ScriptLine g_script[1024]; static int g_nscript, g_script_pos;
static void script_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[600];
    while (g_nscript < 1024 && fgets(line, sizeof line, f)) {
        ScriptLine s = { { 0 }, { 0 } };
        line[strcspn(line, "\r\n")] = 0;
        if (sscanf(line, "%15s", s.cmd) < 1 || s.cmd[0] == '#') continue;
        const char *a = line + strlen(s.cmd); while (*a == ' ') a++;
        snprintf(s.arg, sizeof s.arg, "%s", a);
        g_script[g_nscript++] = s;
    }
    fclose(f);
}

/* ---------------------------------------------------------------- output */
typedef struct { SDL_Window *win; SDL_Renderer *ren; SDL_Texture *tex; SDL_Surface *surf; Canvas *cv; bool tex565; uint32_t *conv; } Out;

static void present(Out *o)
{
    if (o->ren) {
        if (o->tex565) SDL_UpdateTexture(o->tex, NULL, o->cv->px, SCREEN_W * 2);
        else {
            for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
                uint16_t c = o->cv->px[i];
                uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
                o->conv[i] = 0xff000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
            }
            SDL_UpdateTexture(o->tex, NULL, o->conv, SCREEN_W * 4);
        }
        SDL_RenderCopy(o->ren, o->tex, NULL, NULL);
        SDL_RenderPresent(o->ren);
    } else {
        SDL_Surface *ws = SDL_GetWindowSurface(o->win);
        if (ws) { SDL_BlitSurface(o->surf, NULL, ws, NULL); SDL_UpdateWindowSurface(o->win); }
    }
}

/* Logical (possibly turned) canvas -> screen. rot 1: picture top at the screen's right edge; rot 3: at the left. */
static void rotate_to_screen(const Canvas *l, Canvas *phys, int rot)
{
    const int W = SCREEN_W, H = SCREEN_H;
    if (rot == 1) {
        for (int ly = 0; ly < l->h; ly++) {
            const uint16_t *src = l->px + ly * l->w; uint16_t *d = phys->px + (W - 1 - ly);
            for (int lx = 0; lx < l->w; lx++) d[lx * W] = src[lx];
        }
    } else {
        for (int ly = 0; ly < l->h; ly++) {
            const uint16_t *src = l->px + ly * l->w; uint16_t *d = phys->px + ly;
            for (int lx = 0; lx < l->w; lx++) d[(H - 1 - lx) * W] = src[lx];
        }
    }
}

/* Start reading the selected book, with the cover flying off the shelf. */
static void open_from_shelf(Reader *R, Library *L, double t)
{
    Entry *e = &L->e[L->sel];
    char err[128];
    uint16_t *cover = NULL; int cw = 0, ch = 0;
    cache_lock();
    Thumb *th = e->cover ? cache_thumb(e->cover) : NULL;
    if (th && th->state == 1 && th->px) { cw = th->w; ch = th->h; cover = malloc((size_t)cw * ch * 2); memcpy(cover, th->px, (size_t)cw * ch * 2); }
    cache_unlock();
    if (!reader_open(R, e->path, err, sizeof err)) { snprintf(L->msg, sizeof L->msg, "%s", err); free(cover); return; }
    if (!cover) {   /* no cover picture yet: draw the plain booklet cover into a buffer */
        cw = COVER_W; ch = COVER_H;
        Canvas tmp = { calloc((size_t)cw * ch, 2), cw, ch };
        draw_book(&tmp, 0, 0, cw, ch, NULL, e->name, BOOK_ZIP, true);
        cover = tmp.px;
    }
    R->cover = cover; R->cover_w = cw; R->cover_h = ch;
    int x, y, w, h; shelf_rect(0, &x, &y, &w, &h);
    R->from_x = x; R->from_y = y; R->from_w = w; R->from_h = h;
    R->open_t0 = t;
    R->hud_until = t + OPEN_TIME + 2.5;
}

/* ---------------------------------------------------------------- main */
int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    g_log = fopen(LOG_FILE, "w");
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    logf_("Panels starting");

    C_CREAM = rgb565(216, 200, 168); C_SHADE = rgb565(194, 176, 140); C_PAPER = rgb565(246, 238, 220);
    C_INK = rgb565(24, 22, 46); C_ORANGE = rgb565(238, 92, 44); C_ORANGE_D = rgb565(196, 64, 28);
    C_BLUE = rgb565(32, 80, 164); C_YELLOW = rgb565(250, 202, 72); C_DIM = rgb565(112, 98, 84);
    C_GREEN = rgb565(40, 130, 80); C_WHITE = rgb565(255, 255, 255);

    cfg_load();
    if (getenv("PANELS_ROOT")) snprintf(S.root, sizeof S.root, "%s", getenv("PANELS_ROOT"));
    mkdir(S.root, 0755);
    prog_load();
    cache_log = logf_;
    cache_init("thumbs");

    if (SDL_Init(SDL_INIT_VIDEO) != 0) { logf_("SDL_Init: %s", SDL_GetError()); return 1; }
    SDL_ShowCursor(SDL_DISABLE);
    Out o; memset(&o, 0, sizeof o);
    o.win = SDL_CreateWindow("Panels", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
    if (!o.win) { logf_("SDL_CreateWindow: %s", SDL_GetError()); SDL_Quit(); return 1; }
    o.tex565 = true;
    if (!getenv("PANELS_SURFACE")) {
        o.ren = SDL_CreateRenderer(o.win, -1, SDL_RENDERER_ACCELERATED);
        if (!o.ren) o.ren = SDL_CreateRenderer(o.win, -1, 0);
        if (o.ren) {
            o.tex = SDL_CreateTexture(o.ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
            if (!o.tex) { o.tex565 = false; o.tex = SDL_CreateTexture(o.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H); }
            if (!o.tex) { SDL_DestroyRenderer(o.ren); o.ren = NULL; }
        }
    }
    Canvas screen = { calloc(SCREEN_W * SCREEN_H, 2), SCREEN_W, SCREEN_H };
    Canvas turned = { calloc(SCREEN_W * SCREEN_H, 2), SCREEN_H, SCREEN_W };
    o.cv = &screen;
    o.conv = o.tex565 ? NULL : malloc(SCREEN_W * SCREEN_H * 4);
    o.surf = SDL_CreateRGBSurfaceWithFormatFrom(screen.px, SCREEN_W, SCREEN_H, 16, SCREEN_W * 2, SDL_PIXELFORMAT_RGB565);

    Input in; memset(&in, 0, sizeof in);
    in.evfd = getenv("PANELS_SCRIPT") ? -1 : open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (getenv("PANELS_SCRIPT")) script_load(getenv("PANELS_SCRIPT"));
    bool scripted = g_nscript > 0;

    static Library L; static Reader R;
    lib_load(&L, S.root, NULL);
    L.pos = L.sel;
    lib_request_covers(&L);

    bool running = true, dirty = true;
    unsigned last_changes = 0;
    double last_off_check = 0;
    int wait_frames = 0;
    double settle_until = 0;
    while (running && !g_quit) {
        double t = now_s();
        in.t = scripted ? in.t + 1.0 / 60 : t;
        if (scripted) t = in.t;
        memset(in.pressed, 0, sizeof in.pressed);
        memset(in.released, 0, sizeof in.released);

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = false;
            else if (in.evfd < 0 && !scripted && (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && !ev.key.repeat)
                btn_set(&in, sdl_to_btn(ev.key.keysym.sym), ev.type == SDL_KEYDOWN);
        }
        if (in.evfd >= 0) {
            struct input_event ie;
            while (read(in.evfd, &ie, sizeof ie) == (ssize_t)sizeof ie)
                if (ie.type == EV_KEY && ie.value != 2) btn_set(&in, evdev_to_btn(ie.code), ie.value == 1);
        }
        char shot[256] = "";
        if (scripted) {
            static int hold_btn = -1, hold_frames;
            if (hold_frames > 0 && --hold_frames == 0) { btn_set(&in, hold_btn, false); hold_btn = -1; }
            for (int b = 0; b < B_COUNT; b++) if (in.held[b] && b != hold_btn) btn_set(&in, b, false);
            if (settle_until > 0) {
                usleep(20000);
                if (cache_changes() != last_changes) { last_changes = cache_changes(); dirty = true; settle_until = now_s() + 0.4; }
                if (now_s() < settle_until) continue;
                settle_until = 0;
            }
            if (wait_frames > 0) wait_frames--;
            else if (g_script_pos < g_nscript) {
                ScriptLine *sl = &g_script[g_script_pos++];
                int b = -1; char bn[16] = ""; sscanf(sl->arg, "%15s", bn);
                for (int i = 0; i < B_COUNT; i++) if (!strcmp(btn_names[i], bn)) b = i;
                if (!strcmp(sl->cmd, "tap")) btn_set(&in, b, true);
                else if (!strcmp(sl->cmd, "hold")) { int n = 30; sscanf(sl->arg, "%*s %d", &n); btn_set(&in, b, true); hold_btn = b; hold_frames = n; }
                else if (!strcmp(sl->cmd, "wait")) wait_frames = atoi(sl->arg);
                else if (!strcmp(sl->cmd, "settle")) settle_until = now_s() + 0.4;
                else if (!strcmp(sl->cmd, "shot")) snprintf(shot, sizeof shot, "%s", sl->arg);
                else if (!strcmp(sl->cmd, "open")) { char e[128]; reader_open(&R, sl->arg, e, sizeof e); }
                else if (!strcmp(sl->cmd, "fit")) { S.fit = atoi(sl->arg); }
                else if (!strcmp(sl->cmd, "quit")) running = false;
            } else running = false;
        }

        if (t - last_off_check > 0.5) { last_off_check = t; if (exists("/tmp/.offOrder")) g_quit = 1; }

        bool any = false;
        for (int b = 0; b < B_COUNT; b++) if (in.pressed[b] || in.held[b]) any = true;
        if (in.released[B_MENU] && !in.other_since_menu) running = false;
        if (any) dirty = true;
        bool animating = false;

        if (R.open) {
            int rot = eff_rot();
            Input li = in; remap_dpad(&li, rot);
            Input *I = &li;
            bool opening = t - R.open_t0 < OPEN_TIME && R.cover;
            if (opening) { /* let the book open */ }
            else if (R.help) {
                for (int b = 0; b < B_COUNT; b++) if (I->pressed[b] && b != B_MENU) R.help = false;
            } else if (R.menu) {
                int r = menu_input(&R, I, t);
                if (r == 1) R.menu = false;
                if (r == 2) { R.menu = false; char keep[1024]; snprintf(keep, sizeof keep, "%s", R.path); reader_close(&R); lib_show_book(&L, keep); L.pos = L.sel; }
                if (eff_rot() != rot) { R.vw = R.vh = 0; }
            } else if (R.end_card) {
                if (I->pressed[B_A] && R.next_path[0]) {
                    char p[1024], e[128]; snprintf(p, sizeof p, "%s", R.next_path);
                    reader_save(&R);
                    if (!reader_open(&R, p, e, sizeof e)) { R.end_card = false; toast(&R, t, "%s", e); }
                    else { R.page = 0; R.enter = 0; reader_request(&R); }
                } else if (I->pressed[B_B] || (I->pressed[B_A] && !R.next_path[0])) {
                    R.end_card = false;
                    char keep[1024]; snprintf(keep, sizeof keep, "%s", R.path);
                    if (I->pressed[B_A] || !R.next_path[0]) { reader_close(&R); lib_show_book(&L, keep); L.pos = L.sel; }
                } else if (I->pressed[R.rtl ? B_RIGHT : B_LEFT] || I->pressed[B_UP]) R.end_card = false;
            } else {
                int sw = lw(), sh = lh();
                bool book = S.fit == FIT_BOOK;
                bool wide = !book && R.vw > sw + 1;
                int fwd = R.rtl ? B_LEFT : B_RIGHT, back = R.rtl ? B_RIGHT : B_LEFT;
                if (rep(I, fwd)) {
                    bool at_edge = R.rtl ? R.tx <= 0.5 : R.tx >= R.vw - sw - 0.5;
                    if (wide && !at_edge) R.tx = clamp_pos(R.tx + (R.rtl ? -sw * 0.6 : sw * 0.6), R.vw, sw);
                    else if (I->pressed[fwd] || book) next_page(&R, t);
                }
                if (rep(I, back)) {
                    bool at_edge = R.rtl ? R.tx >= R.vw - sw - 0.5 : R.tx <= 0.5;
                    if (wide && !at_edge) R.tx = clamp_pos(R.tx + (R.rtl ? sw * 0.6 : -sw * 0.6), R.vw, sw);
                    else if (I->pressed[back] || book) prev_page(&R, 0, t);
                }
                int dy = I->held[B_DOWN] ? 1 : I->held[B_UP] ? -1 : 0;
                if (dy && !book) {
                    bool at_bottom = R.ty >= R.vh - sh - 0.5, at_top = R.ty <= 0.5 || R.vh <= sh;
                    if (I->pressed[B_DOWN] && at_bottom) next_page(&R, t);
                    else if (I->pressed[B_UP] && at_top) prev_page(&R, 1, t);
                    else {
                        R.vel = R.vel < 9 ? 9 : R.vel + 0.6; if (R.vel > 26) R.vel = 26;
                        R.ty = clamp_pos(R.ty + dy * R.vel, R.vh, sh); R.oy = R.ty;
                    }
                } else R.vel = 0;
                if (I->pressed[B_A]) advance(&R, t);
                if (I->pressed[B_B]) { char keep[1024]; snprintf(keep, sizeof keep, "%s", R.path); reader_close(&R); lib_show_book(&L, keep); L.pos = L.sel; }
                else {
                    if (I->pressed[B_X]) set_fit(&R, (S.fit + 1) % 3, t);
                    if (I->pressed[B_Y]) { R.rtl = !R.rtl; reader_save(&R); toast(&R, t, "%s", R.rtl ? "Manga: right to left" : "Left to right"); }
                    if (rep(I, B_R1) || rep(I, B_L1)) {
                        bool in_ = I->held[B_R1];
                        if (book) { if (in_) set_fit(&R, FIT_WIDTH, t); }
                        else {
                            int z = clampi(S.zoom + (in_ ? 1 : -1), 0, ZOOM_N - 1);
                            if (z != S.zoom) { S.zoom = z; cfg_save(); reader_request(&R); }
                            toast(&R, t, "Zoom %d%%", zoom_levels[S.zoom]);
                        }
                    }
                    if (I->pressed[B_L2] || I->pressed[B_R2]) {
                        char p[1024], e[128];
                        if (sibling_book(R.path, I->pressed[B_R2] ? 1 : -1, p, sizeof p)) {
                            if (!reader_open(&R, p, e, sizeof e)) toast(&R, t, "%s", e);
                            else toast(&R, t, "%s", R.title);
                        } else toast(&R, t, I->pressed[B_R2] ? "This is the last book here" : "This is the first book here");
                    }
                    if (I->pressed[B_SELECT]) { R.hud = !R.hud; R.hud_until = 0; }
                    if (I->pressed[B_START]) { R.menu = true; R.menu_sel = 0; R.goto_page = R.page; R.toast_until = 0; }
                }
            }
            if (R.open) {
                cache_view_now(R.page);
                if (S.fit == FIT_BOOK) cache_view_now(R.page + 1);
                double ddx = R.tx - R.ox, ddy = R.ty - R.oy;
                if (fabs(ddx) > 0.5 || fabs(ddy) > 0.5) { R.ox += ddx * 0.35; R.oy += ddy * 0.35; animating = true; }
                else { R.ox = R.tx; R.oy = R.ty; }
                if (t < R.toast_until + 0.05 || t < R.pagenum_until + 0.05 || t < R.hud_until + 0.05) animating = true;
                if (R.flip_t0 > 0 || t - R.open_t0 < OPEN_TIME + 0.05) animating = true;
                cache_lock(); Slot *s = cache_slot(R.page); bool loading = !s || (s->state == 1 && !s->view); cache_unlock();
                if (loading) animating = true;
            }
            unmap_dpad(&in, &li, rot);
        } else {
            /* shelf */
            int prev_sel = L.sel;
            if (rep(&in, B_RIGHT) && L.n) L.sel = clampi(L.sel + 1, 0, L.n - 1);
            if (rep(&in, B_LEFT) && L.n) L.sel = clampi(L.sel - 1, 0, L.n - 1);
            if (rep(&in, B_R1) || rep(&in, B_DOWN)) L.sel = clampi(L.sel + 5, 0, L.n ? L.n - 1 : 0);
            if (rep(&in, B_L1) || rep(&in, B_UP)) L.sel = clampi(L.sel - 5, 0, L.n ? L.n - 1 : 0);
            if (in.pressed[B_Y]) {
                S.sort = !S.sort; cfg_save();
                char keep[1024] = ""; if (L.n) snprintf(keep, sizeof keep, "%s", base_name(L.e[L.sel].path));
                lib_load(&L, L.dir, keep); L.pos = L.sel;
            }
            if (in.pressed[B_A] && L.n) {
                Entry *e = &L.e[L.sel];
                if (e->kind == K_FOLDER) { char d[1024]; snprintf(d, sizeof d, "%s", e->path); lib_load(&L, d, NULL); L.pos = L.sel; }
                else open_from_shelf(&R, &L, t);
            }
            if (in.pressed[B_B] && strcmp(L.dir, S.root)) {
                char d[1024]; snprintf(d, sizeof d, "%s", L.dir);
                char *sl = strrchr(d, '/'); char child[300] = "";
                if (sl) { snprintf(child, sizeof child, "%s", sl + 1); *sl = 0; }
                lib_load(&L, d, child); L.pos = L.sel;
            }
            if (L.sel != prev_sel || any) lib_request_covers(&L);
            double dp = L.sel - L.pos;
            if (fabs(dp) > 0.01) { L.pos += dp * 0.3; animating = true; } else L.pos = L.sel;
        }
        if (cache_changes() != last_changes) { last_changes = cache_changes(); dirty = true; }

        if (dirty || animating || shot[0]) {
            if (R.open) {
                if (eff_rot()) { draw_reader(&R, &turned, t); rotate_to_screen(&turned, &screen, eff_rot()); }
                else draw_reader(&R, &screen, t);
            } else draw_library(&L, &screen);
            present(&o);
            dirty = false;
            if (shot[0]) SDL_SaveBMP(o.surf, shot);
        }
        if (!R.open && any && L.msg[0] && !in.pressed[B_A]) L.msg[0] = 0;
        if (!scripted) usleep(animating || any ? 6000 : 20000);
    }

    if (R.open) reader_save(&R);
    cfg_save();
    cache_shutdown();
    logf_("bye");
    if (in.evfd >= 0) close(in.evfd);
    SDL_FreeSurface(o.surf);
    if (o.tex) SDL_DestroyTexture(o.tex);
    if (o.ren) SDL_DestroyRenderer(o.ren);
    SDL_DestroyWindow(o.win);
    SDL_Quit();
    return 0;
}
