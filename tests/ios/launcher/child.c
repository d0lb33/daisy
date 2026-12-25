/* The program that launcher.c starts, at the launcher's own address. It checks what it was given and ends with 123. */
#include "win.h"

static int marks[64], ready = 41;
int _fltused;       /* the linker wants it where there are floats */
static u32 __stdcall worker(void *x) { ready++; return 9; }
static void check(int ok, const char *what) { if (!ok) { say("child: FAILED: "); say(what); say("\n"); ExitProcess(1); } }

/* what games ask of Windows in ways that are easy to miss */
static void corners(void) {
    char b[80]; u32 v[20], bytes = 0; int r[4], s[4] = {0, 0, 8, 8};
    check(GetDiskFreeSpaceA(0, 0, &bytes, 0, 0) && bytes == 512, "disk space with values left out");
    check(GetFileAttributesExA("..\\note.txt", 0, v) && v[8] == 17 && !GetFileAttributesExA("none", 0, v), "a file's attributes");
    check(!lstrcmpA(StrStrIA("An NVIDIA card", "nvidia"), "NVIDIA card") && !StrStrIA("a", "b"), "text in text");
    check(PathMatchSpecA("wall.DDS", "*.tga; *.dds") && PathMatchSpecA("a", "*.*") && !PathMatchSpecA("wall.dds", "*.t?a"), "a file's kind");
    SetRect(r, 1, 2, 30, 40); OffsetRect(r, 2, -2); check(r[0] == 3 && r[1] == 0 && r[2] == 32 && r[3] == 38 && IntersectRect(r, r, s) && r[0] == 3 && r[3] == 8, "rectangles");
    v[0] = 72; check(GetMonitorInfoA((H)1, v) && v[3] == GetSystemMetrics(0) && v[4] == GetSystemMetrics(1) && v[9] == 1 && !lstrcmpA((char *)(v + 10), "\\\\.\\DISPLAY1"), "the monitor");
}
/* Pictures in memory into textures: as they are, in another format, and half as large. */
static void pictures(void *dev) {
    void *t = 0, *f = 0; int all[4] = {0, 0, 4, 4}, part[4] = {2, 2, 4, 4}, two[4] = {0, 0, 2, 2}; u32 in[16], l[2], block[2] = {0xf800, 0};
    for (int i = 0; i < 16; i++) in[i] = i & 1 ? 0xffff0000 : 0xff0000ff;
    check(!CALL(dev, 23, 4, 4, 1, 0, 21, 1, &t, 0) && !CALL(t, 18, 0, &f), "a texture");                 /* CreateTexture, GetSurfaceLevel */
    check(!D3DXLoadSurfaceFromMemory(f, 0, 0, in, 21, 16, 0, all, 5, 0) && !CALL(t, 19, 0, l, 0, 0) && ((u32 *)l[1])[1] == 0xffff0000 && ((u32 *)(l[1] + 3 * l[0]))[2] == 0xff0000ff, "a picture as it is");
    CALL(t, 20, 0);
    check(!D3DXLoadSurfaceFromMemory(f, 0, part, in, 21, 16, 0, all, 5, 0) && !CALL(t, 19, 0, l, 0, 0) && ((u32 *)(l[1] + 3 * l[0]))[3] == 0xff800080 && ((u32 *)l[1])[0] == 0xff0000ff, "a picture half as large");
    CALL(t, 20, 0);
    check(!D3DXLoadSurfaceFromMemory(f, 0, 0, block, 0x31545844, 8, 0, all, 2, 0) && !CALL(t, 19, 0, l, 0, 0) && ((u32 *)l[1])[0] == 0xffff0000 && ((u32 *)(l[1] + 3 * l[0]))[3] == 0xffff0000, "a compressed picture");
    CALL(t, 20, 0);
    check(D3DXLoadSurfaceFromMemory(f, 0, 0, in, 21, 16, 0, 0, 5, 0) != 0 && two[2] == 2, "a picture without its size");
}
/* A reverb and an echo in the chain of a voice that others send to */
static void effects(void) {
    static const u32 engine[4] = {0x5a508685, 0x4fbaa254, 0x249a829b, 0xaf0603b0}, reverb[4] = {0x6a93130e, 0x41d11d53, 0x58e7cfa9, 0x79b10b80}, echo[4] = {0xa90bc001, 0xe897e897, 0x55433974, 0x03000000}, zero[4];
    void *x = 0, *fx = 0, *e2 = 0, *master = 0, *send = 0; u32 on = 0; float wet = 40, got = 0;
    check(!CoCreateInstance(engine, 0, 1, zero, &x) && !CALL(x, 5, 0, 1), "XAudio2"); check(!CoCreateInstance(reverb, 0, 1, zero, &fx) && fx, "a reverb");
    u32 (__cdecl *create)(const void *, void **) = GetProcAddress(LoadLibraryA("XAPOFX1_5.dll"), "CreateFX");
    check(create && !create(echo, &e2) && e2, "an echo");
    check(!CALL(x, 10, &master, 2, 48000, 0, 0, 0), "a mastering voice");
    u32 chain[6] = {(u32)fx, 1, 2, (u32)e2, 0, 2}, list[2] = {2, (u32)chain}; float m[4] = {1, 0, 0, 1};
    check(!CALL(x, 9, &send, 1, 48000, 0, 0, 0, list), "a voice with effects");
    CALL(fx, 2); CALL(e2, 2);        /* the voice has them now */
    CALL(send, 5, 0, &on); check(on == 1, "an effect that is on"); CALL(send, 5, 1, &on); check(on == 0, "an effect that is off");
    check(!CALL(send, 6, 0, &wet, 4, 0) && !CALL(send, 7, 0, &got, 4) && got == 40, "an effect's settings");
    check(!CALL(send, 16, 0, 2, 2, m, 0), "the channels that come out of an effect"); check(CALL(send, 16, 0, 1, 2, m, 0) != 0, "those that go in");
    Sleep(50); CALL(send, 18); CALL(master, 18); CALL(x, 2);
}

void __stdcall entry(void) {
    char b[300]; u32 n = 0, type, v = 0, id;
    for (int i = 0; i < 64; i++) check(!marks[i], "memory that nothing has used");
    say("child: command line: "); say(GetCommandLineA()); say("\n");
    check(!lstrcmpA(GetCommandLineA(), "\"bin\\child.exe\" -one \"two words\" 3 -added \"by the build\""), "its command line");
    GetModuleFileNameA(0, b, 300); check(!lstrcmpiA(b, "C:\\data\\bin\\child.exe"), "its own path");
    GetCurrentDirectoryA(300, b); check(!lstrcmpiA(b, "C:\\data\\bin"), "its folder");
    check(GetEnvironmentVariableA("DAISY_TEST", b, 300) == 7 && !lstrcmpA(b, "a value"), "its environment");
    check(added(1) == 42, "a library that is in the app");
    H key; n = 4;
    check(!RegOpenKeyExA(HKCU, "Software\\DaisyTest", 0, 0x20019, &key) && !RegQueryValueExA(key, "Passed", 0, &type, &v, &n) && v == 0x5ca1ab1e, "the registry value");
    u32 launcher = 0; n = 4;
    check(!RegQueryValueExA(key, "LauncherPid", 0, &type, &launcher, &n) && launcher && launcher != GetCurrentProcessId(), "the launcher's process ID");
    RegCloseKey(key);
    H lp = OpenProcess(0x400, 0, launcher);
    check(lp && GetProcessId(lp) == launcher, "opening the launcher process");
    u32 code = 0;
    check(GetExitCodeProcess(lp, &code) && code == 259, "the launcher still runs");
    check(WaitForSingleObject(lp, 0) == 0x102, "the launcher has not ended");
    check(!ReadProcessMemory(lp, (void *)0x400000, b, 16, &n) && !WriteProcessMemory(lp, (void *)0x400000, b, 16, &n), "the launcher's memory");
    CloseHandle(lp);
    u32 pids[8], bytes = 0;
    check(EnumProcesses(pids, sizeof pids, &bytes) && bytes == 8 &&
          ((pids[0] == GetCurrentProcessId() && pids[1] == launcher) || (pids[1] == GetCurrentProcessId() && pids[0] == launcher)), "the processes it can see");
    H f = CreateFileA("..\\note.txt", GENERIC_READ, 1, 0, 3, 0, 0);
    check(f != INVALID && ReadFile(f, b, 299, &n, 0) && n == 17, "the file"); b[n] = 0; check(!lstrcmpA(b, "from the launcher"), "what is in the file"); CloseHandle(f);
    H t = CreateThread(0, 0, worker, 0, 0, &id); check(!WaitForSingleObject(t, 5000) && ready == 42, "a thread of its own");
    H w = window("game"); void *d = device(w); check(w && d && !tone(w), "a window, a picture and a sound");
    corners(); pictures(d); effects();
    for (int i = 0; i < 90; i++) { MESSAGE m; while (PeekMessageA(&m, 0, 0, 0, 1)) DispatchMessageA(&m); check(!frame(d, 0xff0000ff), "drawing"); Sleep(5); }
    f = CreateFileA("C:\\data\\result.txt", GENERIC_WRITE, 0, 0, 2, 0, 0); WriteFile(f, "child ok", 8, &n, 0); CloseHandle(f);
    say("child: all of it arrived\n");
    ExitProcess(123);
}
