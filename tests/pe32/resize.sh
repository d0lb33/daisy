#!/bin/bash
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
clang -arch arm64 -O2 -fblocks -Wl,-dead_strip -framework Cocoa -framework Metal -framework QuartzCore resize.m -o "$d/resize"
"$d/resize"
