/* user32 for a browser: windows, messages, the keyboard and the pointer. Made after ios/user32_uikit.m: windows are records,
   the one with a Direct3D device shows on the page's canvas, and the page (runtime/wasm/page.js) calls web_key, web_mouse
   and web_turn as things happen. */
#include "../pe2.h"
#include "../input.h"
#include "../../w64/pointer_state.h"
#include "web.h"
#include <emscripten.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <mach/mach_time.h>

static inline int32_t max32(int32_t a, int32_t b) { return a > b ? a : b; }
/* ---- shared DirectInput / Win32 input state (runtime/input.h) ---- */
uint8_t pe2_dik[256], pe2_vk[256], pe2_mouse_btn[8], pe2_mouse_press[8];
int32_t pe2_mouse_dx, pe2_mouse_dy, pe2_mouse_dz;
int     pe2_mouse_captured;

typedef struct { uint8_t scan, down; uint32_t time, seq; } DikEvent;
static DikEvent g_kb[256];
static uint32_t g_kh, g_kt, g_kseq;
static pthread_mutex_t g_input_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t nowMs(void) { return (uint32_t)(mach_absolute_time() / 1000000); }

void pe2_dik_event(uint8_t scan, int down) {
    pthread_mutex_lock(&g_input_lock);
    if ((g_kt + 1) % 256 == g_kh) g_kh = (g_kh + 1) % 256;
    g_kb[g_kt] = (DikEvent){scan, (uint8_t)(down ? 1 : 0), nowMs(), g_kseq++};
    g_kt = (g_kt + 1) % 256;
    pthread_mutex_unlock(&g_input_lock);
}
int pe2_dik_pop(uint8_t *scan, int *down, uint32_t *time, uint32_t *seq) {
    pthread_mutex_lock(&g_input_lock);
    if (g_kh == g_kt) { pthread_mutex_unlock(&g_input_lock); return 0; }
    DikEvent e = g_kb[g_kh];
    g_kh = (g_kh + 1) % 256;
    pthread_mutex_unlock(&g_input_lock);
    *scan = e.scan; *down = e.down; *time = e.time; *seq = e.seq;
    return 1;
}
void pe2_pump_events(void) { /* the page sends its events on its own thread */ }
void pe2_set_mouse_capture(int on) { pe2_mouse_captured = on ? 1 : 0; web_pointer(on); }

/* ---- Win32 constants & tables ---- */
enum {
    WM_CREATE = 1, WM_DESTROY = 2, WM_SIZE = 5, WM_ACTIVATE = 6, WM_SETFOCUS = 7,
    WM_PAINT = 15, WM_CLOSE = 16, WM_QUIT = 18, WM_SHOWWINDOW = 24, WM_ACTIVATEAPP = 28,
    WM_SETFONT = 48, WM_NCCREATE = 129, WM_NCDESTROY = 130,
    WM_KEYDOWN = 256, WM_KEYUP = 257, WM_CHAR = 258, WM_COMMAND = 273, WM_TIMER = 275,
    WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201, WM_LBUTTONUP = 0x202,
    WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205
};
enum { windowBase = 0x10010, fontBase = 0x20000, desktopHwnd = 0x10000 };
static const uint32_t childStyle = 0x40000000u, visibleStyle = 0x10000000u;

typedef struct {
    char name[128];
    uint32_t proc, instance, style, cursor;
} WindowClass;

typedef struct {
    uint32_t handle, proc, instance, style, exstyle, userdata, parent, font;
    int32_t x, y, width, height;
    bool visible, destroying;
} GuestWindow;

typedef struct {
    uint32_t window, message, wparam, lparam, time;
    int32_t x, y;
} GuestMessage;

static WindowClass g_classes[64];
static unsigned g_class_count;
static GuestWindow g_windows[64];
static uint32_t g_screen_w = 1024, g_screen_h = 768;
static uint32_t g_display_w = 1024, g_display_h = 768;
static uint32_t g_active_hwnd;

static int32_t g_cursor_x, g_cursor_y;
static bool g_lbtn_down, g_lbtn_pressed, g_rbtn_down, g_rbtn_pressed;
static int32_t g_cursor_show_count;
static PointerSeen g_seen;            /* what the game's cursor calls ask for; under g_qlock */

static GuestMessage g_queue[512];
static size_t g_qcount;
static pthread_mutex_t g_qlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qready = PTHREAD_COND_INITIALIZER;


static void postMessage(GuestMessage msg);
static void updatePointer(uint32_t handle, double px, double py, uint32_t msg);
static bool sameName(const char *a, const char *b) { return !strcasecmp(a, b); }

/* ---- Cross-module host hooks ---- */
void pe2_display_size(uint32_t *w, uint32_t *h) {
    if (w) *w = g_display_w;
    if (h) *h = g_display_h;
}

static GuestWindow *windowFor(uint32_t handle) {
    if (handle < windowBase || handle - windowBase >= sizeof(g_windows) / sizeof(*g_windows)) return NULL;
    GuestWindow *w = &g_windows[handle - windowBase];
    return w->handle == handle ? w : NULL;
}

void pe2_window_size(gp h, int *cw, int *ch) {
    GuestWindow *w = windowFor(h);
    if (cw) *cw = w && w->width > 0 ? w->width : (int)g_display_w;
    if (ch) *ch = w && w->height > 0 ? w->height : (int)g_display_h;
}

void pe2_set_mode(gp h, int mw, int mh) {
    if (mw <= 0 || mh <= 0) return;
    g_display_w = (uint32_t)mw;
    g_display_h = (uint32_t)mh;
    GuestWindow *w = windowFor(h);
    if (w) {
        /* A game may hand Direct3D a hidden one-pixel popup, expecting
           exclusive fullscreen mode to make its rendering surface visible. */
        bool reveal = !w->visible && w->width == 1 && w->height == 1 &&
                      (w->style & 0x80000000u) && !(w->style & childStyle);
        if (reveal) {
            w->visible = true;
            w->style |= visibleStyle;
        }
        w->width = mw;
        w->height = mh;
    }
}

void pe2_autoclick_frame(uint64_t f) { (void)f; }

static uint32_t sendKey(uint8_t vk, uint8_t scan, bool down) {      // returns the message's lParam
    pe2_dik[scan] = down ? 0x80 : 0;
    pe2_vk[vk] = down ? 0x80 : 0;
    pe2_dik_event(scan, down ? 1 : 0);
    uint32_t lp = 1u | ((uint32_t)(scan & 0x7f) << 16) | ((scan & 0x80) ? (1u << 24) : 0) | (down ? 0 : (3u << 30));
    if (g_active_hwnd) postMessage((GuestMessage){.window = g_active_hwnd, .message = down ? WM_KEYDOWN : WM_KEYUP, .wparam = vk, .lparam = lp});
    return lp;
}

/* ---- Message queue ---- */
static void postMessage(GuestMessage msg) {
    msg.time = nowMs();
    pthread_mutex_lock(&g_qlock);
    if (msg.message == WM_PAINT) {
        for (size_t i = 0; i < g_qcount; ++i) {
            if (g_queue[i].message == WM_PAINT && g_queue[i].window == msg.window) {
                pthread_mutex_unlock(&g_qlock);
                return;
            }
        }
    }
    if (msg.message == WM_MOUSEMOVE && g_qcount && g_queue[g_qcount - 1].message == WM_MOUSEMOVE &&
        g_queue[g_qcount - 1].window == msg.window) {
        g_queue[g_qcount - 1] = msg;
    } else if (g_qcount < sizeof(g_queue) / sizeof(*g_queue)) {
        g_queue[g_qcount++] = msg;
        pthread_cond_signal(&g_qready);
    }
    pthread_mutex_unlock(&g_qlock);
}

void pe2_ios_post_window_message(uint32_t handle, uint32_t msg, uint32_t wp, uint32_t lp) {
    postMessage((GuestMessage){.window = handle, .message = msg, .wparam = wp, .lparam = lp});
}

static bool validatePaint(uint32_t handle) {
    pthread_mutex_lock(&g_qlock);
    for (size_t i = 0; i < g_qcount; ++i) {
        if (g_queue[i].window == handle && g_queue[i].message == WM_PAINT) {
            --g_qcount;
            memmove(g_queue + i, g_queue + i + 1, (g_qcount - i) * sizeof(*g_queue));
            pthread_mutex_unlock(&g_qlock);
            return true;
        }
    }
    pthread_mutex_unlock(&g_qlock);
    return false;
}

static void updatePointer(uint32_t handle, double px, double py, uint32_t msg) {
    int32_t x = (int32_t)px, y = (int32_t)py;
    pthread_mutex_lock(&g_qlock);
    pe2_mouse_dx += x - g_cursor_x;
    pe2_mouse_dy += y - g_cursor_y;
    g_cursor_x = x;
    g_cursor_y = y;
    if (msg == WM_LBUTTONDOWN) { g_lbtn_down = g_lbtn_pressed = true; pe2_mouse_btn[0] = pe2_mouse_press[0] = 0x80; pe2_vk[1] = 0x80; }
    if (msg == WM_LBUTTONUP)   { g_lbtn_down = false; pe2_mouse_btn[0] = 0; pe2_vk[1] = 0; }
    if (msg == WM_RBUTTONDOWN) { g_rbtn_down = g_rbtn_pressed = true; pe2_mouse_btn[1] = pe2_mouse_press[1] = 0x80; pe2_vk[2] = 0x80; }
    if (msg == WM_RBUTTONUP)   { g_rbtn_down = false; pe2_mouse_btn[1] = 0; pe2_vk[2] = 0; }
    uint32_t buttons = (g_lbtn_down ? 1u : 0u) | (g_rbtn_down ? 2u : 0u);
    pthread_mutex_unlock(&g_qlock);
    postMessage((GuestMessage){
        .window = handle, .message = msg, .wparam = buttons,
        .lparam = (uint16_t)x | ((uint32_t)(uint16_t)y << 16), .x = x, .y = y
    });
}

static void turnPointer(uint32_t handle, double dx, double dy) {      // movement without a place, for a game that holds the pointer
    static double fx, fy;
    fx += dx; fy += dy;
    int x = (int)fx, y = (int)fy;
    if (!x && !y) return;
    fx -= x; fy -= y;
    pthread_mutex_lock(&g_qlock);
    int held = pointer_point(&g_seen);
    pointer_moved(&g_seen, (mach_absolute_time() / 1e9));
    int32_t cx = g_cursor_x, cy = g_cursor_y;
    if (held) { pe2_mouse_dx += x; pe2_mouse_dy += y; }                // the pointer stays, DirectInput still sees movement
    else { cx += x; cy += y; }
    pthread_mutex_unlock(&g_qlock);
    updatePointer(handle, cx, cy, WM_MOUSEMOVE);
}

static bool readMessage(GuestMessage *out, const uint32_t *args, bool remove, bool wait) {
    pthread_mutex_lock(&g_qlock);
    do {
        for (size_t i = 0; i < g_qcount; ++i) {
            GuestMessage m = g_queue[i];
            if (m.message != WM_QUIT &&
                ((args[1] && m.window != args[1]) ||
                 ((args[2] || args[3]) && (m.message < args[2] || m.message > args[3])))) continue;
            *out = m;
            if (remove) {
                --g_qcount;
                memmove(g_queue + i, g_queue + i + 1, (g_qcount - i) * sizeof(*g_queue));
            }
            pthread_mutex_unlock(&g_qlock);
            return true;
        }
        if (wait) pthread_cond_wait(&g_qready, &g_qlock);
    } while (wait);
    pthread_mutex_unlock(&g_qlock);
    return false;
}

static uint32_t sendWindowMessage(GuestWindow *w, uint32_t msg, uint32_t wp, uint32_t lp) {
    if (!w || !w->proc) return 0;
    uint32_t args[4] = {w->handle, msg, wp, lp};
    return (uint32_t)pe2_callback(w->proc, args, 4);
}

/* names of classes and titles, as UTF-8; the caller's copy, from a ring */
static const char *ansiText(uint32_t addr, int32_t len) {
    static __thread char ring[8][512]; static __thread int at; if (!addr) return "";
    char *o = ring[at++ & 7]; const char *b = P(addr); size_t n = len < 0 ? strlen(b) : (size_t)len; if (n > 511) n = 511;
    memcpy(o, b, n); o[n] = 0; return o;
}
static const char *wideText(uint32_t addr, int32_t len) {
    static __thread char ring[8][512]; static __thread int at; if (!addr) return "";
    char *o = ring[at++ & 7]; const uint16_t *w = P(addr); int n = 0;
    for (int i = 0; n < 508 && (len < 0 ? w[i] != 0 : i < len); i++) {
        uint32_t c = w[i];
        if (c < 0x80) o[n++] = (char)c; else if (c < 0x800) { o[n++] = (char)(0xc0 | c >> 6); o[n++] = (char)(0x80 | (c & 63)); }
        else { o[n++] = (char)(0xe0 | c >> 12); o[n++] = (char)(0x80 | (c >> 6 & 63)); o[n++] = (char)(0x80 | (c & 63)); }
    }
    o[n] = 0; return o;
}


/* ---- Window classes & creation ---- */
static bool classMatches(unsigned idx, uint32_t ident, const char *name) {
    if (ident < 0x10000) return ident == 0xc001u + idx;
    return sameName(g_classes[idx].name, name);
}

static uint32_t registerClassImpl(uint32_t proc, uint32_t instance, uint32_t style, uint32_t cursor, const char *name) {
    if (!proc || !pe2_is_program_code(proc) || !name[0]) { set_last_error(87); return 0; }
    for (unsigned i = 0; i < g_class_count; ++i) {
        if (sameName(g_classes[i].name, name) && g_classes[i].instance == instance) {
            set_last_error(1410);
            return 0;
        }
    }
    if (g_class_count == sizeof(g_classes) / sizeof(*g_classes)) { set_last_error(8); return 0; }
    WindowClass *e = &g_classes[g_class_count++];
    snprintf(e->name, sizeof e->name, "%s", name); e->proc = proc; e->instance = instance; e->style = style; e->cursor = cursor;
    return 0xc000u + g_class_count;
}

NATIVE(user32, RegisterClassA, 1) {
    if (!a[0]) { set_last_error(87); return 0; }
    const uint32_t *c = P(a[0]);
    if (c[9] < 0x10000) { set_last_error(87); return 0; }
    return registerClassImpl(c[1], c[4], c[0], c[6], ansiText(c[9], -1));
}
NATIVE(user32, RegisterClassW, 1) {
    if (!a[0]) { set_last_error(87); return 0; }
    const uint32_t *c = P(a[0]);
    if (c[9] < 0x10000) { set_last_error(87); return 0; }
    return registerClassImpl(c[1], c[4], c[0], c[6], wideText(c[9], -1));
}
NATIVE(user32, RegisterClassExA, 1) {
    if (!a[0]) { set_last_error(87); return 0; }
    const uint32_t *c = P(a[0]);
    if (c[0] != 48 || c[10] < 0x10000) { set_last_error(87); return 0; }
    return registerClassImpl(c[2], c[5], c[1], c[7], ansiText(c[10], -1));
}
NATIVE(user32, RegisterClassExW, 1) {
    if (!a[0]) { set_last_error(87); return 0; }
    const uint32_t *c = P(a[0]);
    if (c[0] != 48 || c[10] < 0x10000) { set_last_error(87); return 0; }
    return registerClassImpl(c[2], c[5], c[1], c[7], wideText(c[10], -1));
}
NATIVE(user32, UnregisterClassA, 2) { return 1; }
NATIVE(user32, UnregisterClassW, 2) { return 1; }

static uint32_t createWindowImpl(const uint32_t *a, bool wide) {
    bool isAtom = a[1] < 0x10000;
    const char *name = isAtom ? "" : (wide ? wideText(a[1], -1) : ansiText(a[1], -1));
    bool isButton = a[1] == 0x80 || sameName(name, "Button");
    WindowClass *cls = NULL;
    for (unsigned i = 0; i < g_class_count; ++i) {
        if (classMatches(i, a[1], name) && (!a[10] || !g_classes[i].instance || g_classes[i].instance == a[10])) {
            cls = &g_classes[i];
            break;
        }
    }
    bool child = (a[3] & childStyle) != 0;
    if (child && !windowFor(a[8])) { set_last_error(1400); return 0; }
    if (child ? (!isButton && !cls) : !cls) {
        set_last_error(1407);
        return 0;
    }
    size_t idx = 0;
    while (idx < sizeof(g_windows) / sizeof(*g_windows) && g_windows[idx].handle) ++idx;
    if (idx == sizeof(g_windows) / sizeof(*g_windows)) { set_last_error(8); return 0; }

    GuestWindow *w = &g_windows[idx];
    uint32_t handle = windowBase + (uint32_t)idx;
    int32_t width = (int32_t)a[6], height = (int32_t)a[7];
    if (!child && (width == INT32_MIN || width <= 0)) width = (int32_t)g_display_w;
    if (!child && (height == INT32_MIN || height <= 0)) height = (int32_t)g_display_h;
    int32_t x = (int32_t)a[4] == INT32_MIN ? 0 : (int32_t)a[4];
    int32_t y = (int32_t)a[5] == INT32_MIN ? 0 : (int32_t)a[5];
    *w = (GuestWindow){
        .handle = handle, .proc = cls ? cls->proc : 0, .instance = a[10],
        .style = a[3], .exstyle = a[0], .parent = child ? a[8] : 0,
        .x = x, .y = y, .width = max32(1, width), .height = max32(1, height)
    };

    if (cls) {
        uint32_t *cs = lo_alloc(12 * sizeof(*cs), 0);
        if (!cs) { *w = (GuestWindow){0}; set_last_error(8); return 0; }
        uint32_t fields[12] = {a[11], a[10], a[9], a[8], (uint32_t)w->height, (uint32_t)w->width,
                               (uint32_t)w->y, (uint32_t)w->x, a[3], a[2], a[1], a[0]};
        memcpy(cs, fields, sizeof(fields));
        bool ok = sendWindowMessage(w, WM_NCCREATE, 0, A32(cs)) != 0 &&
                  sendWindowMessage(w, WM_CREATE, 0, A32(cs)) != UINT32_MAX;
        lo_free(cs);
        if (!ok || !w->handle) { *w = (GuestWindow){0}; return 0; }
    }

    const char *title = wide ? wideText(a[2], -1) : ansiText(a[2], -1);
    if (!child && title[0]) web_title(title);
    bool visible = (a[3] & visibleStyle) != 0;
    w->visible = visible;
    if (!child) g_active_hwnd = handle;

    if (visible && !child) postMessage((GuestMessage){.window = handle, .message = WM_PAINT});
    return handle;
}

NATIVE(user32, CreateWindowExA, 12) { return createWindowImpl(a, false); }
NATIVE(user32, CreateWindowExW, 12) { return createWindowImpl(a, true); }

/* ---- Window state, geometry, and messages ---- */
NATIVE(user32, GetSystemMetrics, 1) {
    switch (a[0]) {
        case 0: return g_display_w;
        case 1: return g_display_h;
        case 16: return g_display_w;
        case 17: return g_display_h;
        case 78: return g_display_w;
        case 79: return g_display_h;
        default: return 0;
    }
}
NATIVE(user32, GetDesktopWindow, 0) { return desktopHwnd; }
NATIVE(user32, GetActiveWindow, 0) { return g_active_hwnd; }
NATIVE(user32, GetForegroundWindow, 0) { return g_active_hwnd; }
NATIVE(user32, SetForegroundWindow, 1) { if (windowFor(a[0])) g_active_hwnd = a[0]; return 1; }
NATIVE(user32, SetActiveWindow, 1) { uint32_t old = g_active_hwnd; if (windowFor(a[0])) g_active_hwnd = a[0]; return old; }
NATIVE(user32, SetFocus, 1) { uint32_t old = g_active_hwnd; if (windowFor(a[0])) g_active_hwnd = a[0]; return old; }
NATIVE(user32, GetFocus, 0) { return g_active_hwnd; }
NATIVE(user32, IsWindow, 1) { return windowFor(a[0]) != NULL; }
NATIVE(user32, IsWindowVisible, 1) { GuestWindow *w = windowFor(a[0]); return w ? w->visible : 0; }
NATIVE(user32, IsIconic, 1) { return 0; }
NATIVE(user32, SetWindowTextA, 2) { return windowFor(a[0]) != NULL; }
NATIVE(user32, SetWindowTextW, 2) { return windowFor(a[0]) != NULL; }
NATIVE(user32, AdjustWindowRect, 3) { return 1; }
NATIVE(user32, AdjustWindowRectEx, 4) { return 1; }
NATIVE(user32, SetCapture, 1) { return a[0]; }
NATIVE(user32, ReleaseCapture, 0) { return 1; }
NATIVE(user32, ClipCursor, 1) {
    pthread_mutex_lock(&g_qlock);
    g_seen.clipped = a[0] != 0; if (!a[0]) web_pointer(0);
    if (a[0]) memcpy(g_seen.clip, P(a[0]), sizeof g_seen.clip);
    pthread_mutex_unlock(&g_qlock);
    return 1;
}
NATIVE(user32, SetCursor, 1) { return a[0]; }
NATIVE(user32, SystemParametersInfoA, 4) { return 1; }

static uint32_t getWindowLongImpl(uint32_t hwnd, int32_t idx) {
    GuestWindow *w = windowFor(hwnd);
    if (!w) { set_last_error(1400); return 0; }
    switch (idx) {
        case -4: return w->proc;
        case -6: return w->instance;
        case -16: return w->style;
        case -20: return w->exstyle;
        case -21: return w->userdata;
    }
    set_last_error(1413);
    return 0;
}
static uint32_t setWindowLongImpl(uint32_t hwnd, int32_t idx, uint32_t val) {
    GuestWindow *w = windowFor(hwnd);
    if (!w) { set_last_error(1400); return 0; }
    uint32_t old = 0;
    switch (idx) {
        case -4: old = w->proc; w->proc = val; return old;
        case -6: old = w->instance; w->instance = val; return old;
        case -16: old = w->style; w->style = val; return old;
        case -20: old = w->exstyle; w->exstyle = val; return old;
        case -21: old = w->userdata; w->userdata = val; return old;
    }
    set_last_error(1413);
    return 0;
}
NATIVE(user32, GetWindowLongA, 2) { return getWindowLongImpl(a[0], (int32_t)a[1]); }
NATIVE(user32, GetWindowLongW, 2) { return getWindowLongImpl(a[0], (int32_t)a[1]); }
NATIVE(user32, SetWindowLongA, 3) { return setWindowLongImpl(a[0], (int32_t)a[1], a[2]); }
NATIVE(user32, SetWindowLongW, 3) { return setWindowLongImpl(a[0], (int32_t)a[1], a[2]); }

NATIVE(user32, GetClientRect, 2) {
    GuestWindow *w = windowFor(a[0]);
    if (!w && a[0] != desktopHwnd) { set_last_error(1400); return 0; }
    if (!a[1]) { set_last_error(87); return 0; }
    int32_t r[4] = {0, 0, w ? w->width : (int32_t)g_display_w, w ? w->height : (int32_t)g_display_h};
    memcpy(P(a[1]), r, sizeof(r));
    return 1;
}
NATIVE(user32, GetWindowRect, 2) {
    GuestWindow *w = windowFor(a[0]);
    if (!w && a[0] != desktopHwnd) { set_last_error(1400); return 0; }
    if (!a[1]) { set_last_error(87); return 0; }
    int32_t x = w ? w->x : 0, y = w ? w->y : 0;
    int32_t rw = w ? w->width : (int32_t)g_display_w, rh = w ? w->height : (int32_t)g_display_h;
    int32_t r[4] = {x, y, x + rw, y + rh};
    memcpy(P(a[1]), r, sizeof(r));
    return 1;
}
NATIVE(user32, ClientToScreen, 2) { return a[1] != 0; }
NATIVE(user32, ScreenToClient, 2) { return a[1] != 0; }

NATIVE(user32, MoveWindow, 6) {
    GuestWindow *w = windowFor(a[0]);
    if (!w) { set_last_error(1400); return 0; }
    if ((int32_t)a[3] < 0 || (int32_t)a[4] < 0) { set_last_error(87); return 0; }
    bool resized = w->width != (int32_t)a[3] || w->height != (int32_t)a[4];
    w->x = (int32_t)a[1]; w->y = (int32_t)a[2]; w->width = (int32_t)a[3]; w->height = (int32_t)a[4];
    uint32_t handle = a[0];
    if (resized) sendWindowMessage(w, WM_SIZE, 0, (uint16_t)a[3] | ((uint32_t)(uint16_t)a[4] << 16));
    if (a[5]) postMessage((GuestMessage){.window = handle, .message = WM_PAINT});
    return 1;
}
NATIVE(user32, SetWindowPos, 7) {
    GuestWindow *w = windowFor(a[0]);
    if (!w) return 0;
    uint32_t flags = a[6];
    int32_t nx = (flags & 2) ? w->x : (int32_t)a[2];
    int32_t ny = (flags & 2) ? w->y : (int32_t)a[3];
    int32_t nw = (flags & 1) ? w->width : (int32_t)a[4];
    int32_t nh = (flags & 1) ? w->height : (int32_t)a[5];
    uint32_t mv[6] = {a[0], (uint32_t)nx, (uint32_t)ny, (uint32_t)nw, (uint32_t)nh, 1};
    return n_user32_MoveWindow(mv);
}
NATIVE(user32, InvalidateRect, 3) {
    if (!windowFor(a[0])) { set_last_error(1400); return 0; }
    postMessage((GuestMessage){.window = a[0], .message = WM_PAINT});
    return 1;
}
NATIVE(user32, GetAsyncKeyState, 1) {
    if (a[0] == 1) {
        pthread_mutex_lock(&g_qlock);
        uint32_t st = (g_lbtn_down ? 0x8000u : 0u) | (g_lbtn_pressed ? 1u : 0u);
        g_lbtn_pressed = false;
        pthread_mutex_unlock(&g_qlock);
        return st;
    }
    if (a[0] == 2) {
        pthread_mutex_lock(&g_qlock);
        uint32_t st = (g_rbtn_down ? 0x8000u : 0u) | (g_rbtn_pressed ? 1u : 0u);
        g_rbtn_pressed = false;
        pthread_mutex_unlock(&g_qlock);
        return st;
    }
    return a[0] < 256 && pe2_vk[a[0]] ? 0x8000u : 0u;
}
NATIVE(user32, GetKeyState, 1) { return a[0] < 256 && pe2_vk[a[0]] ? 0x8000u : 0u; }
NATIVE(user32, GetKeyboardState, 1) { if (!a[0]) return 0; memcpy(P(a[0]), pe2_vk, 256); return 1; }
NATIVE(user32, MapVirtualKeyA, 2) { return a[0]; }
NATIVE(user32, GetCursorPos, 1) {
    if (!a[0]) return 0;
    pthread_mutex_lock(&g_qlock);
    int32_t pt[2] = {g_cursor_x, g_cursor_y};
    pthread_mutex_unlock(&g_qlock);
    memcpy(P(a[0]), pt, sizeof(pt));
    return 1;
}
NATIVE(user32, SetCursorPos, 2) {
    pthread_mutex_lock(&g_qlock);
    g_cursor_x = (int32_t)a[0]; g_cursor_y = (int32_t)a[1];
    pointer_set(&g_seen, g_cursor_x, g_cursor_y, (mach_absolute_time() / 1e9));
    pthread_mutex_unlock(&g_qlock);
    return 1;
}
NATIVE(user32, GetInputState, 0) {
    pthread_mutex_lock(&g_qlock);
    bool any = false;
    for (size_t i = 0; i < g_qcount; ++i)
        if ((g_queue[i].message >= 0x200 && g_queue[i].message <= 0x20e) ||
            (g_queue[i].message >= 0x100 && g_queue[i].message <= 0x108)) { any = true; break; }
    pthread_mutex_unlock(&g_qlock);
    return any;
}
NATIVE(user32, ShowCursor, 1) { g_cursor_show_count += a[0] ? 1 : -1; return (uint32_t)g_cursor_show_count; }
NATIVE(user32, ChangeDisplaySettingsA, 2) {
    if (!a[0]) { g_display_w = g_screen_w; g_display_h = g_screen_h; return 0; }
    const uint8_t *mode = P(a[0]);
    uint16_t sz = 0; memcpy(&sz, mode + 36, sizeof(sz));
    if (sz < 116) return (uint32_t)-5;
    uint32_t dims[2]; memcpy(dims, mode + 108, sizeof(dims));
    if (!dims[0] || !dims[1] || dims[0] > 4096 || dims[1] > 4096) return (uint32_t)-2;
    if (!(a[1] & 2)) { g_display_w = dims[0]; g_display_h = dims[1]; }
    return 0;
}
NATIVE(user32, LoadCursorA, 2) { if (!a[0] && a[1] >= 32512 && a[1] <= 32651) return 0x30000u + a[1]; set_last_error(1814); return 0; }
NATIVE(user32, LoadCursorW, 2) { return n_user32_LoadCursorA(a); }
NATIVE(user32, LoadIconA, 2) {
    if (a[0] && a[1] && pe2_find_resource(a[0], a[1], 14, NULL)) return 0x40000u + (a[1] & 0xffffu);
    if (!a[0] && a[1] >= 32512 && a[1] <= 32518) return 0x40000u + a[1];
    set_last_error(1814);
    return 0;
}
NATIVE(user32, LoadIconW, 2) { return n_user32_LoadIconA(a); }
NATIVE(user32, FindWindowA, 2) {
    if (a[1]) return 0;
    const char *cls = a[0] >= 0x10000 ? ansiText(a[0], -1) : "";
    for (size_t i = 0; i < sizeof(g_windows) / sizeof(*g_windows); ++i) {
        const GuestWindow *w = &g_windows[i];
        if (!w->handle || w->parent) continue;
        if (!a[0]) return w->handle;
        for (unsigned j = 0; j < g_class_count; ++j)
            if (w->proc == g_classes[j].proc && classMatches(j, a[0], cls)) return w->handle;
    }
    return 0;
}
NATIVE(user32, FindWindowW, 2) { return a[1] ? 0 : n_user32_FindWindowA(a); }

static uint32_t showMessageBox(const char *title, const char *message, uint32_t flags) {
    static const uint8_t yes[8] = {1, 1, 5, 6, 6, 2, 11, 1}, no[8] = {1, 2, 3, 7, 7, 2, 2, 1};
    fprintf(stderr, "message box: %s: %s\n", title, message);
    return web_ask(title, message, (flags & 7) != 0) ? yes[flags & 7] : no[flags & 7];
}

NATIVE(user32, MessageBoxA, 4) { return showMessageBox(ansiText(a[2], -1), ansiText(a[1], -1), a[3]); }
NATIVE(user32, MessageBoxW, 4) { return showMessageBox(wideText(a[2], -1), wideText(a[1], -1), a[3]); }

static void destroyWindowImpl(GuestWindow *w) {
    if (w->destroying) return;
    w->destroying = true;
    uint32_t handle = w->handle;
    sendWindowMessage(w, WM_DESTROY, 0, 0);
    for (size_t i = 0; i < sizeof(g_windows) / sizeof(*g_windows); ++i)
        if (g_windows[i].handle && g_windows[i].parent == handle) destroyWindowImpl(&g_windows[i]);
    sendWindowMessage(w, WM_NCDESTROY, 0, 0);
    *w = (GuestWindow){0};
    if (g_active_hwnd == handle) g_active_hwnd = 0;
    validatePaint(handle);
}
NATIVE(user32, DestroyWindow, 1) {
    GuestWindow *w = windowFor(a[0]);
    if (!w) { set_last_error(1400); return 0; }
    destroyWindowImpl(w);
    return 1;
}
NATIVE(user32, DefWindowProcA, 4) {
    if (a[1] == WM_NCCREATE) return 1;
    GuestWindow *w = windowFor(a[0]);
    if (w && a[1] == WM_CLOSE) destroyWindowImpl(w);
    return 0;
}
/* A subclass often consumes only a few messages. Forward the rest (including
   mouse movement) to the previous guest procedure, just as on the Mac. */
NATIVE(user32, CallWindowProcA, 5) {
    if (!a[0]) return 0;
    if (a[0] == pe2_native_addr("user32.dll", "DefWindowProcA") ||
        a[0] == pe2_native_addr("user32.dll", "DefWindowProcW"))
        return n_user32_DefWindowProcA(a + 1);
    return (uint32_t)pe2_callback(a[0], a + 1, 4);
}
NATIVE(user32, CallWindowProcW, 5) { return n_user32_CallWindowProcA(a); }
NATIVE(user32, DefWindowProcW, 4) { return n_user32_DefWindowProcA(a); }

NATIVE(user32, ShowWindow, 2) {
    GuestWindow *w = windowFor(a[0]);
    if (!w) return 0;
    bool wasVis = w->visible, show = a[1] != 0;
    w->visible = show;
    uint32_t handle = a[0];
    if (show && !wasVis) {
        uint32_t sz = (uint16_t)w->width | ((uint32_t)(uint16_t)w->height << 16);
        sendWindowMessage(w, WM_SIZE, 0, sz);
        if (w->handle && !w->parent) postMessage((GuestMessage){.window = handle, .message = WM_PAINT});
    }
    return wasVis;
}
NATIVE(user32, UpdateWindow, 1) {
    GuestWindow *w = windowFor(a[0]);
    if (!w) { set_last_error(1400); return 0; }
    if (w->visible && validatePaint(a[0])) sendWindowMessage(w, WM_PAINT, 0, 0);
    return 1;
}
NATIVE(user32, SendMessageA, 4) {
    GuestWindow *w = windowFor(a[0]);
    return w && a[1] != WM_SETFONT ? sendWindowMessage(w, a[1], a[2], a[3]) : 0;
}

NATIVE(user32, SendMessageW, 4) { return n_user32_SendMessageA(a); }
NATIVE(user32, PostMessageA, 4) { postMessage((GuestMessage){.window = a[0], .message = a[1], .wparam = a[2], .lparam = a[3]}); return 1; }
NATIVE(user32, PostMessageW, 4) { return n_user32_PostMessageA(a); }
NATIVE(user32, GetMessageA, 4) {
    if (!a[0]) { set_last_error(87); return UINT32_MAX; }
    readMessage(P(a[0]), a, true, true);
    return ((GuestMessage *)P(a[0]))->message != WM_QUIT;
}
NATIVE(user32, GetMessageW, 4) { return n_user32_GetMessageA(a); }
NATIVE(user32, PeekMessageA, 5) { return a[0] && readMessage(P(a[0]), a, (a[4] & 1) != 0, false); }
NATIVE(user32, PeekMessageW, 5) { return n_user32_PeekMessageA(a); }
NATIVE(user32, TranslateMessage, 1) { return 0; }
NATIVE(user32, DispatchMessageA, 1) {
    if (!a[0]) return 0;
    const GuestMessage *m = P(a[0]);
    return sendWindowMessage(windowFor(m->window), m->message, m->wparam, m->lparam);
}
NATIVE(user32, DispatchMessageW, 1) { return n_user32_DispatchMessageA(a); }
NATIVE(user32, PostQuitMessage, 1) { postMessage((GuestMessage){.message = WM_QUIT, .wparam = a[0]}); return 0; }
NATIVE(user32, SetTimer, 4) { return a[1] ? a[1] : 1; }
NATIVE(user32, KillTimer, 2) { return 1; }

NATIVE(user32, BeginPaint, 2) {
    GuestWindow *w = windowFor(a[0]);
    if (!w || !a[1]) return 0;
    validatePaint(a[0]);
    uint32_t paint[16] = {a[0], 0, 0, 0, (uint32_t)w->width, (uint32_t)w->height};
    memcpy(P(a[1]), paint, sizeof(paint));
    return a[0];
}
NATIVE(user32, EndPaint, 2) { return windowFor(a[0]) != NULL && a[1] != 0; }

NATIVE(user32, DrawTextA, 5) { return 16; }
NATIVE(user32, DrawTextW, 5) { return 16; }
/* GDI's own drawing is runtime/client_misc.c's; a window has one device context */
NATIVE(user32, GetDC, 1) { return a[0] ? a[0] : desktopHwnd; }
NATIVE(user32, ReleaseDC, 2) { return 1; }

/* ---- what the page calls, on its own thread */
EMSCRIPTEN_KEEPALIVE void web_key(int vk, int scan, int down, int ch) {
    if (scan <= 0 || scan > 255 || vk <= 0 || vk > 255) return;
    if (down && pe2_dik[scan]) { if (ch && g_active_hwnd) postMessage((GuestMessage){.window = g_active_hwnd, .message = WM_CHAR, .wparam = (uint16_t)ch, .lparam = 1}); return; }
    uint32_t lp = sendKey((uint8_t)vk, (uint8_t)scan, down);
    if (down && ch && g_active_hwnd) postMessage((GuestMessage){.window = g_active_hwnd, .message = WM_CHAR, .wparam = (uint16_t)ch, .lparam = lp});
}
/* what: 0 moved, 1 left down, 2 left up, 3 right down, 4 right up. The place is in the program's pixels. */
EMSCRIPTEN_KEEPALIVE void web_mouse(int what, double x, double y) {
    static const uint32_t m[] = {WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_RBUTTONDOWN, WM_RBUTTONUP};
    if (x < 0) { x = g_cursor_x; y = g_cursor_y; }                    /* a held pointer: its buttons are where it is */
    if (what >= 0 && what < 5) updatePointer(g_active_hwnd, x, y, m[what]);
}
EMSCRIPTEN_KEEPALIVE void web_turn(double dx, double dy) { turnPointer(g_active_hwnd, dx, dy); }
EMSCRIPTEN_KEEPALIVE void web_wheel(int d) { pe2_mouse_dz += d; }
EMSCRIPTEN_KEEPALIVE int web_width(void) { return (int)g_display_w; }
EMSCRIPTEN_KEEPALIVE int web_height(void) { return (int)g_display_h; }
/* the page is out of sight or lost the keyboard: nothing stays held */
EMSCRIPTEN_KEEPALIVE void web_release_all(void) {
    for (int s = 1; s < 256; s++) if (pe2_dik[s]) { pe2_dik[s] = 0; pe2_dik_event((uint8_t)s, 0); }
    memset(pe2_vk, 0, sizeof pe2_vk); memset(pe2_mouse_btn, 0, sizeof pe2_mouse_btn); g_lbtn_down = g_rbtn_down = false;
}
