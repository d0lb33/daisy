#!/bin/bash
# Build Transplant.app, the Mac app that sets up and builds games with this checkout's tools.
#   app/transplant/build.sh [--test] [output folder]      default: build/
#   --test: an app that takes pictures of its own window (Snapshot.swift) and quits
# The app runs tools/port_setup.py from this checkout, so keep the checkout where it is.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; root="$(cd "$here/../.." && pwd)"
test=(); if [ "${1:-}" = --test ]; then shift; test=("$here/Snapshot.swift" -D SNAPSHOT); fi
out="${1:-$root/build}"; app="$out/Transplant.app"
rm -rf "$app"; mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
xcrun --sdk macosx swiftc -O -swift-version 5 -parse-as-library -target arm64-apple-macos14.0 \
    "$here/App.swift" "$here/Port.swift" ${test[@]+"${test[@]}"} -o "$app/Contents/MacOS/Transplant"
plist="$app/Contents/Info.plist"
plutil -create xml1 "$plist"
put() { plutil -insert "$1" "-$2" "$3" "$plist"; }
put CFBundleIdentifier string local.daisy.transplant
put CFBundleName string Transplant
put CFBundleExecutable string Transplant
put CFBundlePackageType string APPL
put CFBundleShortVersionString string 0.1
put CFBundleVersion string 1
put LSMinimumSystemVersion string 14.0
put NSHighResolutionCapable bool YES
put TransplantCheckout string "$root"
put CFBundleDocumentTypes json '[{"CFBundleTypeName":"Game folder","CFBundleTypeRole":"Viewer","LSHandlerRank":"None","LSItemContentTypes":["public.folder"]}]'
codesign --force --sign - "$app" 2>/dev/null
echo "Built $app"
