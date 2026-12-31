// Vampire Survivors on the Miyoo: pick a language from the list in Options. On the Language row A goes into the list, the d-pad
// moves, A picks, B goes back. An add-on for the game program (LD_PRELOAD); with any other build of it, it does nothing.
typedef unsigned u32;
typedef struct { const char *frame; int cw, ch; float x, y, w, h, sc, ox, oy; int visible, interactive; u32 tint; void (*onDown)(void *); void *ctx; } Btn;
typedef struct { int kind; const char *label, *key; float value; Btn box; } Row;
typedef struct { Btn *go; int link; } Cell;
typedef struct { int w, h, wrap, cx, cy, on; Btn *cur, *prev; void *onLeft, *onRight; } Grid;
typedef struct { int glyph; const char *label; } Prompt;
#define I(a) (*(volatile int *)(a))
#define ACTIVE I(0x744a90)
#define NROWS I(0x744a98)
#define GRIDMADE I(0x744a9c)
#define ROWS ((Row *)0x744aa8)
#define LANGS ((Btn *)0x74501c)
#define NLANGS I(0x745418)
#define CELLS ((Cell *)0x81d2f0)
#define GRID ((Grid *)0x81e2f0)
#define SEL (*(Btn *volatile *)0x2a0e1c)
#define ONSUBMIT (*(void (*volatile *)(void))0x2a0e2c)
#define ONCANCEL (*(void (*volatile *)(void))0x2a0e30)
#define TIMEDOWN ((volatile float *)0x2a0e48)
#define OVT (*(volatile float *)0x2a0eb0)
#define PROMPTS ((Prompt *)0x747784)
#define NPROMPTS I(0x7369c0)
#define CODE ((const char *)0x2a0de0)
#define codeAt ((const char *(*)(int))0x132f24)
#define rect ((void (*)(int, int, int, int, u32))0xccdb4)
#define pic ((void (*)(const char *, int, float, float, float, float, float))0x17e2e0)
#define HOOK_DRAW 0x1bd970
#define HOOK_NEXT 0x1c2c7c
#define HOOK_LOAD 0x132d30
#define HOOK_OPTS 0x21268c
#define native ((const char *(*)(const char *))0x132f7c)
#define text ((void (*)(const char *, u32, float, float, float, float))0x17f754)   // left aligned: x, y, size, y origin
#define GOLD 0xff4ec1f2

static int mode, hinted, cool;
static Cell cells[16];
static Grid grid;
static Btn *sel;
static void (*cancel)(void);
__attribute__((naked)) static void draw_orig(void) {
    __asm__("movw r3, #0x0e18\n movt r3, #0x2a\n ldr pc, 1f\n1: .word 0x1bd978\n");
}
static int eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int english(void) { return eq(CODE, "en"); }
static int current(void) { for (int i = 0; i < NLANGS; i++) { const char *c = codeAt(i); if (c && eq(c, CODE)) return i; } return 0; }
static void hints(const char *a, const char *b) { PROMPTS[0].glyph = 0, PROMPTS[0].label = a, PROMPTS[1].glyph = 1, PROMPTS[1].label = b, NPROMPTS = 2; }

static void leave(void) {
    if (!mode) return;
    mode = 0, cool = 12;
    for (int i = 0; i < 16; i++) CELLS[i] = cells[i];
    *GRID = grid;
    ONSUBMIT = 0, ONCANCEL = cancel, SEL = sel;
    hinted = 1;
}
static void enter(void *ctx) {
    int n = NLANGS, c = current();
    (void)ctx;
    if (mode || cool || !ACTIVE || !GRIDMADE || n < 2 || n > 16) return;
    for (int i = 0; i < 16; i++) cells[i] = CELLS[i];
    grid = *GRID, sel = SEL, cancel = ONCANCEL;
    for (int i = 0; i < 16; i++) CELLS[i].go = i < n ? &LANGS[i] : 0, CELLS[i].link = 0;
    GRID->w = 1, GRID->h = n, GRID->wrap = 1, GRID->cx = 0, GRID->cy = c, GRID->on = 1;
    GRID->cur = GRID->prev = &LANGS[c], GRID->onLeft = GRID->onRight = 0;
    SEL = &LANGS[c], ONCANCEL = leave;   // leave after A is set while drawing: this very press still runs it
    mode = 1, cool = 12;
}
static void draw(void) {
    if (cool) cool--, TIMEDOWN[4] = TIMEDOWN[5] = 0;   // a button still held does not count twice
    if (mode && (!ACTIVE || SEL < &LANGS[0] || SEL >= &LANGS[NLANGS])) mode = 0;
    if (!mode) {
        if (ACTIVE && GRIDMADE && NLANGS) {
            Btn *b = SEL; int on = 0;
            for (int i = 0; i < NROWS; i++) if (ROWS[i].kind == 4 && &ROWS[i].box == b) on = 1;
            if (on) hints(english() ? "Choose language" : "options_language", "vui_back"), hinted = 1;
            else if (hinted) hints("vui_select", "vui_back"), hinted = 0;
        } else hinted = 0;
        draw_orig();
        return;
    }
    ONSUBMIT = leave;
    if (english()) hints("Use this language", "Back to options"); else hints("vui_select", "vui_back");
    rect(14, 64, 420, 424, 0x99000000);
}

// The game hands lang_load its own buffer 0.35 s after a pick, and copying it onto itself left it empty: every choice fell back to
// English. Give it a copy.
// The languages as one plain list, like the settings on the left, in place of the small boxes.
__attribute__((naked)) static void opts_orig(void) {
    __asm__("push {r4, r5, r6, r7, r8, sb, sl, fp, lr}\n movw sl, #0x58e8\n ldr pc, 1f\n1: .word 0x212694\n");
}
static void opts(void) {
    static const char *const ARROW[8] = { "arrow_01.png", "arrow_02.png", "arrow_03.png", "arrow_04.png", "arrow_05.png", "arrow_06.png", "arrow_07.png", "arrow_08.png" };
    int n = NLANGS;
    if (!ACTIVE || n < 1 || n > 16) { opts_orig(); return; }
    NLANGS = 0;
    opts_orig();
    NLANGS = n;
    int cur = current();
    float step = n <= 12 ? 26 : 312.0f / n;
    for (int i = 0; i < n; i++) {
        float y = 118 + i * step;
        int on = mode && SEL == &LANGS[i];
        const char *c = codeAt(i);
        if (i) rect(467, (int)(y - step / 2), 235, 1, 0x7f2a6a8a);
        if (on) {
            rect(463, (int)(y - step / 2) + 1, 243, (int)step - 1, 0xffbe4830);
            pic(ARROW[(unsigned)(OVT * 0.006f) & 7], -1, 497, y, 1, 0.5f, 1.75f);
        }
        if (c) text(native(c), i == cur ? GOLD : 0xffffffff, 501, y, n <= 12 ? 21 : 18, 0.5f);
        if (i == cur) pic("yes16.png", -1, 687, y, 0.5f, 0.5f, 1.25f);
    }
}
__attribute__((naked)) static void load_orig(const char *code) {
    __asm__("push {r4, r5, r6, lr}\n movw r4, #0x8938\n ldr pc, 1f\n1: .word 0x132d38\n");
}
static void load(const char *code) {
    static char buf[8];
    int i = 0;
    for (; code && code[i] && i < 7; i++) buf[i] = code[i];
    buf[i] = 0;
    load_orig(buf);
}

static int sys3(int n, int a, int b, int c) {
    register int r7 __asm__("r7") = n; register int r0 __asm__("r0") = a; register int r1 __asm__("r1") = b; register int r2 __asm__("r2") = c;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}
static void hook(u32 at, void *to) {
    u32 page = at & ~0xfffu;
    if (sys3(125, (int)page, 0x2000, 7) < 0) return;
    ((volatile u32 *)at)[1] = (u32)to, ((volatile u32 *)at)[0] = 0xe51ff004;   // ldr pc, [pc, #-4]
    sys3(125, (int)page, 0x2000, 5);
    sys3(0xf0002, (int)at, (int)at + 8, 0);
}
__attribute__((constructor)) static void start(void) {
    char p[256];
    int n = sys3(85, (int)"/proc/self/exe", (int)p, sizeof p);
    if (n < 3 || p[n - 1] != 's' || p[n - 2] != 'v' || p[n - 3] != '/') return;
    const u32 *d = (const u32 *)HOOK_DRAW, *x = (const u32 *)HOOK_NEXT, *l = (const u32 *)HOOK_LOAD, *o = (const u32 *)HOOK_OPTS;
    if (d[0] != D0 || d[1] != D1 || d[2] != D2 || x[0] != X0 || x[1] != X1 || x[2] != X2 || l[0] != L0 || l[1] != L1 || l[2] != L2 || o[0] != O0 || o[1] != O1 || o[2] != O2) return;
    hook(HOOK_DRAW, draw);
    hook(HOOK_NEXT, enter);
    hook(HOOK_LOAD, load);
    hook(HOOK_OPTS, opts);
}

void __aeabi_unwind_cpp_pr0(void) {}
void __aeabi_unwind_cpp_pr1(void) {}
