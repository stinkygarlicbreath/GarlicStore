#include "json.h"
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p; JDoc *d; char *out; int depth; } P;

static void ws(P *p) { while (*p->p == ' ' || *p->p == '\t' || *p->p == '\n' || *p->p == '\r') p->p++; }

static int node(P *p, int type)
{
    JDoc *d = p->d;
    if (d->count == d->cap) {
        int nc = d->cap ? d->cap * 2 : 256;
        JNode *nn = realloc(d->n, nc * sizeof *nn);
        if (!nn) return -1;
        d->n = nn; d->cap = nc;
    }
    JNode *n = &d->n[d->count];
    memset(n, 0, sizeof *n);
    n->type = type; n->first = n->next = -1;
    return d->count++;
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* Decode a string into the pool (the pool is as big as the input, and decoding never grows text). */
static char *str(P *p)
{
    if (*p->p != '"') return NULL;
    p->p++;
    char *start = p->out;
    while (*p->p && *p->p != '"') {
        char c = *p->p++;
        if (c != '\\') { *p->out++ = c; continue; }
        c = *p->p++;
        switch (c) {
        case 'n': *p->out++ = '\n'; break;
        case 't': *p->out++ = '\t'; break;
        case 'r': break;
        case 'b': case 'f': break;
        case 'u': {
            unsigned u = 0;
            for (int i = 0; i < 4; i++) { int h = hexv(*p->p); if (h < 0) return NULL; u = u * 16 + h; p->p++; }
            if (u >= 0xD800 && u < 0xDC00 && p->p[0] == '\\' && p->p[1] == 'u') { /* surrogate pair */
                unsigned lo = 0; const char *q = p->p + 2;
                for (int i = 0; i < 4; i++) { int h = hexv(q[i]); if (h < 0) { lo = 0; break; } lo = lo * 16 + h; }
                if (lo >= 0xDC00 && lo < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); p->p += 6; }
            }
            if (u < 0x80) *p->out++ = (char)u;
            else if (u < 0x800) { *p->out++ = (char)(0xC0 | u >> 6); *p->out++ = (char)(0x80 | (u & 63)); }
            else if (u < 0x10000) { *p->out++ = (char)(0xE0 | u >> 12); *p->out++ = (char)(0x80 | ((u >> 6) & 63)); *p->out++ = (char)(0x80 | (u & 63)); }
            else { *p->out++ = (char)(0xF0 | u >> 18); *p->out++ = (char)(0x80 | ((u >> 12) & 63)); *p->out++ = (char)(0x80 | ((u >> 6) & 63)); *p->out++ = (char)(0x80 | (u & 63)); }
            break;
        }
        case 0: return NULL;
        default: *p->out++ = c;
        }
    }
    if (*p->p != '"') return NULL;
    p->p++;
    *p->out++ = 0;
    return start;
}

static int value(P *p);

static int container(P *p, int type, char close)
{
    int me = node(p, type), last = -1;
    if (me < 0) return -1;
    p->p++;
    ws(p);
    if (*p->p == close) { p->p++; return me; }
    for (;;) {
        ws(p);
        char *key = NULL;
        if (type == J_OBJ) {
            key = str(p);
            if (!key) return -1;
            ws(p);
            if (*p->p != ':') return -1;
            p->p++;
        }
        int c = value(p);
        if (c < 0) return -1;
        p->d->n[c].key = key;
        if (last < 0) p->d->n[me].first = c; else p->d->n[last].next = c;
        last = c;
        ws(p);
        if (*p->p == ',') { p->p++; continue; }
        if (*p->p == close) { p->p++; return me; }
        return -1;
    }
}

static int value(P *p)
{
    ws(p);
    if (++p->depth > 64) return -1;
    int r = -1;
    char c = *p->p;
    if (c == '{') r = container(p, J_OBJ, '}');
    else if (c == '[') r = container(p, J_ARR, ']');
    else if (c == '"') { char *s = str(p); if (s && (r = node(p, J_STR)) >= 0) p->d->n[r].str = s; }
    else if (!strncmp(p->p, "true", 4)) { r = node(p, J_BOOL); if (r >= 0) p->d->n[r].num = 1; p->p += 4; }
    else if (!strncmp(p->p, "false", 5)) { r = node(p, J_BOOL); p->p += 5; }
    else if (!strncmp(p->p, "null", 4)) { r = node(p, J_NULL); p->p += 4; }
    else if (c == '-' || (c >= '0' && c <= '9')) {
        char *e; double v = strtod(p->p, &e);
        if (e != p->p && (r = node(p, J_NUM)) >= 0) { p->d->n[r].num = v; p->p = e; }
    }
    p->depth--;
    return r;
}

bool json_parse(JDoc *d, const char *text)
{
    memset(d, 0, sizeof *d);
    d->pool = malloc(strlen(text) + 1);
    if (!d->pool) return false;
    P p = { text, d, d->pool, 0 };
    if (value(&p) != 0) { json_free(d); return false; }
    return true;
}

void json_free(JDoc *d) { free(d->n); free(d->pool); memset(d, 0, sizeof *d); }

int json_get(const JDoc *d, int obj, const char *key)
{
    if (obj < 0 || obj >= d->count || d->n[obj].type != J_OBJ) return -1;
    for (int c = d->n[obj].first; c >= 0; c = d->n[c].next)
        if (d->n[c].key && !strcmp(d->n[c].key, key)) return c;
    return -1;
}

const char *json_str(const JDoc *d, int obj, const char *key, const char *def)
{
    int c = json_get(d, obj, key);
    return c >= 0 && d->n[c].type == J_STR ? d->n[c].str : def;
}

double json_num(const JDoc *d, int obj, const char *key, double def)
{
    int c = json_get(d, obj, key);
    return c >= 0 && d->n[c].type == J_NUM ? d->n[c].num : def;
}
