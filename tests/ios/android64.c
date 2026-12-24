/* A 64-bit Windows program that uses what games' engines use and prints one line for each part: test_android.py builds it and
   runs it on a device. Compiled for Windows with clang, without its SDK. */
typedef unsigned long long u64; typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8; typedef long long i64;
#define I __declspec(dllimport)
I void *GetStdHandle(u32); I int WriteFile(void *, const void *, u32, u32 *, void *); I void ExitProcess(u32); I u32 GetLastError(void);
I void *CreateThread(void *, u64, u32 (*)(void *), void *, u32, u32 *); I u32 SuspendThread(void *), ResumeThread(void *); I int GetThreadContext(void *, void *); I u32 WaitForSingleObject(void *, u32); I int CloseHandle(void *); I void Sleep(u32);
I void *CreateEventW(void *, int, int, void *); I int SetEvent(void *); I void *CreateWaitableTimerW(void *, int, void *); I int SetWaitableTimer(void *, const i64 *, int, void *, void *, int);
I void *VirtualAlloc(void *, u64, u32, u32); I int VirtualFree(void *, u64, u32); I int VirtualProtect(void *, u64, u32, u32 *); I u64 VirtualQuery(const void *, void *, u64);
I void *AddVectoredExceptionHandler(u32, i64 (*)(void **)); I void InitializeSRWLock(void *), AcquireSRWLockExclusive(void *), ReleaseSRWLockExclusive(void *);
I void *CreateFileW(const u16 *, u32, u32, void *, u32, u32, void *); I int ReadFile(void *, void *, u32, u32 *, void *); I int DeleteFileW(const u16 *); I u32 GetFullPathNameW(const u16 *, u32, u16 *, u16 **); I void RaiseException(u32, u32, u32, const u64 *);
I u16 RegisterClassExW(const void *); I void *CreateWindowExW(u32, const u16 *, const u16 *, u32, int, int, int, int, void *, void *, void *, void *); I i64 DefWindowProcW(void *, u32, u64, i64); I int ShowWindow(void *, int), PeekMessageW(void *, void *, u32, u32, u32), GetClientRect(void *, int *); I i64 DispatchMessageW(void *), SendMessageW(void *, u32, u64, i64); I int PostMessageW(void *, u32, u64, i64); I u64 SetTimer(void *, u64, u32, void *); I int DestroyWindow(void *); I int GetSystemMetrics(int);
int _fltused; void *memset(void *p, int c, u64 n) { u8 *d = p; while (n--) *d++ = (u8)c; return p; }
i64 __C_specific_handler(void *, void *, void *, void *);
static void say(const char *n, int ok, u64 v) { char b[120]; int k = 0; const char *s = ok ? "ok   " : "FAIL "; while (*s) b[k++] = *s++; while (*n) b[k++] = *n++; b[k++] = ' '; char t[20]; int j = 0; do { t[j++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v); while (j) b[k++] = t[--j]; b[k++] = '\n'; u32 w; WriteFile(GetStdHandle((u32)-11), b, (u32)k, &w, 0); }

static volatile u64 g_n, g_stop; static volatile u64 *g_place;
static u32 spin(void *p) { volatile u64 here[4] = {0x1234567890abcdefull}; g_place = here; while (!g_stop) g_n++; return (u32)here[0] + *(u32 *)p; }
static u64 g_far; static void suspend(void) {
    u32 five = 5; void *t = CreateThread(0, 0, spin, &five, 0, 0); while (!g_place) Sleep(1); static __declspec(align(16)) u8 ctx[1232]; int bad = 0, stopped = 0;
    for (int i = 0; i < 400; i++) {
        if (SuspendThread(t) == (u32)-1) { bad += 0x1000000; if (!i) say("SuspendThread's error", 0, GetLastError()); continue; }
        *(u32 *)(ctx + 0x30) = 0x100003; if (!GetThreadContext(t, ctx)) bad += 0x10000;
        u64 sp = *(u64 *)(ctx + 0x98), pc = *(u64 *)(ctx + 0xf8), a = (u64)g_place; if (!(sp <= a && a - sp < 16384) || !pc) bad++, g_far = sp - a;
        u64 n = g_n; for (volatile int k = 0; k < 2000; k++) { } if (n == g_n) stopped++;
        ResumeThread(t); if (i % 20 == 0) Sleep(1); }
    u64 n = g_n; Sleep(20); int goes = g_n != n; g_stop = 1; WaitForSingleObject(t, 2000);
    say("a thread is stopped and its registers read", !bad && stopped == 400, (u64)bad << 32 | (u32)g_far); say("and goes on", goes, g_n); CloseHandle(t); }
static int g_seen; static u64 g_at; static i64 vectored(void **x) { u8 *r = x[0]; if (*(u32 *)r == 0xc0000005) { g_seen++; g_at = *(u64 *)(r + 40); } return 0; }
/* (clang looks for exceptions only in functions a __try calls) */
__declspec(noinline) static int load(volatile int *p) { return *p; }
__declspec(noinline) static int store(volatile u8 *p) { *p = 9; return 1; }
static int written(volatile u8 *p) { __try { store(p); } __except (1) { return 78; } return *p; }
static int structured(volatile int *p) { __try { return load(p); } __except (1) { return 77; } }
static int raised(void) { __try { RaiseException(0xe0001234, 0, 0, 0); } __except (1) { return 5; } return 0; }
static void faults(void) {
    u8 *p = VirtualAlloc(0, 65536, 0x3000, 2); u32 o; AddVectoredExceptionHandler(1, vectored); int r = written(p + 100); say("a write to a page that only reads", r == 78 && g_seen == 1 && g_at == (u64)p + 100, (u64)r); VirtualProtect(p, 65536, 4, &o); say("and once it may", written(p + 100) == 9, o);
    say("a null pointer caught by __except", structured((int *)8) == 77, 0); say("an exception raised and caught", raised() == 5, 0); }
static void memory(void) {
    u8 *p = VirtualAlloc(0, 1 << 20, 0x2000, 1); u64 q[6]; VirtualQuery(p, q, 48); say("reserved memory", p && q[3] >= 1 << 20, q[3]);
    VirtualAlloc(p + 65536, 65536, 0x1000, 4); p[65536] = 1; VirtualQuery(p + 65536, q, 48); say("part of it in use", q[3] == 65536 && ((u32 *)q)[8] == 0x1000 && ((u32 *)q)[9] == 4, q[3]); say("given back", VirtualFree(p, 0, 0x8000), 0);
    u8 *h = VirtualAlloc((void *)0x20000000000ull, 1ull << 32, 0x2000, 1), *any = h ? h : VirtualAlloc(0, 1ull << 32, 0x2000, 1); say("4 GB of addresses", any != 0, (u64)any); }
static int g_got[8]; static i64 proc(void *w, u32 m, u64 a, i64 b) { if (m == 0x113) g_got[0]++; if (m == 5) g_got[1]++; if (m == 0x8001) { g_got[2]++; return 42; } if (m == 1) g_got[3]++; if (m == 2) g_got[4]++; return DefWindowProcW(w, m, a, b); }
static u32 other(void *w) { return (u32)SendMessageW(w, 0x8001, 0, 0); }
static void windows(void) {
    u64 c[10] = {0}; *(u32 *)c = 80; c[1] = (u64)proc; c[8] = (u64)L"T"; RegisterClassExW(c); void *w = CreateWindowExW(0, L"T", L"Test", 0xcf0000, 0, 0, 640, 480, 0, 0, 0, 0); ShowWindow(w, 5); int r[4]; GetClientRect(w, r);
    say("a window as large as the screen", w && r[2] == GetSystemMetrics(0) && r[3] == GetSystemMetrics(1) && g_got[3] == 1 && g_got[1] >= 1, (u64)r[2] << 16 | (u32)r[3]);
    SetTimer(w, 1, 10, 0); PostMessageW(w, 0x8001, 0, 0); void *t = CreateThread(0, 0, other, w, 0, 0); u64 msg[6]; for (int i = 0; i < 50; i++) { while (PeekMessageW(msg, 0, 0, 0, 1)) DispatchMessageW(msg); Sleep(2); }
    say("messages, posted and from another thread", g_got[2] == 2 && WaitForSingleObject(t, 0) == 0, (u64)g_got[2]); say("a window's timer", g_got[0] >= 4, (u64)g_got[0]); DestroyWindow(w); say("the window is gone", g_got[4] == 1, 0); }
static void waits(void) {
    void *e = CreateEventW(0, 0, 0, 0), *t = CreateWaitableTimerW(0, 0, 0); i64 in = -200000; SetWaitableTimer(t, &in, 0, 0, 0, 0); say("nothing yet", WaitForSingleObject(e, 5) == 258, 0); say("a waitable timer", WaitForSingleObject(t, 1000) == 0, 0); SetEvent(e); say("an event", WaitForSingleObject(e, 0) == 0, 0); }
static void files(void) {
    void *f = CreateFileW(L"test file.txt", 0xc0000000, 0, 0, 2, 0, 0); u32 n; WriteFile(f, "hello", 5, &n, 0); CloseHandle(f); f = CreateFileW(L"TEST FILE.TXT", 0x80000000, 1, 0, 3, 0, 0); char b[8]; int ok = ReadFile(f, b, 8, &n, 0) && n == 5 && b[4] == 'o'; CloseHandle(f); say("a file, found whatever its case", ok, n); say("deleted", DeleteFileW(L"test file.txt"), 0); }
static double floats(double a, float b, int k) { return a * b + k; }
void start(void) { double (*volatile f)(double, float, int) = floats; say("numbers", f(1.5, 2.f, 3) == 6., 0); waits(); memory(); files(); suspend(); faults(); windows(); say("done", 1, 0); ExitProcess(3); }
