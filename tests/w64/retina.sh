#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp="$(mktemp -d)"
trap 'rm -f "$tmp/retina" && rmdir "$tmp"' EXIT
clang -I w64 -I runtime/arm64 -framework Cocoa -framework CoreGraphics tests/w64/retina.m -o "$tmp/retina"
W64_RETINA=0 "$tmp/retina"
W64_RETINA=1 "$tmp/retina"
W64_SCALE=1.5 "$tmp/retina"
