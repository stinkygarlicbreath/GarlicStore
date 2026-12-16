/* Tiny JSON reader for the store index: parses a whole document into a flat node array. */
#ifndef JSON_H
#define JSON_H
#include <stdbool.h>

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct {
    int type;
    char *key;      /* member name when the parent is an object, else NULL */
    char *str;      /* J_STR value (decoded, UTF-8) */
    double num;     /* J_NUM value, J_BOOL 0/1 */
    int first;      /* first child index, -1 if none */
    int next;       /* next sibling index, -1 if none */
} JNode;

typedef struct { JNode *n; int count, cap; char *pool; } JDoc;

bool json_parse(JDoc *d, const char *text);      /* node 0 is the root */
void json_free(JDoc *d);
int  json_get(const JDoc *d, int obj, const char *key);           /* child by key, -1 if missing */
const char *json_str(const JDoc *d, int obj, const char *key, const char *def);
double json_num(const JDoc *d, int obj, const char *key, double def);

#endif
