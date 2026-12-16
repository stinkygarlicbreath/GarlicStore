/* Panels: comic, zine and manga reader for the Miyoo Mini (Plus), OnionOS / RedOnion.
 * SDL2 (bundled), 640x480, RGB565 software drawing. Reads CBZ/ZIP, CBR/RAR and folders of pictures
 * (JPEG, PNG, GIF, BMP, WebP) from /mnt/SDCARD/Comics.
 *
 * Library: D-pad move, A open, B up a folder, Y sort (name / recent), START settings, MENU quit.
 * Reader:  Left/Right turn pages (swapped in manga mode; pan first when zoomed in), Up/Down scroll,
 *          A next (screen by screen, then page), B library, X fit width / whole page, Y manga mode,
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
static uint16_t C_BG, C_PANEL, C_PANEL2, C_LINE, C_TEXT, C_DIM, C_ACC, C_ACC_D, C_RED, C_GREEN, C_PAPER, C_BLACK;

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

#define LIST_X 14
#define LIST_W 390
#define LIST_Y 62
#define ROW_H 62
#define ROWS 6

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
    int npages, page;
    bool rtl;
    Prog *prog;
    double ox, oy, tx, ty;          /* top-left of the screen inside the page view (target = tx/ty) */
    int vw, vh;                     /* size of the view the position belongs to */
    int enter;                      /* position to take when the page appears: 0 start, 1 end, -1 placed */
    double vel;                     /* held up/down scroll speed */
    bool end_card, hud, menu, help;
    int menu_sel, goto_page;
    char next_path[1024], next_title[300];
    char toast[160]; double toast_until;
    double pagenum_until;
    double last_save;
} Reader;

static int lw(void) { return S.rot ? SCREEN_H : SCREEN_W; }
static int lh(void) { return S.rot ? SCREEN_W : SCREEN_H; }
static ViewKey cur_key(void) { ViewKey k = { lw(), lh(), S.fit, S.zoom, S.trim }; return k; }

static void toast(Reader *R, double t, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(R->toast, sizeof R->toast, fmt, ap); va_end(ap);
    R->toast_until = t + 1.6;
}

static void reader_request(Reader *R)
{
    int p = R->page;
    int want[5] = { p, p + 1, p + 2, p - 1, p + 3 };
    cache_want(want, 5, cur_key());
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

static bool reader_open(Reader *R, const char *path, char *err, size_t errn)
{
    Book *b = book_open(path, err, errn);
    if (!b) { logf_("open %s: %s", path, err); return false; }
    if (R->open) reader_save(R);
    memset(R, 0, sizeof *R);
    R->open = true;
    snprintf(R->path, sizeof R->path, "%s", path);
    pretty_title(path, R->title, sizeof R->title);
    R->npages = b->npages;
    R->prog = prog_get(path);
    R->page = clampi(R->prog->page, 0, b->npages - 1);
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
    return true;
}

static void reader_close(Reader *R)
{
    reader_save(R);
    cfg_save();
    cache_set_book(NULL);
    R->open = false;
}

static void go_page(Reader *R, int p, int enter, double t)
{
    p = clampi(p, 0, R->npages - 1);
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
    if (R->page + 1 >= R->npages) { show_end_card(R); return; }
    go_page(R, R->page + 1, 0, t);
}
static void prev_page(Reader *R, int enter, double t)
{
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
    int sw = lw(), sh = lh();
    if (!R->vw) return;
    int ncol = R->vw > sw ? (int)ceil((R->vw - sw) / (sw * 0.9)) + 1 : 1;
    int nrow = R->vh > sh ? (int)ceil((R->vh - sh) / (sh * 0.85)) + 1 : 1;
    double colstep = ncol > 1 ? (double)(R->vw - sw) / (ncol - 1) : 0, rowstep = nrow > 1 ? (double)(R->vh - sh) / (nrow - 1) : 0;
    int col = ncol > 1 ? (int)floor(R->tx / colstep + 0.5) : 0, row = nrow > 1 ? (int)floor(R->ty / rowstep + 0.5) : 0;
    if (R->rtl) col = ncol - 1 - col;
    /* when the screen sits between two steps, the next step is the one further on */
    if (nrow > 1 && R->ty > row * rowstep + 4) row++;
    if (col + 1 < ncol) col++;
    else if (row + 1 < nrow) { row++; col = 0; }
    else { next_page(R, t); return; }
    if (R->rtl) col = ncol - 1 - col;
    R->tx = col * colstep; R->ty = row * rowstep;
    R->tx = clamp_pos(R->tx, R->vw, sw); R->ty = clamp_pos(R->ty, R->vh, sh);
}

/* ---------------------------------------------------------------- menu */
enum { M_DIR, M_FIT, M_ZOOM, M_ROT, M_TRIM, M_GOTO, M_HELP, M_LIBRARY, M_N };

static void menu_value(Reader *R, int i, char *out, size_t n)
{
    switch (i) {
    case M_DIR: snprintf(out, n, "%s", R->rtl ? "Right to left (manga)" : "Left to right"); break;
    case M_FIT: snprintf(out, n, "%s", S.fit == FIT_WIDTH ? "Fit width" : "Whole page"); break;
    case M_ZOOM: snprintf(out, n, "%d%%", zoom_levels[S.zoom]); break;
    case M_ROT: snprintf(out, n, "%s", S.rot == 0 ? "Off" : S.rot == 1 ? "D-pad at bottom" : "D-pad on top"); break;
    case M_TRIM: snprintf(out, n, "%s", S.trim ? "On" : "Off"); break;
    case M_GOTO: snprintf(out, n, "%d / %d", R->goto_page + 1, R->npages); break;
    default: out[0] = 0;
    }
}
static const char *menu_label[M_N] = { "Reading direction", "Fit", "Zoom", "Turn screen", "Trim margins", "Go to page", "Controls", "Back to library" };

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
        case M_FIT: S.fit = !S.fit; break;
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

/* ---------------------------------------------------------------- drawing helpers */
static void draw_logo(Canvas *c, int x, int y)
{
    /* three little comic panels */
    draw_round_rect(c, x, y, 14, 30, 3, C_ACC);
    draw_round_rect(c, x + 17, y, 17, 13, 3, C_ACC);
    draw_round_rect(c, x + 17, y + 16, 17, 14, 3, C_RED);
}

static void draw_pill(Canvas *c, int x, int y, const Font *f, const char *s, uint16_t bg, uint16_t fg)
{
    int w = text_w(f, s) + 20;
    draw_round_rect(c, x, y, w, f->line_h + 4, (f->line_h + 4) / 2, bg);
    text(c, f, x + 10, y + 2, s, fg);
}

/* Hint row: pairs of "button", "action". */
static void draw_hints(Canvas *c, int y, const char *const *h, int n)
{
    int x = 14;
    for (int i = 0; i + 1 < n; i += 2) {
        int bw = text_w(F_SM, h[i]) + 14;
        draw_round_rect(c, x, y + 3, bw, 24, 7, C_PANEL2);
        text(c, F_SM, x + 7, y + 3, h[i], C_TEXT);
        x += bw + 6;
        x = text(c, F_SM, x, y + 3, h[i + 1], C_DIM) + 16;
    }
}

static void draw_progress_bar(Canvas *c, int x, int y, int w, int h, double frac, uint16_t fg)
{
    draw_round_rect(c, x, y, w, h, h / 2, C_LINE);
    int fw = (int)(w * frac + 0.5);
    if (fw > 0) draw_round_rect(c, x, y, fw < h ? h : fw, h, h / 2, fg);
}

static void blit_565(Canvas *c, const uint16_t *px, int w, int h, int x, int y)
{
    for (int j = 0; j < h; j++) {
        int py = y + j; if (py < 0 || py >= c->h) continue;
        int x0 = x < 0 ? -x : 0, x1 = x + w > c->w ? c->w - x : w;
        if (x1 > x0) memcpy(c->px + py * c->w + x + x0, px + j * w + x0, (x1 - x0) * 2);
    }
}

/* ---------------------------------------------------------------- library drawing */
static void draw_folder_icon(Canvas *c, int x, int y, int w, int h, uint16_t col)
{
    draw_round_rect(c, x, y, w * 2 / 5, h / 4, 4, col);
    draw_round_rect(c, x, y + h / 8, w, h - h / 8, 6, col);
}

static void draw_cover_placeholder(Canvas *c, int x, int y, int w, int h, bool folder)
{
    draw_round_rect(c, x, y, w, h, 8, C_PANEL2);
    if (folder) draw_folder_icon(c, x + w / 2 - 30, y + h / 2 - 22, 60, 44, C_LINE);
    else {
        int pw = w / 3, ph = h / 4;
        draw_round_rect(c, x + w / 2 - pw / 2 - pw / 2 - 3, y + h / 2 - ph, pw, ph * 2, 4, C_LINE);
        draw_round_rect(c, x + w / 2 + 3, y + h / 2 - ph, pw, ph - 3, 4, C_LINE);
        draw_round_rect(c, x + w / 2 + 3, y + h / 2 + 3, pw, ph - 3, 4, C_LINE);
    }
}

static void entry_sub(const Entry *e, char *out, size_t n, double *frac)
{
    *frac = -1;
    if (e->kind == K_FOLDER) { snprintf(out, n, "Folder - %d item%s", e->nitems, e->nitems == 1 ? "" : "s"); return; }
    Prog *p = prog_find(e->path);
    const char *fmt = e->kind == BOOK_ZIP ? "CBZ" : e->kind == BOOK_RAR ? "CBR" : "Pictures";
    if (p && p->npages > 0 && p->t) {
        if (p->page >= p->npages - 1) { snprintf(out, n, "Finished - %d pages", p->npages); *frac = 1; }
        else { snprintf(out, n, "Page %d of %d", p->page + 1, p->npages); *frac = (p->page + 1.0) / p->npages; }
    } else {
        cache_lock(); Thumb *th = cache_thumb(e->path); int np = th && th->state == 1 ? th->npages : 0; cache_unlock();
        if (np) snprintf(out, n, "New - %d pages - %s", np, fmt); else snprintf(out, n, "New - %s", fmt);
    }
}

static void draw_library(Library *L, Canvas *c)
{
    draw_fill(c, 0, 0, c->w, c->h, C_BG);
    /* header */
    draw_logo(c, 16, 14);
    int x = text(c, F_BIG, 60, 10, "Panels", C_TEXT);
    char crumb[300];
    if (!strcmp(L->dir, S.root)) snprintf(crumb, sizeof crumb, "Comics");
    else snprintf(crumb, sizeof crumb, "%s", L->dir + (strncmp(L->dir, S.root, strlen(S.root)) ? 0 : strlen(S.root) + 1));
    text_right_clip(c, F_UI, 626, 16, crumb, C_DIM, 626 - x - 20);
    draw_fill(c, 0, 54, c->w, 1, C_LINE);

    if (L->n == 0) {
        draw_cover_placeholder(c, 320 - 60, 110, 120, 150, false);
        text_center(c, F_BIG, 320, 284, L->msg[0] ? "Can't open this folder" : "No comics here yet", C_TEXT);
        text_center(c, F_UI, 320, 326, "Copy CBZ, CBR or folders of pictures to", C_DIM);
        text_center(c, F_UI, 320, 352, "the Comics folder on the SD card.", C_DIM);
        const char *h[] = { "B", "Back", "MENU", "Quit" };
        draw_hints(c, 446, h, 4);
        return;
    }
    /* list */
    if (L->sel < L->top) L->top = L->sel;
    if (L->sel >= L->top + ROWS) L->top = L->sel - ROWS + 1;
    for (int r = 0; r < ROWS && L->top + r < L->n; r++) {
        int i = L->top + r, y = LIST_Y + r * ROW_H;
        Entry *e = &L->e[i];
        bool sel = i == L->sel;
        if (sel) {
            draw_round_rect(c, LIST_X - 4, y + 2, LIST_W + 8, ROW_H - 4, 12, C_PANEL2);
            draw_round_rect(c, LIST_X - 4, y + 12, 5, ROW_H - 24, 2, C_ACC);
        }
        int tx = LIST_X + 52;
        /* small icon */
        if (e->kind == K_FOLDER) draw_folder_icon(c, LIST_X + 8, y + 17, 34, 27, sel ? C_ACC : C_DIM);
        else if (e->kind == K_CONTINUE) {
            draw_circle(c, LIST_X + 25, y + 31, 16, C_ACC);
            for (int k = 0; k < 14; k++) draw_fill(c, LIST_X + 20 + k / 2, y + 24 + k / 2 - k / 4, 1, 14 - k + (k / 2) * 0, C_BG);
        } else {
            draw_round_rect(c, LIST_X + 12, y + 13, 26, 36, 4, sel ? C_PAPER : C_LINE);
            draw_fill(c, LIST_X + 16, y + 18, 18, 11, sel ? C_BG : C_PANEL);
            draw_fill(c, LIST_X + 16, y + 32, 8, 12, sel ? C_BG : C_PANEL);
            draw_fill(c, LIST_X + 26, y + 32, 8, 12, sel ? C_BG : C_PANEL);
        }
        char sub[160]; double frac;
        if (e->kind == K_CONTINUE) {
            text(c, F_SM, tx, y + 7, "Continue reading", C_ACC);
            text_clip(c, F_UI, tx, y + 28, e->name, C_TEXT, LIST_W - 60);
            continue;
        }
        text_clip(c, F_UI, tx, y + 7, e->name, sel ? C_TEXT : rgb565(215, 218, 228), LIST_W - 60);
        entry_sub(e, sub, sizeof sub, &frac);
        int sx = text(c, F_SM, tx, y + 33, sub, frac >= 1 ? C_GREEN : C_DIM);
        if (frac >= 0 && frac < 1) draw_progress_bar(c, sx + 12, y + 42, LIST_X + LIST_W - 10 - sx - 12 < 90 ? LIST_X + LIST_W - 10 - sx - 12 : 90, 6, frac, C_ACC);
    }
    /* scroll marker */
    if (L->n > ROWS) {
        int track = ROWS * ROW_H - 8, th = track * ROWS / L->n; if (th < 20) th = 20;
        int ty = LIST_Y + 4 + (track - th) * L->top / (L->n - ROWS);
        draw_round_rect(c, LIST_X + LIST_W + 6, ty, 4, th, 2, C_LINE);
    }
    /* cover of the selection */
    Entry *e = &L->e[L->sel];
    int cx = 422, cy = 66, cw = THUMB_W, ch = THUMB_H;
    cache_lock();
    Thumb *th = e->cover ? cache_thumb(e->cover) : NULL;
    if (th && th->state == 1) {
        int dx = cx + (cw - th->w) / 2, dy = cy + (ch - th->h) / 2;
        draw_shadow(c, dx, dy, th->w, th->h, 6, 10, 160);
        blit_565(c, th->px, th->w, th->h, dx, dy);
        if (e->kind == K_FOLDER) {
            /* stacked look for folders */
            draw_round_rect(c, dx + 6, dy + th->h, th->w - 12, 5, 2, C_LINE);
            draw_round_rect(c, dx + 12, dy + th->h + 5, th->w - 24, 4, 2, C_PANEL2);
        }
    } else draw_cover_placeholder(c, cx + 20, cy + 20, cw - 40, ch - 40, e->kind == K_FOLDER);
    cache_unlock();
    char info[120];
    if (e->kind == K_FOLDER) snprintf(info, sizeof info, "%d item%s", e->nitems, e->nitems == 1 ? "" : "s");
    else {
        Prog *p = prog_find(e->path);
        if (p && p->t && p->npages) snprintf(info, sizeof info, "%d%% read%s", (p->page + 1) * 100 / p->npages, p->rtl == 1 ? " - manga" : "");
        else snprintf(info, sizeof info, "Not started");
    }
    text_center(c, F_SM, cx + cw / 2, cy + ch + 14, info, C_DIM);

    draw_fill(c, 0, 438, c->w, 1, C_LINE);
    const char *h[] = { "A", "Open", "B", "Back", "Y", S.sort ? "Recent" : "A-Z", "START", "Settings" };
    draw_hints(c, 446, h, 8);
}

/* ---------------------------------------------------------------- reader drawing */
static void draw_help(Canvas *c)
{
    draw_blend_rect(c, 0, 0, c->w, c->h, 0, 200);
    int w = c->w - 40, h = c->h - 40, x = 20, y = 20;
    draw_round_rect(c, x, y, w, h, 16, C_PANEL);
    text(c, F_BIG, x + 20, y + 12, "Controls", C_TEXT);
    static const char *rows[][2] = {
        { "Left / Right", "Turn page (pan first when zoomed)" }, { "Up / Down", "Scroll" }, { "A", "Next screen, then next page" },
        { "B", "Back to library" }, { "X", "Fit width / whole page" }, { "Y", "Manga mode (right to left)" },
        { "L1 / R1", "Zoom out / in" }, { "L2 / R2", "Previous / next book" }, { "SELECT", "Page bar" },
        { "START", "Settings" }, { "MENU", "Quit" },
    };
    bool narrow = c->w < 600;
    int ry = y + 60, col2 = narrow ? x + 130 : x + 170;
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        text(c, F_SM, x + 20, ry, rows[i][0], C_ACC);
        text_clip(c, F_SM, col2, ry, rows[i][1], C_TEXT, x + w - col2 - 14);
        ry += narrow ? 44 : 30;
        if (narrow) ry -= 12;
    }
    text_center(c, F_SM, c->w / 2, y + h - 34, "Any button closes this", C_DIM);
}

static void draw_menu(Reader *R, Canvas *c)
{
    draw_blend_rect(c, 0, 0, c->w, c->h, 0, 150);
    int w = c->w < 600 ? c->w - 24 : 470, rowh = 44, h = 66 + M_N * rowh + 12;
    int x = (c->w - w) / 2, y = (c->h - h) / 2;
    draw_shadow(c, x, y, w, h, 16, 14, 200);
    draw_round_rect(c, x, y, w, h, 16, C_PANEL);
    text_clip(c, F_BIG, x + 20, y + 10, "Settings", C_TEXT, w - 40);
    for (int i = 0; i < M_N; i++) {
        int ry = y + 60 + i * rowh;
        bool sel = i == R->menu_sel;
        if (sel) draw_round_rect(c, x + 8, ry, w - 16, rowh - 4, 10, C_PANEL2);
        text(c, F_UI, x + 22, ry + 7, menu_label[i], sel ? C_TEXT : rgb565(210, 213, 222));
        char v[64]; menu_value(R, i, v, sizeof v);
        if (v[0]) {
            int vx = x + w - 24 - text_w(F_UI, v);
            text(c, F_UI, vx, ry + 7, v, sel ? C_ACC : C_DIM);
            if (sel) { text(c, F_UI, vx - 18, ry + 7, "<", C_ACC); text(c, F_UI, x + w - 20, ry + 7, ">", C_ACC); }
        }
    }
}

static void draw_reader(Reader *R, Canvas *c, double t)
{
    draw_fill(c, 0, 0, c->w, c->h, C_BLACK);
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
        /* how far down the page we are, when it scrolls */
        if (s->vh > c->h + 8 && !R->hud) {
            int track = c->h - 16, th = track * c->h / s->vh, ty = 8 + (int)((track - th) * (R->oy / (s->vh - c->h)));
            draw_round_blend(c, c->w - 7, ty, 4, th, 2, C_DIM, 150);
        }
    } else if (s && s->state == 2) {
        char m[64]; snprintf(m, sizeof m, "Can't show page %d", R->page + 1);
        text_center(c, F_BIG, c->w / 2, c->h / 2 - 40, m, C_TEXT);
        text_center(c, F_SM, c->w / 2, c->h / 2 + 6, s->err, C_DIM);
    } else {
        char m[64]; snprintf(m, sizeof m, "Loading page %d", R->page + 1);
        text_center(c, F_UI, c->w / 2, c->h / 2 - 24, m, C_DIM);
        for (int i = 0; i < 3; i++) {
            int ph = (int)(t * 6) % 3;
            draw_circle(c, c->w / 2 - 20 + i * 20, c->h / 2 + 18, 5, i == ph ? C_ACC : C_LINE);
        }
    }
    cache_unlock();

    char buf[200];
    if (R->hud) {
        draw_round_blend(c, 0, 0, c->w, 48, 0, C_BG, 225);
        text_clip(c, F_UI, 14, 10, R->title, C_TEXT, c->w - 150);
        snprintf(buf, sizeof buf, "%s%s", R->rtl ? "Manga  " : "", S.fit == FIT_WIDTH ? "Width" : "Page");
        text_right(c, F_SM, c->w - 14, 13, buf, R->rtl ? C_RED : C_DIM);
        int by = c->h - 64;
        draw_round_blend(c, 0, by, c->w, 64, 0, C_BG, 225);
        snprintf(buf, sizeof buf, "%d / %d", R->page + 1, R->npages);
        int bx0 = 16, bx1 = c->w - 16 - text_w(F_UI, buf) - 16;
        text_right(c, F_UI, c->w - 14, by + 8, buf, C_TEXT);
        double frac = R->npages > 1 ? (double)R->page / (R->npages - 1) : 1;
        if (R->rtl) {
            draw_progress_bar(c, bx0, by + 18, bx1 - bx0, 8, 1, C_LINE);
            int fx = bx0 + (int)((bx1 - bx0) * (1 - frac));
            draw_round_rect(c, fx, by + 18, bx1 - fx, 8, 4, C_ACC);
            draw_circle(c, fx, by + 22, 8, C_PAPER);
        } else {
            draw_progress_bar(c, bx0, by + 18, bx1 - bx0, 8, frac, C_ACC);
            draw_circle(c, bx0 + (int)((bx1 - bx0) * frac), by + 22, 8, C_PAPER);
        }
        text(c, F_SM, 16, by + 36, R->rtl ? "Left/Right: page   L1/R1: 10 pages (right to left)" : "Left/Right: page   L1/R1: 10 pages", C_DIM);
    } else if (t < R->pagenum_until) {
        snprintf(buf, sizeof buf, "%d / %d", R->page + 1, R->npages);
        int w = text_w(F_SM, buf) + 20;
        draw_round_blend(c, c->w - w - 10, c->h - 36, w, 26, 13, C_BG, 210);
        text(c, F_SM, c->w - w, c->h - 35, buf, C_TEXT);
    }
    if (R->end_card) {
        draw_blend_rect(c, 0, 0, c->w, c->h, 0, 170);
        int w = c->w - 60, h = R->next_path[0] ? 210 : 160, x = 30, y = (c->h - h) / 2;
        draw_round_rect(c, x, y, w, h, 16, C_PANEL);
        text_center(c, F_SM, c->w / 2, y + 18, "THE END", C_ACC);
        text_center(c, F_UI, c->w / 2, y + 44, "You finished", C_DIM);
        char t2[300]; snprintf(t2, sizeof t2, "%s", R->title);
        if (text_w(F_BIG, t2) > w - 30) text_clip(c, F_BIG, x + 15, y + 70, t2, C_TEXT, w - 30);
        else text_center(c, F_BIG, c->w / 2, y + 70, t2, C_TEXT);
        if (R->next_path[0]) {
            draw_round_rect(c, x + 16, y + 120, w - 32, 70, 12, C_PANEL2);
            text(c, F_SM, x + 30, y + 128, "A  Read next", C_ACC);
            text_clip(c, F_UI, x + 30, y + 152, R->next_title, C_TEXT, w - 60);
            text_right(c, F_SM, x + w - 30, y + 128, "B  Stay here", C_DIM);
        } else text_center(c, F_SM, c->w / 2, y + 116, "A / B  Back to library", C_DIM);
    }
    if (R->menu) draw_menu(R, c);
    if (R->help) draw_help(c);
    if (t < R->toast_until) {
        int w = text_w(F_UI, R->toast) + 32, ty = R->hud ? 62 : 24;
        draw_shadow(c, (c->w - w) / 2, ty, w, 38, 19, 8, 140);
        draw_round_rect(c, (c->w - w) / 2, ty, w, 38, 19, C_PANEL2);
        text_center(c, F_UI, c->w / 2, ty + 5, R->toast, C_TEXT);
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

/* ---------------------------------------------------------------- main */
int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    g_log = fopen(LOG_FILE, "w");
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    logf_("Panels starting");

    C_BG = rgb565(16, 17, 23); C_PANEL = rgb565(29, 31, 41); C_PANEL2 = rgb565(44, 47, 61); C_LINE = rgb565(62, 66, 84);
    C_TEXT = rgb565(245, 245, 248); C_DIM = rgb565(152, 157, 175);
    C_ACC = rgb565(255, 201, 60); C_ACC_D = rgb565(196, 150, 30); C_RED = rgb565(255, 96, 88); C_GREEN = rgb565(110, 220, 140);
    C_PAPER = rgb565(250, 246, 236); C_BLACK = rgb565(8, 8, 10);
    (void)C_ACC_D;

    cfg_load();
    if (getenv("PANELS_ROOT")) snprintf(S.root, sizeof S.root, "%s", getenv("PANELS_ROOT"));
    mkdir(S.root, 0755);
    prog_load();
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
                /* wait (in real time) until the loader has nothing left to do */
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
            Input li = in; remap_dpad(&li, S.rot);
            Input *I = &li;
            if (R.help) {
                for (int b = 0; b < B_COUNT; b++) if (I->pressed[b] && b != B_MENU) R.help = false;
            } else if (R.menu) {
                int prev_rot = S.rot;
                int r = menu_input(&R, I, t);
                if (r == 1) R.menu = false;
                if (r == 2) { R.menu = false; reader_close(&R); lib_show_book(&L, R.path); }
                if (S.rot != prev_rot) { R.vw = R.vh = 0; li = in; remap_dpad(&li, S.rot); }
            } else if (R.end_card) {
                if (I->pressed[B_A] && R.next_path[0]) {
                    char p[1024], e[128]; snprintf(p, sizeof p, "%s", R.next_path);
                    reader_save(&R);
                    if (!reader_open(&R, p, e, sizeof e)) { R.end_card = false; toast(&R, t, "%s", e); }
                    else { R.page = 0; R.enter = 0; reader_request(&R); }
                } else if (I->pressed[B_B] || (I->pressed[B_A] && !R.next_path[0])) {
                    R.end_card = false;
                    char keep[1024]; snprintf(keep, sizeof keep, "%s", R.path);
                    if (I->pressed[B_A] || !R.next_path[0]) { reader_close(&R); lib_show_book(&L, keep); }
                } else if (I->pressed[R.rtl ? B_RIGHT : B_LEFT] || I->pressed[B_UP]) R.end_card = false;
            } else {
                int sw = lw(), sh = lh();
                bool wide = R.vw > sw + 1;
                int fwd = R.rtl ? B_LEFT : B_RIGHT, back = R.rtl ? B_RIGHT : B_LEFT;
                /* Left/Right: pan across a zoomed page first, then turn */
                if (rep(I, fwd)) {
                    bool at_edge = R.rtl ? R.tx <= 0.5 : R.tx >= R.vw - sw - 0.5;
                    if (wide && !at_edge) R.tx = clamp_pos(R.tx + (R.rtl ? -sw * 0.6 : sw * 0.6), R.vw, sw);
                    else if (I->pressed[fwd]) next_page(&R, t);
                }
                if (rep(I, back)) {
                    bool at_edge = R.rtl ? R.tx >= R.vw - sw - 0.5 : R.tx <= 0.5;
                    if (wide && !at_edge) R.tx = clamp_pos(R.tx + (R.rtl ? sw * 0.6 : -sw * 0.6), R.vw, sw);
                    else if (I->pressed[back]) prev_page(&R, 0, t);
                }
                /* Up/Down: smooth scroll; a fresh press at the end of the page turns it */
                int dy = I->held[B_DOWN] ? 1 : I->held[B_UP] ? -1 : 0;
                if (dy) {
                    bool at_bottom = R.ty >= R.vh - sh - 0.5, at_top = R.ty <= 0.5 || R.vh <= sh;
                    if (I->pressed[B_DOWN] && at_bottom) next_page(&R, t);
                    else if (I->pressed[B_UP] && at_top) prev_page(&R, 1, t);
                    else {
                        R.vel = R.vel < 9 ? 9 : R.vel + 0.6; if (R.vel > 26) R.vel = 26;
                        R.ty = clamp_pos(R.ty + dy * R.vel, R.vh, sh); R.oy = R.ty;
                    }
                } else R.vel = 0;
                if (I->pressed[B_A]) advance(&R, t);
                if (I->pressed[B_B]) { char keep[1024]; snprintf(keep, sizeof keep, "%s", R.path); reader_close(&R); lib_show_book(&L, keep); }
                else {
                    if (I->pressed[B_X]) { S.fit = !S.fit; cfg_save(); reader_request(&R); toast(&R, t, "%s", S.fit == FIT_WIDTH ? "Fit width" : "Whole page"); }
                    if (I->pressed[B_Y]) { R.rtl = !R.rtl; reader_save(&R); toast(&R, t, "%s", R.rtl ? "Manga: right to left" : "Left to right"); }
                    if (rep(I, B_R1) || rep(I, B_L1)) {
                        if (R.hud) go_page(&R, R.page + ((I->held[B_R1]) ? 10 : -10) * 1, 0, t);
                        else {
                            int z = clampi(S.zoom + (I->held[B_R1] ? 1 : -1), 0, ZOOM_N - 1);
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
                    if (I->pressed[B_SELECT]) R.hud = !R.hud;
                    if (I->pressed[B_START]) { R.menu = true; R.menu_sel = 0; R.goto_page = R.page; R.toast_until = 0; }
                }
            }
            if (R.open) {
                /* settings changed: rebuild the page view right away on this thread (snappier than waiting) */
                cache_view_now(R.page);
                /* glide towards the target position */
                double ddx = R.tx - R.ox, ddy = R.ty - R.oy;
                if (fabs(ddx) > 0.5 || fabs(ddy) > 0.5) { R.ox += ddx * 0.35; R.oy += ddy * 0.35; animating = true; }
                else { R.ox = R.tx; R.oy = R.ty; }
                if (t < R.toast_until + 0.05 || t < R.pagenum_until + 0.05) animating = true;
                cache_lock(); Slot *s = cache_slot(R.page); bool loading = !s || (s->state == 1 && !s->view); cache_unlock();
                if (loading) animating = true;
            }
            unmap_dpad(&in, &li, S.rot);
        } else {
            /* library */
            int prev_sel = L.sel;
            if (rep(&in, B_DOWN) && L.n) L.sel = (L.sel + 1) % L.n;
            if (rep(&in, B_UP) && L.n) L.sel = (L.sel + L.n - 1) % L.n;
            if (rep(&in, B_RIGHT) || rep(&in, B_R1)) L.sel = clampi(L.sel + ROWS, 0, L.n ? L.n - 1 : 0);
            if (rep(&in, B_LEFT) || rep(&in, B_L1)) L.sel = clampi(L.sel - ROWS, 0, L.n ? L.n - 1 : 0);
            if (in.pressed[B_Y]) {
                S.sort = !S.sort; cfg_save();
                char keep[1024] = ""; if (L.n) snprintf(keep, sizeof keep, "%s", base_name(L.e[L.sel].path));
                char d[1024]; snprintf(d, sizeof d, "%s", L.dir);
                lib_load(&L, d, keep);
            }
            if (in.pressed[B_A] && L.n) {
                Entry *e = &L.e[L.sel];
                if (e->kind == K_FOLDER) { char d[1024]; snprintf(d, sizeof d, "%s", e->path); lib_load(&L, d, NULL); }
                else {
                    char err[128];
                    if (!reader_open(&R, e->path, err, sizeof err)) snprintf(L.msg, sizeof L.msg, "%s", err);
                }
            }
            if (in.pressed[B_B] && strcmp(L.dir, S.root)) {
                char d[1024]; snprintf(d, sizeof d, "%s", L.dir);
                char *sl = strrchr(d, '/'); char child[300] = "";
                if (sl) { snprintf(child, sizeof child, "%s", sl + 1); *sl = 0; }
                lib_load(&L, d, child);
            }
            if (L.sel != prev_sel || any) lib_request_covers(&L);
            (void)prev_sel;
        }
        if (cache_changes() != last_changes) { last_changes = cache_changes(); dirty = true; }

        if (dirty || animating || shot[0]) {
            if (R.open) {
                if (S.rot) { draw_reader(&R, &turned, t); rotate_to_screen(&turned, &screen, S.rot); }
                else draw_reader(&R, &screen, t);
            } else {
                draw_library(&L, &screen);
                if (L.msg[0] && L.n) {
                    int w = text_w(F_UI, L.msg) + 32;
                    draw_round_rect(&screen, (SCREEN_W - w) / 2, 380, w, 40, 20, C_RED);
                    text_center(&screen, F_UI, SCREEN_W / 2, 386, L.msg, C_TEXT);
                }
            }
            present(&o);
            dirty = false;
            if (shot[0]) SDL_SaveBMP(o.surf, shot);
        }
        if (!R.open && any && L.msg[0] && !in.pressed[B_A]) L.msg[0] = 0;
        if (!scripted) usleep(animating || any ? 8000 : 20000);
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
