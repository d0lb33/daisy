/* Waits wake the right threads: each check fails by a wrong result, or by hanging (wait.sh stops it). */
typedef unsigned u32; typedef void *H;
#define W(r) __declspec(dllimport) r __stdcall
W(H) CreateEventA(void *, int, int, const char *); W(int) SetEvent(H); W(int) ResetEvent(H); W(H) CreateSemaphoreA(void *, int, int, const char *);
W(int) ReleaseSemaphore(H, int, int *); W(H) CreateMutexA(void *, int, const char *); W(int) ReleaseMutex(H);
W(H) CreateThread(void *, u32, u32 (__stdcall *)(void *), void *, u32, u32 *); W(u32) ResumeThread(H);
W(u32) WaitForSingleObject(H, u32); W(u32) WaitForMultipleObjects(u32, H *, int, u32); W(void) Sleep(u32); W(u32) GetTickCount(void);
W(int) SetThreadPriority(H, int); W(int) GetThreadPriority(H); W(H) GetCurrentThread(void); W(long) InterlockedIncrement(volatile long *);
W(H) GetCurrentProcess(void); W(u32) GetCurrentProcessId(void); W(H) OpenProcess(u32, int, u32);
W(u32) GetProcessId(H); W(int) GetExitCodeProcess(H, u32 *); W(int) CloseHandle(H);
W(int) DuplicateHandle(H, H, H, H *, u32, int, u32);

enum { IDLE = 24, ROUNDS = 20000 };
static H quit, ping, pong, sem, mtx, gate; static volatile long done, woken; static int shared, seen;
static u32 __stdcall idler(void *own) { H h[2] = {own, quit}; if (WaitForMultipleObjects(2, h, 0, 0xffffffff) == 1) InterlockedIncrement(&done); return 0; }
static u32 __stdcall partner(void *x) { for (int i = 0; i < ROUNDS; i++) { WaitForSingleObject(ping, 0xffffffff); SetEvent(pong); } return 7; }
static u32 __stdcall taker(void *x) { WaitForSingleObject(sem, 0xffffffff); InterlockedIncrement(&woken); return 0; }
static u32 __stdcall adder(void *x) { for (int i = 0; i < 500; i++) { WaitForSingleObject(mtx, 0xffffffff); int v = shared; if (!(i & 63)) Sleep(1); shared = v + 1; ReleaseMutex(mtx); } return 0; }
static u32 __stdcall prio(void *x) { seen = GetThreadPriority(GetCurrentThread()); WaitForSingleObject(gate, 0xffffffff); return 0; }

u32 __stdcall entry(void) {
    H t[IDLE], w[4], both[2]; u32 id;
    H self = GetCurrentProcess(), process = OpenProcess(0x100400, 0, GetCurrentProcessId()), copy;
    if (!process || process == self || GetProcessId(process) != GetCurrentProcessId()) return 13;
    if (WaitForSingleObject(process, 0) != 0x102 || !GetExitCodeProcess(process, &id) || id != 259) return 14;
    if (!DuplicateHandle(self, process, self, &copy, 0, 0, 2) || !CloseHandle(process)) return 15;
    if (GetProcessId(process) || GetExitCodeProcess(process, &id) || OpenProcess(0x400, 0, 0)) return 16;
    if (GetProcessId(copy) != GetProcessId(self) || !CloseHandle(copy)) return 17;
    quit = CreateEventA(0, 1, 0, 0); ping = CreateEventA(0, 0, 0, 0); pong = CreateEventA(0, 0, 0, 0); gate = CreateEventA(0, 1, 0, 0);
    sem = CreateSemaphoreA(0, 0, 8, 0); mtx = CreateMutexA(0, 0, 0);
    for (int i = 0; i < IDLE; i++) t[i] = CreateThread(0, 0, idler, CreateEventA(0, 0, 0, 0), 0, &id);
    H p = CreateThread(0, 0, partner, 0, 0, &id);
    for (int i = 0; i < ROUNDS; i++) { SetEvent(ping); if (WaitForSingleObject(pong, 5000)) return 1; }
    if (WaitForSingleObject(p, 5000)) return 2;
    if (done) return 3;
    for (int i = 0; i < 4; i++) w[i] = CreateThread(0, 0, taker, 0, 0, &id);
    Sleep(20); ReleaseSemaphore(sem, 3, 0); Sleep(50); if (woken != 3) return 4;
    ReleaseSemaphore(sem, 1, 0); if (WaitForMultipleObjects(4, w, 1, 5000)) return 5;
    for (int i = 0; i < 4; i++) w[i] = CreateThread(0, 0, adder, 0, 0, &id);
    if (WaitForMultipleObjects(4, w, 1, 20000) || shared != 2000) return 6;
    u32 t0 = GetTickCount(); if (WaitForSingleObject(ping, 50) != 0x102 || GetTickCount() - t0 < 45) return 7;
    both[0] = ping; both[1] = gate; SetEvent(ping);                  /* all or nothing: ping must not be taken alone */
    if (WaitForMultipleObjects(2, both, 1, 20) != 0x102 || WaitForSingleObject(ping, 0)) return 8;
    H q = CreateThread(0, 0, prio, 0, 4, &id); SetThreadPriority(q, -2); ResumeThread(q); Sleep(30);
    if (seen != -2 || GetThreadPriority(q) != -2) return 9;
    SetEvent(gate); if (WaitForSingleObject(q, 5000)) return 10;
    if (GetThreadPriority(GetCurrentThread())) return 11;
    SetEvent(quit); if (WaitForMultipleObjects(IDLE, t, 1, 5000) || done != IDLE) return 12;
    return 123;
}
