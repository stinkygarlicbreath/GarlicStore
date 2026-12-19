/* Books: folders of images, CBZ/ZIP (own reader + stb_image's inflate), CBR/RAR (dmc_unrar).
 * Pages: decoding (stb_image for JPEG/PNG/GIF/BMP, libwebp for WebP), trimming and scaling. */
#define _GNU_SOURCE
#include "book.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "../third_party/libwebp/src/webp/decode.h"
#define DMC_UNRAR_HEADER_FILE_ONLY
#include "../third_party/dmc_unrar.c"

/* ---------------------------------------------------------------- names */
static const char *ext_of(const char *n) { const char *d = strrchr(n, '.'); return d ? d + 1 : ""; }

bool is_image_name(const char *n)
{
    const char *b = strrchr(n, '/'); b = b ? b + 1 : n;
    if (b[0] == '.' || strstr(n, "__MACOSX")) return false;
    const char *e = ext_of(b);
    static const char *ok[] = { "jpg", "jpeg", "jpe", "jfif", "png", "gif", "bmp", "webp" };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) if (!strcasecmp(e, ok[i])) return true;
    return false;
}

int book_kind_of_path(const char *path, bool is_dir)
{
    if (is_dir) return dir_has_images(path) ? BOOK_DIR : -1;
    const char *e = ext_of(path);
    if (!strcasecmp(e, "cbz") || !strcasecmp(e, "zip")) return BOOK_ZIP;
    if (!strcasecmp(e, "cbr") || !strcasecmp(e, "rar")) return BOOK_RAR;
    return -1;
}

bool dir_has_images(const char *path)
{
    DIR *d = opendir(path);
    if (!d) return false;
    struct dirent *de; bool found = false;
    while (!found && (de = readdir(d))) found = is_image_name(de->d_name);
    closedir(d);
    return found;
}

int natcmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0' && isdigit((unsigned char)a[1])) a++;
            while (*b == '0' && isdigit((unsigned char)b[1])) b++;
            const char *ea = a, *eb = b;
            while (isdigit((unsigned char)*ea)) ea++;
            while (isdigit((unsigned char)*eb)) eb++;
            if (ea - a != eb - b) return (int)(ea - a) - (int)(eb - b);
            int c = strncmp(a, b, ea - a);
            if (c) return c;
            a = ea; b = eb;
        } else {
            int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
            if (ca != cb) return ca - cb;
            a++; b++;
        }
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int page_cmp(const void *x, const void *y) { return natcmp(((const PageEntry *)x)->name, ((const PageEntry *)y)->name); }

static void add_page(Book *b, int *cap, const char *name, uint64_t off, uint32_t cs, uint32_t us, int method)
{
    if (b->npages == *cap) { *cap = *cap ? *cap * 2 : 64; b->pages = realloc(b->pages, *cap * sizeof *b->pages); }
    PageEntry *p = &b->pages[b->npages++];
    p->name = strdup(name); p->off = off; p->csize = cs; p->usize = us; p->method = method;
}

static void check_comicinfo(Book *b, const char *xml, size_t n)
{
    /* <Manga>YesAndRightToLeft</Manga> */
    char *s = malloc(n + 1); memcpy(s, xml, n); s[n] = 0;
    if (strstr(s, "YesAndRightToLeft")) b->rtl_hint = true;
    free(s);
}

/* ---------------------------------------------------------------- zip */
static uint16_t rd16(const unsigned char *p) { return p[0] | p[1] << 8; }
static uint32_t rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static unsigned char *zip_read_entry(FILE *f, uint64_t off, uint32_t cs, uint32_t us, int method, size_t *len)
{
    unsigned char lh[30];
    if (fseeko(f, (off_t)off, SEEK_SET) || fread(lh, 1, 30, f) != 30 || rd32(lh) != 0x04034b50) return NULL;
    if (fseeko(f, rd16(lh + 26) + rd16(lh + 28), SEEK_CUR)) return NULL;
    unsigned char *c = malloc(cs ? cs : 1);
    if (!c || fread(c, 1, cs, f) != cs) { free(c); return NULL; }
    if (method == 0) { *len = cs; return c; }
    unsigned char *u = malloc(us ? us : 1);
    int r = u ? stbi_zlib_decode_noheader_buffer((char *)u, (int)us, (const char *)c, (int)cs) : -1;
    free(c);
    if (r < 0) { free(u); return NULL; }
    *len = (size_t)r;
    return u;
}

static bool zip_open(Book *b, char *err, size_t errn)
{
    FILE *f = fopen(b->path, "rb");
    if (!f) { snprintf(err, errn, "Can't open the file"); return false; }
    b->fp = f;
    fseeko(f, 0, SEEK_END);
    off_t size = ftello(f);
    long tail = size < 66000 ? (long)size : 66000;
    unsigned char *t = malloc(tail);
    fseeko(f, size - tail, SEEK_SET);
    if (fread(t, 1, tail, f) != (size_t)tail) { free(t); snprintf(err, errn, "Can't read the file"); return false; }
    long e = -1;
    for (long i = tail - 22; i >= 0; i--) if (rd32(t + i) == 0x06054b50) { e = i; break; }
    if (e < 0) { free(t); snprintf(err, errn, "Not a ZIP/CBZ file"); return false; }
    uint32_t cd_size = rd32(t + e + 12), cd_off = rd32(t + e + 16);
    free(t);
    unsigned char *cd = malloc(cd_size + 1);
    fseeko(f, cd_off, SEEK_SET);
    if (fread(cd, 1, cd_size, f) != cd_size) { free(cd); snprintf(err, errn, "Broken ZIP directory"); return false; }
    int cap = 0;
    uint64_t ci_off = 0; uint32_t ci_cs = 0, ci_us = 0; int ci_m = -1;
    for (uint32_t p = 0; p + 46 <= cd_size && rd32(cd + p) == 0x02014b50;) {
        int method = rd16(cd + p + 10);
        uint32_t cs = rd32(cd + p + 20), us = rd32(cd + p + 24);
        int nl = rd16(cd + p + 28), xl = rd16(cd + p + 30), cl = rd16(cd + p + 32);
        uint32_t lho = rd32(cd + p + 42);
        if (p + 46 + nl > cd_size) break;
        char name[1024]; int k = nl < 1023 ? nl : 1023;
        memcpy(name, cd + p + 46, k); name[k] = 0;
        bool encrypted = rd16(cd + p + 8) & 1;
        if (!encrypted && (method == 0 || method == 8) && cs != 0xffffffffu && us < 200u * 1024 * 1024) {
            if (is_image_name(name)) add_page(b, &cap, name, lho, cs, us, method);
            else if (!strcasecmp(strrchr(name, '/') ? strrchr(name, '/') + 1 : name, "ComicInfo.xml") && us < 1 << 20)
                { ci_off = lho; ci_cs = cs; ci_us = us; ci_m = method; }
        }
        p += 46 + nl + xl + cl;
    }
    free(cd);
    if (ci_m >= 0) {
        size_t n; unsigned char *x = zip_read_entry(f, ci_off, ci_cs, ci_us, ci_m, &n);
        if (x) { check_comicinfo(b, (char *)x, n); free(x); }
    }
    return true;
}

/* ---------------------------------------------------------------- rar */
static bool rar_open(Book *b, char *err, size_t errn)
{
    dmc_unrar_archive *a = calloc(1, sizeof *a);
    if (dmc_unrar_archive_init(a) != DMC_UNRAR_OK) { free(a); snprintf(err, errn, "Out of memory"); return false; }
    dmc_unrar_return r = dmc_unrar_archive_open_path(a, b->path);
    if (r != DMC_UNRAR_OK) {
        snprintf(err, errn, "Can't open RAR: %s", dmc_unrar_strerror(r));
        dmc_unrar_archive_close(a); free(a); return false;
    }
    b->rar = a;
    int cap = 0;
    size_t n = dmc_unrar_get_file_count(a);
    for (size_t i = 0; i < n; i++) {
        if (dmc_unrar_file_is_directory(a, i)) continue;
        char name[1024];
        if (!dmc_unrar_get_filename(a, i, name, sizeof name)) continue;
        const dmc_unrar_file *st = dmc_unrar_get_file_stat(a, i);
        if (!st || st->uncompressed_size > 200u * 1024 * 1024) continue;
        if (is_image_name(name)) {
            if (dmc_unrar_file_is_supported(a, i) == DMC_UNRAR_OK) add_page(b, &cap, name, i, 0, (uint32_t)st->uncompressed_size, 0);
        } else if (strcasestr(name, "ComicInfo.xml") && st->uncompressed_size < 1 << 20) {
            size_t us = st->uncompressed_size; char *x = malloc(us + 1);
            if (dmc_unrar_extract_file_to_mem(a, i, x, us, &us, false) == DMC_UNRAR_OK) check_comicinfo(b, x, us);
            free(x);
        }
    }
    return true;
}

/* ---------------------------------------------------------------- folder */
static bool dir_open(Book *b, char *err, size_t errn)
{
    DIR *d = opendir(b->path);
    if (!d) { snprintf(err, errn, "Can't open the folder"); return false; }
    struct dirent *de; int cap = 0;
    while ((de = readdir(d))) {
        if (is_image_name(de->d_name)) add_page(b, &cap, de->d_name, 0, 0, 0, 0);
        else if (!strcasecmp(de->d_name, "ComicInfo.xml")) {
            char p[1300]; snprintf(p, sizeof p, "%s/%s", b->path, de->d_name);
            FILE *f = fopen(p, "rb");
            if (f) { char buf[8192]; size_t n = fread(buf, 1, sizeof buf, f); check_comicinfo(b, buf, n); fclose(f); }
        }
    }
    closedir(d);
    return true;
}

Book *book_open(const char *path, char *err, size_t errn)
{
    struct stat st;
    if (stat(path, &st)) { snprintf(err, errn, "Not found"); return NULL; }
    int kind = S_ISDIR(st.st_mode) ? BOOK_DIR : book_kind_of_path(path, false);
    if (kind < 0) { snprintf(err, errn, "Not a comic file"); return NULL; }
    Book *b = calloc(1, sizeof *b);
    b->type = kind;
    snprintf(b->path, sizeof b->path, "%s", path);
    bool ok = kind == BOOK_DIR ? dir_open(b, err, errn) : kind == BOOK_ZIP ? zip_open(b, err, errn) : rar_open(b, err, errn);
    /* A .cbr that is really a zip (or the other way round) is common: try the other reader. */
    if (!ok && kind != BOOK_DIR) {
        char e2[128];
        if (b->fp) { fclose(b->fp); b->fp = NULL; }
        b->type = kind == BOOK_ZIP ? BOOK_RAR : BOOK_ZIP;
        ok = b->type == BOOK_ZIP ? zip_open(b, e2, sizeof e2) : rar_open(b, e2, sizeof e2);
    }
    if (ok && b->npages == 0) { snprintf(err, errn, "No pictures inside"); ok = false; }
    if (!ok) { book_close(b); return NULL; }
    qsort(b->pages, b->npages, sizeof *b->pages, page_cmp);
    return b;
}

void book_close(Book *b)
{
    if (!b) return;
    for (int i = 0; i < b->npages; i++) free(b->pages[i].name);
    free(b->pages);
    if (b->fp) fclose(b->fp);
    if (b->rar) { dmc_unrar_archive_close(b->rar); free(b->rar); }
    free(b);
}

unsigned char *book_read(Book *b, int page, size_t *len)
{
    if (page < 0 || page >= b->npages) return NULL;
    PageEntry *p = &b->pages[page];
    if (b->type == BOOK_ZIP) return zip_read_entry(b->fp, p->off, p->csize, p->usize, p->method, len);
    if (b->type == BOOK_RAR) {
        size_t n = p->usize;
        unsigned char *buf = malloc(n ? n : 1);
        if (dmc_unrar_extract_file_to_mem(b->rar, (size_t)p->off, buf, n, &n, false) != DMC_UNRAR_OK) { free(buf); return NULL; }
        *len = n;
        return buf;
    }
    char path[2200]; snprintf(path, sizeof path, "%s/%s", b->path, p->name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseeko(f, 0, SEEK_END); off_t n = ftello(f); fseeko(f, 0, SEEK_SET);
    unsigned char *buf = malloc(n ? n : 1);
    if (fread(buf, 1, n, f) != (size_t)n) { free(buf); fclose(f); return NULL; }
    fclose(f);
    *len = n;
    return buf;
}

/* ---------------------------------------------------------------- scaling */
/* Each output index takes a weighted sum of n source samples starting at start (weights sum to 1<<14). */
typedef struct { int start, n, off; } Contrib;

static Contrib *make_contrib(int c0, int clen, int dst, int src_size, int16_t **wout)
{
    Contrib *c = malloc(dst * sizeof *c);
    int maxn = clen > dst ? clen / dst + 3 : 2;
    int16_t *w = malloc((size_t)dst * maxn * sizeof *w);
    int off = 0;
    for (int i = 0; i < dst; i++) {
        if (clen > dst) {                       /* shrink: box (area) filter */
            double f = (double)clen / dst, a = i * f, b = a + f;
            int j0 = (int)a, j1 = (int)(b + 0.999999); if (j1 > clen) j1 = clen;
            if (j1 - j0 > maxn) j1 = j0 + maxn;
            int sum = 0, n = j1 - j0;
            for (int j = j0; j < j1; j++) {
                double lo = j > a ? j : a, hi = j + 1 < b ? j + 1 : b;
                int wt = (int)((hi - lo) / f * 16384 + 0.5); if (wt < 0) wt = 0;
                w[off + j - j0] = (int16_t)wt; sum += wt;
            }
            w[off + n - 1] += 16384 - sum;      /* exact total */
            c[i].start = c0 + j0; c[i].n = n;
        } else {                                /* enlarge (or same size): bilinear */
            double x = (i + 0.5) * clen / dst - 0.5;
            int j0 = (int)(x < 0 ? -1 : x); if (x < 0) j0 = 0, x = 0;
            double t = x - j0;
            if (j0 >= clen - 1) { j0 = clen - 1; t = 0; }
            int wt = (int)(t * 16384 + 0.5);
            c[i].start = c0 + j0;
            if (wt == 0 || c0 + j0 + 1 >= src_size) { c[i].n = 1; w[off] = 16384; }
            else { c[i].n = 2; w[off] = (int16_t)(16384 - wt); w[off + 1] = (int16_t)wt; }
        }
        c[i].off = off; off += c[i].n;
    }
    *wout = w;
    return c;
}

static const uint8_t bayer4[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

/* Generic separable resampler. Rows of horizontally filtered samples (value << 8) are cached in a ring. */
static void resample(const Pic *p, const int crop[4], int dw, int dh, void (*emit)(void *ctx, int y, const uint16_t *row), void *ctx)
{
    int n = p->n;
    int16_t *wx, *wy;
    Contrib *cx = make_contrib(crop[0], crop[2], dw, p->w, &wx);
    Contrib *cy = make_contrib(crop[1], crop[3], dh, p->h, &wy);
    int maxny = 1; for (int i = 0; i < dh; i++) if (cy[i].n > maxny) maxny = cy[i].n;
    int R = maxny + 1;
    uint16_t *ring = malloc((size_t)R * dw * n * sizeof *ring);
    int *tag = malloc(R * sizeof *tag); for (int i = 0; i < R; i++) tag[i] = -1;
    uint32_t *acc = malloc((size_t)dw * n * sizeof *acc);
    uint16_t *out = malloc((size_t)dw * n * sizeof *out);
    for (int y = 0; y < dh; y++) {
        memset(acc, 0, (size_t)dw * n * sizeof *acc);
        for (int k = 0; k < cy[y].n; k++) {
            int sy = cy[y].start + k, slot = sy % R;
            uint16_t *h = ring + (size_t)slot * dw * n;
            if (tag[slot] != sy) {
                tag[slot] = sy;
                const unsigned char *src = p->px + (size_t)sy * p->w * n;
                for (int x = 0; x < dw; x++) {
                    const unsigned char *s = src + cx[x].start * n; const int16_t *w = wx + cx[x].off;
                    if (n == 1) {
                        uint32_t v = 0; for (int j = 0; j < cx[x].n; j++) v += w[j] * s[j];
                        h[x] = (uint16_t)(v >> 6);
                    } else {
                        uint32_t r = 0, g = 0, b = 0;
                        for (int j = 0; j < cx[x].n; j++, s += 3) { r += w[j] * s[0]; g += w[j] * s[1]; b += w[j] * s[2]; }
                        h[x * 3] = (uint16_t)(r >> 6); h[x * 3 + 1] = (uint16_t)(g >> 6); h[x * 3 + 2] = (uint16_t)(b >> 6);
                    }
                }
            }
            int wt = wy[cy[y].off + k];
            for (int i = 0; i < dw * n; i++) acc[i] += wt * h[i];
        }
        for (int i = 0; i < dw * n; i++) out[i] = (uint16_t)(acc[i] >> 14);
        emit(ctx, y, out);
    }
    free(ring); free(tag); free(acc); free(out); free(cx); free(cy); free(wx); free(wy);
}

typedef struct { uint16_t *dst; int stride, w, n; } Emit565;
static void emit_565(void *vc, int y, const uint16_t *row)
{
    Emit565 *e = vc; uint16_t *d = e->dst + (size_t)y * e->stride;
    for (int x = 0; x < e->w; x++) {
        int t = bayer4[y & 3][x & 3];
        int r, g, b;
        if (e->n == 1) r = g = b = row[x]; else { r = row[x * 3]; g = row[x * 3 + 1]; b = row[x * 3 + 2]; }
        /* value << 8 -> 5/6 bits with an ordered dither (t/16 of one step) */
        int r5 = (r * 31 + (t << 12) + 2048) / 65280, g6 = (g * 63 + (t << 12) + 2048) / 65280, b5 = (b * 31 + (t << 12) + 2048) / 65280;
        if (r5 > 31) r5 = 31; if (g6 > 63) g6 = 63; if (b5 > 31) b5 = 31;
        d[x] = (uint16_t)(r5 << 11 | g6 << 5 | b5);
    }
}

void pic_scale_565(const Pic *p, const int crop[4], uint16_t *dst, int dw, int dh, int dstride)
{
    Emit565 e = { dst, dstride, dw, p->n };
    resample(p, crop, dw, dh, emit_565, &e);
}

typedef struct { unsigned char *dst; int w, n; } EmitPic;
static void emit_pic(void *vc, int y, const uint16_t *row)
{
    EmitPic *e = vc; unsigned char *d = e->dst + (size_t)y * e->w * e->n;
    for (int i = 0; i < e->w * e->n; i++) { int v = (row[i] + 128) >> 8; d[i] = v > 255 ? 255 : v; }
}

void pic_scale_pic(const Pic *p, Pic *out, int dw, int dh)
{
    out->w = dw; out->h = dh; out->n = p->n;
    out->px = malloc((size_t)dw * dh * p->n);
    int crop[4] = { 0, 0, p->w, p->h };
    EmitPic e = { out->px, dw, p->n };
    resample(p, crop, dw, dh, emit_pic, &e);
}

void pic_free(Pic *p) { free(p->px); p->px = NULL; }

/* ---------------------------------------------------------------- decoding */
static void fit_size(int w, int h, int max_w, int max_px, int *ow, int *oh)
{
    double s = 1;
    if (w > max_w) s = (double)max_w / w;
    if ((double)w * h * s * s > max_px) s = __builtin_sqrt((double)max_px / ((double)w * h));
    *ow = (int)(w * s + 0.5); *oh = (int)(h * s + 0.5);
    if (*ow < 1) *ow = 1; if (*oh < 1) *oh = 1;
}

bool pic_decode(const unsigned char *data, size_t len, int max_w, int max_px, Pic *out, char *err, size_t errn)
{
    memset(out, 0, sizeof *out);
    if (len >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4)) {
        int w, h;
        if (!WebPGetInfo(data, len, &w, &h)) { snprintf(err, errn, "Broken WebP picture"); return false; }
        WebPDecoderConfig cfg;
        WebPInitDecoderConfig(&cfg);
        int ow, oh; fit_size(w, h, max_w, max_px, &ow, &oh);
        if (ow != w || oh != h) { cfg.options.use_scaling = 1; cfg.options.scaled_width = ow; cfg.options.scaled_height = oh; }
        cfg.output.colorspace = MODE_RGB;
        if (WebPDecode(data, len, &cfg) != VP8_STATUS_OK) { snprintf(err, errn, "Can't decode WebP"); return false; }
        WebPRGBABuffer *rb = &cfg.output.u.RGBA;
        out->w = cfg.output.width; out->h = cfg.output.height; out->n = 3;
        out->px = malloc((size_t)out->w * out->h * 3);
        for (int y = 0; y < out->h; y++) memcpy(out->px + (size_t)y * out->w * 3, rb->rgba + (size_t)y * rb->stride, out->w * 3);
        WebPFreeDecBuffer(&cfg.output);
        return true;
    }
    int w, h, comp;
    if (!stbi_info_from_memory(data, (int)len, &w, &h, &comp)) { snprintf(err, errn, "Unknown picture type"); return false; }
    if ((double)w * h > 60e6) { snprintf(err, errn, "Picture too big (%dx%d)", w, h); return false; }
    int want = comp == 1 ? 1 : comp == 2 || comp == 4 ? 4 : 3;
    unsigned char *px = stbi_load_from_memory(data, (int)len, &w, &h, &comp, want);
    if (!px) { snprintf(err, errn, "Can't decode: %s", stbi_failure_reason()); return false; }
    if (want == 4) {   /* see-through pictures go on white paper */
        unsigned char *d = px;
        for (size_t i = 0; i < (size_t)w * h; i++) {
            const unsigned char *s = px + i * 4; int a = s[3];
            unsigned char r = (unsigned char)((s[0] * a + 255 * (255 - a)) / 255);
            unsigned char g = (unsigned char)((s[1] * a + 255 * (255 - a)) / 255);
            unsigned char b = (unsigned char)((s[2] * a + 255 * (255 - a)) / 255);
            d[i * 3] = r; d[i * 3 + 1] = g; d[i * 3 + 2] = b;
        }
        want = 3;
    }
    Pic full = { px, w, h, want };
    int ow, oh; fit_size(w, h, max_w, max_px, &ow, &oh);
    if (ow == w && oh == h) { *out = full; return true; }
    pic_scale_pic(&full, out, ow, oh);
    stbi_image_free(px);
    return true;
}

/* ---------------------------------------------------------------- margins */
static int px_diff(const Pic *p, int x, int y, const int ref[3])
{
    const unsigned char *s = p->px + ((size_t)y * p->w + x) * p->n;
    if (p->n == 1) return abs(s[0] - ref[0]);
    int d = abs(s[0] - ref[0]), e = abs(s[1] - ref[1]), f = abs(s[2] - ref[2]);
    return d > e ? (d > f ? d : f) : (e > f ? e : f);
}

static bool line_plain(const Pic *p, int horiz, int at, int from, int to, const int ref[3])
{
    int bad = 0, len = to - from, allow = len / 200 + 1;   /* a few specks (scanner dust) are fine */
    for (int i = from; i < to; i += 2)
        if ((horiz ? px_diff(p, i, at, ref) : px_diff(p, at, i, ref)) > 40 && ++bad > allow) return false;
    return true;
}

void pic_trim_rect(const Pic *p, int r[4])
{
    r[0] = 0; r[1] = 0; r[2] = p->w; r[3] = p->h;
    if (p->w < 64 || p->h < 64) return;
    /* border colour: the corners must agree */
    int ref[3]; const unsigned char *c = p->px;
    for (int i = 0; i < 3; i++) ref[i] = c[p->n == 1 ? 0 : i];
    int corners[3][2] = { { p->w - 1, 0 }, { 0, p->h - 1 }, { p->w - 1, p->h - 1 } };
    for (int i = 0; i < 3; i++) if (px_diff(p, corners[i][0], corners[i][1], ref) > 40) return;
    int x0 = 0, y0 = 0, x1 = p->w, y1 = p->h;
    while (y0 < p->h * 2 / 5 && line_plain(p, 1, y0, 0, p->w, ref)) y0++;
    while (y1 > p->h * 3 / 5 && line_plain(p, 1, y1 - 1, 0, p->w, ref)) y1--;
    while (x0 < p->w * 2 / 5 && line_plain(p, 0, x0, y0, y1, ref)) x0++;
    while (x1 > p->w * 3 / 5 && line_plain(p, 0, x1 - 1, y0, y1, ref)) x1--;
    int mx = p->w / 100 + 2, my = p->h / 100 + 2;    /* keep a thin margin */
    x0 = x0 > mx ? x0 - mx : 0; y0 = y0 > my ? y0 - my : 0;
    x1 = x1 + mx < p->w ? x1 + mx : p->w; y1 = y1 + my < p->h ? y1 + my : p->h;
    r[0] = x0; r[1] = y0; r[2] = x1 - x0; r[3] = y1 - y0;
}
