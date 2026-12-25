#!/bin/bash
# On Apple silicon with the installed converter, lld-link and llvm-dlltool.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$repo"
resources="${DAISY_RESOURCES:-/Applications/DAISY.app/Contents/Resources}"
llvm="${LLVM_BIN:-/opt/homebrew/opt/llvm/bin}"
test "$(uname -m)" = arm64
work="$(mktemp -d "${TMPDIR:-/tmp}/mac64-cache.XXXXXX")"
trap 'rm -rf "$work"' EXIT
mkdir "$work"/{Home,Input,Apps,Data,Build}
cp -cR "$resources" "$work/Resources"
cp app/convert.sh "$work/Resources/"
rsync -aL --exclude __pycache__ --exclude '*.pyc' pe2mac runtime w64 tools "$work/Resources/kit/"
py="$work/Resources/py/arm64/bin/python3"
# A required module opens a later, optional module during process attach.
cat > "$work/first.c" <<'C'
__declspec(dllimport) void *LoadLibraryA(const char *);
static int ready;
int DllMain(void *m, unsigned reason, void *arg) {
    if (reason == 1) ready = LoadLibraryA("later.dll") != 0;
    return 1;
}
__declspec(dllexport) int check(void) { return ready; }
C
cat > "$work/later.c" <<'C'
int DllMain(void *m, unsigned reason, void *arg) { return 1; }
C
cat > "$work/test.c" <<'C'
__declspec(dllimport) int check(void);
int start(void) { return check() ? 0 : 57; }
C
(
    cd "$work"
    printf 'LIBRARY kernel32.dll\nEXPORTS\nLoadLibraryA\n' > kernel.def
    "$llvm/llvm-dlltool" -m i386:x86-64 -d kernel.def -l kernel.lib
    for f in first later test; do
        clang -target x86_64-pc-windows-msvc -O1 -fno-stack-protector -c "$f.c" -o "$f.obj"
    done
    lld-link /dll /nodefaultlib /entry:DllMain /out:Input/later.dll later.obj
    lld-link /dll /nodefaultlib /entry:DllMain /out:Input/first.dll /implib:first.lib first.obj kernel.lib
    lld-link /nodefaultlib /entry:start /subsystem:console /out:Input/test.exe test.obj first.lib
)
# A PE section's zero-fill tail stays in its mapped image, outside static discovery.
"$py" -I -B - "$repo" "$work/Input/test.exe" <<'PY'
import struct, sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from pe2mac.lift_a64 import Disc64
p = Path(sys.argv[2])
before = Disc64(p)
before.discover()
b = bytearray(p.read_bytes())
pe = struct.unpack_from('<I', b, 60)[0]
sections = pe + 24 + struct.unpack_from('<H', b, pe + 20)[0]
i, (_, va, _, raw, _, _) = next((i, s) for i, s in enumerate(before.pe.secs) if s[5] & 0x20000000)
assert 0 < raw < 4096
struct.pack_into('<I', b, sections + 40*i + 8, 4096)
p.write_bytes(b)
after = Disc64(p)
after.discover()
assert after.in_code(va + raw - 1) and not after.in_code(va + raw)
assert after.pe.img[va+raw:va+4096] == bytes(4096 - raw)
assert set(after.insns) == set(before.insns)
PY
HOME="$work/Home" DAISY_TMP="$work/Build" DAISY_APPS="$work/Apps" DAISY_GAMES="$work/Data" \
    DAISY_ARCH=arm64 DAISY_FULL_ACCESS=0 DAISY_EXE=test.exe DAISY_TITLE=CacheProbe \
    DAISY_MAC64_CACHE="$work/snapshot" bash "$work/Resources/convert.sh" "$work/Input" > "$work/convert.log" || {
        tail -30 "$work/convert.log"
        exit 1
    }
rebuild() { "$py" -I -B tools/rebuild_mac64.py "$work/snapshot" "$@"; }
probe() {
    codesign --verify --deep --strict "$1"
    "$1/Contents/MacOS/CacheProbe" > "$work/launch.log" 2>&1 || { cat "$work/launch.log"; exit 1; }
    test "$(grep -c 'later.dll at .*DllMain ok' "$work/launch.log")" = 1
}
probe "$work/Apps/CacheProbe.app"
rebuild --check
rebuild --app "$work/Apps/CacheProbe.app" > "$work/rebuild.log"
app=$(sed -n 's/^Verified rebuilt app: //p' "$work/rebuild.log")
test -f "$app/Contents/Resources/GuestImages/m2.img"
probe "$app"
printf bad >> "$work/snapshot/Objects/src_m0.s.o"
if rebuild --check > "$work/failure" 2>&1; then exit 1; fi
grep -q 'Missing or changed object' "$work/failure"
echo 'PASS: file-backed discovery, deferred DLL, cache reuse, resource launch and corruption check'
