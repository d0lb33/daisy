#!/bin/bash
# The run-time code engine (w64/jit.c, docs/JIT.md): a Windows program that writes its own code must print what the same
# source prints as an Intel Mac program under Rosetta. Compiled and interpreted, on a Mac with Apple silicon.
#   run.sh [work dir]     PYTHON: a Python with Capstone; SEED: other random values
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); W=${1:-$R/build/jit}; mkdir -p "$W/pe" "$W/sys"; PY=${PYTHON:-python3}; L=${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}
def() { printf 'LIBRARY %s\nEXPORTS\n' "$2" > "$W/$1.def"; shift 2; printf '%s\n' "$@" >> "$W/$n.def"; "$L/llvm-dlltool" -m i386:x86-64 -d "$W/$n.def" -l "$W/$n.lib"; }
n=crt; def crt msvcrt.dll printf memcpy memset __C_specific_handler
n=k32; def k32 kernel32.dll VirtualAlloc VirtualProtect FlushInstructionCache GetTickCount CreateThread WaitForSingleObject ExitProcess GetEnvironmentVariableA
"$L/clang" -target x86_64-pc-windows-msvc -O2 -fno-stack-protector -fno-builtin -Wno-everything ${SEED:+-DSEED=${SEED}ull} -c "$R/tests/jit/jit64.c" -o "$W/jit64.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /subsystem:console /entry:mainCRTStartup /out:"$W/pe/jit64.exe" "$W/jit64.obj" "$W/crt.lib" "$W/k32.lib"
clang -arch x86_64 -O1 -DHOST -Wno-everything ${SEED:+-DSEED=${SEED}ull} -o "$W/host" "$R/tests/jit/jit64.c"
DAISY_JIT=1 DAISY_SYS="$W/sys" DAISY_OUT="$W/app" "$PY" -I "$R/tools/daisy64.py" "$W/pe" jit64.exe "$(basename "$W")" --arch arm64 > "$W/build.log" 2>&1 || { tail -20 "$W/build.log"; exit 1; }
one() {   # $1: native, interp, or small (native with little memory, which is emptied again and again)
    kb=; [ $1 = small ] && kb=1024
    ok=1; (cd "$W/app" && W64_NOALERT=1 W64_JIT=$1 W64_JITKB=$kb W64_JITSTAT=1 perl -e 'alarm 20; exec @ARGV' ./bin) > "$W/$1.txt" 2> "$W/$1.err" || { echo "FAIL $1 stopped"; ok=0; }
    grep -h 'w64: jit' "$W/$1.err" || true; grep '^#' "$W/$1.txt" || true
    if diff <(grep -v '^#' "$W/host.txt") <(grep -v '^#' "$W/$1.txt"); then echo "ok   $1: $(grep -vc '^#' "$W/$1.txt") lines as on x86-64"; else echo "FAIL $1"; ok=0; fi
    [ $ok = 1 ]
}
"$W/host" > "$W/host.txt"; bad=0
for m in native interp small; do one $m > "$W/$m.log" & done
for j in $(jobs -p); do wait $j || bad=1; done
cat "$W"/{native,interp,small}.log
exit $bad
