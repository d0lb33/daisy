#!/bin/bash
# wait.sh [checkout]: run the wait checks with this checkout's runtime, or another's to compare the time
set -eu
cd "$(dirname "$0")"
top="${1:-../..}"; d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
mkdir "$d/data"
cat > "$d/k.def" <<'DEF'
LIBRARY kernel32.dll
EXPORTS
CreateEventA@16
SetEvent@4
ResetEvent@4
CreateSemaphoreA@16
ReleaseSemaphore@12
CreateMutexA@12
ReleaseMutex@4
CreateThread@24
ResumeThread@4
WaitForSingleObject@8
WaitForMultipleObjects@16
Sleep@4
GetTickCount@0
SetThreadPriority@8
GetThreadPriority@4
GetCurrentThread@0
GetCurrentProcess@0
GetCurrentProcessId@0
OpenProcess@12
GetProcessId@4
GetExitCodeProcess@8
DuplicateHandle@28
CloseHandle@4
InterlockedIncrement@4
DEF
"${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}/llvm-dlltool" -m i386 -k -d "$d/k.def" -l "$d/k.lib"
clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -c wait.c -o "$d/test.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /entry:entry /subsystem:console /fixed:no /out:"$d/data/test.exe" "$d/test.obj" "$d/k.lib"
"${PYTHON:-python3}" -I -B "$top/tools/build.py" "$d/data" "$d/out" test.exe --arch arm64 >"$d/build" 2>&1 || { cat "$d/build"; exit 1; }
PE2_ROOT="$d" PE2_TRACE=1 perl -e 'alarm 60; exec @ARGV' /usr/bin/time -p "$d/out/test" 2>"$d/results" || true
grep -E 'entry point returned|^real|^user|^sys' "$d/results"
grep -qF 'entry point returned 123' "$d/results"
