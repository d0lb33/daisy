#!/bin/bash
# Build only the Windows test. Supply a separate 32-bit d3d8.dll for translation.
set -eu
out=${1:?usage: build.sh output-directory}
win=${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}
mkdir -p "$out"
imports() {
    local lib=$1
    shift
    printf '%s\n' "LIBRARY $lib.dll" EXPORTS "$@" > "$out/$lib.def"
    "$win/llvm-dlltool" -m i386 -k -d "$out/$lib.def" -l "$out/$lib.lib"
}
imports user32 DefWindowProcA@16 RegisterClassA@4 CreateWindowExA@48
imports kernel32 GetModuleHandleA@4 ExitProcess@4
imports msvcrt printf
imports d3d8 Direct3DCreate8@4
"$win/clang" -target i686-pc-windows-msvc -O2 -fno-stack-protector -fno-builtin -c "$(dirname "$0")/triangle.c" -o "$out/triangle.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /subsystem:console /entry:mainCRTStartup /out:"$out/triangle.exe" "$out/triangle.obj" "$out"/{kernel32,user32,msvcrt,d3d8}.lib
