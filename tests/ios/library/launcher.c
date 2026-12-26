/* Launcher Test's launcher: Play starts the game, and so does waiting for five seconds. */
typedef unsigned U; typedef void *H;
#define IMPORT(r) __declspec(dllimport) r __stdcall
IMPORT(void) ExitProcess(U); IMPORT(U) GetTickCount(void); IMPORT(void) Sleep(U); IMPORT(H) GetStdHandle(U); IMPORT(int) WriteFile(H, const void *, U, U *, void *);
IMPORT(int) CreateProcessA(const char *, char *, void *, void *, int, U, void *, const char *, void *, void *);
typedef struct { U style; void *proc; int extra[2]; H instance, icon, cursor, back; const char *menu, *name; } CLASS;
typedef struct { H window; U message, w, l, time; int x, y; } MESSAGE;
IMPORT(unsigned short) RegisterClassA(const CLASS *); IMPORT(U) DefWindowProcA(H, U, U, U); IMPORT(H) CreateWindowExA(U, const char *, const char *, U, int, int, int, int, H, H, H, void *);
IMPORT(int) PeekMessageA(MESSAGE *, H, U, U, U); IMPORT(int) TranslateMessage(const MESSAGE *); IMPORT(U) DispatchMessageA(const MESSAGE *);
static int play, leave;
static void say(const char *s) { U n = 0, w; while (s[n]) n++; WriteFile(GetStdHandle((U)-12), s, n, &w, 0); }
static U __stdcall proc(H h, U m, U w, U l) {
    if (m == 0x111 && (w & 0xffff) == 1) play = 1;
    if (m == 0x111 && (w & 0xffff) == 2) leave = 1;
    if (m == 0x10) leave = 1;
    return DefWindowProcA(h, m, w, l);
}
void __stdcall entry(void) {
    CLASS c = {0}; c.proc = (void *)proc; c.back = (H)16; c.name = "Launcher"; RegisterClassA(&c);
    H w = CreateWindowExA(0, "Launcher", "Launcher Test", 0x10ca0000, 240, 140, 460, 220, 0, 0, 0, 0);
    CreateWindowExA(0, "BUTTON", "Play", 0x50010001, 24, 110, 180, 48, w, (H)1, 0, 0);
    CreateWindowExA(0, "BUTTON", "Quit", 0x50010000, 230, 110, 180, 48, w, (H)2, 0, 0);
    say("test launcher: its window is open\n");
    U start = GetTickCount();
    while (!play && !leave && GetTickCount() - start < 5000) { MESSAGE m; while (PeekMessageA(&m, 0, 0, 0, 1)) { TranslateMessage(&m); DispatchMessageA(&m); } Sleep(10); }
    if (leave) ExitProcess(0);
    U s[17] = {68}, p[4] = {0}; char line[] = "\"paddle.exe\" -launched";
    if (!CreateProcessA("paddle.exe", line, 0, 0, 0, 0, 0, 0, s, p)) { say("test game: FAILED: the launcher could not start it\n"); ExitProcess(1); }
    ExitProcess(0);
}
