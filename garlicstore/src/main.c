/* Garlic Store: a small app store for the Miyoo Mini (Plus) on OnionOS / RedOnion.
 * Reads store.json from the store's web address, shows the apps with icons and screenshots,
 * and installs, updates and removes them over Wi-Fi (downloads and file work are done by shelf.sh).
 * SDL2 (bundled), 640x480, RGB565 software drawing.
 *
 * Controls: D-pad move, A open / install, B back, X remove, Y install or update from the list,
 * L1/R1 switch list (All, Installed, Updates), START refresh, SELECT help, MENU quit.
 */
#define _GNU_SOURCE
#include "app.h"
#include "json.h"
#include "image.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <math.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <dirent.h>
#include <strings.h>
#include <linux/input.h>

#define APP_VERSION "1.2.4"
#define SELF_FOLDER "GarlicStore"
#define DEFAULT_URL "https://raw.githubusercontent.com/stinkygarlicbreath/GarlicStore/main/store.json"
#define URL_FILE "store_url.txt"
#define CACHE_DIR "cache"
#define STORE_CACHE "cache/store.json"
#define STATUS_FILE "cache/status.txt"
#define DL_FILE "cache/dl.zip"
#define NEED_FILE "cache/need.txt"
#define LOG_FILE "log.txt"
#define RESTART_CODE 42

/* ---------------------------------------------------------------- util */
static FILE *g_log;
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static void logf_(const char *fmt, ...)
{
    if (!g_log) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log); fflush(g_log);
}
static bool g_perf;   /* a file named perf.txt next to the app turns on timing lines in log.txt */
static volatile sig_atomic_t g_quit;
static void on_signal(int s) { (void)s; g_quit = 1; }
static bool exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static long file_size(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }
static const char *apps_dir(void) { const char *e = getenv("SHELF_APPS_DIR"); return e && *e ? e : "/mnt/SDCARD/App"; }

static char *read_all(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 4 * 1024 * 1024) { fclose(f); return NULL; }
    char *b = malloc(n + 1);
    if (b && fread(b, 1, n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) b[n] = 0;
    fclose(f);
    return b;
}

/* First line of a small file (sysfs files report a size of 4096, so read_all can't be used). */
static bool read_line(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    return ok;
}

static void trim(char *s)
{
    char *p = s; while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t')) s[--n] = 0;
}

/* The fonts hold ASCII only: turn common typographic UTF-8 into ASCII, anything else into '?'. */
static void ascii_fold(char *s)
{
    unsigned char *r = (unsigned char *)s; char *w = s;
    while (*r) {
        if (*r < 0x80) { *w++ = (char)*r++; continue; }
        unsigned cp = 0; int len = 1;
        if ((*r & 0xE0) == 0xC0) { cp = *r & 0x1F; len = 2; }
        else if ((*r & 0xF0) == 0xE0) { cp = *r & 0x0F; len = 3; }
        else if ((*r & 0xF8) == 0xF0) { cp = *r & 0x07; len = 4; }
        int i = 1;
        for (; i < len && (r[i] & 0xC0) == 0x80; i++) cp = cp << 6 | (r[i] & 0x3F);
        r += i;
        const char *rep = "?";
        switch (cp) {
        case 0x2018: case 0x2019: case 0x2032: rep = "'"; break;
        case 0x201C: case 0x201D: rep = "\""; break;
        case 0x2013: case 0x2014: case 0x2212: rep = "-"; break;
        case 0x2026: rep = "..."; break;
        case 0x2022: case 0x00B7: rep = "*"; break;
        case 0x00A0: case 0x2009: case 0x202F: rep = " "; break;
        case 0x00D7: rep = "x"; break;
        case 0x2192: rep = "->"; break;
        case 0x00E9: case 0x00E8: case 0x00EA: rep = "e"; break;
        case 0x00E1: case 0x00E0: case 0x00E2: rep = "a"; break;
        case 0x00F3: case 0x00F6: rep = "o"; break;
        case 0x00ED: rep = "i"; break;
        case 0x00FA: case 0x00FC: rep = "u"; break;
        case 0x00F1: rep = "n"; break;
        }
        size_t rl = strlen(rep);
        if ((unsigned char *)w + rl > r) rl = 1;  /* never write past what we have read */
        memcpy(w, rep, rl); w += rl;
    }
    *w = 0;
}

/* Compare dotted version numbers ("1.10.2" > "1.9"). */
static int vcmp(const char *a, const char *b)
{
    while (*a || *b) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        while (*a && *a != '.') a++;
        while (*b && *b != '.') b++;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

static void fmt_size(long b, char *out, size_t n)
{
    if (b <= 0) snprintf(out, n, "?");
    else if (b < 1024 * 1024) snprintf(out, n, "%ld KB", (b + 1023) / 1024);
    else snprintf(out, n, "%.1f MB", b / (1024.0 * 1024.0));
}

/* ---------------------------------------------------------------- colors */
static uint16_t C_BG, C_SURF, C_SURF2, C_KEY, C_LINE, C_DOT, C_TEXT, C_DIM, C_FAINT, C_WHITE,
                C_OR0, C_OR1, C_MINT, C_GOLD, C_LAV, C_AMBER, C_RED, C_RED2, C_DARK;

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
        in->held[b] = in->pressed[b] = true; in->since[b] = in->t; in->next_rep[b] = in->t + 0.38;
        if (b == B_MENU) in->other_since_menu = false; else if (in->held[B_MENU]) in->other_since_menu = true;
    } else if (!down && in->held[b]) {
        in->held[b] = false; in->released[b] = true;
    }
}

static bool rep(Input *in, int b)
{
    if (in->pressed[b]) return true;
    if (in->held[b] && in->t >= in->next_rep[b]) {
        double held = in->t - in->since[b];
        in->next_rep[b] = in->t + (held > 1.5 ? 0.05 : 0.1);
        return true;
    }
    return false;
}

/* ---------------------------------------------------------------- store data */
enum { ST_NONE, ST_OK, ST_UPDATE, ST_UNKNOWN };

#define MAX_SHOTS 4
#define MAX_HIST 8
typedef struct { char label[24], date[32], title[80], text[420], url[300], path[200]; } Hist;
typedef struct {
    char id[48], name[64], folder[64], version[24], category[32], author[48];
    char summary[200], changes[300];
    char *desc;
    char url[512], sha[80];
    long size;
    char icon_url[512], icon_path[256];
    char shot_url[MAX_SHOTS][512], shot_path[MAX_SHOTS][256];
    int nshots;
    Hist hist[MAX_HIST];        /* the app's story, oldest first */
    int nhist;
    Img *icon, *icon_mid;       /* 88 px for the grid, 80 px for cards */
    char inst_ver[24];
    int state;
    bool self;
} Entry;

#define MAX_APPS 128
static Entry g_apps[MAX_APPS];
static int g_napps;
static char g_store_name[64] = "Garlic Store";
static char g_store_note[200];
static char g_url[512];

static void copy_field(char *dst, size_t n, const char *src)
{
    snprintf(dst, n, "%s", src ? src : "");
    ascii_fold(dst);
}

/* Make a store-relative address ("apps/x/icon.png") absolute, using the folder that store.json came from. */
static void resolve_url(const char *rel, char *out, size_t n)
{
    if (!rel || !*rel) { out[0] = 0; return; }
    if (strstr(rel, "://")) { snprintf(out, n, "%s", rel); return; }
    const char *slash = strrchr(g_url, '/');
    int base = slash ? (int)(slash - g_url + 1) : 0;
    snprintf(out, n, "%.*s%s", base, g_url, rel);
}

static bool safe_name(const char *s)
{
    if (!*s || *s == '.') return false;
    for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_' || *s == '-' || *s == '.')) return false;
    return true;
}

static void entry_free_images(Entry *e)
{
    img_free(e->icon); img_free(e->icon_mid);
    e->icon = e->icon_mid = NULL;
}

static void scan_installed(void)
{
    for (int i = 0; i < g_napps; i++) {
        Entry *e = &g_apps[i];
        char p[512];
        snprintf(p, sizeof p, "%s/%s", apps_dir(), e->folder);
        e->inst_ver[0] = 0;
        if (!exists(p)) { e->state = ST_NONE; continue; }
        snprintf(p, sizeof p, "%s/%s/.shelf_version", apps_dir(), e->folder);
        char *v = read_all(p);
        if (v) { trim(v); snprintf(e->inst_ver, sizeof e->inst_ver, "%s", v); free(v); }
        if (e->self && !e->inst_ver[0]) snprintf(e->inst_ver, sizeof e->inst_ver, "%s", APP_VERSION);
        if (!e->inst_ver[0]) e->state = ST_UNKNOWN;
        else e->state = vcmp(e->inst_ver, e->version) < 0 ? ST_UPDATE : ST_OK;
    }
}

static void load_images(void)
{
    for (int i = 0; i < g_napps; i++) {
        Entry *e = &g_apps[i];
        if (!e->icon && e->icon_path[0] && exists(e->icon_path)) {
            e->icon = img_load(e->icon_path, 88, 88); img_round(e->icon, 22);
            e->icon_mid = img_load(e->icon_path, 80, 80); img_round(e->icon_mid, 20);
        }
    }
}

/* Parse store.json. Returns false (and keeps the old list) if it isn't a valid store index. */
static bool store_load(const char *path)
{
    char *txt = read_all(path);
    if (!txt) return false;
    JDoc d;
    bool ok = json_parse(&d, txt);
    free(txt);
    if (!ok) { logf_("store: bad JSON"); return false; }
    int apps = json_get(&d, 0, "apps");
    if (apps < 0 || d.n[apps].type != J_ARR) { json_free(&d); logf_("store: no apps"); return false; }

    for (int i = 0; i < g_napps; i++) { entry_free_images(&g_apps[i]); free(g_apps[i].desc); }
    memset(g_apps, 0, sizeof g_apps);
    g_napps = 0;
    copy_field(g_store_name, sizeof g_store_name, json_str(&d, 0, "name", "Garlic Store"));
    copy_field(g_store_note, sizeof g_store_note, json_str(&d, 0, "note", ""));

    for (int c = d.n[apps].first; c >= 0 && g_napps < MAX_APPS; c = d.n[c].next) {
        if (d.n[c].type != J_OBJ) continue;
        Entry *e = &g_apps[g_napps];
        copy_field(e->id, sizeof e->id, json_str(&d, c, "id", ""));
        copy_field(e->folder, sizeof e->folder, json_str(&d, c, "folder", e->id));
        if (!safe_name(e->id) || !safe_name(e->folder)) continue;
        copy_field(e->name, sizeof e->name, json_str(&d, c, "name", e->id));
        copy_field(e->version, sizeof e->version, json_str(&d, c, "version", "0"));
        copy_field(e->category, sizeof e->category, json_str(&d, c, "category", ""));
        copy_field(e->author, sizeof e->author, json_str(&d, c, "author", ""));
        copy_field(e->summary, sizeof e->summary, json_str(&d, c, "summary", ""));
        copy_field(e->changes, sizeof e->changes, json_str(&d, c, "changes", ""));
        e->desc = strdup(json_str(&d, c, "description", e->summary));
        if (e->desc) ascii_fold(e->desc);
        snprintf(e->url, sizeof e->url, "%s", json_str(&d, c, "download", ""));
        snprintf(e->sha, sizeof e->sha, "%s", json_str(&d, c, "sha256", ""));
        e->size = (long)json_num(&d, c, "size", 0);
        resolve_url(json_str(&d, c, "icon", ""), e->icon_url, sizeof e->icon_url);
        int shots = json_get(&d, c, "screenshots");
        if (shots >= 0 && d.n[shots].type == J_ARR)
            for (int k = d.n[shots].first; k >= 0 && e->nshots < MAX_SHOTS; k = d.n[k].next) {
                if (d.n[k].type != J_STR || !d.n[k].str[0]) continue;
                resolve_url(d.n[k].str, e->shot_url[e->nshots], sizeof e->shot_url[0]);
                snprintf(e->shot_path[e->nshots], sizeof e->shot_path[0], CACHE_DIR "/img/%s-%s-shot%d.png", e->id, e->version, e->nshots + 1);
                e->nshots++;
            }
        if (e->icon_url[0]) snprintf(e->icon_path, sizeof e->icon_path, CACHE_DIR "/img/%s-%s-icon.png", e->id, e->version);
        int hist = json_get(&d, c, "history");
        if (hist >= 0 && d.n[hist].type == J_ARR)
            for (int k = d.n[hist].first; k >= 0 && e->nhist < MAX_HIST; k = d.n[k].next) {
                if (d.n[k].type != J_OBJ) continue;
                Hist *h = &e->hist[e->nhist];
                copy_field(h->label, sizeof h->label, json_str(&d, k, "label", ""));
                copy_field(h->date, sizeof h->date, json_str(&d, k, "date", ""));
                copy_field(h->title, sizeof h->title, json_str(&d, k, "title", ""));
                copy_field(h->text, sizeof h->text, json_str(&d, k, "text", ""));
                resolve_url(json_str(&d, k, "image", ""), h->url, sizeof h->url);
                if (h->url[0]) snprintf(h->path, sizeof h->path, CACHE_DIR "/img/%s-%s-hist%d.png", e->id, e->version, e->nhist + 1);
                e->nhist++;
            }
        e->self = !strcmp(e->folder, SELF_FOLDER);
        if (!e->url[0] || !e->sha[0]) { free(e->desc); memset(e, 0, sizeof *e); continue; }
        g_napps++;
    }
    json_free(&d);
    scan_installed();
    load_images();
    logf_("store: %d apps", g_napps);
    return true;
}

/* ---------------------------------------------------------------- background jobs (shelf.sh) */
enum { JOB_NONE, JOB_REFRESH, JOB_ASSETS, JOB_INSTALL, JOB_REMOVE, JOB_SIZES };
typedef struct { int kind; pid_t pid; int entry; double start; } Job;
static Job g_job;
static int g_job_rc;      /* exit code of the last finished job */
static int g_job_done;    /* kind of the job that just finished (handled by the main loop), 0 if none */

static bool job_start(int kind, int entry, const char *a1, const char *a2, const char *a3, const char *a4, const char *a5)
{
    if (g_job.kind) return false;
    unlink(STATUS_FILE);
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setpgid(0, 0);
        int fd = open(LOG_FILE, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        execl("/bin/sh", "sh", "./shelf.sh", a1, a2, a3, a4, a5, (char *)NULL);
        _exit(127);
    }
    setpgid(pid, pid);
    g_job = (Job){ kind, pid, entry, now_s() };
    logf_("job %d started: %s %s", kind, a1, a2 ? a2 : "");
    return true;
}

static void job_cancel(void)
{
    if (!g_job.kind) return;
    kill(-g_job.pid, SIGTERM);
    kill(g_job.pid, SIGTERM);
    waitpid(g_job.pid, NULL, 0);
    logf_("job %d cancelled", g_job.kind);
    g_job.kind = 0;
}

static void job_poll(void)
{
    if (!g_job.kind) return;
    int st;
    if (waitpid(g_job.pid, &st, WNOHANG) == g_job.pid) {
        g_job_rc = WIFEXITED(st) ? WEXITSTATUS(st) : 99;
        g_job_done = g_job.kind;
        logf_("job %d finished rc %d", g_job.kind, g_job_rc);
        g_job.kind = 0;
    }
}

static void job_status_text(char *out, size_t n)
{
    char *s = read_all(STATUS_FILE);
    if (s) { trim(s); snprintf(out, n, "%s", s); free(s); ascii_fold(out); }
    else out[0] = 0;
}

static void start_refresh(void) { job_start(JOB_REFRESH, -1, "fetch", g_url, STORE_CACHE, NULL, NULL); }

/* Download the icons and screenshots of every app that aren't cached yet. */
static bool start_assets(void)
{
    FILE *f = fopen(NEED_FILE, "w");
    if (!f) return false;
    int n = 0;
    for (int i = 0; i < g_napps; i++) {
        Entry *e = &g_apps[i];
        if (e->icon_url[0] && !exists(e->icon_path)) { fprintf(f, "%s %s\n", e->icon_url, e->icon_path); n++; }
        for (int k = 0; k < e->nshots; k++)
            if (!exists(e->shot_path[k])) { fprintf(f, "%s %s\n", e->shot_url[k], e->shot_path[k]); n++; }
        for (int k = 0; k < e->nhist; k++)
            if (e->hist[k].path[0] && !exists(e->hist[k].path)) { fprintf(f, "%s %s\n", e->hist[k].url, e->hist[k].path); n++; }
    }
    fclose(f);
    return n ? job_start(JOB_ASSETS, -1, "getlist", NEED_FILE, NULL, NULL, NULL) : false;
}

/* ---------------------------------------------------------------- app state */
enum { TAB_ALL, TAB_INSTALLED, TAB_UPDATES, TAB_MANAGE, TAB_N };
enum { V_LIST, V_DETAIL, V_HISTORY };
enum { M_NONE, M_CONFIRM_REMOVE, M_PROGRESS, M_RESULT, M_HELP };

typedef struct {
    int tab, view, modal;
    int sel[TAB_N], scroll[TAB_N];
    int cur;                    /* entry shown on the detail page */
    int dscroll;                /* detail text scroll, in lines */
    int shot;                   /* screenshot shown on the detail page */
    int hsel;                   /* moment picked on the history timeline */
    int hist_back;              /* view to return to from the timeline */
    /* what the remove dialog is about: a store app or any folder in App/ */
    char rm_folder[64], rm_label[64]; const Img *rm_icon; bool rm_system; int rm_entry;
    int net;                    /* 0 refreshing, 1 online, 2 offline */
    bool had_cache;
    char result_title[64], result_text[200]; bool result_ok, result_restart;
    char toast[120]; double toast_until;
    bool dirty;
    bool restart;
} App;

static void toast(App *a, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(a->toast, sizeof a->toast, fmt, ap); va_end(ap);
    a->toast_until = now_s() + 3.0;
}

static bool in_tab(const Entry *e, int tab)
{
    if (tab == TAB_INSTALLED) return e->state != ST_NONE;
    if (tab == TAB_UPDATES) return e->state == ST_UPDATE || e->state == ST_UNKNOWN;
    return true;
}

static int tab_list(int tab, int *idx)
{
    int n = 0;
    for (int i = 0; i < g_napps; i++) if (in_tab(&g_apps[i], tab)) idx[n++] = i;
    return n;
}

static int updates_count(void) { int n = 0; for (int i = 0; i < g_napps; i++) if (in_tab(&g_apps[i], TAB_UPDATES)) n++; return n; }

static const char *action_word(const Entry *e)
{
    switch (e->state) {
    case ST_NONE: return "Install";
    case ST_UPDATE: case ST_UNKNOWN: return "Update";
    default: return "Reinstall";
    }
}

static void begin_install(App *a, int i)
{
    Entry *e = &g_apps[i];
    if (g_job.kind == JOB_REFRESH || g_job.kind == JOB_ASSETS) job_cancel();
    if (g_job.kind) { toast(a, "Please wait a moment..."); return; }
    if (!job_start(JOB_INSTALL, i, "install", e->url, e->sha, e->folder, e->version)) { toast(a, "Could not start the download."); return; }
    a->modal = M_PROGRESS;
}

/* ---------------------------------------------------------------- every app on the SD card (Manage tab) */
typedef struct {
    char folder[64], label[64], icon_path[320];
    bool system;    /* came with RedOnion (its icon lives in the theme) */
    bool self;      /* Garlic Store itself */
    long kb;        /* folder size, -1 until measured */
    Img *icon; bool icon_tried;
} Local;
#define MAX_LOCAL 256
#define MROWS 6
static Local g_loc[MAX_LOCAL];
static int g_nloc;
static bool g_sizes_done;

/* Value of "key": "..." in a config.json, without a full parser (some of these files aren't strict JSON). */
static bool cfg_str(const char *txt, const char *key, char *out, size_t n)
{
    char pat[40]; snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(txt, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) { if (*p == '\\' && p[1]) p++; out[i++] = *p++; }
    out[i] = 0;
    return true;
}

static int local_cmp(const void *x, const void *y) { return strcasecmp(((const Local *)x)->label, ((const Local *)y)->label); }

static void sizes_load(void)
{
    FILE *f = fopen(CACHE_DIR "/sizes.txt", "r");
    if (!f) return;
    char line[600];
    while (fgets(line, sizeof line, f)) {
        long kb = strtol(line, NULL, 10);
        char *path = strchr(line, '\t');
        if (!path) continue;
        path++;
        trim(path);
        size_t l = strlen(path);
        while (l && path[l - 1] == '/') path[--l] = 0;
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        for (int i = 0; i < g_nloc; i++) if (!strcmp(g_loc[i].folder, base)) g_loc[i].kb = kb;
    }
    fclose(f);
}

static void locals_scan(void)
{
    for (int i = 0; i < g_nloc; i++) img_free(g_loc[i].icon);
    memset(g_loc, 0, sizeof g_loc);
    g_nloc = 0;
    DIR *d = opendir(apps_dir());
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) && g_nloc < MAX_LOCAL) {
        if (de->d_name[0] == '.' || strlen(de->d_name) >= 64) continue;
        char p[600];
        snprintf(p, sizeof p, "%s/%s", apps_dir(), de->d_name);
        struct stat st;
        if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        Local *l = &g_loc[g_nloc];
        snprintf(l->folder, sizeof l->folder, "%s", de->d_name);
        l->kb = -1;
        snprintf(p, sizeof p, "%s/%s/config.json", apps_dir(), de->d_name);
        char *cfg = read_all(p);
        if (!cfg) {     /* a game that moved itself to the Ports menu keeps its config.json under this name */
            snprintf(p, sizeof p, "%s/%s/config.hidden.json", apps_dir(), de->d_name);
            cfg = read_all(p);
        }
        char icon[300] = "";
        if (cfg) {
            if (!cfg_str(cfg, "label", l->label, sizeof l->label)) l->label[0] = 0;
            cfg_str(cfg, "icon", icon, sizeof icon);
            free(cfg);
        }
        trim(l->label);
        if (!l->label[0]) snprintf(l->label, sizeof l->label, "%s", l->folder);
        ascii_fold(l->label);
        if (!icon[0]) snprintf(icon, sizeof icon, "icon.png");
        if (icon[0] == '/') snprintf(l->icon_path, sizeof l->icon_path, "%s", icon);
        else snprintf(l->icon_path, sizeof l->icon_path, "%s/%s/%s", apps_dir(), l->folder, icon[0] == '.' && icon[1] == '/' ? icon + 2 : icon);
        l->system = strstr(l->icon_path, "/Themes/") != NULL;
        l->self = !strcmp(l->folder, SELF_FOLDER);
        g_nloc++;
    }
    closedir(d);
    qsort(g_loc, g_nloc, sizeof g_loc[0], local_cmp);
    sizes_load();
}

static void remove_target_entry(App *a, int i)
{
    Entry *e = &g_apps[i];
    snprintf(a->rm_folder, sizeof a->rm_folder, "%s", e->folder);
    snprintf(a->rm_label, sizeof a->rm_label, "%s", e->name);
    a->rm_icon = e->icon_mid; a->rm_system = false; a->rm_entry = i;
}

static void remove_target_local(App *a, Local *l)
{
    snprintf(a->rm_folder, sizeof a->rm_folder, "%s", l->folder);
    snprintf(a->rm_label, sizeof a->rm_label, "%s", l->label);
    a->rm_icon = l->icon; a->rm_system = l->system; a->rm_entry = -1;
}

static void begin_remove(App *a)
{
    if (g_job.kind == JOB_SIZES) g_sizes_done = false;
    if (g_job.kind == JOB_REFRESH || g_job.kind == JOB_ASSETS || g_job.kind == JOB_SIZES) job_cancel();
    if (g_job.kind || !job_start(JOB_REMOVE, a->rm_entry, "remove", a->rm_folder, NULL, NULL, NULL)) { toast(a, "Please wait a moment..."); return; }
    a->modal = M_PROGRESS;
}

/* ---------------------------------------------------------------- layered drawing
 * A screen is drawn in two layers. The base layer is the backdrop, the frosted panels and the shadows:
 * those cost the most (every pixel is blended) and change rarely, so finished base layers are kept and
 * reused. The content layer (text, icons, buttons) is drawn on a copy of the base each time.
 * PH_RECORD runs the layout without drawing and hashes the base layer's calls, to find a kept base. */
/* Kept base layers, least recently used dropped first. */
#define NBASE 8
typedef struct { uint64_t hash; uint16_t *px; unsigned use; } Base;
static Base g_base[NBASE];
static unsigned g_base_clock;
enum { PH_ALL, PH_RECORD, PH_BASE, PH_CONTENT };
static int g_phase = PH_ALL;
static uint64_t g_hash;
static void hash_ints(const int *v, int n)
{
    for (int i = 0; i < n; i++) { g_hash ^= (uint32_t)v[i]; g_hash *= 1099511628211ULL; }
}
#define CONTENT_ON (g_phase == PH_ALL || g_phase == PH_CONTENT)
static inline void P_draw_fill(Canvas *c, int x, int y, int w, int h, uint16_t col) { if (CONTENT_ON) draw_fill(c, x, y, w, h, col); }
static inline void P_draw_blend_rect(Canvas *c, int x, int y, int w, int h, uint16_t col, int al) { if (CONTENT_ON) draw_blend_rect(c, x, y, w, h, col, al); }
static inline void P_draw_round_rect(Canvas *c, int x, int y, int w, int h, int r, uint16_t col) { if (CONTENT_ON) draw_round_rect(c, x, y, w, h, r, col); }
static inline void P_draw_round_frame(Canvas *c, int x, int y, int w, int h, int r, int t, uint16_t col, uint16_t in) { if (CONTENT_ON) draw_round_frame(c, x, y, w, h, r, t, col, in); }
static inline void P_draw_round_blend(Canvas *c, int x, int y, int w, int h, int r, uint16_t col, int al) { if (CONTENT_ON) draw_round_blend(c, x, y, w, h, r, col, al); }
static inline void P_draw_circle(Canvas *c, int cx, int cy, int r, uint16_t col) { if (CONTENT_ON) draw_circle(c, cx, cy, r, col); }
static inline void P_draw_hgrad(Canvas *c, int x, int y, int w, int h, int r, uint16_t c0, uint16_t c1) { if (CONTENT_ON) draw_hgrad(c, x, y, w, h, r, c0, c1); }
static inline int P_text(Canvas *c, const Font *f, int x, int y, const char *s, uint16_t col) { return CONTENT_ON ? text(c, f, x, y, s, col) : x + text_w(f, s); }
static inline void P_text_right(Canvas *c, const Font *f, int xr, int y, const char *s, uint16_t col) { if (CONTENT_ON) text_right(c, f, xr, y, s, col); }
static inline void P_text_center(Canvas *c, const Font *f, int cx, int y, const char *s, uint16_t col) { if (CONTENT_ON) text_center(c, f, cx, y, s, col); }
static inline void P_text_right_clip(Canvas *c, const Font *f, int xr, int y, const char *s, uint16_t col, int mw) { if (CONTENT_ON) text_right_clip(c, f, xr, y, s, col, mw); }
static inline void P_img_draw(Canvas *c, const Img *im, int x, int y) { if (CONTENT_ON) img_draw(c, im, x, y); }

/* ---------------------------------------------------------------- drawing helpers */
static void text_clip(Canvas *cv, const Font *f, int x, int y, const char *s, uint16_t col, int maxw)
{
    if (text_w(f, s) <= maxw) { P_text(cv, f, x, y, s, col); return; }
    char buf[256]; snprintf(buf, sizeof buf, "%s", s);
    int ell = text_w(f, "...");
    size_t n = strlen(buf);
    while (n && text_w(f, buf) + ell > maxw) buf[--n] = 0;
    while (n && buf[n - 1] == ' ') buf[--n] = 0;
    P_text(cv, f, P_text(cv, f, x, y, buf, col), y, "...", col);
}

/* Shorten s with "..." so it fits in maxw pixels. */
static void clip_str(const Font *f, const char *s, int maxw, char *out, size_t n)
{
    snprintf(out, n, "%s", s);
    if (text_w(f, out) <= maxw) return;
    int ell = text_w(f, "...");
    size_t l = strlen(out);
    while (l && text_w(f, out) + ell > maxw) out[--l] = 0;
    while (l && out[l - 1] == ' ') out[--l] = 0;
    snprintf(out + l, n - l, "...");
}

/* Word-wrap s into lines of at most maxw pixels. Returns the number of lines; '\n' starts a new line. */
#define MAX_LINES 200
static char g_lines[MAX_LINES][120];
static int wrap(const Font *f, const char *s, int maxw, int start)
{
    int n = start;
    char line[120] = "";
    while (*s && n < MAX_LINES) {
        if (*s == '\n') { snprintf(g_lines[n++], 120, "%s", line); line[0] = 0; s++; continue; }
        const char *e = s; while (*e && *e != ' ' && *e != '\n') e++;
        char word[120]; int wl = (int)(e - s) < 119 ? (int)(e - s) : 119;
        memcpy(word, s, wl); word[wl] = 0;
        char trial[240]; snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
        if (line[0] && text_w(f, trial) > maxw) { snprintf(g_lines[n++], 120, "%s", line); snprintf(line, sizeof line, "%s", word); }
        else snprintf(line, sizeof line, "%s", trial);
        s = e; while (*s == ' ') s++;
    }
    if (line[0] && n < MAX_LINES) snprintf(g_lines[n++], 120, "%s", line);
    return n;
}

/* A soft line with round ends (check marks, arrows). */
static void stroke(Canvas *cv, float x0, float y0, float x1, float y1, int r, uint16_t col)
{
    float dx = x1 - x0, dy = y1 - y0;
    int n = (int)(fabsf(dx) > fabsf(dy) ? fabsf(dx) : fabsf(dy)) + 1;
    for (int i = 0; i <= n; i++) P_draw_circle(cv, (int)(x0 + dx * i / n + 0.5f), (int)(y0 + dy * i / n + 0.5f), r, col);
}
static void mark_check(Canvas *cv, int cx, int cy, uint16_t col)
{
    stroke(cv, cx - 5, cy, cx - 2, cy + 4, 1, col);
    stroke(cv, cx - 2, cy + 4, cx + 5, cy - 4, 1, col);
}
static void mark_down(Canvas *cv, int cx, int cy, uint16_t col)
{
    stroke(cv, cx, cy - 6, cx, cy + 5, 1, col);
    stroke(cv, cx - 5, cy, cx, cy + 5, 1, col);
    stroke(cv, cx + 5, cy, cx, cy + 5, 1, col);
}

/* Frosted panel: the surface colour laid over whatever is behind it. */
static void glass(Canvas *cv, int x, int y, int w, int h, int r, int alpha)
{
    if (g_phase == PH_RECORD) { int v[] = { 1, x, y, w, h, r, alpha }; hash_ints(v, 7); return; }
    if (g_phase == PH_CONTENT) return;
    draw_round_blend(cv, x, y, w, h, r, C_SURF, alpha);
}
static void shadow(Canvas *cv, int x, int y, int w, int h, int r, int spread, int alpha)
{
    if (g_phase == PH_RECORD) { int v[] = { 2, x, y, w, h, r, spread, alpha }; hash_ints(v, 8); return; }
    if (g_phase == PH_CONTENT) return;
    draw_shadow(cv, x, y, w, h, r, spread, alpha);
}

/* A button letter in a round key, coloured like the face buttons. Returns its width. */
static int chip_w(const char *s) { int w = text_w(F_SM, s) + 14; return w < 26 ? 26 : w; }
static int chip(Canvas *cv, int x, int cy, const char *s)
{
    uint16_t fg = C_TEXT;
    if (!strcmp(s, "A")) fg = C_MINT; else if (!strcmp(s, "B")) fg = C_RED;
    else if (!strcmp(s, "X")) fg = C_LAV; else if (!strcmp(s, "Y")) fg = C_GOLD;
    int w = chip_w(s);
    P_draw_round_rect(cv, x, cy - 13, w, 26, 13, C_KEY);
    P_text_center(cv, F_SM, x + w / 2, cy - 12, s, fg);
    return w;
}

/* Small rounded label ("v1.1.0", "2.4 MB"). Returns its width. */
static int tag(Canvas *cv, int x, int y, const char *s, uint16_t fg, uint16_t tint, int alpha)
{
    int w = text_w(F_SM, s) + 20;
    P_draw_round_blend(cv, x, y, w, 26, 13, tint, alpha);
    P_text(cv, F_SM, x + 10, y + 1, s, fg);
    return w;
}

static void icon_placeholder(Canvas *cv, int x, int y, int s, const Entry *e)
{
    P_draw_hgrad(cv, x, y, s, s, s / 4, C_SURF2, C_KEY);
    char l[2] = { e && e->name[0] ? e->name[0] : '?', 0 };
    const Font *f = s >= 70 ? F_HUGE : F_BIG;
    P_text_center(cv, f, x + s / 2, y + (s - f->line_h) / 2, l, C_DIM);
}

/* "by wariobro  .  Maps" */
static void byline(Canvas *cv, int x, int y, const Entry *e, int maxw)
{
    char by[80]; snprintf(by, sizeof by, "by %s", e->author[0] ? e->author : "unknown");
    int bw = text_w(F_SM, by);
    if (!e->category[0] || bw + 20 + text_w(F_SM, e->category) > maxw) { text_clip(cv, F_SM, x, y, by, C_DIM, maxw); return; }
    int nx = P_text(cv, F_SM, x, y, by, C_DIM);
    P_draw_circle(cv, nx + 8, y + 12, 2, C_FAINT);
    P_text(cv, F_SM, nx + 16, y, e->category, C_DIM);
}

/* ---------------------------------------------------------------- picture cache
 * Decoding a PNG takes a noticeable moment on the Miyoo, so decoded pictures are kept (least recently
 * used ones are dropped), and the main loop decodes the next likely pictures while nothing is happening. */
typedef struct { char key[240]; Img *im; unsigned use; bool used; } Slot;
#define NCACHE 24
static Img *g_self_icon;
static Slot g_cache[NCACHE];
static unsigned g_use_clock, g_loads;

static void bases_reset(void);
static void caches_reset(void)
{
    bases_reset();
    for (int i = 0; i < NCACHE; i++) { img_free(g_cache[i].im); g_cache[i] = (Slot){ 0 }; }
}

static Slot *cache_slot(const char *key, bool *hit)
{
    Slot *free_s = NULL, *old = NULL;
    for (int i = 0; i < NCACHE; i++) {
        Slot *s = &g_cache[i];
        if (s->used && !strcmp(s->key, key)) { s->use = ++g_use_clock; *hit = true; return s; }
        if (!s->used) { if (!free_s) free_s = s; }
        else if (!old || s->use < old->use) old = s;
    }
    Slot *s = free_s ? free_s : old;
    img_free(s->im);
    *s = (Slot){ 0 };
    snprintf(s->key, sizeof s->key, "%s", key);
    s->used = true; s->use = ++g_use_clock;
    *hit = false;
    return s;
}

static Img *cache_picture(const char *path, int w, int h, int round)
{
    if (!path || !path[0] || !exists(path)) return NULL;
    char key[240]; snprintf(key, sizeof key, "P|%d|%d|%s", w, h, path);
    bool hit; Slot *s = cache_slot(key, &hit);
    if (hit) return s->im;
    double t0 = now_s();
    s->im = img_load(path, w, h);
    img_round(s->im, round);
    g_loads++;
    if (g_perf) logf_("perf: picture %.1f ms %s", (now_s() - t0) * 1000, path);
    return s->im;
}

/* Blurred, darkened copy of a picture with the fades already applied, ready to copy to the screen. */
static Img *cache_backdrop(const char *path, int h)
{
    if (!path || !path[0] || !exists(path)) return NULL;
    char key[240]; snprintf(key, sizeof key, "B|%d|%s", h, path);
    bool hit; Slot *s = cache_slot(key, &hit);
    if (hit) return s->im;
    double t0 = now_s();
    Img *im = img_load_cover(path, SCREEN_W, h, 16, 90);
    if (im) {
        Canvas c = { im->px, im->w, im->h };
        for (int y = 0; y < 64 && y < h; y++) draw_blend_rect(&c, 0, y, SCREEN_W, 1, 0, (64 - y) * 2);
        int f0 = h - 110;
        for (int y = f0 < 0 ? 0 : f0; y < h; y++) {
            int a = (y - f0) * 256 / (h - f0);
            draw_blend_rect(&c, 0, y, SCREEN_W, 1, C_BG, a * a / 256);
        }
    }
    s->im = im;
    g_loads++;
    if (g_perf) logf_("perf: backdrop %.1f ms %s", (now_s() - t0) * 1000, path);
    return im;
}

static const char *backdrop_src(int i, int s)
{
    Entry *e = &g_apps[i];
    if (s >= 8 && s - 8 < e->nhist && e->hist[s - 8].path[0] && exists(e->hist[s - 8].path)) return e->hist[s - 8].path;   /* 8+k: history picture k */
    if (s < e->nshots && exists(e->shot_path[s])) return e->shot_path[s];
    if (e->nshots && exists(e->shot_path[0])) return e->shot_path[0];
    if (e->icon_path[0] && exists(e->icon_path)) return e->icon_path;
    return NULL;
}

static Img *hero_get(int i, int s, int h) { return cache_backdrop(backdrop_src(i, s), h); }

#define SHOT_W 336
#define SHOT_H 252
static Img *shot_get(int i, int s)
{
    Entry *e = &g_apps[i];
    return s < e->nshots ? cache_picture(e->shot_path[s], SHOT_W, SHOT_H, 16) : NULL;
}

/* The page behind everything: dotted background, then the backdrop picture on top. */
static uint16_t *g_bg;
static void draw_backdrop(Canvas *cv, Img *hero, int h)
{
    if (g_phase == PH_RECORD) {   /* identify the picture by a few of its pixels (a freed one's address can come back) */
        int v[24] = { 3, h, hero ? hero->w : 0, hero ? hero->h : 0 };
        for (int i = 0; hero && i < 20; i++) v[4 + i] = hero->px[(size_t)(i * 7919) % ((size_t)hero->w * hero->h)];
        hash_ints(v, 24);
        return;
    }
    if (g_phase == PH_CONTENT) return;
    if (!g_bg) {
        g_bg = malloc(SCREEN_W * SCREEN_H * 2);
        Canvas b = { g_bg, SCREEN_W, SCREEN_H };
        draw_fill(&b, 0, 0, SCREEN_W, SCREEN_H, C_BG);
        for (int y = 11; y < SCREEN_H; y += 22)
            for (int x = 11; x < SCREEN_W; x += 22) draw_fill(&b, x, y, 2, 2, C_DOT);
    }
    memcpy(cv->px, g_bg, SCREEN_W * SCREEN_H * 2);
    if (hero && hero->w == SCREEN_W) memcpy(cv->px, hero->px, (size_t)SCREEN_W * (hero->h < h ? hero->h : h) * 2);
}

/* ---------------------------------------------------------------- status (clock, Wi-Fi, battery) */
static char g_clock[16];
static int g_wifi = -1, g_batt = -1;
static double g_status_t = -100;

static bool status_poll(double t)
{
    char clk[16];
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    int h12 = tm.tm_hour % 12 ? tm.tm_hour % 12 : 12;
    snprintf(clk, sizeof clk, "%d:%02d %s", h12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    bool changed = strcmp(clk, g_clock) != 0;
    snprintf(g_clock, sizeof g_clock, "%s", clk);
    if (t - g_status_t < 10) return changed;
    g_status_t = t;
    int wifi = 0, batt = -1;
    if (getenv("PC_FAKE_STATUS")) { wifi = 1; batt = 82; }
    else {
        char l[32];
        if (read_line("/sys/class/net/wlan0/operstate", l, sizeof l)) wifi = !strncmp(l, "up", 2);
        if (read_line("/tmp/percBat", l, sizeof l)) { batt = atoi(l); if (batt < 0 || batt > 100) batt = -1; }
    }
    if (wifi != g_wifi || batt != g_batt) changed = true;
    g_wifi = wifi; g_batt = batt;
    return changed;
}

static void top_bar(App *a, Canvas *cv, double t)
{
    (void)a; (void)t;
    if (!g_clock[0]) status_poll(t);
    /* left: the store's badge */
    int x = 12, y = 10, h = 38;
    int w = 7 + 26 + 9 + text_w(F_UI, g_store_name) + 11 + 2 + 11 + text_w(F_UI, "store") + 16;
    shadow(cv, x, y, w, h, 19, 6, 60);
    glass(cv, x, y, w, h, 19, 225);
    if (g_self_icon) P_img_draw(cv, g_self_icon, x + 7, y + 6);
    int tx = P_text(cv, F_UI, x + 7 + 26 + 9, y + 5, g_store_name, C_TEXT) + 11;
    P_draw_fill(cv, tx, y + 10, 2, 18, C_LINE);
    P_text(cv, F_UI, tx + 13, y + 5, "store", C_OR0);

    /* right: Wi-Fi, time, battery */
    int cw = text_w(F_UI, g_clock);
    char pct[8] = ""; if (g_batt >= 0) snprintf(pct, sizeof pct, "%d%%", g_batt);
    int bw = g_batt >= 0 ? 10 + 25 + 6 + text_w(F_SM, pct) : 0;
    w = 14 + 19 + 11 + cw + bw + 14;
    x = SCREEN_W - 12 - w;
    shadow(cv, x, y, w, h, 19, 6, 60);
    glass(cv, x, y, w, h, 19, 225);
    int bx = x + 14;
    for (int i = 0; i < 3; i++) {
        int bh = 6 + i * 4;
        P_draw_round_rect(cv, bx + i * 7, y + 26 - bh, 5, bh, 2, g_wifi > 0 ? C_TEXT : C_LINE);
    }
    if (g_wifi == 0) stroke(cv, bx - 1, y + 11, bx + 19, y + 28, 1, C_RED);
    bx += 19 + 11;
    P_text(cv, F_UI, bx, y + 5, g_clock, C_TEXT);
    if (g_batt >= 0) {
        bx += cw + 10;
        P_draw_round_rect(cv, bx, y + 12, 22, 14, 4, C_DIM);
        P_draw_round_rect(cv, bx + 2, y + 14, 18, 10, 3, C_SURF);
        int fw = 16 * g_batt / 100; if (fw < 2) fw = 2;
        P_draw_round_rect(cv, bx + 3, y + 15, fw, 8, 2, g_batt <= 15 ? C_RED : g_batt <= 30 ? C_AMBER : C_MINT);
        P_draw_round_rect(cv, bx + 22, y + 16, 3, 6, 1, C_DIM);
        P_text(cv, F_SM, bx + 31, y + 8, pct, C_DIM);
    }
}

/* Footer: one frosted pill per button. items holds pairs: button, label. */
static void hint_bar(Canvas *cv, const char *const *items, int n)
{
    int x = 12, y = 438, h = 34;
    for (int i = 0; i < n; i++) {
        const char *k = items[i * 2], *l = items[i * 2 + 1];
        int w = 4 + chip_w(k) + 8 + text_w(F_UI, l) + 14;
        if (x + w > SCREEN_W - 12) break;
        glass(cv, x, y, w, h, 17, 235);
        int cx = x + 4 + chip(cv, x + 4, y + 17, k) + 8;
        P_text(cv, F_UI, cx, y + 3, l, C_TEXT);
        x += w + 8;
    }
}

/* Big accent button with a face-button key inside. */
static void action_button(Canvas *cv, int x, int y, int w, int h, const char *key, const char *label, int style)
{
    uint16_t fg = C_DARK;
    if (style == 0) P_draw_hgrad(cv, x, y, w, h, h / 2, C_OR0, C_OR1);
    else if (style == 1) P_draw_hgrad(cv, x, y, w, h, h / 2, C_GOLD, C_OR0);
    else if (style == 2) { P_draw_round_rect(cv, x, y, w, h, h / 2, C_KEY); fg = C_TEXT; }
    else { P_draw_hgrad(cv, x, y, w, h, h / 2, C_RED, C_RED2); }
    int lw = text_w(F_UI, label), kw = key ? 26 + 10 : 0;
    int sx = x + (w - kw - lw) / 2;
    if (key) {
        P_draw_round_blend(cv, sx, y + (h - 26) / 2, 26, 26, 13, 0, style == 2 ? 90 : 60);
        P_text_center(cv, F_SM, sx + 13, y + (h - 26) / 2 + 1, key, style == 2 ? C_TEXT : C_WHITE);
    }
    P_text(cv, F_UI, sx + kw, y + (h - F_UI->line_h) / 2, label, fg);
}

/* ---------------------------------------------------------------- home screen */
static const char *tab_names[TAB_N] = { "All", "Installed", "Updates", "Manage" };
#define GRID_COLS 5
#define GRID_Y 300
#define TILE_W 104
#define ICON_S 88

static void notice(Canvas *cv, int y, const char *msg, uint16_t col)
{
    int w = text_w(F_SM, msg) + 28;
    glass(cv, 12, y, w, 28, 14, 225);
    P_draw_circle(cv, 25, y + 14, 4, col);
    P_text(cv, F_SM, 34, y + 2, msg, col == C_FAINT ? C_DIM : col);
}

static void app_card(Canvas *cv, const Entry *e, const char *empty)
{
    int x = 16, y = 112, w = SCREEN_W - 32, h = 116;
    shadow(cv, x, y, w, h, 24, 14, 110);
    glass(cv, x, y, w, h, 24, 205);
    if (!e) {
        if (g_self_icon) P_img_draw(cv, g_self_icon, x + 24, y + (h - 26) / 2);
        text_clip(cv, F_BIG, x + 64, y + (h - F_BIG->line_h) / 2, empty, C_DIM, w - 90);
        return;
    }
    int ix = x + 18, iy = y + (h - 80) / 2;
    shadow(cv, ix, iy, 80, 80, 20, 8, 90);
    if (e->icon_mid) P_img_draw(cv, e->icon_mid, ix, iy); else icon_placeholder(cv, ix, iy, 80, e);

    const char *lab; int style;
    switch (e->state) {
    case ST_NONE: lab = "GET"; style = 0; break;
    case ST_UPDATE: case ST_UNKNOWN: lab = "UPDATE"; style = 1; break;
    default: lab = "INSTALLED"; style = 2; break;
    }
    int bw = text_w(F_UI, lab) + 36 + 40, bh = 46;
    if (bw < 150) bw = 150;
    int bx = x + w - 18 - bw, by = y + (h - bh) / 2;
    if (style == 2) {
        P_draw_round_rect(cv, bx, by, bw, bh, bh / 2, C_SURF2);
        int lw = text_w(F_UI, lab), sx = bx + (bw - lw - 28) / 2;
        P_draw_circle(cv, sx + 10, by + bh / 2, 10, C_MINT);
        mark_check(cv, sx + 10, by + bh / 2, C_DARK);
        P_text(cv, F_UI, sx + 28, by + (bh - F_UI->line_h) / 2, lab, C_MINT);
    } else action_button(cv, bx, by, bw, bh, "Y", lab, style);

    int tx = x + 116, tw = bx - tx - 14;
    text_clip(cv, F_BIG, tx, y + 12, e->name, C_TEXT, tw);
    byline(cv, tx, y + 50, e, tw);
    char v[40], sz[24];
    snprintf(v, sizeof v, "v%s", e->version);
    fmt_size(e->size, sz, sizeof sz);
    int px = tx;
    px += tag(cv, px, y + 80, v, C_MINT, C_MINT, 50) + 6;
    px += tag(cv, px, y + 80, sz, C_DIM, C_WHITE, 22) + 6;
    if (e->state == ST_UPDATE && px + 90 < bx) tag(cv, px, y + 80, "new version", C_GOLD, C_GOLD, 45);
}

static void tab_bar(App *a, Canvas *cv, int y)
{
    char lab[TAB_N][32];
    int idx[MAX_APPS], tw[TAB_N], total = 6 + chip_w("L1") + 8 + chip_w("R1") + 6;
    for (int i = 0; i < TAB_N; i++) {
        int c = i == TAB_MANAGE ? g_nloc : tab_list(i, idx);
        if (i == TAB_ALL || (c && i != TAB_MANAGE)) snprintf(lab[i], 32, "%s %d", tab_names[i], c); else snprintf(lab[i], 32, "%s", tab_names[i]);
        tw[i] = text_w(F_UI, lab[i]) + 24;
        total += tw[i] + 4;
    }
    int h = 44, x = (SCREEN_W - total) / 2;
    shadow(cv, x, y, total, h, 22, 8, 70);
    glass(cv, x, y, total, h, 22, 235);
    int cx = x + 6 + chip(cv, x + 6, y + h / 2, "L1") + 6;
    for (int i = 0; i < TAB_N; i++) {
        bool on = i == a->tab;
        if (on) P_draw_hgrad(cv, cx, y + 5, tw[i], h - 10, (h - 10) / 2, C_OR0, C_OR1);
        uint16_t col = on ? C_DARK : (i == TAB_UPDATES && updates_count()) ? C_GOLD : C_DIM;
        P_text_center(cv, F_UI, cx + tw[i] / 2, y + (h - F_UI->line_h) / 2, lab[i], col);
        cx += tw[i] + 4;
    }
    chip(cv, cx + 2, y + h / 2, "R1");
}

static void grid(App *a, Canvas *cv, const int *idx, int n)
{
    int sel = a->sel[a->tab];
    int row = sel / GRID_COLS, rows = (n + GRID_COLS - 1) / GRID_COLS;
    int gap = (SCREEN_W - 2 * 22 - GRID_COLS * TILE_W) / (GRID_COLS - 1);
    for (int k = 0; k < GRID_COLS; k++) {
        int j = row * GRID_COLS + k;
        if (j >= n) break;
        const Entry *e = &g_apps[idx[j]];
        int tx = 22 + k * (TILE_W + gap), ix = tx + (TILE_W - ICON_S) / 2, iy = GRID_Y;
        bool on = j == sel;
        if (on) {
            shadow(cv, ix - 6, iy - 6, ICON_S + 12, ICON_S + 12, 28, 12, 120);
            P_draw_round_rect(cv, ix - 6, iy - 6, ICON_S + 12, ICON_S + 12, 28, C_WHITE);
            P_draw_round_rect(cv, ix - 3, iy - 3, ICON_S + 6, ICON_S + 6, 25, C_BG);
        }
        if (e->icon) P_img_draw(cv, e->icon, ix + (ICON_S - e->icon->w) / 2, iy + (ICON_S - e->icon->h) / 2);
        else icon_placeholder(cv, ix, iy, ICON_S, e);
        int bx = ix + ICON_S - 4, by = iy + 4;
        if (e->state == ST_UPDATE || e->state == ST_UNKNOWN) {
            P_draw_circle(cv, bx, by, 13, C_BG); P_draw_circle(cv, bx, by, 11, C_GOLD); mark_down(cv, bx, by, C_DARK);
        } else if (e->state == ST_OK) {
            P_draw_circle(cv, bx, by, 13, C_BG); P_draw_circle(cv, bx, by, 11, C_MINT); mark_check(cv, bx, by, C_DARK);
        }
        char nm[80]; clip_str(F_SM, e->name, TILE_W + gap - 4, nm, sizeof nm);
        P_text_center(cv, F_SM, tx + TILE_W / 2, iy + ICON_S + 10, nm, on ? C_TEXT : C_FAINT);
    }
    if (rows > 1) {   /* which row of icons is showing */
        int dy = GRID_Y + ICON_S / 2 - (rows - 1) * 7;
        for (int r = 0; r < rows; r++) {
            if (r == row) P_draw_round_rect(cv, SCREEN_W - 12, dy + r * 14 - 7, 6, 14, 3, C_OR0);
            else P_draw_circle(cv, SCREEN_W - 9, dy + r * 14, 2, C_LINE);
        }
    }
}

static void manage_list(App *a, Canvas *cv)
{
    int y0 = 118;
    if (!g_nloc) { P_text_center(cv, F_BIG, SCREEN_W / 2, 240, "No apps found on the SD card.", C_DIM); return; }
    int *sel = &a->sel[TAB_MANAGE], *scr = &a->scroll[TAB_MANAGE];
    if (*sel >= g_nloc) *sel = g_nloc - 1;
    if (*sel < 0) *sel = 0;
    if (*sel < *scr) *scr = *sel;
    if (*sel >= *scr + MROWS) *scr = *sel - MROWS + 1;
    int w = SCREEN_W - 32 - 12;
    for (int r = 0; r < MROWS && *scr + r < g_nloc; r++) {
        Local *l = &g_loc[*scr + r];
        bool on = *scr + r == *sel;
        int x = 16, y = y0 + r * 52;
        glass(cv, x, y, w, 46, 14, 215);
        if (on) { P_draw_round_rect(cv, x - 2, y - 2, w + 4, 50, 16, C_WHITE); P_draw_round_rect(cv, x, y, w, 46, 14, C_SURF2); }
        if (!l->icon && !l->icon_tried) { l->icon_tried = true; l->icon = img_load(l->icon_path, 34, 34); img_round(l->icon, 9); }
        if (l->icon) P_img_draw(cv, l->icon, x + 8 + (34 - l->icon->w) / 2, y + 6 + (34 - l->icon->h) / 2);
        else { P_draw_round_rect(cv, x + 8, y + 6, 34, 34, 9, C_KEY); char c1[2] = { l->label[0], 0 }; P_text_center(cv, F_UI, x + 25, y + 9, c1, C_DIM); }
        int rx = x + w - 14;
        char sz[24];
        if (l->kb >= 0) fmt_size(l->kb * 1024L, sz, sizeof sz); else snprintf(sz, sizeof sz, "...");
        int sw = text_w(F_SM, sz);
        P_text(cv, F_SM, rx - sw, y + 11, sz, l->kb >= 50 * 1024 ? C_GOLD : C_DIM);
        rx -= sw + 10;
        const char *tg = l->self ? "this store" : l->system ? "RedOnion" : NULL;
        if (tg) { int tw = text_w(F_SM, tg) + 20; tag(cv, rx - tw, y + 10, tg, l->self ? C_OR0 : C_LAV, l->self ? C_OR0 : C_LAV, 45); rx -= tw + 10; }
        text_clip(cv, F_UI, x + 54, y + 9, l->label, on ? C_TEXT : C_DIM, rx - (x + 54) - 6);
    }
    if (g_nloc > MROWS) {
        int th = MROWS * 52 - 6, bh = th * MROWS / g_nloc, by = y0 + (th - bh) * *scr / (g_nloc - MROWS);
        P_draw_round_rect(cv, SCREEN_W - 14, by, 5, bh, 2, C_OR0);
    }
}

static void draw_home(App *a, Canvas *cv, double t)
{
    if (a->tab == TAB_MANAGE) {
        draw_backdrop(cv, NULL, 0);
        top_bar(a, cv, t);
        tab_bar(a, cv, 62);
        manage_list(a, cv);
        static const char *const hm[] = { "X", "Remove", "L1/R1", "Lists", "SELECT", "Help" };
        hint_bar(cv, hm, 3);
        return;
    }
    int idx[MAX_APPS], n = tab_list(a->tab, idx);
    int *sel = &a->sel[a->tab];
    if (*sel >= n) *sel = n - 1;
    if (*sel < 0) *sel = 0;
    const Entry *e = n ? &g_apps[idx[*sel]] : NULL;
    draw_backdrop(cv, n ? hero_get(idx[*sel], 0, 236) : NULL, 236);
    top_bar(a, cv, t);
    if (a->net == 2)
        notice(cv, 62, a->had_cache ? "Offline, showing the saved list. START to retry." : "No connection. Turn on Wi-Fi, then press START.", C_AMBER);
    else if (a->net == 0 && g_job.kind == JOB_REFRESH) {
        static const char *dots[4] = { "", ".", "..", "..." };
        char m[64]; snprintf(m, sizeof m, "Checking the store%s", dots[(int)(t * 3) % 4]);
        notice(cv, 62, m, C_FAINT);
    }
    const char *empty = a->tab == TAB_UPDATES ? "Everything is up to date." : a->tab == TAB_INSTALLED ? "Nothing from the store yet." :
                        a->net == 0 ? "Loading the store..." : "The store list is empty.";
    app_card(cv, e, empty);
    tab_bar(a, cv, 240);
    if (n) grid(a, cv, idx, n);
    static const char *const h[] = { "A", "Open", "Y", "Get", "X", "History", "START", "Refresh", "SELECT", "Help" };
    hint_bar(cv, h, 5);
}

/* ---------------------------------------------------------------- app page */
#define DESC_X 32
#define DESC_Y 344
#define DESC_W (SCREEN_W - 64 - 10)
#define DESC_VIS 3

static int detail_lines(const Entry *e, int maxw)
{
    int n = wrap(F_UI, e->desc ? e->desc : "", maxw, 0);
    if (e->changes[0] && n < MAX_LINES - 2) {
        g_lines[n++][0] = 0;
        char c[320]; snprintf(c, sizeof c, "New in %s: %s", e->version, e->changes);
        n = wrap(F_UI, c, maxw, n);
    }
    if (n < MAX_LINES - 2) {
        char info[200];
        g_lines[n++][0] = 0;
        snprintf(info, sizeof info, "Installs to App/%s", e->folder);
        n = wrap(F_UI, info, maxw, n);
    }
    return n;
}

/* ---------------------------------------------------------------- history timeline */
#define HIMG_W 368
#define HIMG_H 276
static Img *hist_img(int i, int k) { return cache_picture(g_apps[i].hist[k].path, HIMG_W, HIMG_H, 16); }

static void draw_history(App *a, Canvas *cv, double t)
{
    Entry *e = &g_apps[a->cur];
    int n = e->nhist;
    if (a->hsel >= n) a->hsel = n - 1;
    if (a->hsel < 0) a->hsel = 0;
    draw_backdrop(cv, hero_get(a->cur, 8 + a->hsel, 330), 330);
    top_bar(a, cv, t);
    if (!n) return;
    Hist *h = &e->hist[a->hsel];

    /* timeline, oldest at the top */
    int px = 16, py = 58, pw = 224, ph = 374;
    shadow(cv, px, py, pw, ph, 20, 10, 90);
    glass(cv, px, py, pw, ph, 20, 225);
    P_text(cv, F_SM, px + 16, py + 10, e->self ? "STORE HISTORY" : "THE STORY SO FAR", C_FAINT);
    const int step = 60, vis = 5, top = py + 54;
    int first = a->hsel - vis / 2;
    if (first > n - vis) first = n - vis;
    if (first < 0) first = 0;
    int last = first + vis < n ? first + vis : n;
    int lx = px + 26;
    if (last - first > 1) P_draw_fill(cv, lx - 1, top, 3, (last - first - 1) * step, C_LINE);
    if (first > 0) P_draw_fill(cv, lx - 1, top - 24, 3, 24, C_LINE);
    if (last < n) P_draw_fill(cv, lx - 1, top + (last - first - 1) * step, 3, 30, C_LINE);
    for (int k = first; k < last; k++) {
        int ny = top + (k - first) * step;
        bool on = k == a->hsel, today = k == n - 1;
        if (on) { P_draw_circle(cv, lx, ny, 11, C_OR1); P_draw_circle(cv, lx, ny, 6, C_WHITE); }
        else P_draw_circle(cv, lx, ny, 6, today ? C_OR0 : C_DIM);
        Hist *hk = &e->hist[k];
        int tx = lx + 22;
        int nx = P_text(cv, F_UI, tx, ny - 22, hk->label[0] ? hk->label : "?", on ? C_TEXT : C_DIM);
        if (today) tag(cv, nx + 8, ny - 20, "TODAY", C_OR0, C_OR0, 50);
        text_clip(cv, F_SM, tx, ny + 2, hk->date, on ? C_OR0 : C_FAINT, px + pw - tx - 10);
    }

    /* the picture from that time */
    int ix = SCREEN_W - 16 - HIMG_W, iy = 58;
    shadow(cv, ix, iy, HIMG_W, HIMG_H, 16, 16, 140);
    Img *im = hist_img(a->cur, a->hsel);
    if (im) {
        if (im->w < HIMG_W || im->h < HIMG_H) P_draw_round_rect(cv, ix, iy, HIMG_W, HIMG_H, 16, C_DARK);
        P_img_draw(cv, im, ix + (HIMG_W - im->w) / 2, iy + (HIMG_H - im->h) / 2);
    } else {
        glass(cv, ix, iy, HIMG_W, HIMG_H, 16, 230);
        if (e->icon) P_img_draw(cv, e->icon, ix + (HIMG_W - ICON_S) / 2, iy + (HIMG_H - ICON_S) / 2 - 16);
        P_text_center(cv, F_SM, ix + HIMG_W / 2, iy + HIMG_H / 2 + 40, h->path[0] ? "Loading the picture..." : "No picture from this time", C_FAINT);
    }

    /* what happened */
    text_clip(cv, F_UI, ix, iy + HIMG_H + 4, h->title, C_TEXT, HIMG_W);
    int nl = wrap(F_SM, h->text, HIMG_W, 0);
    for (int i = 0; i < nl && i < 3; i++) P_text(cv, F_SM, ix, iy + HIMG_H + 32 + i * 21, g_lines[i], C_DIM);

    static const char *const hh[] = { "UP/DOWN", "Timeline", "B", "Back" };
    hint_bar(cv, hh, 2);
    (void)nl;
}

static void draw_detail(App *a, Canvas *cv, double t)
{
    Entry *e = &g_apps[a->cur];
    if (a->shot >= e->nshots) a->shot = 0;
    draw_backdrop(cv, hero_get(a->cur, a->shot, 330), 330);
    top_bar(a, cv, t);

    /* screenshot */
    int sx = 16, sy = 60;
    shadow(cv, sx, sy, SHOT_W, SHOT_H, 16, 16, 140);
    Img *s = shot_get(a->cur, a->shot);
    if (s) {
        if (s->w < SHOT_W || s->h < SHOT_H) P_draw_round_rect(cv, sx, sy, SHOT_W, SHOT_H, 16, C_DARK);
        P_img_draw(cv, s, sx + (SHOT_W - s->w) / 2, sy + (SHOT_H - s->h) / 2);
    } else {
        glass(cv, sx, sy, SHOT_W, SHOT_H, 16, 230);
        if (e->icon) P_img_draw(cv, e->icon, sx + (SHOT_W - ICON_S) / 2, sy + (SHOT_H - ICON_S) / 2);
        else P_text_center(cv, F_UI, sx + SHOT_W / 2, sy + SHOT_H / 2 - 14, e->nshots ? "Loading pictures..." : "No pictures yet", C_DIM);
    }
    if (e->nshots > 1) {
        int dw = 0;
        for (int i = 0; i < e->nshots; i++) dw += (i == a->shot ? 22 : 8) + 6;
        int dx = sx + (SHOT_W - dw + 6) / 2, dy = sy + SHOT_H + 12;
        for (int i = 0; i < e->nshots; i++) {
            if (i == a->shot) { P_draw_hgrad(cv, dx, dy, 22, 8, 4, C_OR0, C_OR1); dx += 28; }
            else { P_draw_round_rect(cv, dx, dy, 8, 8, 4, C_LINE); dx += 14; }
        }
    }

    /* info column */
    int rx = 368, rw = SCREEN_W - 16 - rx;
    shadow(cv, rx, 60, 80, 80, 20, 8, 100);
    if (e->icon_mid) P_img_draw(cv, e->icon_mid, rx, 60); else icon_placeholder(cv, rx, 60, 80, e);
    char v[40], sz[24];
    snprintf(v, sizeof v, "v%s", e->version);
    fmt_size(e->size, sz, sizeof sz);
    tag(cv, rx + 96, 66, v, C_MINT, C_MINT, 50);
    tag(cv, rx + 96, 100, sz, C_DIM, C_WHITE, 22);
    text_clip(cv, F_BIG, rx, 150, e->name, C_TEXT, rw);
    byline(cv, rx, 188, e, rw);
    char st[96]; uint16_t sc;
    switch (e->state) {
    case ST_NONE: snprintf(st, sizeof st, "Not installed"); sc = C_FAINT; break;
    case ST_UPDATE: snprintf(st, sizeof st, "Update: v%s to v%s", e->inst_ver, e->version); sc = C_GOLD; break;
    case ST_UNKNOWN: snprintf(st, sizeof st, "Older copy on your SD card"); sc = C_GOLD; break;
    default: snprintf(st, sizeof st, "Installed, up to date"); sc = C_MINT; break;
    }
    P_draw_circle(cv, rx + 5, 224, 4, sc);
    text_clip(cv, F_SM, rx + 16, 212, st, sc == C_FAINT ? C_DIM : sc, rw - 16);
    const char *lab = e->state == ST_NONE ? "INSTALL" : e->state == ST_OK ? "REINSTALL" : "UPDATE";
    action_button(cv, rx, 246, rw, 46, "A", lab, e->state == ST_NONE ? 0 : e->state == ST_OK ? 2 : 1);
    if (e->state != ST_NONE && !e->self) {
        glass(cv, rx, 300, rw, 34, 17, 235);
        int lw = chip_w("X") + 8 + text_w(F_UI, "Remove"), bx = rx + (rw - lw) / 2;
        bx += chip(cv, bx, 317, "X") + 8;
        P_text(cv, F_UI, bx, 303, "Remove", C_RED);
    }

    /* description */
    int cy = 340 - 4;
    glass(cv, 16, cy, SCREEN_W - 32, 96, 18, 235);
    int n = detail_lines(e, DESC_W);
    if (a->dscroll > n - DESC_VIS) a->dscroll = n - DESC_VIS;
    if (a->dscroll < 0) a->dscroll = 0;
    for (int i = 0; i < DESC_VIS && a->dscroll + i < n; i++) {
        const char *l = g_lines[a->dscroll + i];
        uint16_t col = !strncmp(l, "New in ", 7) || !strncmp(l, "Installs to", 11) ? C_DIM : C_TEXT;
        P_text(cv, F_UI, DESC_X, DESC_Y + i * F_UI->line_h, l, col);
    }
    if (n > DESC_VIS) {
        int th = 96 - 20, bh = th * DESC_VIS / n, bby = cy + 10 + (th - bh) * a->dscroll / (n - DESC_VIS);
        P_draw_round_rect(cv, SCREEN_W - 30, bby, 4, bh, 2, C_OR0);
    }

    const char *h[10]; int nh = 0;
    h[nh * 2] = "A"; h[nh * 2 + 1] = action_word(e); nh++;
    if (e->nhist) { h[nh * 2] = "Y"; h[nh * 2 + 1] = "History"; nh++; }
    if (e->state != ST_NONE && !e->self) { h[nh * 2] = "X"; h[nh * 2 + 1] = "Remove"; nh++; }
    h[nh * 2] = "B"; h[nh * 2 + 1] = "Back"; nh++;
    if (e->nshots > 1) { h[nh * 2] = "< >"; h[nh * 2 + 1] = "Photos"; nh++; }
    hint_bar(cv, h, nh);
}

/* ---------------------------------------------------------------- dialogs */
static void modal_card(Canvas *cv, int h, int *x, int *y, int *w)
{
    P_draw_blend_rect(cv, 0, 0, SCREEN_W, SCREEN_H, 0, 150);
    *w = 540; *x = (SCREEN_W - *w) / 2; *y = (SCREEN_H - h) / 2 - 10;
    shadow(cv, *x, *y, *w, h, 26, 18, 160);
    P_draw_round_rect(cv, *x, *y, *w, h, 26, C_SURF);
}

static void draw_progress(App *a, Canvas *cv, double t)
{
    int x, y, w, h = 196;
    modal_card(cv, h, &x, &y, &w);
    Entry *e = g_job.entry >= 0 ? &g_apps[g_job.entry] : NULL;
    const Img *pic = g_job.kind == JOB_REMOVE ? a->rm_icon : e ? e->icon_mid : NULL;
    if (pic) P_img_draw(cv, pic, x + 24 + (80 - pic->w) / 2, y + 24 + (80 - pic->h) / 2);
    else if (g_job.kind == JOB_REMOVE) { P_draw_hgrad(cv, x + 24, y + 24, 80, 80, 20, C_SURF2, C_KEY); }
    else icon_placeholder(cv, x + 24, y + 24, 80, e);
    char title[96], st[120], pct[16] = "";
    if (g_job.kind == JOB_REMOVE) snprintf(title, sizeof title, "Removing %s", a->rm_label);
    else snprintf(title, sizeof title, "%s %s", e && e->state != ST_NONE ? "Updating" : "Installing", e ? e->name : "");
    text_clip(cv, F_BIG, x + 124, y + 30, title, C_TEXT, w - 148);
    job_status_text(st, sizeof st);
    if (!st[0]) snprintf(st, sizeof st, "Starting...");
    double frac = -1;
    if (g_job.kind == JOB_INSTALL && e && e->size > 0 && !strncmp(st, "Downloading", 11)) {
        long got = file_size(DL_FILE);
        frac = got > 0 ? (double)got / e->size : 0;
        if (frac > 1) frac = 1;
        char sz1[24], sz2[24]; fmt_size(got > 0 ? got : 0, sz1, sizeof sz1); fmt_size(e->size, sz2, sizeof sz2);
        snprintf(st, sizeof st, "Downloading  %s of %s", got > 0 ? sz1 : "0 KB", sz2);
        snprintf(pct, sizeof pct, "%d%%", (int)(frac * 100));
    } else if (!strncmp(st, "Checking", 8)) frac = 0.92;
    else if (!strncmp(st, "Unpacking", 9)) frac = 0.95;
    else if (!strncmp(st, "Copying", 7)) frac = 0.98;
    text_clip(cv, F_SM, x + 124, y + 70, st, C_DIM, w - 148 - 50);
    if (pct[0]) P_text_right(cv, F_SM, x + w - 24, y + 70, pct, C_OR0);
    int bx = x + 24, bw = w - 48, by = y + 126;
    P_draw_round_rect(cv, bx, by, bw, 12, 6, C_KEY);
    if (frac >= 0) {
        int fw = (int)(bw * frac);
        if (fw >= 12) P_draw_hgrad(cv, bx, by, fw, 12, 6, C_OR0, C_OR1);
    } else {   /* unknown length: a sliding block */
        int pos = (int)((t * 0.7 - (long)(t * 0.7)) * (bw + 120)) - 120;
        int s = pos < 0 ? 0 : pos, e2 = pos + 120 > bw ? bw : pos + 120;
        if (e2 - s >= 12) P_draw_hgrad(cv, bx + s, by, e2 - s, 12, 6, C_OR0, C_OR1);
    }
    bool can_cancel = g_job.kind == JOB_INSTALL && !strncmp(st, "Downloading", 11);
    if (can_cancel) {
        int lw = chip_w("B") + 8 + text_w(F_SM, "Cancel"), cx = x + (w - lw) / 2;
        cx += chip(cv, cx, y + h - 26, "B") + 8;
        P_text(cv, F_SM, cx, y + h - 38, "Cancel", C_DIM);
    } else P_text_center(cv, F_SM, x + w / 2, y + h - 38, "Please don't turn off the device", C_FAINT);
}

static void draw_result(App *a, Canvas *cv)
{
    int x, y, w, h = 220;
    modal_card(cv, h, &x, &y, &w);
    Entry *e = &g_apps[g_job.entry >= 0 ? g_job.entry : a->cur];
    int cx = x + w / 2;
    P_draw_circle(cv, cx, y + 40, 22, a->result_ok ? C_MINT : C_RED);
    if (a->result_ok) { stroke(cv, cx - 9, y + 40, cx - 3, y + 47, 2, C_DARK); stroke(cv, cx - 3, y + 47, cx + 10, y + 33, 2, C_DARK); }
    else { stroke(cv, cx - 7, y + 33, cx + 7, y + 47, 2, C_DARK); stroke(cv, cx + 7, y + 33, cx - 7, y + 47, 2, C_DARK); }
    (void)e;
    P_text_center(cv, F_BIG, cx, y + 70, a->result_title, C_TEXT);
    int n = wrap(F_UI, a->result_text, w - 60, 0);
    for (int i = 0; i < n && i < 2; i++) P_text_center(cv, F_UI, cx, y + 108 + i * F_UI->line_h, g_lines[i], C_DIM);
    const char *lab = a->result_restart ? "Restart" : "OK";
    int bw = text_w(F_UI, lab) + 36 + 60;
    action_button(cv, cx - bw / 2, y + h - 56, bw, 42, "A", lab, a->result_ok ? 0 : 2);
}

static void draw_confirm(App *a, Canvas *cv)
{
    int x, y, w, h = 220;
    modal_card(cv, h, &x, &y, &w);
    if (a->rm_icon) P_img_draw(cv, a->rm_icon, x + 24 + (80 - a->rm_icon->w) / 2, y + 24 + (80 - a->rm_icon->h) / 2);
    else { P_draw_hgrad(cv, x + 24, y + 24, 80, 80, 20, C_SURF2, C_KEY); char c1[2] = { a->rm_label[0], 0 }; P_text_center(cv, F_HUGE, x + 64, y + 39, c1, C_DIM); }
    char t[96]; snprintf(t, sizeof t, "Remove %s?", a->rm_label);
    text_clip(cv, F_BIG, x + 124, y + 26, t, C_TEXT, w - 148);
    char m[240];
    if (!strcmp(a->rm_folder, "ClaudeAgent")) snprintf(m, sizeof m, "This deletes App/%s. Claude won't be able to reach this Miyoo until it's installed again.", a->rm_folder);
    else if (a->rm_system) snprintf(m, sizeof m, "This deletes App/%s. It came with RedOnion, so an update may bring it back.", a->rm_folder);
    else snprintf(m, sizeof m, "This deletes App/%s, with its settings and saved data.", a->rm_folder);
    int n = wrap(F_SM, m, w - 148, 0);
    for (int i = 0; i < n && i < 3; i++) P_text(cv, F_SM, x + 124, y + 66 + i * F_SM->line_h, g_lines[i], C_DIM);
    int bw = 200, gap = 16, bx = x + w / 2 - bw - gap / 2, by = y + h - 62;
    action_button(cv, bx, by, bw, 44, "A", "Remove", 3);
    action_button(cv, bx + bw + gap, by, bw, 44, "B", "Keep", 2);
}

static void draw_help(Canvas *cv)
{
    int x, y, w, h = 400;
    modal_card(cv, h, &x, &y, &w);
    if (g_self_icon) P_img_draw(cv, g_self_icon, x + 28, y + 24);
    P_text(cv, F_BIG, x + 64, y + 18, "Garlic Store", C_TEXT);
    P_text_right(cv, F_SM, x + w - 28, y + 26, "v" APP_VERSION, C_FAINT);
    static const char *lines[][2] = {
        { "D-PAD", "choose an app" }, { "A", "open the app's page" }, { "Y", "get or update" }, { "X", "the store's history" },
        { "X", "remove (app page, Manage)" }, { "L1/R1", "All, Installed, Updates, Manage" }, { "START", "check the store again" },
        { "MENU", "quit" },
    };
    for (unsigned i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        int ly = y + 76 + i * 34;
        chip(cv, x + 40, ly + 13, lines[i][0]);
        text_clip(cv, F_UI, x + 150, ly, lines[i][1], C_TEXT, w - 150 - 24);
    }
    P_text_center(cv, F_SM, x + w / 2, y + h - 36, "Manage lists every app on the SD card, store or not.", C_FAINT);
}

static void bases_reset(void) { for (int i = 0; i < NBASE; i++) g_base[i].hash = 0; }

static void render_view(App *a, Canvas *cv, double t)
{
    if (a->view == V_HISTORY) draw_history(a, cv, t);
    else if (a->view == V_DETAIL) draw_detail(a, cv, t);
    else draw_home(a, cv, t);
}

/* Find or build the base layer for the screen as it is now. Returns true if it had to be built. */
static bool base_for(App *a, double t, Base **out)
{
    g_phase = PH_RECORD; g_hash = 1469598103934665603ULL;
    Canvas dummy = { NULL, SCREEN_W, SCREEN_H };
    render_view(a, &dummy, t);
    uint64_t h = g_hash;
    Base *b = NULL, *old = NULL;
    for (int i = 0; i < NBASE; i++) {
        if (g_base[i].hash == h && g_base[i].px) { b = &g_base[i]; break; }
        if (!old || g_base[i].use < old->use) old = &g_base[i];
    }
    bool built = false;
    if (!b) {
        b = old;
        if (!b->px) b->px = malloc(SCREEN_W * SCREEN_H * 2);
        Canvas bc = { b->px, SCREEN_W, SCREEN_H };
        g_phase = PH_BASE;
        render_view(a, &bc, t);
        b->hash = h;
        built = true;
    }
    b->use = ++g_base_clock;
    g_phase = PH_ALL;
    *out = b;
    return built;
}

static void render(App *a, Canvas *cv, double t)
{
    Base *b;
    base_for(a, t, &b);
    memcpy(cv->px, b->px, SCREEN_W * SCREEN_H * 2);
    g_phase = PH_CONTENT;
    render_view(a, cv, t);
    g_phase = PH_ALL;
    switch (a->modal) {
    case M_PROGRESS: draw_progress(a, cv, t); break;
    case M_RESULT: draw_result(a, cv); break;
    case M_CONFIRM_REMOVE: draw_confirm(a, cv); break;
    case M_HELP: draw_help(cv); break;
    }
    if (t < a->toast_until) {
        int w = text_w(F_UI, a->toast) + 44, x = (SCREEN_W - w) / 2, y = 386;
        shadow(cv, x, y, w, 42, 21, 10, 120);
        P_draw_hgrad(cv, x, y, w, 42, 21, C_OR0, C_OR1);
        P_text_center(cv, F_UI, SCREEN_W / 2, y + 7, a->toast, C_DARK);
    }
}

/* ---------------------------------------------------------------- decode ahead while idle */
/* Decode one picture the user is likely to see next. Returns true if it did any work. */
static bool base_for(App *a, double t, Base **out);
/* Build the base layer for a nearby selection (sel points at the value to vary). */
static bool preload_bases(App *a, int *sel, int n, int around)
{
    int keep = *sel;
    bool built = false;
    for (int d = 1; d < n && d < 9 && !built; d++) {
        int j = around + (d % 2 ? (d + 1) / 2 : -(d / 2));
        if (j < 0 || j >= n) continue;
        *sel = j;
        Base *b;
        built = base_for(a, now_s(), &b);
    }
    *sel = keep;
    return built;
}

static bool preload_step(App *a)
{
    unsigned before = g_loads;
    if (a->view == V_HISTORY) {
        Entry *e = &g_apps[a->cur];
        for (int k = 0; k < e->nhist && g_loads == before; k++) { hist_img(a->cur, k); hero_get(a->cur, 8 + k, 330); }
        return g_loads != before || preload_bases(a, &a->hsel, e->nhist, a->hsel);
    }
    if (a->view == V_DETAIL) {
        Entry *e = &g_apps[a->cur];
        for (int k = 0; k < e->nshots && g_loads == before; k++) { shot_get(a->cur, k); hero_get(a->cur, k, 330); }
        if (g_loads == before && e->nhist) { hist_img(a->cur, 0); hero_get(a->cur, 8, 330); }
        return g_loads != before || (e->nshots > 1 && preload_bases(a, &a->shot, e->nshots, a->shot));
    }
    if (a->tab == TAB_MANAGE) return false;
    int idx[MAX_APPS], n = tab_list(a->tab, idx), sel = a->sel[a->tab];
    if (sel >= n) sel = n - 1;
    if (sel < 0) sel = 0;
    for (int d = 0; d < n && d < 12 && g_loads == before; d++) {   /* nearest icons first */
        int j = ((sel + (d % 2 ? (d + 1) / 2 : -(d / 2))) % n + n) % n;
        hero_get(idx[j], 0, 236);
    }
    for (int d = 0; d < n && d < 6 && g_loads == before; d++) {
        int j = ((sel + (d % 2 ? (d + 1) / 2 : -(d / 2))) % n + n) % n;
        hero_get(idx[j], 0, 330);
        if (g_loads == before) shot_get(idx[j], 0);
    }
    return g_loads != before || preload_bases(a, &a->sel[a->tab], n, sel);
}

/* ---------------------------------------------------------------- job results */
static void after_job(App *a)
{
    int kind = g_job_done, rc = g_job_rc;
    g_job_done = 0;
    a->dirty = true;
    if (kind == JOB_REFRESH) {
        if (rc == 0 && store_load(STORE_CACHE)) { a->net = 1; caches_reset(); start_assets(); }
        else { a->net = 2; if (g_napps) toast(a, "Couldn't reach the store. Showing the saved list."); }
    } else if (kind == JOB_ASSETS) {
        load_images();
        caches_reset();
    } else if (kind == JOB_SIZES) {
        sizes_load();
    } else if (kind == JOB_INSTALL || kind == JOB_REMOVE) {
        if (kind == JOB_REMOVE) {
            scan_installed(); locals_scan();
            a->modal = M_NONE;
            if (rc == 0) toast(a, "%s removed", a->rm_label); else toast(a, "Couldn't remove %s", a->rm_label);
            if (a->view == V_DETAIL && a->tab != TAB_ALL && !in_tab(&g_apps[a->cur], a->tab)) a->view = V_LIST;
            if (!g_job.kind && a->net == 1) start_assets();
            return;
        }
        int i = g_job.entry >= 0 ? g_job.entry : a->cur;
        Entry *e = &g_apps[i];
        bool was_update = e->state != ST_NONE;
        scan_installed(); locals_scan();
        char st[160]; job_status_text(st, sizeof st);
        a->modal = M_RESULT; a->result_restart = false;
        if (kind == JOB_REMOVE) {
            a->modal = M_NONE;
            if (rc == 0) toast(a, "%s removed", e->name); else toast(a, "Couldn't remove %s", e->name);
        } else if (rc == 0) {
            a->result_ok = true;
            snprintf(a->result_title, sizeof a->result_title, was_update ? "Updated!" : "Installed!");
            if (e->self) {
                snprintf(a->result_text, sizeof a->result_text, "Garlic Store v%s is ready. It will restart now.", e->version);
                a->result_restart = true;
            } else {
                char port[600];
                snprintf(port, sizeof port, "%s/%s/in_ports", apps_dir(), e->folder);
                snprintf(a->result_text, sizeof a->result_text, "%s v%s is in your %s menu.", e->name, e->version, exists(port) ? "Ports" : "Apps");
            }
        } else if (rc == 143 || rc == 99) {
            a->modal = M_NONE; toast(a, "Download cancelled");
        } else {
            a->result_ok = false;
            snprintf(a->result_title, sizeof a->result_title, "Didn't work");
            snprintf(a->result_text, sizeof a->result_text, "%s", st[0] ? st : "Something went wrong. Check Wi-Fi and try again.");
        }
        if (!g_job.kind && a->net == 1) start_assets();
    }
}

/* ---------------------------------------------------------------- input handling */
static void handle_input(App *a, Input *in)
{
    if (a->modal == M_HELP) {
        for (int b = 0; b < B_COUNT; b++) if (in->pressed[b] && b != B_MENU) a->modal = M_NONE;
        return;
    }
    if (a->modal == M_PROGRESS) {
        char st[64]; job_status_text(st, sizeof st);
        if (in->pressed[B_B] && g_job.kind == JOB_INSTALL && (!st[0] || !strncmp(st, "Downloading", 11))) {
            job_cancel(); unlink(DL_FILE);
            a->modal = M_NONE; toast(a, "Download cancelled");
        }
        return;
    }
    if (a->modal == M_RESULT) {
        if (in->pressed[B_A] || in->pressed[B_B] || in->pressed[B_START]) {
            a->modal = M_NONE;
            if (a->result_restart) a->restart = true;
            if (a->view == V_DETAIL && a->tab != TAB_ALL && !in_tab(&g_apps[a->cur], a->tab)) a->view = V_LIST;
        }
        return;
    }
    if (a->modal == M_CONFIRM_REMOVE) {
        if (in->pressed[B_A]) { a->modal = M_NONE; begin_remove(a); }
        else if (in->pressed[B_B]) a->modal = M_NONE;
        return;
    }
    if (in->pressed[B_SELECT]) { a->modal = M_HELP; return; }
    if (in->pressed[B_START] && !g_job.kind) { a->net = 0; start_refresh(); }

    if (a->view == V_HISTORY) {
        Entry *e = &g_apps[a->cur];
        if (in->pressed[B_B] || in->pressed[B_Y] || in->pressed[B_X]) { a->view = a->hist_back; return; }
        if ((rep(in, B_DOWN) || rep(in, B_RIGHT)) && a->hsel + 1 < e->nhist) a->hsel++;
        if ((rep(in, B_UP) || rep(in, B_LEFT)) && a->hsel > 0) a->hsel--;
        return;
    }
    if (a->view == V_DETAIL) {
        Entry *e = &g_apps[a->cur];
        if (in->pressed[B_B]) { a->view = V_LIST; return; }
        if (in->pressed[B_Y]) {
            if (e->nhist) { a->view = V_HISTORY; a->hsel = 0; a->hist_back = V_DETAIL; }
            else toast(a, "No history for this app yet");
            return;
        }
        if (rep(in, B_DOWN)) a->dscroll++;
        if (rep(in, B_UP)) a->dscroll--;
        if (e->nshots > 1 && rep(in, B_RIGHT)) a->shot = (a->shot + 1) % e->nshots;
        if (e->nshots > 1 && rep(in, B_LEFT)) a->shot = (a->shot + e->nshots - 1) % e->nshots;
        if (in->pressed[B_A]) begin_install(a, a->cur);
        if (in->pressed[B_X] && e->state != ST_NONE && !e->self) { remove_target_entry(a, a->cur); a->modal = M_CONFIRM_REMOVE; }
        return;
    }
    if (in->pressed[B_L1]) a->tab = (a->tab + TAB_N - 1) % TAB_N;
    if (in->pressed[B_R1]) a->tab = (a->tab + 1) % TAB_N;
    if (in->pressed[B_X] && a->tab != TAB_MANAGE) {   /* the store's own story */
        int self = -1;
        for (int i = 0; i < g_napps; i++) if (g_apps[i].self) self = i;
        if (self >= 0 && g_apps[self].nhist) { a->cur = self; a->view = V_HISTORY; a->hsel = 0; a->hist_back = V_LIST; }
        else toast(a, "The store's history isn't loaded yet");
        return;
    }
    if (a->tab == TAB_MANAGE) {
        if (!g_nloc) return;
        int *sel = &a->sel[TAB_MANAGE];
        if (rep(in, B_DOWN)) *sel = *sel + 1 < g_nloc ? *sel + 1 : 0;
        if (rep(in, B_UP)) *sel = *sel > 0 ? *sel - 1 : g_nloc - 1;
        if (rep(in, B_RIGHT) || rep(in, B_R2)) { *sel += MROWS; if (*sel >= g_nloc) *sel = g_nloc - 1; }
        if (rep(in, B_LEFT) || rep(in, B_L2)) { *sel -= MROWS; if (*sel < 0) *sel = 0; }
        if (in->pressed[B_X] || in->pressed[B_A]) {
            Local *l = &g_loc[*sel];
            if (l->self) toast(a, "Garlic Store can't remove itself");
            else { remove_target_local(a, l); a->modal = M_CONFIRM_REMOVE; }
        }
        return;
    }
    int idx[MAX_APPS], n = tab_list(a->tab, idx);
    if (!n) return;
    int *sel = &a->sel[a->tab];
    if (rep(in, B_RIGHT)) *sel = *sel + 1 < n ? *sel + 1 : 0;
    if (rep(in, B_LEFT)) *sel = *sel > 0 ? *sel - 1 : n - 1;
    if (rep(in, B_DOWN) || rep(in, B_R2)) { if (*sel + GRID_COLS < n) *sel += GRID_COLS; else if (*sel / GRID_COLS < (n - 1) / GRID_COLS) *sel = n - 1; }
    if (rep(in, B_UP) || rep(in, B_L2)) { if (*sel >= GRID_COLS) *sel -= GRID_COLS; }
    if (*sel >= n) *sel = n - 1;
    if (in->pressed[B_A]) { a->cur = idx[*sel]; a->view = V_DETAIL; a->dscroll = 0; a->shot = 0; }
    if (in->pressed[B_Y]) {
        a->cur = idx[*sel];
        if (g_apps[a->cur].state == ST_OK) toast(a, "%s is up to date", g_apps[a->cur].name);
        else begin_install(a, a->cur);
    }
}

/* ---------------------------------------------------------------- test script (desktop only) */
typedef struct { char cmd[16]; char arg[256]; } ScriptLine;
static ScriptLine g_script[512]; static int g_nscript, g_script_pos;
static void script_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[300];
    while (g_nscript < 512 && fgets(line, sizeof line, f)) {
        ScriptLine s = {{0}, {0}};
        if (sscanf(line, "%15s %255s", s.cmd, s.arg) < 1 || s.cmd[0] == '#') continue;
        g_script[g_nscript++] = s;
    }
    fclose(f);
}

/* ---------------------------------------------------------------- main */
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

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    g_log = fopen(LOG_FILE, "w");
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGPIPE, SIG_IGN);
    logf_("Garlic Store %s starting", APP_VERSION);
    mkdir(CACHE_DIR, 0755);
    g_perf = exists("perf.txt");
    mkdir(CACHE_DIR "/img", 0755);

    /* dark palette: graphite surfaces, warm orange accent */
    C_BG = rgb565(27, 28, 31); C_SURF = rgb565(38, 40, 44); C_SURF2 = rgb565(47, 50, 54);
    C_KEY = rgb565(58, 61, 66); C_LINE = rgb565(74, 78, 84); C_DOT = rgb565(40, 42, 46);
    C_TEXT = rgb565(238, 241, 242); C_DIM = rgb565(169, 181, 185); C_FAINT = rgb565(111, 123, 128); C_WHITE = rgb565(255, 255, 255);
    C_OR0 = rgb565(255, 150, 40); C_OR1 = rgb565(255, 90, 44);
    C_MINT = rgb565(108, 195, 165); C_GOLD = rgb565(255, 210, 31); C_LAV = rgb565(157, 146, 240);
    C_AMBER = rgb565(255, 192, 78); C_RED = rgb565(255, 112, 112); C_RED2 = rgb565(226, 70, 70); C_DARK = rgb565(18, 19, 21);

    char *u = read_all(URL_FILE);
    if (u) { trim(u); snprintf(g_url, sizeof g_url, "%s", u); free(u); }
    if (!g_url[0]) snprintf(g_url, sizeof g_url, "%s", DEFAULT_URL);
    logf_("store url: %s", g_url);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) { logf_("SDL_Init: %s", SDL_GetError()); return 1; }
    SDL_ShowCursor(SDL_DISABLE);
    Out o; memset(&o, 0, sizeof o);
    o.win = SDL_CreateWindow("Garlic Store", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
    if (!o.win) { logf_("SDL_CreateWindow: %s", SDL_GetError()); SDL_Quit(); return 1; }
    o.tex565 = true;
    if (!getenv("PC_SURFACE")) {
        o.ren = SDL_CreateRenderer(o.win, -1, SDL_RENDERER_ACCELERATED);
        if (!o.ren) o.ren = SDL_CreateRenderer(o.win, -1, 0);
        if (o.ren) {
            o.tex = SDL_CreateTexture(o.ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
            if (!o.tex) { o.tex565 = false; o.tex = SDL_CreateTexture(o.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H); }
            if (!o.tex) { SDL_DestroyRenderer(o.ren); o.ren = NULL; }
        }
    }
    Canvas cv = { calloc(SCREEN_W * SCREEN_H, 2), SCREEN_W, SCREEN_H };
    o.cv = &cv;
    o.conv = o.tex565 ? NULL : malloc(SCREEN_W * SCREEN_H * 4);
    o.surf = SDL_CreateRGBSurfaceWithFormatFrom(cv.px, SCREEN_W, SCREEN_H, 16, SCREEN_W * 2, SDL_PIXELFORMAT_RGB565);

    Input in; memset(&in, 0, sizeof in);
    in.evfd = getenv("PC_SCRIPT") ? -1 : open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (getenv("PC_SCRIPT")) script_load(getenv("PC_SCRIPT"));
    bool scripted = g_nscript > 0;

    g_self_icon = img_load("icon.png", 26, 26); img_round(g_self_icon, 7);
    static App app; App *a = &app;
    a->had_cache = store_load(STORE_CACHE);
    locals_scan();
    a->net = 0;
    start_refresh();
    a->dirty = true;

    bool running = true;
    double last_off_check = 0, last_anim = 0, last_input = 0;
    int last_state = -1, wait_frames = 0;
    bool wait_job = false;
    while (running && !g_quit && !a->restart) {
        double t = now_s();
        in.t = scripted ? in.t + 1.0 / 30 : t;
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
            for (int b = 0; b < B_COUNT; b++) if (in.held[b]) btn_set(&in, b, false);
            if (wait_job) { if (!g_job.kind && !g_job_done) wait_job = false; else usleep(20000); }
            else if (wait_frames > 0) wait_frames--;
            else if (g_script_pos < g_nscript) {
                ScriptLine *sl = &g_script[g_script_pos++];
                int b = -1;
                for (int i = 0; i < B_COUNT; i++) if (!strcmp(btn_names[i], sl->arg)) b = i;
                if (!strcmp(sl->cmd, "tap")) btn_set(&in, b, true);
                else if (!strcmp(sl->cmd, "wait")) wait_frames = atoi(sl->arg);
                else if (!strcmp(sl->cmd, "waitjob")) wait_job = true;
                else if (!strcmp(sl->cmd, "shot")) snprintf(shot, sizeof shot, "%s", sl->arg);
                else if (!strcmp(sl->cmd, "quit")) running = false;
            } else running = false;
        }

        if (t - last_off_check > 0.5) {
            last_off_check = t;
            if (exists("/tmp/.offOrder")) g_quit = 1;
            if (status_poll(t)) a->dirty = true;    /* the clock, Wi-Fi or battery changed */
        }

        job_poll();
        if (g_job_done) after_job(a);
        if (a->tab == TAB_MANAGE && !g_sizes_done && !g_job.kind && !a->modal) {   /* measure folder sizes once */
            g_sizes_done = true;
            job_start(JOB_SIZES, -1, "sizes", NULL, NULL, NULL, NULL);
        }

        bool any = false;
        for (int b = 0; b < B_COUNT; b++) if (in.pressed[b] || in.held[b]) any = true;
        bool busy = g_job.kind == JOB_INSTALL || g_job.kind == JOB_REMOVE;
        if (in.released[B_MENU] && !in.other_since_menu && !busy) running = false;

        handle_input(a, &in);
        if (any) { a->dirty = true; last_input = t; }

        int state = (t < a->toast_until) | (a->modal << 1) | (g_job.kind << 4) | (a->net << 8);
        if (state != last_state) { a->dirty = true; last_state = state; }
        /* animate the progress bar and the "checking" dots */
        if ((a->modal == M_PROGRESS || (g_job.kind == JOB_REFRESH && a->view == V_LIST)) && t - last_anim > 0.1) { a->dirty = true; last_anim = t; }

        if (a->dirty || shot[0]) {
            double r0 = now_s();
            render(a, &cv, t);
            double r1 = now_s();
            present(&o);
            if (g_perf) logf_("perf: frame view %d tab %d modal %d  draw %.1f ms  show %.1f ms", a->view, a->tab, a->modal, (r1 - r0) * 1000, (now_s() - r1) * 1000);
            a->dirty = false;
            if (shot[0]) SDL_SaveBMP(o.surf, shot);
        }
        bool worked = false;
        if (!any && !a->dirty && !a->modal && (scripted || t - last_input > 0.2)) {
            double p0 = now_s();
            worked = preload_step(a);
            if (worked && g_perf) logf_("perf: preloaded in %.1f ms", (now_s() - p0) * 1000);
        }
        if (!scripted && !worked) usleep(any ? 12000 : 25000);
    }

    if (g_job.kind == JOB_REFRESH || g_job.kind == JOB_ASSETS) job_cancel();
    else if (g_job.kind) waitpid(g_job.pid, NULL, 0);   /* never cut an install short */
    logf_("bye%s", a->restart ? " (restart)" : "");
    if (in.evfd >= 0) close(in.evfd);
    SDL_FreeSurface(o.surf);
    if (o.tex) SDL_DestroyTexture(o.tex);
    if (o.ren) SDL_DestroyRenderer(o.ren);
    SDL_DestroyWindow(o.win);
    SDL_Quit();
    return a->restart ? RESTART_CODE : 0;
}
