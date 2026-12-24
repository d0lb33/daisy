#!/bin/bash
# The same program with rests and without: the same results, and far less processor time with them
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
mkdir "$d/data"
cat > "$d/k.def" <<'DEF'
LIBRARY kernel32.dll
EXPORTS
QueryPerformanceCounter@4
QueryPerformanceFrequency@4
GetTickCount@0
Sleep@4
CreateThread@24
WaitForSingleObject@8
DEF
"${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}/llvm-dlltool" -m i386 -k -d "$d/k.def" -l "$d/k.lib"
clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -w -c clock.c -o "$d/test.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /entry:entry /subsystem:console /fixed:no /out:"$d/data/test.exe" "$d/test.obj" "$d/k.lib"
"${PYTHON:-python3}" -I -B ../../tools/build.py "$d/data" "$d/out" test.exe --arch arm64 >"$d/build" 2>&1 || { cat "$d/build"; exit 1; }
for rest in 0 1; do
    PE2_ROOT="$d" PE2_TRACE=1 PE2_CLOCK_REST=$rest perl -e 'alarm 30; exec @ARGV' /usr/bin/time -p "$d/out/test" 2>"$d/results" || true
    grep -qF 'entry point returned 123' "$d/results" || { grep -F 'entry point returned' "$d/results"; exit 1; }
    awk -v rest=$rest '/^(user|sys) /{t += $2} END {printf "rests %s: %.2f s of processor time\n", rest ? "on" : "off", t; exit !(rest == 1 ? t < 0.35 : t > 0.8)}' "$d/results"
done
