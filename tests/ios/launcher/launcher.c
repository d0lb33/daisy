/* A launcher: it leaves child.exe a file, a registry value, an environment and a folder, starts it, and ends with threads,
   a picture and a sound still going. Both programs are linked at 0x400000. mode.txt beside it changes how it ends: "stay" waits for its window
   to be closed, "none" starts nothing, "thread" ends the process from another thread. */
#include "win.h"

static int marks[64];
static volatile long spins;
static u32 __stdcall spinner(void *x) { for (;;) spins++; }
static u32 __stdcall sleeper(void *x) { for (;;) Sleep(5); }
static u32 __stdcall waiter(void *x) { WaitForSingleObject(CreateEventA(0, 1, 0, 0), INFINITE); say("launcher: FAILED: an event nobody set\n"); return 0; }
static volatile long frames;
static H shown;
static u32 __stdcall painter(void *x) { void *d = device(shown); for (u32 i = 0; d; i++) if (!frame(d, 0xff000000 | i << 8)) frames++; return 1; }
static u32 __stdcall reader(void *x) { MESSAGE m; window("a second window"); while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m); return 0; }
static u32 __stdcall ender(void *x) { ExitProcess(8); return 0; }
static int run(const char *app, const char *line, u32 flags, const char *env, const char *dir, PROCESS *p) {
    STARTUP s = {sizeof s}; char l[300]; lstrcpyA(l, line);
    return CreateProcessA(app, l, 0, 0, 0, flags, env, dir, &s, p);
}
static void check(int ok, const char *what) { if (!ok) { say("launcher: FAILED: "); say(what); say("\n"); ExitProcess(1); } }

void __stdcall entry(void) {
    PROCESS p = {0}, q; char mode[16] = {0}, buf[16]; u32 n = 0, id;
    for (int i = 0; i < 64; i++) marks[i] = 0x1a0c;
    H f = CreateFileA("mode.txt", GENERIC_READ, 1, 0, 3, 0, 0);     /* beside the program: a launcher starts in its own folder */
    if (f != INVALID) { ReadFile(f, mode, 15, &n, 0); CloseHandle(f); }
    if (!lstrcmpA(mode, "none")) ExitProcess(5);
    if (added(1) != 42) { say("launcher: FAILED: a library that is in the app\n"); ExitProcess(1); }

    check(!run(0, "gone.exe", 0, 0, 0, &q) && GetLastError() == 2, "a program that is not there");
    check(!run("other.exe", "other.exe", 0, 0, 0, &q) && GetLastError() == 2, "a program the app does not have");
    check(!run(0, "bin\\child.exe", 0, 0, "C:\\data\\nowhere", &q) && GetLastError() == 267, "a folder that is not there");

    f = CreateFileA("note.txt", GENERIC_WRITE, 0, 0, 2, 0, 0); check(f != INVALID && WriteFile(f, "from the launcher", 17, &n, 0), "writing a file"); CloseHandle(f);
    H key; u32 v = 0x5ca1ab1e, me = GetCurrentProcessId();
    check(!RegCreateKeyExA(HKCU, "Software\\DaisyTest", 0, 0, 0, 0xf003f, 0, &key, 0) && !RegSetValueExA(key, "Passed", 0, 4, &v, 4) && !RegSetValueExA(key, "LauncherPid", 0, 4, &me, 4), "a registry value"); RegCloseKey(key);
    check(SetEnvironmentVariableA("DAISY_TEST", "a value"), "an environment variable");
    shown = window("launcher"); check(shown != 0, "a window"); check(!tone(shown), "a sound");
    CreateThread(0, 0, painter, 0, 0, &id); CreateThread(0, 0, reader, 0, 0, &id);
    for (u32 t = GetTickCount(); frames < 30; Sleep(5)) check(GetTickCount() - t < 10000, "30 pictures");
    CreateThread(0, 0, spinner, 0, 0, &id); CreateThread(0, 0, sleeper, 0, 0, &id); CreateThread(0, 0, waiter, 0, 0, &id);

    check(run(0, "\"bin\\child.exe\" -one \"two words\" 3", 0, 0, "bin", &p) && p.process && p.thread && p.process != p.thread, "starting child.exe");
    check(p.pid && p.pid != GetCurrentProcessId() && GetProcessId(p.process) == p.pid, "its process ID");
    check(GetExitCodeProcess(p.process, &n) && n == 259, "still active");
    check(WaitForSingleObject(p.process, 0) == 0x102, "a look whether it has ended");
    u32 t = GetTickCount(); check(WaitForSingleObject(p.process, INFINITE) == 0xffffffff && GetTickCount() - t < 1000, "a wait for it that cannot end");
    check(!ReadProcessMemory(p.process, (void *)0x400000, buf, 16, &n) && !WriteProcessMemory(p.process, (void *)0x400000, buf, 16, &n), "its memory");
    check(ReadProcessMemory(GetCurrentProcess(), (void *)0x400000, buf, 2, &n) && buf[0] == 'M' && buf[1] == 'Z', "its own memory");
    check(!run(0, "bin\\child.exe", 0, 0, 0, &q) && GetLastError() == 50, "a second program");
    CloseHandle(p.thread); CloseHandle(p.process);
    say("launcher: started child.exe\n");
    if (!lstrcmpA(mode, "stay")) for (;;) Sleep(20);
    if (!lstrcmpA(mode, "thread")) { CreateThread(0, 0, ender, 0, 0, &id); Sleep(INFINITE); }
    ExitProcess(7);
}
