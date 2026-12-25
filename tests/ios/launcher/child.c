/* The program that launcher.c starts, at the launcher's own address. It checks what it was given and ends with 123. */
#include "win.h"

static int marks[64], ready = 41;
static u32 __stdcall worker(void *x) { ready++; return 9; }
static void check(int ok, const char *what) { if (!ok) { say("child: FAILED: "); say(what); say("\n"); ExitProcess(1); } }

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
    for (int i = 0; i < 90; i++) { MESSAGE m; while (PeekMessageA(&m, 0, 0, 0, 1)) DispatchMessageA(&m); check(!frame(d, 0xff0000ff), "drawing"); Sleep(5); }
    f = CreateFileA("C:\\data\\result.txt", GENERIC_WRITE, 0, 0, 2, 0, 0); WriteFile(f, "child ok", 8, &n, 0); CloseHandle(f);
    say("child: all of it arrived\n");
    ExitProcess(123);
}
