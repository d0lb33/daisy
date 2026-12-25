#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for variant in pinned standard-signs stored; do
    flags=(-O2)
    if [[ $variant == standard-signs ]]; then flags+=(-DPE2_GUEST_STANDARD_SIGNS=1); fi
    if [[ $variant == stored ]];then flags+=(-DA64_STORED -fsanitize=address,undefined -fno-sanitize-recover=all);fi
    xcrun clang -arch arm64 -Iruntime "${flags[@]}" tests/pe32/test-slot-dispatch.c -o "$tmp/test"
    echo "$variant registers"
    "$tmp/test"
done
