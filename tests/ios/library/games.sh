#!/bin/bash
# games.sh <new folder>: the small Windows games of library.sh, each in a folder of its own.
# HLSLC is the compiler in the DAISY app; Orbit Test gets its shaders already compiled, as a game does.
set -eu
cd "$(dirname "$0")"
to="${1:?new folder}"; llvm="${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}"; lld="${LLD_LINK:-/opt/homebrew/bin/lld-link}"
hlslc="${HLSLC:-/Applications/DAISY.app/Contents/Resources/bin/hlslc}"
mkdir -p "$to"/{lib,lib64,paddle,meteor,launched,orbit}
library() {     # folder, machine, then the DLL and its functions
    printf 'LIBRARY %s\nEXPORTS\n' "$3" > "$to/$1/$3.def"; printf '%s\n' "${@:4}" >> "$to/$1/$3.def"
    "$llvm/llvm-dlltool" -m "$2" -k -d "$to/$1/$3.def" -l "$to/$1/$3.lib"
}
old() { library lib i386 "$@"; }; new() { library lib64 i386:x86-64 "$@"; }
old kernel32.dll ExitProcess@4 GetTickCount@0 lstrlenA@4 GetCommandLineA@0 CreateFileA@28 ReadFile@20 WriteFile@20 CloseHandle@4 GetStdHandle@4 Sleep@4 CreateProcessA@40
old user32.dll RegisterClassA@4 DefWindowProcA@16 CreateWindowExA@48 PeekMessageA@20 DispatchMessageA@4 TranslateMessage@4 GetAsyncKeyState@4
old d3d9.dll Direct3DCreate9@4
old dsound.dll DirectSoundCreate8@12
old xinput1_3.dll XInputGetState@8
libs=("$to"/lib/*.lib)
exe() {         # source, program, more for the compiler and the linker
    clang -target i686-pc-windows-msvc -O2 -fno-stack-protector -Wno-deprecated-non-prototype ${3:-} -c "$1.c" -o "$to/lib/${2##*/}.obj"
    "$lld" /nodefaultlib /entry:entry /subsystem:windows /base:0x400000 /fixed:no "/out:$to/$2.exe" "$to/lib/${2##*/}.obj" "${libs[@]}" ${4:+"$4"}
}
exe paddle paddle/paddle; exe meteor meteor/meteor; exe launcher launched/launcher
clang -target i686-pc-windows-msvc -O2 -c steam_api.c -o "$to/lib/steam_api.obj"
"$lld" /dll /nodefaultlib /entry:DllMain "/implib:$to/steam_api.lib" "/out:$to/launched/steam_api.dll" "$to/lib/steam_api.obj"
exe paddle launched/paddle -DOWN_STEAM "$to/steam_api.lib"

new kernel32.dll ExitProcess GetTickCount GetCommandLineA WriteFile GetStdHandle
new user32.dll RegisterClassA DefWindowProcA CreateWindowExA PeekMessageA DispatchMessageA GetAsyncKeyState GetSystemMetrics
new d3d11.dll D3D11CreateDeviceAndSwapChain
new xinput1_4.dll XInputGetState
new msvcrt.dll __C_specific_handler
for s in vertex:vs pixel:ps; do
    "$hlslc" -x hlsl -b dxbc-tpf -p "${s#*:}_5_0" -e "${s%:*}" -o "$to/lib64/${s%:*}" orbit.hlsl
    (cd "$to/lib64" && xxd -i "${s%:*}" | sed 's/^unsigned char/static const unsigned char/; /^unsigned int/d') >> "$to/lib64/orbit_made.h"
done
wide() { clang -target x86_64-pc-windows-msvc -O1 -fno-stack-protector -mno-stack-arg-probe -I"$to/lib64" -c "$1.c" -o "$to/lib64/$1.obj"; }
wide orbit; wide orbit_dll
"$lld" /dll /nodefaultlib /entry:DllMain "/implib:$to/lib64/orbit.lib" "/out:$to/orbit/orbit.dll" "$to/lib64/orbit_dll.obj"
"$lld" /nodefaultlib /entry:entry /subsystem:windows /dynamicbase "/out:$to/orbit/orbit.exe" "$to/lib64/orbit.obj" "$to"/lib64/*.lib
