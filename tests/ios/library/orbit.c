/* Orbit Test, a 64-bit Direct3D 11 game: left and right (a controller, the arrow keys or A and D) lead the ship around the planet
 * to the next star. Escape ends it. It checks first what a 64-bit game needs of the app that holds it (runtime/game_library.h):
 * a library of its own, a caught fault, and a locked instruction across two cache lines after one that failed. */
typedef unsigned U; typedef unsigned long long U64; typedef unsigned char B; typedef void *H;
#define API(t) __declspec(dllimport) t
API(U) D3D11CreateDeviceAndSwapChain(H, int, H, U, H, U, U, U *, void **, void **, void *, void **);
API(H) GetStdHandle(U); API(int) WriteFile(H, const void *, U, U *, void *); API(void) ExitProcess(U); API(U) GetTickCount(void); API(char *) GetCommandLineA(void);
typedef struct { U style; void *proc; int extra[2]; H instance, icon, cursor, back; const char *menu, *name; } CLASS;
typedef struct { H window; U message; U64 w, l; U time; int x, y; } MESSAGE;
API(unsigned short) RegisterClassA(const CLASS *); API(U64) DefWindowProcA(H, U, U64, U64); API(H) CreateWindowExA(U, const char *, const char *, U, int, int, int, int, H, H, H, void *);
API(int) PeekMessageA(MESSAGE *, H, U, U, U); API(U64) DispatchMessageA(const MESSAGE *); API(short) GetAsyncKeyState(int); API(int) GetSystemMetrics(int);
typedef struct { U packet; unsigned short buttons; B lt, rt; short lx, ly, rx, ry; } PAD;
API(U) XInputGetState(U, PAD *);
API(double) orbit_sin(double);
int _fltused;
void *memset(void *d, int c, U64 n) { volatile B *p = d; while (n--) *p++ = (B)c; return d; }
void *memcpy(void *d, const void *s, U64 n) { volatile B *p = d; const B *q = s; while (n--) *p++ = *q++; return d; }
#include "orbit_made.h"
#define CALL(type, object, slot, ...) ((type (*)(void *, __VA_ARGS__))(*(void ***)(object))[slot])
static void say(const char *s) { U n = 0, w; while (s[n]) n++; WriteFile(GetStdHandle((U)-12), s, n, &w, 0); }
static void must(int ok, const char *what) { if (!ok) { say("test game: FAILED: "); say(what); say("\n"); ExitProcess(1); } }
static int within(const char *s, const char *word) { for (; *s; s++) { int i = 0; while (word[i] && s[i] == word[i]) i++; if (!word[i]) return 1; } return 0; }

static __attribute__((noinline)) int add(volatile int *at) { return __atomic_fetch_add(at, 1, __ATOMIC_SEQ_CST); }
static __attribute__((noinline)) int put(volatile int *at) { *at = 1; return 0; }
static int (*volatile may_fault)(volatile int *);       /* clang keeps __try only around a call that it knows nothing of */
static __attribute__((noinline)) int faults(int (*f)(volatile int *), U64 at) { int caught = 0; may_fault = f; __try { may_fault((volatile int *)at); } __except (1) { caught = 1; } return caught; }

void entry(void) {
    say("test game: this is Orbit Test\n");
    static _Alignas(64) B line[128];
    must(sizeof(void *) == 8 && orbit_sin(0) == 0, "its own library");
    must(faults(put, 16), "a caught fault");
    must(faults(add, 0x3e) && add((volatile int *)(line + 62)) == 0 && add((volatile int *)(line + 62)) == 1, "a lock across two lines");
    CLASS c = {0}; c.proc = (void *)DefWindowProcA; c.name = "Orbit"; RegisterClassA(&c);
    int WIDE = GetSystemMetrics(0), HIGH = GetSystemMetrics(1);     /* the screen has the shape of the device */
    H win = CreateWindowExA(0, "Orbit", "Orbit Test", 0x90000000, 0, 0, WIDE, HIGH, 0, 0, 0, 0);
    struct { U mode[7], samples[2], usage, count; H window; U windowed, effect, flags; } s = {{WIDE, HIGH, 60, 1, 28, 0, 0}, {1, 0}, 0x20, 2, win, 1, 0, 0};
    void *chain = 0, *d = 0, *x = 0, *back = 0, *view = 0, *vs = 0, *ps = 0, *cb = 0;
    static const B texture2d[16] = {0xf2, 0xaa, 0x15, 0x6f, 0x08, 0xd2, 0x89, 0x4e, 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c};
    must(win && !D3D11CreateDeviceAndSwapChain(0, 1, 0, 0, 0, 0, 7, (U *)&s, &chain, &d, 0, &x), "a window and a picture");
    must(!CALL(U, chain, 9, U, const B *, void **)(chain, 0, texture2d, &back) && !CALL(U, d, 9, void *, void *, void **)(d, back, 0, &view), "a target");
    U buffer[6] = {48, 0, 4, 0, 0, 0};
    must(!CALL(U, d, 12, const void *, U64, void *, void **)(d, vertex, sizeof vertex, 0, &vs) && !CALL(U, d, 15, const void *, U64, void *, void **)(d, pixel, sizeof pixel, 0, &ps)
         && !CALL(U, d, 3, U *, void *, void **)(d, buffer, 0, &cb), "shaders");
    float port[6] = {0, 0, WIDE, HIGH, 0, 1}; double at = 0, star = 2; U frames = 0, stars = 0, start = GetTickCount(), seen = 0, quit = within(GetCommandLineA(), "-quit");
    for (;;) {
        MESSAGE m; while (PeekMessageA(&m, 0, 0, 0, 1)) DispatchMessageA(&m);
        PAD p = {0}; double turn = 0;
        if (!XInputGetState(0, &p)) turn = p.lx / 32768. + !!(p.buttons & 8) - !!(p.buttons & 4);
        turn += ((GetAsyncKeyState(0x27) | GetAsyncKeyState('D')) & 0x8000 ? 1 : 0) - ((GetAsyncKeyState(0x25) | GetAsyncKeyState('A')) & 0x8000 ? 1 : 0);
        if (turn && !seen) { seen = 1; say("test game: controller input arrived\n"); }
        at -= turn * .045 + .004;
        double gap = orbit_sin((at - star) / 2); if (gap < 0) gap = -gap;
        if (gap < .05) { stars = stars % 20 + 1; star += 1.3 + stars * .37; }
        float f[12] = {(float)(.62 * orbit_sin(at + 1.5707963)), (float)(.62 * orbit_sin(at)), .055f, 0, (float)(.62 * orbit_sin(star + 1.5707963)), (float)(.62 * orbit_sin(star)), .04f, 0,
                       (float)stars, (GetTickCount() - start) / 1000.f, WIDE / (float)HIGH, 0};
        CALL(void, x, 48, void *, U, void *, const void *, U, U)(x, cb, 0, 0, f, 0, 0);
        CALL(void, x, 33, U, void **, void *)(x, 1, &view, 0); CALL(void, x, 44, U, float *)(x, 1, port); CALL(void, x, 24, U)(x, 4);
        CALL(void, x, 11, void *, void *, U)(x, vs, 0, 0); CALL(void, x, 9, void *, void *, U)(x, ps, 0, 0); CALL(void, x, 16, U, U, void **)(x, 0, 1, &cb);
        CALL(void, x, 13, U, U)(x, 3, 0);
        must(!CALL(U, chain, 8, U, U)(chain, 1, 0), "a frame");
        if (++frames == 60) say("test game: 60 frames drawn\n");
        if (GetAsyncKeyState(0x1b) & 0x8000 || (quit && frames > 90)) ExitProcess(0);
    }
}
