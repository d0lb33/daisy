#!/bin/bash
# The protocol by which an iPhone app gets executable memory from StikDebug (docs/JIT.md), with lldb in StikDebug's place.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); W=${1:-$R/build/jit-debugger}; mkdir -p "$W"
clang -DDAISY_JIT -DRESULT="\"$W/result.txt\"" -Wno-everything -I"$R" -I"$R/w64" -I"$R/runtime/arm64" -o "$W/app" "$R/tests/jit/debugger.c"
check() { if [ "$(cat "$W/result.txt")" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1: $(cat "$W/result.txt")"; exit 1; fi; }
rm -f "$W/result.txt"; "$W/app"; check "alone: no executable memory, and a breakpoint nobody answers does no harm" "none 0"
rm -f "$W/result.txt"; lldb --no-lldbinit --batch -o "command script import $R/tests/jit/debugger.py" "$W/app" | grep '^debugger\|stopped' || true
sleep 0.5; check "with a debugger: code runs, also after it has left" "41 42 "
