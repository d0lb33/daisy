#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -f "$tmp/probe"; rmdir "$tmp"' EXIT
xcrun --sdk iphonesimulator clang -target arm64-apple-ios18.0-simulator \
    -fobjc-arc -framework UIKit -framework Foundation -framework QuartzCore -framework CoreGraphics \
    -Wall -Werror touch_ui.m -o "$tmp/probe"
xcrun simctl spawn "${1:-booted}" "$tmp/probe"
