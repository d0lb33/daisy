/* Loops that only wait on the clock may rest; loops that work, or time out, must not notice (clock.sh). */
typedef unsigned u32; typedef long long i64; typedef void *H;
#define W(r) __declspec(dllimport) r __stdcall
W(int) QueryPerformanceCounter(i64 *); W(int) QueryPerformanceFrequency(i64 *); W(u32) GetTickCount(void); W(void) Sleep(u32);
W(H) CreateThread(void *, u32, u32 (__stdcall *)(void *), void *, u32, u32 *); W(u32) WaitForSingleObject(H, u32);

static i64 ms; static volatile int flag; static u32 table[256];
static i64 now(void) { i64 t; QueryPerformanceCounter(&t); return t; }
static __declspec(noinline) void wait_ms(int n) { i64 t, end; QueryPerformanceCounter(&t); end = t + n * ms; while (t < end) QueryPerformanceCounter(&t); }
static __declspec(noinline) u32 work_ms(int n) { u32 i = 0; i64 t, end = now() + n * ms; do { table[i & 255] += i; i++; QueryPerformanceCounter(&t); } while (t < end); return i; }
static u32 __stdcall setter(void *x) { Sleep(30); flag = 1; return 0; }

u32 __stdcall entry(void) {
    i64 f, t0; u32 id; QueryPerformanceFrequency(&f); ms = (i64)((int)f / 1000);
    int late = 0;                                     /* a frame limiter: on time, never early. A busy Mac may slip a few */
    for (int i = 0; i < 40; i++) { t0 = now(); wait_ms(20); t0 = now() - t0; if (t0 < 20 * ms) return 1; late += t0 > 21 * ms; }
    if (late > 10) return 2;
    for (int i = 0; i < 10; i++) { u32 t = GetTickCount(); while (GetTickCount() - t < 20) ; late += GetTickCount() - t > 22; }
    if (late > 15) return 3;
    if (work_ms(50) < 20000) return 4;                                     /* work that watches the clock keeps its speed */
    H h = CreateThread(0, 0, setter, 0, 0, &id); t0 = now(); while (!flag && now() - t0 < 1000 * ms) ;
    t0 = now() - t0; if (!flag || t0 > 100 * ms) return 5;                  /* a flag from another thread is seen */
    WaitForSingleObject(h, 1000);
    return 123;
}
