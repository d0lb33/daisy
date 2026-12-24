/* user32 of 64-bit programs where there is no Mac: windows, messages, timers, the keyboard and the pointer. Made after
   w64/user32.m. A window is a record; the program's main one is as large as the screen and shows what Direct3D draws. The
   app around the program (runtime/portable/page.h) says what is touched and typed. No controls and no drawing with GDI. */
#include "w64/w64.h"
#include "w64/pointer_state.h"
#include "../portable/page.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef WINAPI64 int64_t (*wndproc)(void *, uint32_t, uint64_t, int64_t);
typedef struct win { wndproc proc; void *inst, *menu; uint64_t user; struct win *parent; uint32_t style, ex, cs, tid; int x, y, w, h, shown, said_w, said_h, dirty, child; int extra; uint8_t *more; void *cinst; void *cicon; char cls[128]; uint16_t text[256]; } win;
typedef struct { void *h; uint32_t m, pad; uint64_t w; int64_t l; uint32_t t; int32_t x, y; } msg64;
typedef struct { char name[128]; wndproc proc; void *inst; uint32_t style; int extra; } wclass;
#define NW 512
#define NQ 4096
static win *g_w[NW]; static wclass g_c[256]; static int g_nc;
static struct { msg64 m; uint32_t tid; } g_q[NQ]; static int g_nq;
static struct { win *w; uint64_t id; uint32_t ms, tid; uint64_t due; void *f; } g_t[256]; static uint64_t g_tid = 1000;
static struct { uint32_t tid; int code; } g_quit[64];
static struct { int32_t dx, dy; uint32_t btn, wheel, vk, scan, up, kind; } g_rawq[256]; static uint32_t g_rawn; static int g_raw;
static uint8_t g_key[256], g_tog[256];
static win *g_main, *g_focus, *g_cap; static int32_t g_mx, g_my; static int g_show; static PointerSeen g_seen;
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_c1 = PTHREAD_COND_INITIALIZER;
#define L() pthread_mutex_lock(&g_m)
#define UL() pthread_mutex_unlock(&g_m)
#define U(n, r, ...) W64(user32, n, r, __VA_ARGS__)
#define G(n, r, ...) W64(gdi32, n, r, __VA_ARGS__)
int w64_plugin_mode;                                                   /* a Windows plug-in in a Mac program: never here */
void *w64_native_fn(const char *, const char *); int w64_tid_state(uint32_t tid);
static uint64_t ms(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000; }
static double secs(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
static uint32_t self(void) { uint8_t *t = w64_teb(); return t ? *(uint32_t *)(t + DAISY_W32_TID) : 0; }
static void err(uint32_t e) { uint8_t *t = w64_teb(); if (t) *(uint32_t *)(t + 0x68) = e; }
static int trace(void) { static int v = -1; if (v < 0) v = getenv("W64_TRACE") != 0; return v; }
static win *W(const void *h) { if (h) for (int i = 0; i < NW; i++) if (g_w[i] == h) return g_w[i]; return 0; }
static void screen(int *w, int *h) { *w = host_width(); *h = host_height(); }
static const char *narrow(const uint16_t *w, char *o, int n) {      /* UTF-8 */
    int k = 0; if ((uint64_t)w < 0x10000) { snprintf(o, (size_t)n, "#%d", (int)(uint64_t)w); return o; }
    for (; *w && k < n - 4; w++) { uint32_t c = *w; if (c >= 0xd800 && c < 0xdc00 && w[1] >= 0xdc00 && w[1] < 0xe000) c = 0x10000 + ((c - 0xd800) << 10) + (*++w - 0xdc00);
        if (c < 0x80) o[k++] = (char)c; else if (c < 0x800) { o[k++] = (char)(0xc0 | c >> 6); o[k++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { o[k++] = (char)(0xe0 | c >> 12); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); }
        else { o[k++] = (char)(0xf0 | c >> 18); o[k++] = (char)(0x80 | (c >> 12 & 63)); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); } }
    o[k] = 0; return o; }
static const char *name8(const char *s, char *o, int n) { if ((uint64_t)s < 0x10000) snprintf(o, (size_t)n, "#%d", (int)(uint64_t)s); else snprintf(o, (size_t)n, "%s", s); return o; }
static void widen(const char *s, uint16_t *o, int n) { int i = 0; for (; s && s[i] && i < n - 1; i++) o[i] = (uint8_t)s[i]; o[i] = 0; }

/* ---- messages. Each has the thread whose window it is for; one sent to another thread's window runs there. */
typedef struct sent { struct sent *next; win *w; uint32_t m, tid; uint64_t wp; int64_t lp, res; int done, left; } sent; static sent *g_s;
static void put(uint32_t tid, void *h, uint32_t m, uint64_t wp, int64_t lp) {
    L();
    if (m == 0x200 && g_nq && g_q[g_nq - 1].m.h == h && g_q[g_nq - 1].m.m == m) g_nq--;
    if (g_nq < NQ) { g_q[g_nq].tid = tid; g_q[g_nq++].m = (msg64){h, m, 0, wp, lp, (uint32_t)ms(), g_mx, g_my}; }
    pthread_cond_broadcast(&g_c1); UL(); }
static void post(win *w, uint32_t m, uint64_t wp, int64_t lp) { if (w) put(w->tid, w, m, wp, lp); }
static void drain(void) { uint32_t me = self(); for (;;) {
    L(); sent **p = &g_s; while (*p && (*p)->tid != me) p = &(*p)->next; sent *q = *p; if (q) *p = q->next; UL(); if (!q) return;
    q->res = W(q->w) && q->w->proc ? WCALL(q->w->proc, q->w, q->m, q->wp, q->lp) : 0;
    L(); q->done = 1; if (q->left) free(q); pthread_cond_broadcast(&g_c1); UL(); } }
static void rest(int t) { struct timespec d = {0, t * 1000000l}; pthread_cond_timedwait_relative_np(&g_c1, &g_m, &d); }
static int64_t tell_t(win *w, uint32_t m, uint64_t wp, int64_t lp, uint32_t limit, int *ok) {
    if (ok) *ok = 1; if (!w || !w->proc) return 0; uint32_t me = self(); if (!me || w->tid == me) return WCALL(w->proc, w, m, wp, lp);
    sent *q = calloc(1, sizeof *q); *q = (sent){.w = w, .m = m, .tid = w->tid, .wp = wp, .lp = lp}; uint64_t end = limit == ~0u ? ~0ull : ms() + limit;
    L(); sent **p = &g_s; while (*p) p = &(*p)->next; *p = q; pthread_cond_broadcast(&g_c1);
    for (int k = 0; !q->done; k++) { UL(); drain(); L(); if (q->done) break;
        if ((k % 10 == 9 && w64_tid_state(w->tid) == 0) || ms() >= end) { sent **r = &g_s; while (*r && *r != q) r = &(*r)->next; if (*r) { *r = q->next; free(q); } else q->left = 1; UL(); if (ok) *ok = 0; err(ms() >= end ? 1460 : 1400); return 0; }
        rest(10); }
    int64_t r = q->res; free(q); UL(); return r; }
static int64_t tell(win *w, uint32_t m, uint64_t wp, int64_t lp) { return tell_t(w, m, wp, lp, ~0u, 0); }
/* g_m held: what waits for this thread; o: take it */
static int next(msg64 *o, void *h, uint32_t lo, uint32_t hi, int take) {
    uint32_t me = self(); uint64_t t = ms(); win *f = h == (void *)-1 ? 0 : W(h);
#define FITS(x, n) ((!h || (h == (void *)-1 ? !(x) : (x) == h || (f && (x) && ((win *)(x))->parent == f))) && ((!lo && !hi) || ((n) >= lo && (n) <= hi)))
    for (int i = 0; i < g_nq; i++) if (g_q[i].tid == me && FITS(g_q[i].m.h, g_q[i].m.m)) { if (o) *o = g_q[i].m; if (take) { g_nq--; memmove(g_q + i, g_q + i + 1, (size_t)(g_nq - i) * sizeof *g_q); } return 1; }
    for (int i = 0; i < 64; i++) if (g_quit[i].tid == me) { if (o) *o = (msg64){0, 0x12, 0, (uint64_t)(int64_t)g_quit[i].code, 0, (uint32_t)t, g_mx, g_my}; if (take) g_quit[i].tid = 0; return 1; }
    if (FITS((void *)0, 0xfu) || h) for (int i = 0; i < NW; i++) if (g_w[i] && g_w[i]->dirty && g_w[i]->shown && g_w[i]->tid == me && FITS(g_w[i], 0xfu)) { if (o) *o = (msg64){g_w[i], 0xf, 0, 0, 0, (uint32_t)t, g_mx, g_my}; return 1; }
    for (int i = 0; i < 256; i++) if (g_t[i].ms && g_t[i].tid == me && t >= g_t[i].due && FITS((void *)g_t[i].w, 0x113u)) { if (o) *o = (msg64){g_t[i].w, 0x113, 0, g_t[i].id, (int64_t)g_t[i].f, (uint32_t)t, g_mx, g_my}; if (take) g_t[i].due = t + g_t[i].ms; return 1; }
    return 0; }
static int waiting(void) { uint32_t me = self(); if (next(0, 0, 0, 0, 0)) return 1; for (sent *q = g_s; q; q = q->next) if (q->tid == me) return 1; return 0; }
static uint32_t g_lastt; static int32_t g_lastp[2];
static int peek(msg64 *o, void *h, uint32_t lo, uint32_t hi, uint32_t f) { drain(); L(); int r = next(o, h, lo, hi, f & 1); UL(); if (r) { g_lastt = o->t; g_lastp[0] = o->x; g_lastp[1] = o->y; } return r; }
static int get(msg64 *o, void *h, uint32_t lo, uint32_t hi) { for (;;) { if (peek(o, h, lo, hi, 1)) return o->m != 0x12; L(); if (!waiting()) rest(10); UL(); } }
U(PeekMessageA, int, msg64 *o, void *h, uint32_t lo, uint32_t hi, uint32_t f) { return peek(o, h, lo, hi, f); }
U(PeekMessageW, int, msg64 *o, void *h, uint32_t lo, uint32_t hi, uint32_t f) { return peek(o, h, lo, hi, f); }
U(GetMessageA, int, msg64 *o, void *h, uint32_t lo, uint32_t hi) { return get(o, h, lo, hi); }
U(GetMessageW, int, msg64 *o, void *h, uint32_t lo, uint32_t hi) { return get(o, h, lo, hi); }
static void place(win *w, int x, int y, int cx, int cy, int move, int size);
static int64_t dispatch(const msg64 *m) { win *w = W(m->h); if (m->m == 0x113 && m->l) { WCALL((wndproc)m->l, m->h, 0x113, m->w, (int64_t)(uint32_t)ms()); return 0; } if (!w || !w->proc) return 0;
    if (m->m == 0x7fe1) { place(w, 0, 0, w->w, w->h, 1, 1); return 0; }      /* the device was turned or folded: the window is as large as the screen */
    int64_t r = WCALL(w->proc, w, m->m, m->w, m->l); if (m->m == 0xf && W(w)) w->dirty = 0; return r; }
U(DispatchMessageA, int64_t, const msg64 *m) { return dispatch(m); }
U(DispatchMessageW, int64_t, const msg64 *m) { return dispatch(m); }
U(PostMessageA, int, void *h, uint32_t m, uint64_t wp, int64_t lp) { if (!h) { put(self(), 0, m, wp, lp); return 1; } win *w = W(h); if (!w) { err(1400); return 0; } post(w, m, wp, lp); return 1; }
U(PostMessageW, int, void *h, uint32_t m, uint64_t wp, int64_t lp) { return w_user32_PostMessageA(h, m, wp, lp); }
U(PostThreadMessageA, int, uint32_t t, uint32_t m, uint64_t wp, int64_t lp) { if (!t || w64_tid_state(t) == 0) { err(1444); return 0; } put(t, 0, m, wp, lp); return 1; }
U(PostThreadMessageW, int, uint32_t t, uint32_t m, uint64_t wp, int64_t lp) { return w_user32_PostThreadMessageA(t, m, wp, lp); }
U(SendMessageA, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return tell(W(h), m, wp, lp); }
U(SendMessageW, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return tell(W(h), m, wp, lp); }
U(SendNotifyMessageW, int, void *h, uint32_t m, uint64_t wp, int64_t lp) { win *w = W(h); if (w && w->tid == self()) tell(w, m, wp, lp); else post(w, m, wp, lp); return w != 0; }
U(SendMessageTimeoutW, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp, uint32_t f, uint32_t t, int64_t *r) { int ok; int64_t v = tell_t(W(h), m, wp, lp, t, &ok); if (r) *r = v; return ok; }
U(PostQuitMessage, void, int c) { uint32_t me = self(); L(); for (int i = 0; i < 64; i++) if (!g_quit[i].tid || g_quit[i].tid == me) { g_quit[i].tid = me; g_quit[i].code = c; break; } pthread_cond_broadcast(&g_c1); UL(); }
static uint32_t msgwait(uint32_t n, void **h, int all, uint32_t limit) {
    WINAPI64 uint32_t (*wf)(uint32_t, void **, int, uint32_t) = w64_native_fn("KERNEL32.dll", "WaitForMultipleObjects"); uint64_t end = limit == ~0u ? ~0ull : ms() + limit;
    for (;;) { drain(); L(); int m = waiting(); if (!m && !n && ms() < end) rest(5); UL(); if (m) return n; if (n) { uint32_t r = wf(n, h, all, ms() < end ? 2 : 0); if (r != 258) return r; } if (ms() >= end) return 258; } }
U(MsgWaitForMultipleObjects, uint32_t, uint32_t n, void **h, int a, uint32_t t, uint32_t m) { return msgwait(n, h, a, t); }
U(MsgWaitForMultipleObjectsEx, uint32_t, uint32_t n, void **h, uint32_t t, uint32_t m, uint32_t f) { return msgwait(n, h, f & 1, t); }
U(WaitMessage, int, void) { return msgwait(0, 0, 0, ~0u) == 0; }
U(GetQueueStatus, uint32_t, uint32_t f) { L(); int r = waiting(); UL(); return r ? f << 16 | f : 0; }
U(GetMessageTime, int, void) { return (int)g_lastt; }
U(GetMessagePos, uint32_t, void) { return (uint32_t)(uint16_t)g_lastp[0] | (uint32_t)(uint16_t)g_lastp[1] << 16; }
U(GetMessageExtraInfo, int64_t, void) { return 0; }
U(InSendMessage, int, void) { return 0; }
U(SetTimer, uint64_t, void *h, uint64_t id, uint32_t t, void *f) { win *w = W(h); L(); int k = -1; for (int i = 0; i < 256; i++) { if (g_t[i].ms && w && g_t[i].w == w && g_t[i].id == id) { k = i; break; } if (!g_t[i].ms && k < 0) k = i; }
    if (k >= 0) { if (!w) id = ++g_tid; if (t < 10) t = 10; g_t[k].w = w; g_t[k].id = id; g_t[k].tid = w ? w->tid : self(); g_t[k].f = f; g_t[k].due = ms() + t; g_t[k].ms = t; } UL(); return k < 0 ? 0 : id ? id : 1; }
U(KillTimer, int, void *h, uint64_t id) { int n = 0; L(); for (int i = 0; i < 256; i++) if (g_t[i].ms && g_t[i].w == h && g_t[i].id == id) { g_t[i].ms = 0; n = 1; } UL(); return n; }
static uint32_t regmsg(const char *n) { static char *t[512]; static int k; L(); int i = 0; while (i < k && strcmp(t[i], n)) i++; if (i == k && k < 512) t[k++] = strdup(n); UL(); return 0xc100u + (uint32_t)i; }
U(RegisterWindowMessageA, uint32_t, const char *n) { return regmsg(n); }
U(RegisterWindowMessageW, uint32_t, const uint16_t *n) { char b[256]; return regmsg(narrow(n, b, 256)); }

/* ---- windows */
static uint16_t addclass(const char *n, void *proc, void *inst, uint32_t style, int extra) {
    L(); int i = 0; while (i < g_nc && (strcasecmp(g_c[i].name, n) || g_c[i].inst != inst)) i++;
    int r = i < 256 && i == g_nc; if (r) { g_nc++; snprintf(g_c[i].name, 128, "%s", n); g_c[i].proc = (wndproc)proc; g_c[i].inst = inst; g_c[i].style = style; g_c[i].extra = extra; } UL();
    if (!r) { err(i < g_nc ? 1410 : 8); return 0; } return (uint16_t)(0xc001 + i); }
/* WNDCLASS and WNDCLASSEX: the procedure at 8, extra bytes of each window at 20, instance at 24, name at 64; the style is behind the size when there is one */
#define CLASS(p, ex) uint32_t st = *(uint32_t *)((p) + ((ex) ? 4 : 0)); void *pr = *(void **)((p) + 8), *in = *(void **)((p) + 24); int xt = *(int *)((p) + 20); const void *nm = *(void **)((p) + 64); char b[128];
U(RegisterClassExA, uint16_t, const uint8_t *c) { CLASS(c, 1) return addclass(name8(nm, b, 128), pr, in, st, xt); }
U(RegisterClassExW, uint16_t, const uint8_t *c) { CLASS(c, 1) return addclass(narrow(nm, b, 128), pr, in, st, xt); }
U(RegisterClassA, uint16_t, const uint8_t *c) { CLASS(c, 0) return addclass(name8(nm, b, 128), pr, in, st, xt); }
U(RegisterClassW, uint16_t, const uint8_t *c) { CLASS(c, 0) return addclass(narrow(nm, b, 128), pr, in, st, xt); }
static int dropclass(const char *n, void *in) { L(); int i = 0; while (i < g_nc && (strcasecmp(g_c[i].name, n) || (in && g_c[i].inst != in))) i++; int r = i < g_nc; if (r) { g_c[i].name[0] = 1; g_c[i].name[1] = 0; } UL(); if (!r) err(1411); return r; }
U(UnregisterClassA, int, const char *n, void *in) { char b[128]; return (uint64_t)n < 0x10000 || dropclass(name8(n, b, 128), in); }
U(UnregisterClassW, int, const uint16_t *n, void *in) { char b[128]; return (uint64_t)n < 0x10000 || dropclass(narrow(n, b, 128), in); }
static void sized(win *w) {
    uint8_t b[40] = {0}; memcpy(b, &w, 8); int32_t v[5] = {w->x, w->y, w->w, w->h, 0x4}; memcpy(b + 16, v, 20); tell(w, 0x47, 0, (int64_t)b); }
static void place(win *w, int x, int y, int cx, int cy, int move, int size) {
    if (w == g_main || (!w->parent && w->shown && !(w->ex & 0x80))) { screen(&cx, &cy); x = y = 0; size = move = 1; }      /* as the whole screen shows it */
    int ch = (move && (x != w->x || y != w->y)) || (size && (cx != w->w || cy != w->h)); if (move) { w->x = x; w->y = y; } if (size) { w->w = cx < 0 ? 0 : cx; w->h = cy < 0 ? 0 : cy; } if (ch) sized(w); }
static void focus(win *w) { win *o = g_focus; if (o == w) return; g_focus = w; if (o && W(o)) tell(o, 8, (uint64_t)w, 0); if (w) tell(w, 7, (uint64_t)o, 0); }
static void show(win *w, int cmd) {
    int on = cmd != 0; if (w->shown == on) { if (on && !w->child && cmd != 4 && cmd != 8) focus(w); return; }
    tell(w, 0x18, (uint64_t)on, 0); w->shown = on; if (on) w->style |= 0x10000000; else w->style &= ~0x10000000u;
    if (on) { w->dirty = 1;
        if (!w->child && !(w->ex & 0x80)) { if (!g_main || !W(g_main)) { g_main = w; char t[600]; host_title(narrow(w->text, t, sizeof t)); fprintf(stderr, "window: %s, %d x %d, on a screen of %d x %d\n", w->cls, w->w, w->h, host_width(), host_height()); }
            place(w, w->x, w->y, w->w, w->h, 1, 1); tell(w, 0x1c, 1, 0); tell(w, 0x86, 1, 0); tell(w, 6, 1, 0); focus(w); }
        if (w->said_w != w->w || w->said_h != w->h) { w->said_w = w->w; w->said_h = w->h; tell(w, 5, 0, (int64_t)((uint32_t)(uint16_t)w->w | (uint32_t)(uint16_t)w->h << 16)); } }
    else if (g_focus == w) focus(0); }
static int alive(win *w) { return W(w) != 0; }
static void *create(uint32_t ex, const char *cls, const uint16_t *text, uint32_t st, int x, int y, int cx, int cy, void *par, void *menu, void *in, void *param, const void *rcls, const void *rtext) {
    wclass k = {0}; if (cls[0] == '#' && (uint64_t)rcls >= 0xc001 && (uint64_t)rcls < 0xc001u + (unsigned)g_nc) k = g_c[(uint64_t)rcls - 0xc001];
    else { L(); for (int i = 0; i < g_nc; i++) if (!strcasecmp(g_c[i].name, cls)) { k = g_c[i]; if (g_c[i].inst == in) break; } UL(); }
    if (!k.proc) { fprintf(stderr, "window: no class %s\n", cls); err(1407); return 0; }
    win *w = calloc(1, sizeof *w); w->proc = k.proc; w->cs = k.style; w->cinst = k.inst; w->inst = in; w->menu = menu; w->style = st & ~0x10000000u; w->ex = ex; w->tid = self(); w->extra = k.extra; w->more = calloc(1, (size_t)k.extra + 8);
    w->child = (st & 0x40000000) != 0; w->parent = par == (void *)-3 ? 0 : W(par); snprintf(w->cls, sizeof w->cls, "%s", k.name); if (text) for (int i = 0; i < 255 && text[i]; i++) w->text[i] = text[i];
    int sw, sh; screen(&sw, &sh); if (x == (int)0x80000000) x = y = 0; if (cx == (int)0x80000000) { cx = sw; cy = sh; } w->x = x; w->y = y; w->w = cx; w->h = cy;
    L(); int i = 0; while (i < NW && g_w[i]) i++; if (i < NW) g_w[i] = w; UL(); if (i == NW) { free(w->more); free(w); err(8); return 0; }
    if (trace()) fprintf(stderr, "window: %p %s style %x ex %x %d,%d %dx%d parent %p thread %u\n", (void *)w, w->cls, st, ex, x, y, cx, cy, par, w->tid);
    /* CREATESTRUCT */
    uint8_t cs[80] = {0}; void *p4[4] = {param, in, menu, par}; memcpy(cs, p4, 32); int32_t d[5] = {cy, cx, y, x, (int32_t)st}; memcpy(cs + 32, d, 20); memcpy(cs + 56, &rtext, 8); memcpy(cs + 64, &rcls, 8); memcpy(cs + 72, &ex, 4);
    if (!tell(w, 0x81, 0, (int64_t)cs) || !alive(w)) { if (alive(w)) { L(); g_w[i] = 0; UL(); } return 0; }
    int32_t r[4] = {x, y, x + cx, y + cy}; tell(w, 0x83, 0, (int64_t)r);
    if (tell(w, 1, 0, (int64_t)cs) == -1) { L(); g_w[i] = 0; UL(); return 0; }
    if (alive(w) && st & 0x10000000) show(w, 5);
    return alive(w) ? w : 0; }
U(CreateWindowExW, void *, uint32_t ex, const uint16_t *c, const uint16_t *t, uint32_t st, int x, int y, int cx, int cy, void *p, void *m, void *in, void *a) { char b[128]; return create(ex, narrow(c, b, 128), t, st, x, y, cx, cy, p, m, in, a, c, t); }
U(CreateWindowExA, void *, uint32_t ex, const char *c, const char *t, uint32_t st, int x, int y, int cx, int cy, void *p, void *m, void *in, void *a) { char b[128]; uint16_t w[256]; widen(t, w, 256); return create(ex, name8(c, b, 128), w, st, x, y, cx, cy, p, m, in, a, c, t); }
U(DestroyWindow, int, void *h) { win *w = W(h); if (!w) { err(1400); return 0; }
    for (int i = 0; i < NW; i++) if (g_w[i] && g_w[i] != w && g_w[i]->parent == w) w_user32_DestroyWindow(g_w[i]);
    if (w->shown) show(w, 0); tell(w, 2, 0, 0); tell(w, 0x82, 0, 0); if (g_focus == w) g_focus = 0; if (g_cap == w) g_cap = 0; if (g_main == w) g_main = 0;
    L(); for (int i = 0; i < NW; i++) if (g_w[i] == w) g_w[i] = 0; for (int i = 0; i < 256; i++) if (g_t[i].w == w) g_t[i].ms = 0; int n = 0; for (int i = 0; i < g_nq; i++) if (g_q[i].m.h != w) g_q[n++] = g_q[i]; g_nq = n; UL();
    return 1; }        /* the record stays: another thread may be reading it */
static int64_t defproc(win *w, uint32_t m, uint64_t wp, int64_t lp, int wide) {
    if (!w) return 0;
    switch (m) {
    case 0x81: return 1; case 0x14: return 1; case 0x86: return 1; case 0x20: return 0;
    case 0x10: w_user32_DestroyWindow(w); return 0;
    case 0x112: if ((wp & 0xfff0) == 0xf060) tell(w, 0x10, 0, 0); return 0;
    case 0xf: w->dirty = 0; return 0;
    case 0x47: { uint8_t *p = (uint8_t *)lp; int32_t v[5]; memcpy(v, p + 16, 20); if (!(v[4] & 2)) tell(w, 3, 0, (int64_t)((uint32_t)(uint16_t)w->x | (uint32_t)(uint16_t)w->y << 16));
        if (w->said_w != w->w || w->said_h != w->h) { w->said_w = w->w; w->said_h = w->h; tell(w, 5, 0, (int64_t)((uint32_t)(uint16_t)w->w | (uint32_t)(uint16_t)w->h << 16)); } return 0; }
    case 0xc: if (wide) { const uint16_t *t = (void *)lp; int i = 0; for (; t && t[i] && i < 255; i++) w->text[i] = t[i]; w->text[i] = 0; } else widen((char *)lp, w->text, 256); return 1;
    case 0xd: { uint64_t i = 0; if (!wp) return 0; for (; w->text[i] && i < wp - 1; i++) if (wide) ((uint16_t *)lp)[i] = w->text[i]; else ((char *)lp)[i] = (char)w->text[i]; if (wide) ((uint16_t *)lp)[i] = 0; else ((char *)lp)[i] = 0; return (int64_t)i; }
    case 0xe: { int i = 0; while (w->text[i]) i++; return i; }
    case 0x104: case 0x105: return 0;
    case 0x84: return 1; case 0x21: return 1; }
    return 0; }
U(DefWindowProcA, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return defproc(W(h), m, wp, lp, 0); }
U(DefWindowProcW, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return defproc(W(h), m, wp, lp, 1); }
U(CallWindowProcA, int64_t, wndproc p, void *h, uint32_t m, uint64_t wp, int64_t lp) { return p ? WCALL(p, h, m, wp, lp) : 0; }
U(CallWindowProcW, int64_t, wndproc p, void *h, uint32_t m, uint64_t wp, int64_t lp) { return p ? WCALL(p, h, m, wp, lp) : 0; }
static uint64_t *slot(win *w, int i, uint64_t *t) { switch (i) { case -4: return (uint64_t *)&w->proc; case -6: return (uint64_t *)&w->inst; case -8: *t = (uint64_t)w->parent; return t; case -12: return (uint64_t *)&w->menu; case -21: return &w->user; case -16: *t = w->style; return t; case -20: *t = w->ex; return t; } return i >= 0 && i + 8 <= w->extra + 8 ? (uint64_t *)(w->more + i) : 0; }
static uint64_t getl(void *h, int i, int n) { win *w = W(h); if (!w) { err(1400); return 0; } uint64_t t, *p = slot(w, i, &t), v = 0; if (p) memcpy(&v, p, 8); return n == 4 ? (uint64_t)(int64_t)(int32_t)v : v; }
static uint64_t setl(void *h, int i, uint64_t v, int n) { win *w = W(h); if (!w) { err(1400); return 0; } uint64_t old = getl(h, i, n), t, *p = slot(w, i, &t); err(0);
    if (i == -16) { w->style = ((uint32_t)v & ~0x10000000u) | (w->shown ? 0x10000000 : 0); } else if (i == -20) w->ex = (uint32_t)v; else if (i == -8) w->parent = W((void *)v); else if (p) memcpy(p, &v, (size_t)n); return old; }
U(GetWindowLongA, int, void *h, int i) { return (int)getl(h, i, 4); }
U(GetWindowLongW, int, void *h, int i) { return (int)getl(h, i, 4); }
U(SetWindowLongA, int, void *h, int i, int v) { return (int)setl(h, i, (uint64_t)(int64_t)v, 4); }
U(SetWindowLongW, int, void *h, int i, int v) { return (int)setl(h, i, (uint64_t)(int64_t)v, 4); }
U(GetWindowLongPtrA, uint64_t, void *h, int i) { return getl(h, i, 8); }
U(GetWindowLongPtrW, uint64_t, void *h, int i) { return getl(h, i, 8); }
U(SetWindowLongPtrA, uint64_t, void *h, int i, uint64_t v) { return setl(h, i, v, 8); }
U(SetWindowLongPtrW, uint64_t, void *h, int i, uint64_t v) { return setl(h, i, v, 8); }
U(ShowWindow, int, void *h, int c) { win *w = W(h); if (!w) return 0; int was = w->shown; if (c != 6 && c != 7 && c != 2) show(w, c); return was; }
U(ShowWindowAsync, int, void *h, int c) { return w_user32_ShowWindow(h, c); }
U(SetWindowPos, int, void *h, void *a, int x, int y, int cx, int cy, uint32_t f) { win *w = W(h); if (!w) { err(1400); return 0; } if (f & 0x80) show(w, 0); if (f & 0x40 && !w->shown) show(w, 4); place(w, x, y, cx, cy, !(f & 2), !(f & 1)); return 1; }
U(MoveWindow, int, void *h, int x, int y, int cx, int cy, int r) { return w_user32_SetWindowPos(h, 0, x, y, cx, cy, 4); }
U(UpdateWindow, int, void *h) { win *w = W(h); if (w && w->dirty && w->shown) { tell(w, 0xf, 0, 0); w->dirty = 0; } return 1; }
U(InvalidateRect, int, void *h, void *r, int e) { win *w = W(h); if (w) { w->dirty = 1; L(); pthread_cond_broadcast(&g_c1); UL(); } return 1; }
U(ValidateRect, int, void *h, void *r) { win *w = W(h); if (w) w->dirty = 0; return 1; }
U(BeginPaint, void *, void *h, uint8_t *ps) { win *w = W(h); memset(ps, 0, 72); if (!w) return 0; int32_t r[4] = {0, 0, w->w, w->h}; void *dc = (void *)0xdc01; memcpy(ps, &dc, 8); memcpy(ps + 12, r, 16); w->dirty = 0; return dc; }
U(EndPaint, int, void *h, void *ps) { return 1; }
static void origin(win *w, int *x, int *y) { *x = *y = 0; for (; w; w = w->child ? w->parent : 0) { *x += w->x; *y += w->y; } }
U(GetClientRect, int, void *h, int32_t *r) { win *w = W(h); if (!w) { err(1400); return 0; } r[0] = r[1] = 0; r[2] = w->w; r[3] = w->h; return 1; }
U(GetWindowRect, int, void *h, int32_t *r) { win *w = W(h); if (!w) { if (h != (void *)0x10010) { err(1400); return 0; } r[0] = r[1] = 0; screen(&r[2], &r[3]); return 1; } origin(w, &r[0], &r[1]); r[2] = r[0] + w->w; r[3] = r[1] + w->h; return 1; }
U(ClientToScreen, int, void *h, int32_t *p) { win *w = W(h); if (!w) return 0; int x, y; origin(w, &x, &y); p[0] += x; p[1] += y; return 1; }
U(ScreenToClient, int, void *h, int32_t *p) { win *w = W(h); if (!w) return 0; int x, y; origin(w, &x, &y); p[0] -= x; p[1] -= y; return 1; }
U(MapWindowPoints, int, void *a, void *b, int32_t *p, uint32_t n) { int x, y, u, v; origin(W(a), &x, &y); origin(W(b), &u, &v); for (uint32_t i = 0; i < n; i++) { p[2 * i] += x - u; p[2 * i + 1] += y - v; } return (int)((uint32_t)(uint16_t)(x - u) | (uint32_t)(uint16_t)(y - v) << 16); }
U(AdjustWindowRect, int, void *r, uint32_t s, int m) { return 1; }
U(AdjustWindowRectEx, int, void *r, uint32_t s, int m, uint32_t e) { return 1; }                  /* windows have no frame */
U(AdjustWindowRectExForDpi, int, void *r, uint32_t s, int m, uint32_t e, uint32_t d) { return 1; }
U(GetWindowPlacement, int, void *h, uint8_t *o) { win *w = W(h); if (!w) return 0; memset(o + 4, 0, 40); o[8] = w->shown; int32_t r[4]; w_user32_GetWindowRect(h, r); memcpy(o + 28, r, 16); return 1; }
U(SetWindowPlacement, int, void *h, const uint8_t *o) { int32_t c; memcpy(&c, o + 8, 4); w_user32_ShowWindow(h, c); return 1; }
U(IsWindow, int, void *h) { return W(h) != 0; }
U(IsWindowVisible, int, void *h) { win *w = W(h); return w && w->shown; }
U(IsWindowEnabled, int, void *h) { win *w = W(h); return w && !(w->style & 0x8000000); }
U(EnableWindow, int, void *h, int on) { win *w = W(h); if (!w) return 0; int was = (w->style & 0x8000000) != 0; if (on) w->style &= ~0x8000000u; else w->style |= 0x8000000; return was; }
U(IsIconic, int, void *h) { return 0; }
U(IsZoomed, int, void *h) { return 0; }
U(GetParent, void *, void *h) { win *w = W(h); return w ? w->parent : 0; }
U(GetAncestor, void *, void *h, uint32_t f) { win *w = W(h); if (f == 1) return w ? w->parent : 0; while (w && w->child && w->parent) w = w->parent; return w; }
U(GetWindow, void *, void *h, uint32_t c) { win *w = W(h); return c == 4 && w ? w->parent : 0; }
U(GetDesktopWindow, void *, void) { return (void *)0x10010; }
U(GetForegroundWindow, void *, void) { return W(g_main); }
U(SetForegroundWindow, int, void *h) { win *w = W(h); if (w && w->shown) focus(w); return 1; }
U(GetActiveWindow, void *, void) { return W(g_focus); }
U(SetActiveWindow, void *, void *h) { win *o = W(g_focus), *w = W(h); if (w) focus(w); return o; }
U(BringWindowToTop, int, void *h) { return 1; }
U(GetFocus, void *, void) { return W(g_focus); }
U(SetFocus, void *, void *h) { win *o = W(g_focus), *w = W(h); if (h && !w) return 0; focus(w); return o; }
U(SetCapture, void *, void *h) { win *o = W(g_cap); g_cap = W(h); if (o && o != g_cap) tell(o, 0x215, 0, (int64_t)h); return o; }
U(ReleaseCapture, int, void) { win *o = W(g_cap); g_cap = 0; if (o) tell(o, 0x215, 0, 0); return 1; }
U(GetCapture, void *, void) { return W(g_cap); }
U(EnumWindows, int, void *f, int64_t l) { for (int i = 0; i < NW; i++) if (g_w[i] && !g_w[i]->child) if (!GCALL(int, f, 2, (void *)g_w[i], l)) return 0; return 1; }
U(EnumThreadWindows, int, uint32_t t, void *f, int64_t l) { for (int i = 0; i < NW; i++) if (g_w[i] && !g_w[i]->child && g_w[i]->tid == t) if (!GCALL(int, f, 2, (void *)g_w[i], l)) return 0; return 1; }
U(GetWindowThreadProcessId, uint32_t, void *h, uint32_t *p) { win *w = W(h); if (p) *p = (uint32_t)getpid(); return w ? w->tid : 0; }
U(SetWindowTextW, int, void *h, const uint16_t *t) { win *w = W(h); if (!w) return 0; tell(w, 0xc, 0, (int64_t)t); return 1; }
U(SetWindowTextA, int, void *h, const char *t) { uint16_t b[256]; widen(t, b, 256); return w_user32_SetWindowTextW(h, b); }
U(GetWindowTextW, int, void *h, uint16_t *o, int n) { win *w = W(h); if (!w || n < 1) return 0; int i = 0; for (; w->text[i] && i < n - 1; i++) o[i] = w->text[i]; o[i] = 0; return i; }
U(GetWindowTextLengthW, int, void *h) { win *w = W(h); int i = 0; while (w && w->text[i]) i++; return i; }
U(GetClassNameW, int, void *h, uint16_t *o, int n) { win *w = W(h); if (!w) return 0; widen(w->cls, o, n); return (int)strlen(w->cls); }
U(GetClassNameA, int, void *h, char *o, int n) { win *w = W(h); if (!w) return 0; snprintf(o, (size_t)n, "%s", w->cls); return (int)strlen(o); }
U(FindWindowW, void *, const uint16_t *c, const uint16_t *t) { char b[128]; if (c) { narrow(c, b, 128); for (int i = 0; i < NW; i++) if (g_w[i] && !strcasecmp(g_w[i]->cls, b)) return g_w[i]; } return 0; }
U(FlashWindowEx, int, void *i) { return 0; }
U(SetWindowRgn, int, void *w, void *r, int d) { return 1; }
U(SetLayeredWindowAttributes, int, void *w, uint32_t c, uint8_t a, uint32_t f) { return 1; }

/* ---- the screen */
U(GetSystemMetrics, int, int i) { int w, h; screen(&w, &h); switch (i) {
    case 0: case 16: case 78: case 61: return w; case 1: case 17: case 79: case 62: return h; case 2: case 3: case 9: case 10: case 20: case 21: return 17;
    case 11: case 12: case 13: case 14: return 32; case 15: return 20; case 19: case 75: case 80: case 81: case 83: case 84: return 1; case 28: case 34: return 136; case 29: case 35: return 39;
    case 36: case 37: case 68: case 69: return 4; case 38: case 39: return 75; case 43: return 3; case 49: case 50: return 16; case 59: return w + 12; case 60: return h + 12; } return 0; }
U(GetSystemMetricsForDpi, int, int i, uint32_t d) { return w_user32_GetSystemMetrics(i); }
U(EnumDisplayMonitors, int, void *dc, void *c, void *f, int64_t l) { int32_t r[4] = {0}; screen(&r[2], &r[3]); return GCALL(int, f, 4, (void *)0x77, (void *)0, r, l); }
U(MonitorFromWindow, void *, void *w, uint32_t f) { return (void *)0x77; }
U(MonitorFromPoint, void *, uint64_t p, uint32_t f) { return (void *)0x77; }
U(MonitorFromRect, void *, void *r, uint32_t f) { return (void *)0x77; }
static int minfo(uint8_t *o, int wide) { int32_t r[4] = {0}; uint32_t n, one = 1; screen(&r[2], &r[3]); memcpy(&n, o, 4); memcpy(o + 4, r, 16); memcpy(o + 20, r, 16); memcpy(o + 36, &one, 4); if (wide && n >= 104) widen("\\\\.\\DISPLAY1", (uint16_t *)(o + 40), 32); else if (!wide && n >= 72) strcpy((char *)o + 40, "\\\\.\\DISPLAY1"); return 1; }
U(GetMonitorInfoW, int, void *m, uint8_t *o) { return minfo(o, 1); }
U(GetMonitorInfoA, int, void *m, uint8_t *o) { return minfo(o, 0); }
U(EnumDisplayDevicesW, int, const void *d, uint32_t i, uint8_t *o, uint32_t f) { if (i) return 0; memset(o + 4, 0, 836); widen("\\\\.\\DISPLAY1", (uint16_t *)(o + 4), 32); widen("Screen", (uint16_t *)(o + 68), 128); uint32_t s = 5; memcpy(o + 324, &s, 4); return 1; }
static int mode(uint32_t i, uint8_t *o) { static const int m[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 1024}, {1600, 900}, {1920, 1080}}; int w, h; screen(&w, &h);
    if (i < 0xfffffffe && i) { if (i > 7) return 0; w = m[i - 1][0]; h = m[i - 1][1]; } memset(o, 0, 220); uint16_t z = 220; memcpy(o + 68, &z, 2); uint32_t f = 0x5c0000, v[5] = {32, (uint32_t)w, (uint32_t)h, 0, 60}; memcpy(o + 72, &f, 4); memcpy(o + 168, v, 20); return 1; }
U(EnumDisplaySettingsW, int, const void *d, uint32_t i, uint8_t *o) { return mode(i, o); }
U(EnumDisplaySettingsExW, int, const void *d, uint32_t i, uint8_t *o, uint32_t f) { return mode(i, o); }
U(ChangeDisplaySettingsW, int, void *m, uint32_t f) { return 0; }
U(ChangeDisplaySettingsExW, int, void *d, void *m, void *w, uint32_t f, void *l) { return 0; }
U(SystemParametersInfoW, int, uint32_t a, uint32_t b, uint8_t *p, uint32_t f) { if (!p) return a != 0x30; int32_t r[4] = {0}; uint32_t v = 1; screen(&r[2], &r[3]);
    if (a == 0x30) { memcpy(p, r, 16); return 1; } if (a == 0x68) v = 3; else if (a == 0x0a) v = 31; else if (a == 0x16) v = 1; else if (a == 0x66) v = 400; else if (a == 0x70) v = 10; else if (a == 3 || a == 0x72) return 0; else if (a == 0x29 || a == 0x1f || a == 0x48 || a == 0x32 || a == 0x34 || a == 0x3a || a == 0x42) return a == 0x3a || a == 0x32 || a == 0x34; else if (a == 0x10 || a == 0x61) v = 0;
    memcpy(p, &v, 4); return 1; }
U(SystemParametersInfoA, int, uint32_t a, uint32_t b, uint8_t *p, uint32_t f) { return w_user32_SystemParametersInfoW(a, b, p, f); }
U(GetDpiForWindow, uint32_t, void *w) { return 96; }
U(GetDpiForSystem, uint32_t, void) { return 96; }
U(SetProcessDPIAware, int, void) { return 1; }
U(IsProcessDPIAware, int, void) { return 1; }
U(SetProcessDpiAwarenessContext, int, void *c) { return 1; }
U(SetThreadDpiAwarenessContext, void *, void *c) { return (void *)-1; }
U(EnableNonClientDpiScaling, int, void *w) { return 1; }
U(GetDC, void *, void *h) { return (void *)0xdc01; }
U(GetWindowDC, void *, void *h) { return (void *)0xdc01; }
U(ReleaseDC, int, void *h, void *d) { return 1; }
G(GetDeviceCaps, int, void *d, int i) { int w, h; screen(&w, &h); switch (i) { case 8: case 118: return w; case 10: case 117: return h; case 12: return 32; case 14: return 1; case 88: case 90: return 96; case 116: return 60; case 4: return w * 254 / 960; case 6: return h * 254 / 960; case 38: return 0x7e99; } return 0; }
G(CreateSolidBrush, void *, uint32_t c) { return (void *)0xb001; }
G(GetStockObject, void *, int i) { return (void *)(uint64_t)(0xb100 + i); }
G(DeleteObject, int, void *o) { return 1; }
G(ChoosePixelFormat, int, void *d, void *p) { return 0; }
G(SetPixelFormat, int, void *d, int i, void *p) { return 0; }
G(SwapBuffers, int, void *d) { return 0; }

/* ---- the pointer */
static void pointer_told(void) { L(); g_seen.hidden = g_show < 0; int m = pointer_mode(&g_seen); static int was; int ch = m != was; was = m; UL(); if (ch) host_pointer(m == PointerLocked); }
U(ShowCursor, int, int on) { g_show += on ? 1 : -1; pointer_told(); return g_show; }
U(SetCursor, void *, void *c) { static void *cur; void *o = cur; cur = c; return o; }
U(GetCursorPos, int, int32_t *p) { p[0] = g_mx; p[1] = g_my; return 1; }
U(SetCursorPos, int, int x, int y) { L(); g_mx = x; g_my = y; pointer_set(&g_seen, x, y, secs()); UL(); pointer_told(); return 1; }
U(ClipCursor, int, const int32_t *r) { L(); g_seen.clipped = r != 0; if (r) memcpy(g_seen.clip, r, 16); UL(); pointer_told(); return 1; }
U(GetClipCursor, int, int32_t *r) { L(); if (g_seen.clipped) memcpy(r, g_seen.clip, 16); else { r[0] = r[1] = 0; screen(&r[2], &r[3]); } UL(); return 1; }
U(GetCursorInfo, int, uint8_t *o) { uint32_t f = g_show >= 0; void *c = (void *)0xc001; memcpy(o + 4, &f, 4); memcpy(o + 8, &c, 8); int32_t p[2] = {g_mx, g_my}; memcpy(o + 16, p, 8); return 1; }
U(TrackMouseEvent, int, void *t) { return 1; }
U(DragDetect, int, void *w, uint64_t p) { return 0; }
U(GetDoubleClickTime, uint32_t, void) { return 500; }
U(GetCaretBlinkTime, uint32_t, void) { return 530; }
U(WindowFromPoint, void *, uint64_t p) { return W(g_main); }
U(LoadCursorA, void *, void *i, const char *n) { return (void *)0xc001; }
U(LoadCursorW, void *, void *i, const void *n) { return (void *)0xc001; }
U(LoadIconA, void *, void *i, const char *n) { return (void *)0xc002; }
U(LoadIconW, void *, void *i, const void *n) { return (void *)0xc002; }
U(LoadImageA, void *, void *i, const void *n, uint32_t t, int w, int h, uint32_t f) { return (void *)0xc003; }
U(LoadImageW, void *, void *i, const void *n, uint32_t t, int w, int h, uint32_t f) { return (void *)0xc003; }
U(CreateIconIndirect, void *, void *i) { return (void *)0xc004; }
U(DestroyIcon, int, void *i) { return 1; }
U(DestroyCursor, int, void *i) { return 1; }

/* ---- rectangles */
U(CopyRect, int, int32_t *a, const int32_t *b) { memcpy(a, b, 16); return 1; }
U(SetRect, int, int32_t *a, int l, int t, int r, int b) { a[0] = l; a[1] = t; a[2] = r; a[3] = b; return 1; }
U(OffsetRect, int, int32_t *a, int x, int y) { a[0] += x; a[2] += x; a[1] += y; a[3] += y; return 1; }
U(PtInRect, int, const int32_t *r, uint64_t p) { int x = (int)p, y = (int)(p >> 32); return x >= r[0] && x < r[2] && y >= r[1] && y < r[3]; }
U(IntersectRect, int, int32_t *o, const int32_t *a, const int32_t *b) { int32_t r[4] = {a[0] > b[0] ? a[0] : b[0], a[1] > b[1] ? a[1] : b[1], a[2] < b[2] ? a[2] : b[2], a[3] < b[3] ? a[3] : b[3]}; int ok = r[0] < r[2] && r[1] < r[3]; if (!ok) memset(r, 0, 16); memcpy(o, r, 16); return ok; }

/* ---- the keyboard: a US one. The characters of each key, plain and with Shift */
static unsigned vk_char(uint32_t vk, int shift) { if (vk >= 'A' && vk <= 'Z') return shift ? vk : vk + 32; if (vk == ' ' || vk == 8 || vk == 9 || vk == 13 || vk == 27) return vk; if (vk >= 0x60 && vk <= 0x69) return '0' + vk - 0x60;
    static const char *ch = "1234567890-=[]\\;',./`"; for (int i = 0; ch[i]; i++) { int s; if ((uint32_t)key_of_char((unsigned)ch[i], &s) == vk) return shift ? char_with_shift((unsigned)ch[i]) : (unsigned)ch[i]; } return 0; }
static const uint8_t g_sc[256] = {[8]=14,[9]=15,[13]=28,[0x10]=42,[0x11]=29,[0x12]=56,[0x13]=69,[0x14]=58,[27]=1,[32]=57,[0x21]=73,[0x22]=81,[0x23]=79,[0x24]=71,[0x25]=75,[0x26]=72,[0x27]=77,[0x28]=80,[0x2c]=55,[0x2d]=82,[0x2e]=83,
    ['0']=11,['1']=2,['2']=3,['3']=4,['4']=5,['5']=6,['6']=7,['7']=8,['8']=9,['9']=10,['A']=30,['B']=48,['C']=46,['D']=32,['E']=18,['F']=33,['G']=34,['H']=35,['I']=23,['J']=36,['K']=37,['L']=38,['M']=50,['N']=49,['O']=24,['P']=25,['Q']=16,['R']=19,['S']=31,['T']=20,['U']=22,['V']=47,['W']=17,['X']=45,['Y']=21,['Z']=44,
    [0x60]=82,[0x61]=79,[0x62]=80,[0x63]=81,[0x64]=75,[0x65]=76,[0x66]=77,[0x67]=71,[0x68]=72,[0x69]=73,[0x6a]=55,[0x6b]=78,[0x6d]=74,[0x6e]=83,[0x6f]=53,[0x70]=59,[0x71]=60,[0x72]=61,[0x73]=62,[0x74]=63,[0x75]=64,[0x76]=65,[0x77]=66,[0x78]=67,[0x79]=68,[0x7a]=87,[0x7b]=88,[0x90]=69,[0x91]=70,
    [0xa0]=42,[0xa1]=54,[0xa2]=29,[0xa3]=29,[0xa4]=56,[0xa5]=56,[0xba]=39,[0xbb]=13,[0xbc]=51,[0xbd]=12,[0xbe]=52,[0xbf]=53,[0xc0]=41,[0xdb]=26,[0xdc]=43,[0xdd]=27,[0xde]=40};
static int extended(uint32_t vk) { return (vk >= 0x21 && vk <= 0x2e && vk != 0x2c) || vk == 0xa3 || vk == 0xa5 || vk == 0x6f || vk == 0x90; }
static uint32_t mapkey(uint32_t c, uint32_t t) {
    if (t == 0 || t == 4) return c < 256 ? g_sc[c] | (t == 4 && extended(c) ? 0xe000u : 0) : 0;
    if (t == 2) { unsigned v = c < 256 ? vk_char(c, 0) : 0; return v >= 'a' && v <= 'z' ? v - 32 : v; }
    int ext = (c & 0xe000) == 0xe000, s = (int)(c & 0xff); if (t == 3) for (uint32_t v = 0xa0; v <= 0xa5; v++) if (g_sc[v] == s && extended(v) == ext) return v;
    for (uint32_t v = 8; v < 256; v++) if (g_sc[v] == s && s && !(v >= 0x60 && v <= 0x6e) && !(v >= 0xa0 && v <= 0xa5) && (extended(v) == ext || t == 1)) return v; return 0; }
U(MapVirtualKeyA, uint32_t, uint32_t c, uint32_t t) { return mapkey(c, t); }
U(MapVirtualKeyW, uint32_t, uint32_t c, uint32_t t) { return mapkey(c, t); }
U(MapVirtualKeyExW, uint32_t, uint32_t c, uint32_t t, void *l) { return mapkey(c, t); }
U(GetKeyboardLayout, void *, uint32_t t) { return (void *)0x4090409; }
U(GetKeyboardLayoutList, int, int n, void **o) { if (n > 0) o[0] = (void *)0x4090409; return 1; }
static int chars(uint32_t vk, uint32_t sc, const uint8_t *ks, uint16_t *o, int n) { if (!o || n < 1 || sc & 0x8000) return 0; uint8_t z[256] = {0}; if (!ks) ks = z; int sh = (ks[0x10] | ks[0xa0] | ks[0xa1]) & 0x80, ct = (ks[0x11] | ks[0xa2] | ks[0xa3]) & 0x80;
    unsigned c = vk_char(vk & 255, sh != 0); if (!c) return 0; if (ks[0x14] & 1 && ((c | 32) >= 'a' && (c | 32) <= 'z')) c ^= 32; if (ct) { c &= ~32u; if (c < '@' || c > '_') return 0; c -= '@'; } o[0] = (uint16_t)c; if (n > 1) o[1] = 0; return 1; }
U(ToUnicode, int, uint32_t k, uint32_t s, void *st, uint16_t *o, int n, uint32_t f) { return chars(k, s, st, o, n); }
U(ToUnicodeEx, int, uint32_t k, uint32_t s, void *st, uint16_t *o, int n, uint32_t f, void *l) { return chars(k, s, st, o, n); }
U(GetKeyNameTextW, int, int l, uint16_t *o, int n) { static const struct { int s; const char *t; } nm[] = {{1, "Esc"}, {14, "Backspace"}, {15, "Tab"}, {28, "Enter"}, {29, "Ctrl"}, {42, "Shift"}, {54, "Right Shift"}, {56, "Alt"}, {57, "Space"}, {58, "Caps Lock"}, {0x148, "Up"}, {0x150, "Down"}, {0x14b, "Left"}, {0x14d, "Right"}, {0x152, "Insert"}, {0x153, "Delete"}, {0x147, "Home"}, {0x14f, "End"}, {0x149, "Page Up"}, {0x151, "Page Down"}};
    int s = l >> 16 & 0x1ff; char b[32] = ""; for (size_t i = 0; i < sizeof nm / sizeof *nm; i++) if (nm[i].s == s) strcpy(b, nm[i].t); if (!b[0] && s >= 59 && s <= 68) snprintf(b, 32, "F%d", s - 58); if (!b[0] && (s == 87 || s == 88)) snprintf(b, 32, "F%d", s - 76);
    if (!b[0]) { uint32_t v = mapkey((uint32_t)s & 0xff, 1); unsigned c = vk_char(v, 0); if (c > 32) { b[0] = (char)(c >= 'a' && c <= 'z' ? c - 32 : c); b[1] = 0; } } widen(b, o, n); return (int)strlen(b); }
U(GetKeyState, int16_t, int k) { k &= 255; return (int16_t)((g_key[k] ? 0x8000 : 0) | g_tog[k]); }
U(GetAsyncKeyState, int16_t, int k) { return g_key[k & 255] ? (int16_t)0x8000 : 0; }
U(GetKeyboardState, int, uint8_t *o) { for (int i = 0; i < 256; i++) o[i] = g_key[i] | g_tog[i]; return 1; }
U(TranslateMessage, int, const msg64 *m) { return m->m == 0x100 || m->m == 0x104; }                /* host_key posts the character with the key */
U(TranslateAcceleratorW, int, void *w, void *a, void *m) { return 0; }

/* ---- raw input */
static void rawpush(win *w, int kind, int dx, int dy, uint32_t btn, uint32_t wheel, uint32_t vk, uint32_t sc, int up) {
    if (!(g_raw & (kind ? 2 : 1))) return; L(); uint32_t i = g_rawn++ % 256; g_rawq[i].kind = (uint32_t)kind; g_rawq[i].dx = dx; g_rawq[i].dy = dy; g_rawq[i].btn = btn; g_rawq[i].wheel = wheel; g_rawq[i].vk = vk; g_rawq[i].scan = sc; g_rawq[i].up = (uint32_t)up; UL(); post(w, 0xff, 0, 0x1000 + (int64_t)i); }
U(RegisterRawInputDevices, int, const uint8_t *d, uint32_t n, uint32_t sz) { for (uint32_t i = 0; i < n; i++, d += sz) { uint16_t u = *(uint16_t *)(d + 2); int b = u == 2 ? 1 : u == 6 ? 2 : 0; if (*(uint32_t *)(d + 4) & 1) g_raw &= ~b; else g_raw |= b; } return 1; }
U(GetRawInputDeviceList, uint32_t, void *l, uint32_t *n, uint32_t s) { *n = 0; return 0; }
U(GetRawInputDeviceInfoW, uint32_t, void *h, uint32_t c, void *o, uint32_t *n) { return ~0u; }
U(GetRawInputBuffer, uint32_t, void *o, uint32_t *n, uint32_t h) { if (n) *n = 0; return 0; }
U(DefRawInputProc, int64_t, void *r, int n, uint32_t h) { return 0; }
U(GetRawInputData, uint32_t, uint64_t h, uint32_t cmd, uint8_t *o, uint32_t *n, uint32_t hs) { uint32_t i = (uint32_t)(h - 0x1000) & 255, k = g_rawq[i].kind, need = cmd == 0x10000005 ? 24 : k ? 40 : 48; if (!o) { *n = need; return 0; } if (*n < need) return ~0u;
    memset(o, 0, need); uint32_t hd[2] = {k ? 1 : 0, k ? 40 : 48}; memcpy(o, hd, 8); o[8] = 1; if (need == 24) return 24;
    if (k) { uint16_t v[4] = {(uint16_t)(g_rawq[i].scan & 0x7f), (uint16_t)((g_rawq[i].up ? 1 : 0) | (g_rawq[i].scan & 0x100 ? 2 : 0)), 0, (uint16_t)g_rawq[i].vk}; memcpy(o + 24, v, 8); uint32_t m = g_rawq[i].up ? 0x101 : 0x100; memcpy(o + 32, &m, 4); }
    else { uint16_t f[2] = {(uint16_t)g_rawq[i].btn, (uint16_t)g_rawq[i].wheel}; memcpy(o + 28, f, 4); memcpy(o + 36, &g_rawq[i].dx, 4); memcpy(o + 40, &g_rawq[i].dy, 4); } return need; }

/* ---- what the app reports */
void (*w64_input_tap)(int kind, int a, int b);                       /* DirectInput listens here (w64/dinput.c) */
static win *target(void) { win *w = W(g_focus); return w ? w : W(g_main); }
static uint64_t held(void) { return (g_key[1] ? 1u : 0) | (g_key[2] ? 2u : 0) | (g_key[0x10] ? 4u : 0) | (g_key[0x11] ? 8u : 0) | (g_key[4] ? 16u : 0); }
FROM_HOST void host_key(int vk, int scan, int down, int ch) {
    if (vk <= 0 || vk > 255) return; win *w = target(); uint32_t g = vk == 0xa0 || vk == 0xa1 ? 0x10 : vk == 0xa2 || vk == 0xa3 ? 0x11 : vk == 0xa4 || vk == 0xa5 ? 0x12 : (uint32_t)vk;
    int rep = down && g_key[vk], ext = scan & 0x80 ? 1 : extended((uint32_t)vk); if (down && !rep) g_tog[vk] ^= 1; g_key[vk] = down ? 0x80 : 0; if (g != (uint32_t)vk) g_key[g] = g_key[vk];
    if (vk == 0x10 || vk == 0x11 || vk == 0x12) g_key[0xa0 + 2 * (vk - 0x10)] = g_key[vk];
    uint32_t sc = scan > 0 ? (uint32_t)scan & 0x7f : g_sc[vk]; if (w64_input_tap) w64_input_tap(0, (int)(sc | (ext ? 0x80 : 0)), down); if (!w) return;
    int64_t lp = 1 | (int64_t)sc << 16 | (ext ? 1ll << 24 : 0) | (rep ? 1ll << 30 : 0) | (down ? 0 : 3ll << 30); int sys = g == 0x12 || (g_key[0x12] && !g_key[0x11]);
    if (!rep) rawpush(w, 1, 0, 0, 0, 0, g, sc | (ext ? 0x100 : 0), !down); post(w, (sys ? 0x104u : 0x100u) + !down, g, lp);
    if (down && !ch) { uint16_t c[2]; if (chars((uint32_t)vk, 0, g_key, c, 2) == 1 && !sys) ch = c[0]; } if (down && ch) post(w, 0x102, (uint16_t)ch, lp); }
/* what: 0 moved, 1 left down, 2 left up, 3 right down, 4 right up. The place is in the screen's pixels; below 0: where it is */
FROM_HOST void host_mouse(int what, double x, double y) {
    static const uint32_t m[] = {0x200, 0x201, 0x202, 0x204, 0x205}; win *w = W(g_cap); if (!w) w = target(); if (what < 0 || what > 4) return;
    if (x >= 0) { g_mx = (int32_t)x; g_my = (int32_t)y; } if (what) { g_key[what > 2 ? 2 : 1] = what & 1 ? 0x80 : 0; if (w64_input_tap) w64_input_tap(1, what > 2, what & 1); } if (!w) return;
    static const uint32_t raw[] = {0, 1, 2, 4, 8}; rawpush(w, 0, 0, 0, raw[what], 0, 0, 0, 0); int ox, oy; origin(w, &ox, &oy); post(w, m[what], held(), (int64_t)((uint32_t)(uint16_t)(g_mx - ox) | (uint32_t)(uint16_t)(g_my - oy) << 16)); }
FROM_HOST void host_turn(double dx, double dy) {                     /* movement without a place, for a program that holds the pointer */
    static double fx, fy; fx += dx; fy += dy; int x = (int)fx, y = (int)fy; if (!x && !y) return; fx -= x; fy -= y; win *w = target(); if (!w) return;
    rawpush(w, 0, x, y, 0, 0, 0, 0, 0); if (w64_input_tap) w64_input_tap(2, x, y); L(); int fixed = pointer_point(&g_seen); pointer_moved(&g_seen, secs()); UL(); int sw, sh; screen(&sw, &sh);
    if (!fixed) { g_mx = g_mx + x < 0 ? 0 : g_mx + x >= sw ? sw - 1 : g_mx + x; g_my = g_my + y < 0 ? 0 : g_my + y >= sh ? sh - 1 : g_my + y; } post(w, 0x200, held(), (int64_t)((uint32_t)(uint16_t)g_mx | (uint32_t)(uint16_t)g_my << 16)); pointer_told(); }
FROM_HOST void host_wheel(int d) { win *w = target(); if (w64_input_tap) w64_input_tap(3, d, 0); if (!w) return; rawpush(w, 0, 0, 0, 0x400, (uint16_t)d, 0, 0, 0); post(w, 0x20a, held() | (uint64_t)(uint16_t)d << 16, (int64_t)((uint32_t)(uint16_t)g_mx | (uint32_t)(uint16_t)g_my << 16)); }
FROM_HOST void host_release_all(void) { for (int i = 1; i < 256; i++) if (g_key[i] && i > 6) host_key(i, 0, 0, 0); if (g_key[1]) host_mouse(2, -1, -1); if (g_key[2]) host_mouse(4, -1, -1); }
/* the screen has another size now, seen from any thread */
void user64_resized(void) { win *w = W(g_main); if (w) post(w, 0x7fe1, 0, 0); }
void *user64_window(void) { return W(g_main); }

/* ---- messages to the player, the clipboard, and what programs ask for and can do without */
U(MessageBoxA, int, void *w, const char *t, const char *c, uint32_t f) { fprintf(stderr, "message: %s: %s\n", c ? c : "", t ? t : ""); int k = f & 15, r = host_ask(c ? c : "", t ? t : "", k != 0); static const int yes[] = {1, 1, 3, 6, 6, 4, 2}, no[] = {1, 2, 5, 2, 7, 2, 11}; return k > 6 ? 1 : r ? yes[k] : no[k]; }
U(MessageBoxW, int, void *w, const uint16_t *t, const uint16_t *c, uint32_t f) { char a[4096], b[256]; a[0] = b[0] = 0; if (t) narrow(t, a, sizeof a); if (c) narrow(c, b, sizeof b); return w_user32_MessageBoxA(w, a, b, f); }
U(MessageBeep, int, uint32_t t) { return 1; }
U(DialogBoxParamW, int64_t, void *i, const uint16_t *n, void *w, void *f, int64_t l) { char b[128]; fprintf(stderr, "window: a dialog (%s) that cannot be shown\n", narrow(n, b, 128)); return -1; }
U(EndDialog, int, void *w, int64_t r) { return 1; }
U(SetDlgItemTextW, int, void *w, int i, void *t) { return 0; }
U(SetDlgItemTextA, int, void *w, int i, void *t) { return 0; }
U(SendDlgItemMessageW, int64_t, void *w, int i, uint32_t m, uint64_t a, int64_t b) { return 0; }
U(RegisterDeviceNotificationW, void *, void *w, void *f, uint32_t n) { return (void *)1; }
U(RegisterDeviceNotificationA, void *, void *w, void *f, uint32_t n) { return (void *)1; }
U(UnregisterDeviceNotification, int, void *h) { return 1; }
U(RegisterTouchWindow, int, void *w, uint32_t f) { return 0; }
U(OpenClipboard, int, void *w) { return 1; }
U(CloseClipboard, int, void) { return 1; }
static void *g_clip[2];
U(EmptyClipboard, int, void) { g_clip[0] = g_clip[1] = 0; return 1; }
U(SetClipboardData, void *, uint32_t f, void *h) { if (f == 13) g_clip[1] = h; else if (f == 1) g_clip[0] = h; return h; }
U(GetClipboardData, void *, uint32_t f) { return f == 13 ? g_clip[1] : f == 1 ? g_clip[0] : 0; }
U(IsClipboardFormatAvailable, int, uint32_t f) { return (f == 13 && g_clip[1]) || (f == 1 && g_clip[0]); }
U(SetWindowsHookExA, void *, int i, void *f, void *m, uint32_t t) { return (void *)1; }
U(SetWindowsHookExW, void *, int i, void *f, void *m, uint32_t t) { return (void *)1; }
U(UnhookWindowsHookEx, int, void *h) { return 1; }
U(CallNextHookEx, int64_t, void *h, int c, uint64_t w, int64_t l) { return 0; }
U(AttachThreadInput, int, uint32_t a, uint32_t b, int c) { return 1; }
void *w64_game_object(const uint32_t *);
W64(ole32, CoCreateInstance, uint32_t, const uint32_t *c, void *o, uint32_t x, const uint32_t *i, void **p) { *p = w64_game_object(c); if (*p) return 0; if (trace()) fprintf(stderr, "w64: no object %08x\n", c[0]); return 0x80040154u; }
