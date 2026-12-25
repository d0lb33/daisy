/* the little of Windows that launcher.c and child.c use */
typedef unsigned u32; typedef void *H;
/* the DLL each is in; launcher.sh reads these lines */
#define W(r) __declspec(dllimport) r __stdcall   /* kernel32 */
#define A(r) __declspec(dllimport) r __stdcall   /* advapi32 */
#define U(r) __declspec(dllimport) r __stdcall   /* user32 */
#define G(r) __declspec(dllimport) r __stdcall   /* d3d9 */
#define S(r) __declspec(dllimport) r __stdcall   /* dsound */
#define P(r) __declspec(dllimport) r __stdcall   /* psapi */
#define L(r) __declspec(dllimport) r __stdcall   /* shlwapi */
#define X(r) __declspec(dllimport) r __stdcall   /* d3dx9_43 */
#define O(r) __declspec(dllimport) r __stdcall   /* ole32 */
#define I(r) __declspec(dllimport) r __stdcall   /* dinput8 */
#define INFINITE 0xffffffff
#define INVALID ((H)-1)
#define GENERIC_READ 0x80000000
#define GENERIC_WRITE 0x40000000
#define HKCU ((H)0x80000001)
typedef struct { u32 size; char *a, *desktop, *title; u32 x[7], flags; unsigned short show, y; void *z; H in, out, err; } STARTUP;
typedef struct { H process, thread; u32 pid, tid; } PROCESS;
W(int) CreateProcessA(const char *, char *, void *, void *, int, u32, const void *, const char *, STARTUP *, PROCESS *);
W(void) ExitProcess(u32); W(u32) GetLastError(void); W(u32) GetTickCount(void); W(void) Sleep(u32);
W(H) CreateFileA(const char *, u32, u32, void *, u32, u32, H); W(int) ReadFile(H, void *, u32, u32 *, void *); W(int) WriteFile(H, const void *, u32, u32 *, void *);
W(int) CloseHandle(H); W(H) CreateEventA(void *, int, int, const char *); W(H) GetStdHandle(u32);
W(H) CreateThread(void *, u32, u32 (__stdcall *)(void *), void *, u32, u32 *); W(u32) WaitForSingleObject(H, u32);
W(int) SetEnvironmentVariableA(const char *, const char *); W(u32) GetEnvironmentVariableA(const char *, char *, u32);
W(H) GetCurrentProcess(void); W(u32) GetCurrentProcessId(void); W(u32) GetProcessId(H); W(int) GetExitCodeProcess(H, u32 *);
W(H) OpenProcess(u32, int, u32);
W(int) ReadProcessMemory(H, const void *, void *, u32, u32 *); W(int) WriteProcessMemory(H, void *, const void *, u32, u32 *);
P(int) EnumProcesses(u32 *, u32, u32 *);
W(char *) GetCommandLineA(void); W(u32) GetModuleFileNameA(H, char *, u32); W(u32) GetCurrentDirectoryA(u32, char *);
W(int) lstrcmpA(const char *, const char *); W(int) lstrcmpiA(const char *, const char *); W(char *) lstrcpyA(char *, const char *); W(int) lstrlenA(const char *);
A(int) RegCreateKeyExA(H, const char *, u32, char *, u32, u32, void *, H *, u32 *); A(int) RegOpenKeyExA(H, const char *, u32, u32, H *);
A(int) RegSetValueExA(H, const char *, u32, u32, const void *, u32); A(int) RegQueryValueExA(H, const char *, u32 *, u32 *, void *, u32 *); A(int) RegCloseKey(H);
W(int) GetDiskFreeSpaceA(const char *, u32 *, u32 *, u32 *, u32 *); W(int) GetFileAttributesExA(const char *, int, void *); W(H) LoadLibraryA(const char *); W(void *) GetProcAddress(H, const char *);
L(char *) StrStrIA(const char *, const char *); L(int) PathMatchSpecA(const char *, const char *);
U(H) GetParent(H);
I(u32) DirectInput8Create(H, u32, const void *, void **, void *);
U(int) SetRect(int *, int, int, int, int); U(int) OffsetRect(int *, int, int); U(int) IntersectRect(int *, const int *, const int *); U(int) GetMonitorInfoA(H, void *); U(int) GetSystemMetrics(int);
X(u32) D3DXLoadSurfaceFromMemory(void *, void *, const int *, const void *, u32, u32, void *, const int *, u32, u32);
O(u32) CoCreateInstance(const void *, void *, u32, const void *, void **);
__declspec(dllimport) int __stdcall added(int);     /* added.c */
static void say(const char *s) { u32 n; WriteFile(GetStdHandle((u32)-12), s, lstrlenA(s), &n, 0); }

/* ---- a window, a picture and a sound, as a launcher and a game have them */
typedef u32 (__stdcall *PROC)(H, u32, u32, u32);
typedef struct { u32 style; PROC proc; u32 x[4], cursor, back; const char *menu, *name; } CLASS;
typedef struct { H window; u32 message, w, l, time, x, y; } MESSAGE;
U(unsigned short) RegisterClassA(const CLASS *); U(u32) DefWindowProcA(H, u32, u32, u32);
U(H) CreateWindowExA(u32, const char *, const char *, u32, int, int, int, int, H, H, H, void *); U(int) GetMessageA(MESSAGE *, H, u32, u32); U(u32) DispatchMessageA(const MESSAGE *);
U(int) PeekMessageA(MESSAGE *, H, u32, u32, u32);
G(void *) Direct3DCreate9(u32); S(u32) DirectSoundCreate8(const void *, void **, void *);
#define CALL(o, slot, ...) ((u32 (__stdcall *)())(*(void ***)(o))[slot])(o, ##__VA_ARGS__)
static H window(const char *title) {
    CLASS c = {.proc = DefWindowProcA, .name = "test"}; RegisterClassA(&c);
    return CreateWindowExA(0, "test", title, 0x10cf0000, 0, 0, 640, 480, 0, 0, 0, 0);
}
static void *device(H w) {
    void *d3d = Direct3DCreate9(32), *dev = 0; u32 p[14] = {640, 480, 22, 1, 0, 0, 1, (u32)w, 1};
    return d3d && !CALL(d3d, 16, 0, 1, w, 0x40, p, &dev) ? dev : 0;
}
static u32 frame(void *dev, u32 color) { return CALL(dev, 43, 0, 0, 1, color, 0, 0) | CALL(dev, 17, 0, 0, 0, 0); }     /* Clear, Present */
static u32 tone(H w) {
    static struct { unsigned short tag, ch; u32 rate, avg; unsigned short align, bits, more; } f = {1, 2, 44100, 176400, 4, 16, 0};
    void *ds, *b, *at; u32 n, d[5] = {20, 0, 176400, 0, (u32)&f};
    if (DirectSoundCreate8(0, &ds, 0) || CALL(ds, 6, w, 2) || CALL(ds, 3, d, &b, 0) || CALL(b, 11, 0, 176400, &at, &n, 0, 0, 0)) return 1;
    for (u32 i = 0; i < n / 4; i++) ((u32 *)at)[i] = i / 50 & 1 ? 0x00400040 : 0;       /* 441 Hz, hardly to be heard */
    return CALL(b, 19, at, n, 0, 0) | CALL(b, 12, 0, 0, 1);                              /* Unlock, Play in a loop */
}
