#!/bin/bash
# Requires Apple clang, LLVM's dlltool and lld-link, and Python with capstone.
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
mkdir "$d/data"
printf '%s\n' 'LIBRARY kernel32.dll' 'EXPORTS' 'RaiseException@16' > "$d/k.def"
"${DLLTOOL:-llvm-dlltool}" -m i386 -k -d "$d/k.def" -l "$d/k.lib"
clang -target i686-pc-windows-msvc -c seh.s -o "$d/test.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /entry:entry /subsystem:console /safeseh:no /out:"$d/data/test.exe" "$d/test.obj" "$d/k.lib"
"${PYTHON:-python3}" -I -B ../../tools/build.py "$d/data" "$d/out" test.exe --arch arm64
PE2_ROOT="$d" PE2_TRACE=1 "$d/out/test" 2>"$d/results" || { tail -8 "$d/results"; exit 1; }
grep -F 'entry point returned 123' "$d/results" || { tail -8 "$d/results"; exit 1; }
