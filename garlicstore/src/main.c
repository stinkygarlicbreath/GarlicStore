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
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <linux/input.h>

#define APP_VERSION "1.0.1"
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
static uint16_t C_BG, C_PANEL, C_PANEL2, C_KEY, C_TEXT, C_DIM, C_GREEN, C_AMBER, C_RED, C_DARK, C_SEL, C_BLUE;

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

typedef struct {
    char id[48], name[64], folder[64], version[24], category[32], author[48];
    char summary[200], changes[300];
    char *desc;
    char url[512], sha[80];
    long size;
    char icon_url[512], shot_url[512], icon_path[256], shot_path[256];
    Img *icon, *icon_big, *shot;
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
    img_free(e->icon); img_free(e->icon_big); img_free(e->shot);
    e->icon = e->icon_big = e->shot = NULL;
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
            e->icon = img_load(e->icon_path, 64, 64);
            e->icon_big = img_load(e->icon_path, 96, 96);
        }
        if (!e->shot && e->shot_path[0] && exists(e->shot_path)) e->shot = img_load(e->shot_path, 272, 204);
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
        const char *s0 = shots >= 0 && d.n[shots].type == J_ARR && d.n[shots].first >= 0 && d.n[d.n[shots].first].type == J_STR ? d.n[d.n[shots].first].str : "";
        resolve_url(s0, e->shot_url, sizeof e->shot_url);
        if (e->icon_url[0]) snprintf(e->icon_path, sizeof e->icon_path, CACHE_DIR "/img/%s-%s-icon.png", e->id, e->version);
        if (e->shot_url[0]) snprintf(e->shot_path, sizeof e->shot_path, CACHE_DIR "/img/%s-%s-shot.png", e->id, e->version);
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
enum { JOB_NONE, JOB_REFRESH, JOB_ASSETS, JOB_INSTALL, JOB_REMOVE };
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

/* Download icons and the first screenshot of every app that isn't cached yet. */
static bool start_assets(void)
{
    FILE *f = fopen(NEED_FILE, "w");
    if (!f) return false;
    int n = 0;
    for (int i = 0; i < g_napps; i++) {
        Entry *e = &g_apps[i];
        if (e->icon_url[0] && !exists(e->icon_path)) { fprintf(f, "%s %s\n", e->icon_url, e->icon_path); n++; }
        if (e->shot_url[0] && !exists(e->shot_path)) { fprintf(f, "%s %s\n", e->shot_url, e->shot_path); n++; }
    }
    fclose(f);
    return n ? job_start(JOB_ASSETS, -1, "getlist", NEED_FILE, NULL, NULL, NULL) : false;
}

/* ---------------------------------------------------------------- app state */
enum { TAB_ALL, TAB_INSTALLED, TAB_UPDATES, TAB_N };
enum { V_LIST, V_DETAIL };
enum { M_NONE, M_CONFIRM_REMOVE, M_PROGRESS, M_RESULT, M_HELP };

typedef struct {
    int tab, view, modal;
    int sel[TAB_N], scroll[TAB_N];
    int cur;                    /* entry shown on the detail page */
    int dscroll;                /* detail text scroll, in lines */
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

static void begin_remove(App *a, int i)
{
    if (g_job.kind == JOB_REFRESH || g_job.kind == JOB_ASSETS) job_cancel();
    if (g_job.kind || !job_start(JOB_REMOVE, i, "remove", g_apps[i].folder, NULL, NULL, NULL)) { toast(a, "Please wait a moment..."); return; }
    a->modal = M_PROGRESS;
}

/* ---------------------------------------------------------------- drawing helpers */
static void text_clip(Canvas *cv, const Font *f, int x, int y, const char *s, uint16_t col, int maxw)
{
    if (text_w(f, s) <= maxw) { text(cv, f, x, y, s, col); return; }
    char buf[256]; snprintf(buf, sizeof buf, "%s", s);
    int ell = text_w(f, "...");
    size_t n = strlen(buf);
    while (n && text_w(f, buf) + ell > maxw) buf[--n] = 0;
    while (n && buf[n - 1] == ' ') buf[--n] = 0;
    text(cv, f, text(cv, f, x, y, buf, col), y, "...", col);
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

static void pill(Canvas *cv, int xr, int y, const char *label, uint16_t bg, uint16_t fg)
{
    int w = text_w(F_UI, label) + 28;
    draw_round_rect(cv, xr - w, y, w, 32, 16, bg);
    text_center(cv, F_UI, xr - w / 2, y + 4, label, fg);
}

static void icon_placeholder(Canvas *cv, int x, int y, int s, const Entry *e)
{
    draw_round_rect(cv, x, y, s, s, s / 5, C_KEY);
    char l[2] = { e->name[0] ? e->name[0] : '?', 0 };
    const Font *f = s >= 90 ? F_HUGE : F_BIG;
    text_center(cv, f, x + s / 2, y + (s - f->line_h) / 2, l, C_DIM);
}

/* ---------------------------------------------------------------- screens */
static const char *tab_names[TAB_N] = { "All", "Installed", "Updates" };

static void draw_header(App *a, Canvas *cv)
{
    draw_fill(cv, 0, 0, SCREEN_W, 52, C_PANEL);
    if (a->view == V_DETAIL) {
        text(cv, F_UI, 18, 14, "< B", C_DIM);
        text_clip(cv, F_BIG, 70, 9, g_store_name, C_AMBER, 520);
        return;
    }
    text_clip(cv, F_BIG, 16, 9, g_store_name, C_AMBER, 210);
    int x = SCREEN_W - 12;
    char lab[TAB_N][32];
    int w[TAB_N];
    for (int i = TAB_N - 1; i >= 0; i--) {
        int u = updates_count();
        if (i == TAB_UPDATES && u) snprintf(lab[i], 32, "Updates %d", u); else snprintf(lab[i], 32, "%s", tab_names[i]);
        w[i] = text_w(F_UI, lab[i]) + 26;
        x -= w[i];
        bool on = i == a->tab;
        if (on) draw_round_rect(cv, x, 9, w[i], 34, 17, C_GREEN);
        else if (i == TAB_UPDATES && u) draw_round_rect(cv, x, 9, w[i], 34, 17, C_KEY);
        text_center(cv, F_UI, x + w[i] / 2, 13, lab[i], on ? C_DARK : (i == TAB_UPDATES && u) ? C_AMBER : C_DIM);
        x -= 6;
    }
}

static void draw_footer(Canvas *cv, const char *hints)
{
    draw_fill(cv, 0, SCREEN_H - 34, SCREEN_W, 34, C_PANEL);
    text_center(cv, F_UI, SCREEN_W / 2, SCREEN_H - 30, hints, C_DIM);
}

#define ROW_H 86
#define ROW_GAP 6
#define LIST_Y 60
#define LIST_ROWS 4

static void draw_list(App *a, Canvas *cv, double t)
{
    int idx[MAX_APPS], n = tab_list(a->tab, idx);
    int y0 = LIST_Y;
    if (a->net == 2) {
        draw_round_rect(cv, 16, y0, SCREEN_W - 32, 34, 10, rgb565(70, 46, 20));
        text_center(cv, F_UI, SCREEN_W / 2, y0 + 5, a->had_cache ? "Offline: showing the saved list. START to retry." : "No connection. Turn on Wi-Fi, then press START.", C_AMBER);
        y0 += 42;
    } else if (a->net == 0 && g_job.kind == JOB_REFRESH) {
        static const char *dots[4] = { "", ".", "..", "..." };
        char m[64]; snprintf(m, sizeof m, "Checking the store%s", dots[(int)(t * 3) % 4]);
        text_center(cv, F_UI, SCREEN_W / 2, SCREEN_H - 34 - 28, m, C_DIM);
    }
    if (!n) {
        const char *m = a->tab == TAB_UPDATES ? "Everything is up to date." : a->tab == TAB_INSTALLED ? "Nothing from the store is installed yet." : g_napps ? "" : a->net == 0 ? "Loading the store..." : "The store list is empty.";
        text_center(cv, F_BIG, SCREEN_W / 2, 200, m, C_DIM);
        return;
    }
    int rows = (SCREEN_H - 34 - 8 - y0 + ROW_GAP) / (ROW_H + ROW_GAP);
    int *sel = &a->sel[a->tab], *scr = &a->scroll[a->tab];
    if (*sel >= n) *sel = n - 1;
    if (*sel < 0) *sel = 0;
    if (*sel < *scr) *scr = *sel;
    if (*sel >= *scr + rows) *scr = *sel - rows + 1;
    for (int r = 0; r < rows && *scr + r < n; r++) {
        int i = idx[*scr + r];
        Entry *e = &g_apps[i];
        bool on = *scr + r == *sel;
        int x = 16, y = y0 + r * (ROW_H + ROW_GAP), w = SCREEN_W - 32;
        if (on) draw_round_frame(cv, x - 3, y - 3, w + 6, ROW_H + 6, 16, 3, C_SEL, C_PANEL2);
        else draw_round_rect(cv, x, y, w, ROW_H, 14, C_PANEL);
        if (e->icon) img_draw(cv, e->icon, x + 11 + (64 - e->icon->w) / 2, y + 11 + (64 - e->icon->h) / 2);
        else icon_placeholder(cv, x + 11, y + 11, 64, e);
        const char *badge; uint16_t bg, fg;
        switch (e->state) {
        case ST_NONE: badge = "GET"; bg = C_GREEN; fg = C_DARK; break;
        case ST_UPDATE: case ST_UNKNOWN: badge = "UPDATE"; bg = C_AMBER; fg = C_DARK; break;
        default: badge = "INSTALLED"; bg = C_KEY; fg = C_DIM; break;
        }
        pill(cv, x + w - 14, y + (ROW_H - 32) / 2, badge, bg, fg);
        int tw = w - 90 - 14 - (text_w(F_UI, badge) + 28) - 14;
        text_clip(cv, F_BIG, x + 88, y + 12, e->name, C_TEXT, tw);
        text_clip(cv, F_UI, x + 88, y + 48, e->summary, C_DIM, tw);
    }
    if (n > rows) { /* scroll bar */
        int th = SCREEN_H - 34 - 8 - y0, bh = th * rows / n, by = y0 + (th - bh) * *scr / (n - rows);
        draw_round_rect(cv, SCREEN_W - 9, by, 5, bh, 2, C_KEY);
    }
}

#define DESC_X 22
#define DESC_Y 200
#define DESC_BOTTOM (SCREEN_H - 34 - 6)

static int detail_lines(const Entry *e, int maxw)
{
    int n = wrap(F_UI, e->desc ? e->desc : "", maxw, 0);
    if (e->changes[0] && n < MAX_LINES - 2) {
        g_lines[n++][0] = 0;
        char c[320]; snprintf(c, sizeof c, "New in %s: %s", e->version, e->changes);
        n = wrap(F_UI, c, maxw, n);
    }
    char info[200];
    if (n < MAX_LINES - 2) {
        g_lines[n++][0] = 0;
        snprintf(info, sizeof info, "Installs to App/%s%s%s", e->folder, e->author[0] ? "   By " : "", e->author);
        n = wrap(F_UI, info, maxw, n);
    }
    return n;
}

static void draw_detail(App *a, Canvas *cv)
{
    Entry *e = &g_apps[a->cur];
    int x = 22, y = 66;
    if (e->icon_big) img_draw(cv, e->icon_big, x + (96 - e->icon_big->w) / 2, y + (96 - e->icon_big->h) / 2);
    else icon_placeholder(cv, x, y, 96, e);
    int tx = x + 114;
    text_clip(cv, F_BIG, tx, y - 2, e->name, C_TEXT, SCREEN_W - tx - 20);
    char sz[24], meta[160];
    fmt_size(e->size, sz, sizeof sz);
    snprintf(meta, sizeof meta, "v%s%s%s   %s", e->version, e->category[0] ? "   " : "", e->category, sz);
    text_clip(cv, F_UI, tx, y + 32, meta, C_DIM, SCREEN_W - tx - 20);

    char st[96]; uint16_t sc;
    switch (e->state) {
    case ST_NONE: snprintf(st, sizeof st, "Not installed"); sc = C_DIM; break;
    case ST_UPDATE: snprintf(st, sizeof st, "Update ready: v%s -> v%s", e->inst_ver, e->version); sc = C_AMBER; break;
    case ST_UNKNOWN: snprintf(st, sizeof st, "On your SD card (older copy)"); sc = C_AMBER; break;
    default: snprintf(st, sizeof st, "Installed, up to date"); sc = C_GREEN; break;
    }
    text_clip(cv, F_UI, tx, y + 58, st, sc, SCREEN_W - tx - 20);

    /* action buttons */
    int bx = tx, by = y + 86;
    char lab[40]; snprintf(lab, sizeof lab, "A  %s", action_word(e));
    int bw = text_w(F_UI, lab) + 36;
    draw_round_rect(cv, bx, by, bw, 36, 18, e->state == ST_OK ? C_KEY : C_GREEN);
    text_center(cv, F_UI, bx + bw / 2, by + 6, lab, e->state == ST_OK ? C_TEXT : C_DARK);
    if (e->state != ST_NONE && !e->self) {
        int rx = bx + bw + 12, rw = text_w(F_UI, "X  Remove") + 36;
        draw_round_frame(cv, rx, by, rw, 36, 18, 2, C_RED, C_BG);
        text_center(cv, F_UI, rx + rw / 2, by + 6, "X  Remove", C_RED);
    }

    /* description (left) and screenshot (right) */
    bool shot = e->shot != NULL;
    int dw = shot ? SCREEN_W - DESC_X - 272 - 36 : SCREEN_W - DESC_X * 2;
    int n = detail_lines(e, dw);
    int vis = (DESC_BOTTOM - DESC_Y) / F_UI->line_h;
    if (a->dscroll > n - vis) a->dscroll = n - vis;
    if (a->dscroll < 0) a->dscroll = 0;
    for (int i = 0; i < vis && a->dscroll + i < n; i++) {
        const char *l = g_lines[a->dscroll + i];
        uint16_t col = !strncmp(l, "New in ", 7) || !strncmp(l, "Installs to", 11) ? C_DIM : C_TEXT;
        text(cv, F_UI, DESC_X, DESC_Y + i * F_UI->line_h, l, col);
    }
    if (n > vis) {
        int th = DESC_BOTTOM - DESC_Y, bh = th * vis / n, bby = DESC_Y + (th - bh) * a->dscroll / (n - vis);
        draw_round_rect(cv, DESC_X + dw + 6, bby, 5, bh, 2, C_KEY);
    }
    if (shot) {
        int sx = SCREEN_W - 22 - 272, sy = DESC_Y + 4;
        draw_round_rect(cv, sx - 4, sy - 4, 280, 212, 8, C_PANEL);
        img_draw(cv, e->shot, sx + (272 - e->shot->w) / 2, sy + (204 - e->shot->h) / 2);
    }
}

static void draw_modal_box(Canvas *cv, int h, int *x, int *y, int *w)
{
    draw_blend_rect(cv, 0, 0, SCREEN_W, SCREEN_H, C_DARK, 170);
    *w = 520; *x = (SCREEN_W - *w) / 2; *y = (SCREEN_H - h) / 2;
    draw_round_frame(cv, *x, *y, *w, h, 20, 2, C_KEY, C_PANEL);
}

static void draw_progress(App *a, Canvas *cv, double t)
{
    int x, y, w, h = 190;
    draw_modal_box(cv, h, &x, &y, &w);
    Entry *e = g_job.entry >= 0 ? &g_apps[g_job.entry] : NULL;
    char title[96], st[120];
    if (g_job.kind == JOB_REMOVE) snprintf(title, sizeof title, "Removing %s", e ? e->name : "");
    else snprintf(title, sizeof title, "%s %s", e && e->state != ST_NONE ? "Updating" : "Installing", e ? e->name : "");
    text_clip(cv, F_BIG, x + 24, y + 20, title, C_TEXT, w - 48);
    job_status_text(st, sizeof st);
    if (!st[0]) snprintf(st, sizeof st, "Starting...");
    int bx = x + 24, bw = w - 48, by = y + 76;
    draw_round_rect(cv, bx, by, bw, 22, 11, C_KEY);
    double frac = -1;
    if (g_job.kind == JOB_INSTALL && e && e->size > 0 && !strncmp(st, "Downloading", 11)) {
        long got = file_size(DL_FILE);
        frac = got > 0 ? (double)got / e->size : 0;
        if (frac > 1) frac = 1;
        char sz1[24], sz2[24]; fmt_size(got > 0 ? got : 0, sz1, sizeof sz1); fmt_size(e->size, sz2, sizeof sz2);
        char m[140]; snprintf(m, sizeof m, "Downloading  %s of %s", got > 0 ? sz1 : "0 KB", sz2); snprintf(st, sizeof st, "%s", m);
    } else if (!strncmp(st, "Checking", 8)) frac = 0.92;
    else if (!strncmp(st, "Unpacking", 9)) frac = 0.95;
    else if (!strncmp(st, "Copying", 7)) frac = 0.98;
    if (frac >= 0) {
        int fw = (int)(bw * frac);
        if (fw > 22) draw_round_rect(cv, bx, by, fw, 22, 11, C_GREEN);
    } else { /* unknown length: a sliding block */
        int pos = (int)((t * 0.7 - (long)(t * 0.7)) * (bw + 120)) - 120;
        int s = pos < 0 ? 0 : pos, e2 = pos + 120 > bw ? bw : pos + 120;
        if (e2 - s > 22) draw_round_rect(cv, bx + s, by, e2 - s, 22, 11, C_GREEN);
    }
    text_clip(cv, F_UI, x + 24, y + 112, st, C_DIM, w - 48);
    bool can_cancel = g_job.kind == JOB_INSTALL && !strncmp(st, "Downloading", 11);
    text_center(cv, F_UI, SCREEN_W / 2, y + h - 38, can_cancel ? "B  cancel" : "Please don't turn off the device", C_DIM);
}

static void draw_result(App *a, Canvas *cv)
{
    int x, y, w, h = 200;
    draw_modal_box(cv, h, &x, &y, &w);
    text_center(cv, F_BIG, SCREEN_W / 2, y + 22, a->result_title, a->result_ok ? C_GREEN : C_RED);
    int n = wrap(F_UI, a->result_text, w - 60, 0);
    for (int i = 0; i < n && i < 3; i++) text_center(cv, F_UI, SCREEN_W / 2, y + 70 + i * F_UI->line_h, g_lines[i], C_TEXT);
    text_center(cv, F_UI, SCREEN_W / 2, y + h - 40, a->result_restart ? "A  restart Garlic Store" : "A  OK", C_DIM);
}

static void draw_confirm(App *a, Canvas *cv)
{
    int x, y, w, h = 200;
    draw_modal_box(cv, h, &x, &y, &w);
    char t[96]; snprintf(t, sizeof t, "Remove %s?", g_apps[a->cur].name);
    text_center(cv, F_BIG, SCREEN_W / 2, y + 22, t, C_TEXT);
    char m[160]; snprintf(m, sizeof m, "This deletes App/%s, including its settings and saved data.", g_apps[a->cur].folder);
    int n = wrap(F_UI, m, w - 60, 0);
    for (int i = 0; i < n && i < 3; i++) text_center(cv, F_UI, SCREEN_W / 2, y + 68 + i * F_UI->line_h, g_lines[i], C_DIM);
    int bw = 150, gap = 20, bx = SCREEN_W / 2 - bw - gap / 2, by = y + h - 56;
    draw_round_rect(cv, bx, by, bw, 38, 19, C_RED); text_center(cv, F_UI, bx + bw / 2, by + 7, "A  Remove", C_DARK);
    draw_round_rect(cv, bx + bw + gap, by, bw, 38, 19, C_KEY); text_center(cv, F_UI, bx + bw + gap + bw / 2, by + 7, "B  Keep", C_TEXT);
}

static void draw_help(Canvas *cv)
{
    int x, y, w, h = 340;
    draw_modal_box(cv, h, &x, &y, &w);
    text_center(cv, F_BIG, SCREEN_W / 2, y + 18, "Garlic Store " APP_VERSION, C_TEXT);
    static const char *lines[][2] = {
        { "D-pad", "choose an app" }, { "A", "open, then install or update" }, { "Y", "install or update from the list" },
        { "X", "remove (on the app's page)" }, { "L1 / R1", "All, Installed, Updates" }, { "START", "check the store again" },
        { "MENU", "quit" },
    };
    for (unsigned i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        text(cv, F_UI, x + 40, y + 62 + i * 30, lines[i][0], C_AMBER);
        text(cv, F_UI, x + 150, y + 62 + i * 30, lines[i][1], C_TEXT);
    }
    text_center(cv, F_UI, SCREEN_W / 2, y + h - 40, "Apps install to the Apps menu. Needs Wi-Fi.", C_DIM);
}

static void render(App *a, Canvas *cv, double t)
{
    draw_fill(cv, 0, 0, SCREEN_W, SCREEN_H, C_BG);
    draw_header(a, cv);
    if (a->view == V_DETAIL) {
        Entry *e = &g_apps[a->cur];
        char h[120];
        if (e->state == ST_NONE || e->self) snprintf(h, sizeof h, "A %s   B back   SELECT help", action_word(e));
        else snprintf(h, sizeof h, "A %s   X remove   B back", action_word(e));
        draw_detail(a, cv);
        draw_footer(cv, h);
    } else {
        draw_list(a, cv, t);
        draw_footer(cv, "A open   Y get/update   L1 R1 lists   START refresh");
    }
    switch (a->modal) {
    case M_PROGRESS: draw_progress(a, cv, t); break;
    case M_RESULT: draw_result(a, cv); break;
    case M_CONFIRM_REMOVE: draw_confirm(a, cv); break;
    case M_HELP: draw_help(cv); break;
    }
    if (t < a->toast_until) {
        int w = text_w(F_UI, a->toast) + 40, x = (SCREEN_W - w) / 2, y = SCREEN_H - 90;
        draw_round_rect(cv, x, y, w, 40, 20, C_SEL);
        text_center(cv, F_UI, SCREEN_W / 2, y + 8, a->toast, C_DARK);
    }
}

/* ---------------------------------------------------------------- job results */
static void after_job(App *a)
{
    int kind = g_job_done, rc = g_job_rc;
    g_job_done = 0;
    a->dirty = true;
    if (kind == JOB_REFRESH) {
        if (rc == 0 && store_load(STORE_CACHE)) { a->net = 1; start_assets(); }
        else { a->net = 2; if (g_napps) toast(a, "Couldn't reach the store. Showing the saved list."); }
    } else if (kind == JOB_ASSETS) {
        load_images();
    } else if (kind == JOB_INSTALL || kind == JOB_REMOVE) {
        int i = g_job.entry >= 0 ? g_job.entry : a->cur;
        Entry *e = &g_apps[i];
        bool was_update = e->state != ST_NONE;
        scan_installed();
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
            } else snprintf(a->result_text, sizeof a->result_text, "%s v%s is in your Apps menu.", e->name, e->version);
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
        if (in->pressed[B_A]) { a->modal = M_NONE; begin_remove(a, a->cur); }
        else if (in->pressed[B_B]) a->modal = M_NONE;
        return;
    }
    if (in->pressed[B_SELECT]) { a->modal = M_HELP; return; }
    if (in->pressed[B_START] && !g_job.kind) { a->net = 0; start_refresh(); }

    if (a->view == V_DETAIL) {
        Entry *e = &g_apps[a->cur];
        if (in->pressed[B_B]) { a->view = V_LIST; return; }
        if (rep(in, B_DOWN)) a->dscroll++;
        if (rep(in, B_UP)) a->dscroll--;
        if (in->pressed[B_A]) begin_install(a, a->cur);
        if (in->pressed[B_X] && e->state != ST_NONE && !e->self) a->modal = M_CONFIRM_REMOVE;
        return;
    }
    if (in->pressed[B_L1]) a->tab = (a->tab + TAB_N - 1) % TAB_N;
    if (in->pressed[B_R1]) a->tab = (a->tab + 1) % TAB_N;
    int idx[MAX_APPS], n = tab_list(a->tab, idx);
    if (!n) return;
    int *sel = &a->sel[a->tab];
    if (rep(in, B_DOWN)) *sel = (*sel + 1) % n;
    if (rep(in, B_UP)) *sel = (*sel + n - 1) % n;
    if (rep(in, B_RIGHT) || rep(in, B_R2)) { *sel += LIST_ROWS; if (*sel >= n) *sel = n - 1; }
    if (rep(in, B_LEFT) || rep(in, B_L2)) { *sel -= LIST_ROWS; if (*sel < 0) *sel = 0; }
    if (*sel >= n) *sel = n - 1;
    if (in->pressed[B_A]) { a->cur = idx[*sel]; a->view = V_DETAIL; a->dscroll = 0; }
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
    mkdir(CACHE_DIR "/img", 0755);

    C_BG = rgb565(14, 17, 23); C_PANEL = rgb565(28, 33, 43); C_PANEL2 = rgb565(36, 43, 56);
    C_KEY = rgb565(46, 54, 68);
    C_TEXT = rgb565(242, 244, 247); C_DIM = rgb565(150, 158, 172);
    C_GREEN = rgb565(88, 214, 128);
    C_AMBER = rgb565(255, 192, 78); C_RED = rgb565(255, 112, 112); C_DARK = rgb565(10, 12, 16); C_SEL = rgb565(255, 214, 64);
    C_BLUE = rgb565(96, 170, 255);
    (void)C_BLUE;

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

    static App app; App *a = &app;
    a->had_cache = store_load(STORE_CACHE);
    a->net = 0;
    start_refresh();
    a->dirty = true;

    bool running = true;
    double last_off_check = 0, last_anim = 0;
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

        if (t - last_off_check > 0.5) { last_off_check = t; if (exists("/tmp/.offOrder")) g_quit = 1; }

        job_poll();
        if (g_job_done) after_job(a);

        bool any = false;
        for (int b = 0; b < B_COUNT; b++) if (in.pressed[b] || in.held[b]) any = true;
        bool busy = g_job.kind == JOB_INSTALL || g_job.kind == JOB_REMOVE;
        if (in.released[B_MENU] && !in.other_since_menu && !busy) running = false;

        handle_input(a, &in);
        if (any) a->dirty = true;

        int state = (t < a->toast_until) | (a->modal << 1) | (g_job.kind << 4) | (a->net << 8);
        if (state != last_state) { a->dirty = true; last_state = state; }
        /* animate the progress bar and the "checking" dots */
        if ((a->modal == M_PROGRESS || (g_job.kind == JOB_REFRESH && a->view == V_LIST)) && t - last_anim > 0.1) { a->dirty = true; last_anim = t; }

        if (a->dirty || shot[0]) {
            render(a, &cv, t);
            present(&o);
            a->dirty = false;
            if (shot[0]) SDL_SaveBMP(o.surf, shot);
        }
        if (!scripted) usleep(any ? 12000 : 25000);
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
