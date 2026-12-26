#!/bin/bash
# library.sh catalyst | <booted simulator UDID>: one app without a game takes two packages and runs each (tools/build_library.py).
# KEEP=folder keeps the build there, and uses it again.
# On a Mac the packages are unpacked and signed by a tool, because what a sandboxed Mac app writes is in quarantine and does
# not load. A simulator takes them as a phone does, but signs for nobody. Only a device checks a real certificate.
set -eu
cd "$(dirname "$0")"
where="${1:?catalyst or a simulator UDID}"; top="$(cd ../.. && pwd)"; py="${PYTHON:-/Applications/DAISY.app/Contents/Resources/py/arm64/bin/python3}"
if [ -n "${KEEP:-}" ]; then d="$KEEP"; mkdir -p "$d"; else d=$(mktemp -d); trap 'rm -r "$d"' EXIT; fi
sdk=iphonesimulator; [ "$where" = catalyst ] && sdk=maccatalyst
id=local.transplant.librarytest; ssl="${OPENSSL:-/opt/homebrew/opt/openssl@3/bin/openssl}"

# the signer, with a made-up identity of three certificates
s="$d/sign"; mkdir -p "$s"
clang -fobjc-arc -fmodules -DDAISY_SIGN_TEST -Wall -I"$top/runtime" -I"$top/ios" game_sign.m "$top"/ios/{game_import.m,zip_stream.m,zip_blocks.c} \
    -framework Foundation -framework Security -lz -lcompression -o "$s/game_sign"
if [ ! -f "$s/t.p12" ]; then (cd "$s"
    "$ssl" req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.pem -days 900 -subj "/O=Test/CN=Test Root"
    "$ssl" req -newkey rsa:2048 -nodes -keyout i.key -out i.csr -subj "/O=Test/CN=Test Issuer"
    "$ssl" x509 -req -in i.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 800 -extfile <(echo basicConstraints=critical,CA:TRUE) -out i.pem
    "$ssl" req -newkey rsa:2048 -nodes -keyout l.key -out l.csr -subj "/CN=Test Developer/OU=TESTTEAM01/O=Test"
    "$ssl" x509 -req -in l.csr -CA i.pem -CAkey i.key -CAcreateserial -days 300 -extfile <(printf 'extendedKeyUsage=critical,codeSigning\nkeyUsage=critical,digitalSignature\n') -out l.pem
    "$ssl" pkcs12 -export -legacy -inkey l.key -in l.pem -out t.p12 -passout pass:test
    for x in ca i; do "$ssl" x509 -in $x.pem -outform der -out $x.der; done) > "$s/log" 2>&1 || { cat "$s/log"; exit 1; }; fi

[ -d "$d/games" ] || bash library/games.sh "$d/games"
"$py" -I -B "$top/tools/build_library.py" app "$d/app-$sdk" --sdk "$sdk" --bundle-id "$id" > "$d/app.log" 2>&1 || { tail -40 "$d/app.log"; exit 1; }
app="$d/app-$sdk/Derived/Build/Products/Release-$sdk/Transplant.app"
package() {     # name, title, touch input
    "$py" -I -B "$top/tools/build_ios.py" "$d/games/$1" "$d/$sdk/$1" "$1.exe" --auto --name "${2// /}" --display-name "$2" --bundle-id "local.transplant.test.$1" \
        --touch-input "$3" --steam-appid 0 --sdk "$sdk" --device-family universal > "$d/$1.log" 2>&1 || { tail -40 "$d/$1.log"; exit 1; }
    rm -f "$d/$sdk/$2.transplant"; "$py" -I -B "$top/tools/build_library.py" game "$d/$sdk/$1" "$d/$sdk/$2.transplant"
    rm -rf "$d/signed/$1"; "$s/game_sign" "$s/t.p12" "$d/$sdk/$2.transplant" "$d/signed/$1" "$s/i.der" "$s/ca.der"
    codesign --verify -vv "$d/signed/$1/game.dylib"
    ! xcrun nm -mu "$d/signed/$1/game.dylib" | grep -E '_(daisy|pe2|a64)_'          # it must need nothing of the app
}
package paddle "Paddle Test" xinput; package meteor "Meteor Test" keyboard

sim() { xcrun simctl "$1" "$where" "${@:2}"; }
if [ "$sdk" = maccatalyst ]; then
    data="$HOME/Library/Containers/$id/Data"; ready="$app/Contents/Resources/TestGames"; rm -rf "$ready"; mkdir -p "$ready"
    for g in paddle:Paddle meteor:Meteor; do "$s/game_sign" - "$d/$sdk/${g#*:} Test.transplant" "$ready/${g%%:*}"; done
else
    sim install "$app"; data=$(sim get_app_container "$id" data); mkdir -p "$data/Documents"; cp "$d/$sdk"/*.transplant "$data/Documents/"
fi
log="$data/Documents/DAISY Logs/Current.log"
for g in "paddle:this is Paddle Test" "meteor:this is Meteor Test"; do
    rm -f "$log"; pid=
    if [ "$sdk" = maccatalyst ]; then PE2_PLAY=1 PE2_PACKAGES="$ready" PE2_GAME="local.transplant.test.${g%%:*}" "$app/Contents/MacOS/Transplant" >/dev/null 2>&1 & pid=$!
    else SIMCTL_CHILD_PE2_PLAY=1 SIMCTL_CHILD_PE2_ADD=1 SIMCTL_CHILD_PE2_GAME="local.transplant.test.${g%%:*}" sim launch "$id" >/dev/null; fi
    for _ in $(seq 200); do grep -q "60 frames drawn\|FAILED" "$log" 2>/dev/null && break; sleep .1; done
    if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; else sim terminate "$id" || true; fi
    if ! grep -qF "${g#*:}" "$log" || ! grep -q "60 frames drawn" "$log" || grep -q FAILED "$log"; then echo "FAILED: $g"; cut -c1-300 "$log"; exit 1; fi
done
[ "$sdk" = maccatalyst ] || sim uninstall "$id"
echo "library: passed on $where"
