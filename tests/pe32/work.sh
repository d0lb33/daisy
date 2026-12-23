#!/bin/bash
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
mkdir "$d/data"
cat > "$d/k.def" <<'DEF'
LIBRARY kernel32.dll
EXPORTS
GetCurrentThreadId@0
CreateThreadpoolWork@12
SubmitThreadpoolWork@4
WaitForThreadpoolWorkCallbacks@8
CloseThreadpoolWork@4
Sleep@4
DEF
"${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}/llvm-dlltool" -m i386 -k -d "$d/k.def" -l "$d/k.lib"
clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -c work.c -o "$d/test.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /entry:entry /subsystem:console /fixed:no /out:"$d/data/test.exe" "$d/test.obj" "$d/k.lib"
"${PYTHON:-python3}" -I -B ../../tools/build.py "$d/data" "$d/out" test.exe --arch arm64
PE2_ROOT="$d" PE2_TRACE=1 "$d/out/test" 2>"$d/results"
grep -F 'entry point returned 123' "$d/results"
