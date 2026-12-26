/* What the two small games of tests/ios/library.sh share: a full-screen Direct3D 9 picture made of rectangles, letters of
 * three by five squares, a number kept in a file, a tone, and the controls. No C runtime and no floating point. */
typedef unsigned u32; typedef void *H;
#define IMPORT(r) __declspec(dllimport) r __stdcall
IMPORT(void) ExitProcess(u32); IMPORT(u32) GetTickCount(void); IMPORT(int) lstrlenA(const char *); IMPORT(char *) GetCommandLineA(void);
IMPORT(H) CreateFileA(const char *, u32, u32, void *, u32, u32, H); IMPORT(int) ReadFile(H, void *, u32, u32 *, void *);
IMPORT(int) WriteFile(H, const void *, u32, u32 *, void *); IMPORT(int) CloseHandle(H); IMPORT(H) GetStdHandle(u32);
typedef struct { u32 style; u32 (__stdcall *proc)(H, u32, u32, u32); u32 x[4], cursor, back; const char *menu, *name; } CLASS;
typedef struct { H window; u32 message, w, l, time, x, y; } MESSAGE;
IMPORT(unsigned short) RegisterClassA(const CLASS *); IMPORT(u32) DefWindowProcA(H, u32, u32, u32);
IMPORT(H) CreateWindowExA(u32, const char *, const char *, u32, int, int, int, int, H, H, H, void *);
IMPORT(int) PeekMessageA(MESSAGE *, H, u32, u32, u32); IMPORT(u32) DispatchMessageA(const MESSAGE *); IMPORT(short) GetAsyncKeyState(int);
IMPORT(void *) Direct3DCreate9(u32); IMPORT(u32) DirectSoundCreate8(const void *, void **, void *);
typedef struct { u32 packet; unsigned short buttons; unsigned char lt, rt; short lx, ly, rx, ry; } PAD;
IMPORT(u32) XInputGetState(u32, PAD *);
#define CALL(o, slot, ...) ((u32 (__stdcall *)())(*(void ***)(o))[slot])(o, ##__VA_ARGS__)
enum { WIDE = 1280, HIGH = 720 };
static void *dev, *sound; static H win; static u32 seed = 7;

static void say(const char *s) { u32 n; WriteFile(GetStdHandle((u32)-12), s, lstrlenA(s), &n, 0); }
static void must(int ok, const char *what) { if (!ok) { say("test game: FAILED: "); say(what); say("\n"); ExitProcess(1); } }
static u32 chance(u32 n) { seed = seed * 1103515245 + 12345; return (seed >> 16) % n; }
static int within(const char *s, const char *word) { for (; *s; s++) { int i = 0; while (word[i] && s[i] == word[i]) i++; if (!word[i]) return 1; } return 0; }
static void open_game(const char *title) {
    CLASS c = {.proc = DefWindowProcA, .name = title}; RegisterClassA(&c);
    win = CreateWindowExA(0, title, title, 0x90000000, 0, 0, WIDE, HIGH, 0, 0, 0, 0);
    void *d3d = Direct3DCreate9(32); u32 p[14] = {WIDE, HIGH, 22, 1, 0, 0, 1, (u32)win, 0, 0, 0, 0, 0, 1};
    must(win && d3d && !CALL(d3d, 16, 0, 1, win, 0x40, p, &dev), "a window and a picture");
    static struct { unsigned short tag, ch; u32 rate, avg; unsigned short align, bits, more; } f = {1, 1, 22050, 44100, 2, 16, 0};
    void *ds, *at; u32 n, d[5] = {20, 0, 3000, 0, (u32)&f};
    if (DirectSoundCreate8(0, &ds, 0) || CALL(ds, 6, win, 2) || CALL(ds, 3, d, &sound, 0) || CALL(sound, 11, 0, 3000, &at, &n, 0, 0, 0)) { sound = 0; return; }
    for (u32 i = 0; i < n / 2; i++) ((short *)at)[i] = (i / 16 & 1 ? 1 : -1) * (int)(1500 - i);
    CALL(sound, 19, at, n, 0, 0);
}
static void beep(void) { if (sound) { CALL(sound, 13, 0); CALL(sound, 12, 0, 0, 0); } }
static void box(int x, int y, int w, int h, u32 color) { int r[4] = {x, y, x + w, y + h}; if (w > 0 && h > 0) CALL(dev, 43, 1, r, 1, color, 0, 0); }
static void letters(int x, int y, int size, u32 color, const char *s) {
    static const unsigned short font[36] = {075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717,     /* 0-9, five rows of three */
        025755, 065656, 034443, 065556, 074647, 074644, 034553, 055755, 072227, 011157, 055655, 044447, 057755, 065555, 025552, 065644, 025573, 065655,
        034216, 072222, 055557, 055552, 055775, 055255, 055222, 071247};
    for (; *s; s++, x += 4 * size) {
        int k = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : -1;
        for (int i = 0; k >= 0 && i < 15; i++) if (font[k] >> (14 - i) & 1) box(x + i % 3 * size, y + i / 3 * size, size, size, color);
    }
}
static void number(int x, int y, int size, u32 color, u32 v) { char s[12], *p = s + 11; *p = 0; do *--p = '0' + v % 10; while (v /= 10); letters(x, y, size, color, p); }
static u32 best(u32 score) {        /* the best so far, kept beside the game */
    u32 v = 0, n; H f = CreateFileA("best.dat", 0x80000000, 1, 0, 3, 0, 0);
    if (f != (H)-1) { ReadFile(f, &v, 4, &n, 0); CloseHandle(f); }
    if (score > v) { v = score; f = CreateFileA("best.dat", 0x40000000, 0, 0, 2, 0, 0); must(f != (H)-1, "a file to write"); WriteFile(f, &v, 4, &n, 0); CloseHandle(f); }
    return v;
}
static void next_frame(void) {
    static u32 frames; MESSAGE m; CALL(dev, 17, 0, 0, 0, 0);
    if (++frames == 60) say("test game: 60 frames drawn\n");
    while (PeekMessageA(&m, 0, 0, 0, 1)) DispatchMessageA(&m);
}
