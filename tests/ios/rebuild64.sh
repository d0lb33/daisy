#!/bin/bash
# tools/rebuild_ios64.py on the bundled Counter demo: a runtime change keeps the translated objects, a changed module
# replaces only its own, a missing DLL is added, and a changed CPU header is refused. Works in a copy of the checkout. PYTHON needs 3.11+ and Capstone.
set -euo pipefail
cd "$(dirname "$0")/../.."
py="${PYTHON:-/Applications/DAISY.app/Contents/Resources/py/arm64/bin/python3}"
t="$(cd "$(mktemp -d)" && pwd -P)"; trap 'rm -rf "$t"' EXIT
mkdir "$t/repo" "$t/new"; { git ls-files; git ls-files -o --exclude-standard; } | tar -cf - -T - | tar -xf - -C "$t/repo"
cp -R tests/ipados64/demo/data "$t/game"
cd "$t/repo"; out="$t/out"; name=counter64.exe
run() { if ! "$@" > "$t/log" 2>&1; then tail -30 "$t/log" | cut -c1-300; echo "FAILED: $*"; exit 1; fi; }
rebuild() { run "$py" -I -B tools/rebuild_ios64.py "$out" "$@"; }
exe() { unzip -p "$1" 'Payload/*.app/Counter64' > "$t/exe"; }
objects() { (cd "$out/obj64_iphoneos" && stat -f '%i %m %N' lift_*.o); }

run "$py" -I -B tools/build_ios.py "$t/game" "$out" $name --auto --name Counter64 --sdk iphoneos --device-family universal --external-data --ipa "$t/1.ipa"
rebuild record; before="$(objects)"

perl -pi -e 's/fprintf\(stderr, "VA /fprintf(stderr, "rebuilt runtime /' w64/k32.c
rebuild build --ipa "$t/2.ipa" --build-number 7
exe "$t/1.ipa"; ! grep -aq "rebuilt runtime" "$t/exe"; exe "$t/2.ipa"; grep -aq "rebuilt runtime" "$t/exe"
[[ "$(objects)" = "$before" ]]; unzip -p "$t/2.ipa" 'Payload/*.app/Info.plist' > "$t/i.plist"; [[ "$(plutil -extract CFBundleVersion raw "$t/i.plist")" = 7 ]]
echo "runtime change: in the app, translated objects untouched"

"$py" - "$t/game/$name" "$t/new/$name" <<'P'
import sys
b = open(sys.argv[1], 'rb').read(); old, new = (s.encode('utf-16le') for s in ('DAISY', 'DAIS2'))
old, new = (old, new) if old in b else (b'DAISY', b'DAIS2'); assert old in b; open(sys.argv[2], 'wb').write(b.replace(old, new))
P
cp "$t/new/$name" "$t/game/$name"
rebuild module $name "$t/new/$name" "$t/game" --ipa "$t/3.ipa"
"$py" -c "import sys; b = open(sys.argv[1], 'rb').read(); sys.exit(not (b'DAIS2' in b or 'DAIS2'.encode('utf-16le') in b))" "$out/src64/m0.img"
exe "$t/3.ipa"; "$py" -c "import sys; b = open(sys.argv[1], 'rb').read(); sys.exit(not (b'DAIS2' in b or 'DAIS2'.encode('utf-16le') in b))" "$t/exe"
unzip -p "$t/3.ipa" 'Payload/*.app/GameFiles.plist' > "$t/m.plist"; "$py" -I -B tools/game_data.py check "$t/m.plist" "$t/game" > /dev/null
echo "changed module: only its objects replaced, manifest renewed"

mkdir "$t/game/Plugins"; before="$(objects)"
"$py" tests/ios/tiny_dll.py "$t/game/Plugins/one.dll"; "$py" tests/ios/tiny_dll.py "$t/game/Plugins/two.dll" one.dll
if "$py" -I -B tools/rebuild_ios64.py "$out" add "$t/game/Plugins/two.dll" "$t/game" > "$t/log" 2>&1; then echo "FAILED: two.dll was added without one.dll"; exit 1; fi
grep -q "needs one.dll" "$t/log"
rebuild add "$t/game/Plugins/one.dll" "$t/game"
rebuild add "$t/game/Plugins/two.dll" "$t/game" --ipa "$t/4.ipa"
[[ "$(objects)" = "$before" ]]
grep -q 'app_mods\[\] = {&m1_mod, &m2_mod, &m0_mod, 0}' "$out/src64/mods.c"
exe "$t/4.ipa"; [[ "$(nm "$t/exe" 2>/dev/null | grep -c '_m[012]_mod$' || true)" = 3 ]] || { nm "$t/4.ipa.symbols"/*.dSYM/Contents/Resources/DWARF/* | grep -c '_m[012]_mod$' | grep -qx 3; }
unzip -p "$t/4.ipa" 'Payload/*.app/GameFiles.plist' > "$t/m.plist"
"$py" -c "import plistlib, sys; print(sorted(f['path'] for f in plistlib.load(open(sys.argv[1], 'rb'))['files'] if f['code']))" "$t/m.plist" | grep -qxF "['Plugins/one.dll', 'Plugins/two.dll', 'counter64.exe']"
echo "added DLLs: loaded in the right order, other objects untouched"

echo "/* changed */" >> runtime/arm64/x86cpu.h
if "$py" -I -B tools/rebuild_ios64.py "$out" build > "$t/log" 2>&1; then echo "FAILED: a changed CPU header was accepted"; exit 1; fi
grep -q "header of translated code changed" "$t/log"
echo "changed CPU header: refused"
echo "rebuild64: passed"
