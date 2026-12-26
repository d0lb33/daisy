#!/bin/bash
# games.sh <new folder>: the two small Windows games, each in a folder of its own.
set -eu
cd "$(dirname "$0")"
to="${1:?new folder}"; llvm="${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}"; libs=()
mkdir -p "$to/lib" "$to/paddle" "$to/meteor"
library() {
    printf 'LIBRARY %s\nEXPORTS\n' "$1" > "$to/lib/$1.def"; printf '%s\n' "${@:2}" >> "$to/lib/$1.def"
    "$llvm/llvm-dlltool" -m i386 -k -d "$to/lib/$1.def" -l "$to/lib/$1.lib"; libs+=("$to/lib/$1.lib")
}
library kernel32.dll ExitProcess@4 GetTickCount@0 lstrlenA@4 GetCommandLineA@0 CreateFileA@28 ReadFile@20 WriteFile@20 CloseHandle@4 GetStdHandle@4
library user32.dll RegisterClassA@4 DefWindowProcA@16 CreateWindowExA@48 PeekMessageA@20 DispatchMessageA@4 GetAsyncKeyState@4
library d3d9.dll Direct3DCreate9@4
library dsound.dll DirectSoundCreate8@12
library xinput1_3.dll XInputGetState@8
for g in paddle meteor; do
    clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -Wno-deprecated-non-prototype -c "$g.c" -o "$to/lib/$g.obj"
    "${LLD_LINK:-/opt/homebrew/bin/lld-link}" /nodefaultlib /entry:entry /subsystem:windows /base:0x400000 "/out:$to/$g/$g.exe" "$to/lib/$g.obj" "${libs[@]}"
done
