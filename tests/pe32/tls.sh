#!/bin/bash
# Requires Apple clang, lld-link and a Python with capstone.
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
mkdir "$d/data"
cc=(clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -c tls.c)
ld=("${LLD_LINK:-lld-link}" /nodefaultlib /entry:entry /subsystem:console /include:__tls_used /fixed:no)
"${cc[@]}" -DLIB -o "$d/lib.obj"
"${ld[@]}" /dll /out:"$d/data/probe.dll" /implib:"$d/probe.lib" "$d/lib.obj"
"${cc[@]}" -o "$d/test.obj"
"${ld[@]}" /out:"$d/data/test.exe" "$d/test.obj" "$d/probe.lib"
"${PYTHON:-python3}" -I -B ../../tools/build.py "$d/data" "$d/out" test.exe probe.dll --arch arm64
PE2_ROOT="$d" PE2_TRACE=1 "$d/out/test" 2>"$d/results" || { tail -8 "$d/results"; exit 1; }
grep -F 'entry point returned 123' "$d/results" || { tail -8 "$d/results"; exit 1; }
