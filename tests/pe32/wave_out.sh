#!/bin/bash
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
mkdir "$d/data"
lib() { local dll=$1; shift; { echo "LIBRARY $dll.dll"; echo EXPORTS; printf '%s\n' "$@"; } > "$d/$dll.def"; "${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}/llvm-dlltool" -m i386 -k -d "$d/$dll.def" -l "$d/$dll.lib"; }
lib winmm waveOutOpen@24 waveOutClose@4 waveOutPrepareHeader@12 waveOutUnprepareHeader@12 waveOutWrite@12 waveOutReset@4 waveOutPause@4 waveOutRestart@4 \
    waveOutGetNumDevs@0 waveOutGetDevCapsA@12 waveOutGetPosition@12 waveOutGetID@8
lib kernel32 Sleep@4 CreateEventA@16 WaitForSingleObject@8 GetTickCount@0
clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -c wave_out.c -o "$d/test.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /entry:entry /subsystem:console /fixed:no /out:"$d/data/test.exe" "$d/test.obj" "$d/winmm.lib" "$d/kernel32.lib"
"${PYTHON:-python3}" -I -B ../../tools/build.py "$d/data" "$d/out" test.exe --arch arm64 > "$d/log" || { cat "$d/log"; exit 1; }
PE2_ROOT="$d" PE2_TRACE=1 "$d/out/test" 2>"$d/results" || true
grep -E 'waveOut:|entry point returned' "$d/results"
grep -qF 'entry point returned 123' "$d/results"
