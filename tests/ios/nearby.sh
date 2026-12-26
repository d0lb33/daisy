#!/bin/bash
# Pairing and sending between the Mac's code (app/transplant/Nearby.swift) and the device's (ios/Nearby.m), as two commands on
# this Mac over 127.0.0.1. Finding each other with Bonjour and peer-to-peer Wi-Fi need the apps and a device.
set -eu
cd "$(dirname "$0")"; top="$(cd ../.. && pwd)"
d=$(mktemp -d); pid=; trap 'if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || true; fi; rm -r "$d"' EXIT
clang -fobjc-arc -fmodules -Wall -Wextra -Werror -DDAISY_NEARBY_TEST nearby.m "$top/ios/Nearby.m" -framework Foundation -framework Network -framework Security -o "$d/device" &
swiftc -O -swift-version 5 -target arm64-apple-macos14.0 -parse-as-library "$top/app/transplant/Nearby.swift" nearby_mac.swift -o "$d/mac" & wait %1; wait %2
export DAISY_NEARBY_TEST_DIR="$d/in" TRANSPLANT_DEVICES="$d/devices.plist"; mkdir "$d/in"
fail() { echo "FAILED: $1"; cat "$d/log"; exit 1; }
port() { sed -n "s/.*$1._tcp on port \([0-9]*\)/\1/p" "$d/log" | tail -1; }
device() { "$d/device" > "$d/log" 2>&1 & pid=$!; for _ in $(seq 50); do [ -n "$(port _transplant-pair)" ] && return; sleep .1; done; fail "no listener"; }

DAISY_NEARBY_TEST_NO=1 device
if "$d/mac" pair "$(port _transplant-pair)" > "$d/out"; then fail "paired although the device said no"; fi
[ ! -e "$TRANSPLANT_DEVICES" ] || fail "kept a device that said no"
kill "$pid"; wait "$pid" 2>/dev/null || true

device
if "$d/mac" pair "$(port _transplant-pair)" no > "$d/out"; then fail "paired although the Mac said no"; fi
sleep .3; [ -z "$(port _transplant)" ] || fail "open to a Mac that said no"
"$d/mac" pair "$(port _transplant-pair)" > "$d/out" || fail "$(cat "$d/out")"
[ "$(sed -n 's/^number //p' "$d/out")" = "$(sed -n 's/^number \([0-9]*\) .*/\1/p' "$d/log" | tail -1)" ] || fail "the numbers differ"
[ "$(stat -f %Lp "$TRANSPLANT_DEVICES")" = 600 ] || fail "others can read the key"
for _ in $(seq 50); do [ -n "$(port _transplant)" ] && break; sleep .1; done
to=$(port _transplant); [ -n "$to" ] || fail "not open after pairing"

if "$d/mac" wrong "$to" > "$d/out"; then fail "a wrong key got in"; fi
dd if=/dev/urandom of="$d/Game.transplant" bs=1m count=3 2>/dev/null; dd if=/dev/urandom of="$d/Files.zip" bs=1m count=300 2>/dev/null
"$d/mac" send "$to" game "$d/Game.transplant" test.game > "$d/out" || fail "$(cat "$d/out")"
cmp "$d/Game.transplant" "$d/in/got-Game.transplant"
"$d/mac" send "$to" files "$d/Files.zip" test.game 120000000 > "$d/out"; grep -q "stopped" "$d/out" || fail "it did not stop"
sleep .5
"$d/mac" send "$to" files "$d/Files.zip" test.game > "$d/out" || fail "$(cat "$d/out")"
[ "$(sed -n 's/^from //p' "$d/out")" -gt 50000000 ] || fail "it began again from $(cat "$d/out")"
cmp "$d/Files.zip" "$d/in/got-Files.zip"; cat "$d/out"
"$d/mac" send "$to" files "$d/Files.zip" test.already > "$d/out" || fail "$(cat "$d/out")"; grep -q "from 314572800" "$d/out" || fail "sent what is there already"
if "$d/mac" send "$to" files "$d/Files.zip" test.refused > "$d/out"; then fail "took a refused one"; fi; grep -q "Not this one" "$d/out" || fail "no reason given"
sum=$(printf '0%.0s' $(seq 64)); echo hello > "$d/part"
bad() { if "$d/mac" raw "$to" "$1" > "$d/out"; then fail "answered $1: $(cat "$d/out")"; fi; }
bad '{"op":"put","kind":"game","name":"../../x.transplant","size":5,"sha256":"'$sum'","game":"g"}'
bad '{"op":"put","kind":"game","name":".x.transplant","size":5,"sha256":"'$sum'","game":"g"}'
bad '{"op":"put","kind":"game","name":"x.dylib","size":5,"sha256":"'$sum'","game":"g"}'
bad '{"op":"put","kind":"game","name":"x.transplant","size":5,"sha256":"../../../x","game":"g"}'
bad '{"op":"put","kind":"game","name":"x.transplant","size":-5,"sha256":"'$sum'","game":"g"}'
if "$d/mac" raw "$to" '{"op":"put","kind":"game","name":"x.transplant","size":9000000000000000,"sha256":"'$sum'","game":"g"}' > "$d/out"; then fail "took more than fits"; fi; grep -q "not enough room" "$d/out" || fail "$(cat "$d/out")"
dd if=/dev/urandom of="$d/in/$(shasum -a 256 "$d/Game.transplant" | cut -d' ' -f1).part" bs=1m count=1 2>/dev/null       # a part that is not this file's
if "$d/mac" send "$to" game "$d/Game.transplant" test.game > "$d/out"; then fail "took a damaged file"; fi; grep -q damaged "$d/out" || fail "$(cat "$d/out")"
"$d/mac" send "$to" game "$d/Game.transplant" test.game > "$d/out" || fail "$(cat "$d/out")"
! ls "$d/in" | grep part || fail "parts are left"
kill -0 "$pid" || fail "the device's side ended"
echo "nearby: passed"
