# Code made at run time (experimental)

Branch `experimental/jit`. Transplant translates a program's code ahead of time. This branch adds an engine for the code that cannot be: machine code a program writes, or unpacks, while it runs. It is off unless the build asks for it. Builds without it contain none of it, and upstream DAISY does not accept run-time code (its CONTRIBUTING.md), so this work stays here.

```bash
DAISY_JIT=1 python3 -I tools/daisy64.py <folder> <program.exe> <name> --arch arm64     # a Mac app
DAISY_JIT=1 python3 -I -B tools/build_ios.py <folder> <project> <program.exe> ...      # an iPhone or iPad app, 64-bit programs
tests/jit/run.sh
tests/jit/debugger.sh
```

| Variable, at launch | Effect |
|---|---|
| `W64_JIT=interp` | Interpret everything, as on a device that allows no executable memory |
| `W64_JITSTAT=1` | Print how many blocks were made when the program ends |
| `W64_JITKB=1024` | Memory for compiled code, in KB. A small one is for tests |

## How it works

| File | Part |
|---|---|
| `w64/jit.c` | Which memory holds code, the blocks made from it, and running them |
| `w64/jit_x86.c` | Takes an instruction apart, and runs one in C (`jit_step`) |
| `w64/jit_a64.c` | Makes arm64 code of a run of instructions, with `jit_step` for the less frequent ones |
| `w64/jit_mem.c` | Executable memory on each system |

- **Coming here.** Translated blocks keep running as before. The dispatcher (`a64_next` in `w64/a64glue.c`) calls `w64_jit_run` for an address with no translated block, if the program made that memory executable or it is in a library's own code section. Made code can call translated functions and Windows functions, and return to them.
- **Speed.** The program's registers and flags stay in arm64 registers from block to block. Flags are worked out only where something reads them. A jump to a known address is tied to its block the first time; returns and indirect jumps find theirs in a table.
- **Code that changes.** A block starts by comparing the program's bytes with those it was made from. If they differ it leads to a block made from the new ones.
- **Translated code that changes.** A program can write over its own functions, as a hook does. When it makes such a page writable, the page is copied. From then on each translated block compares its bytes with the copy, and new code runs here instead. This is a check of one flag at the start of each translated block, and only in builds with `DAISY_JIT=1`: translate again when you turn it on.
- **Room.** 120 MB of compiled code, 32 MB on iOS. When it is full it is emptied and used again, once every thread has left it.
- **Errors.** A memory fault or a division error in made code becomes a Windows exception with the registers of that instruction, and a handler can mend it and go on. Flags that nothing reads may be old ones there. The stack walker treats made code without an unwind table as a leaf function, as Windows does. An instruction with no answer stops the program with exit 77 and prints its bytes.

## Executable memory

Every system uses the same method: one piece of memory at two addresses, one that runs and one that is written.

| | Compiled | Interpreted |
|---|---|---|
| macOS on Apple silicon | Works, also in the App Sandbox. The hardened runtime needs the entitlement `com.apple.security.cs.allow-unsigned-executable-memory` | Works |
| iOS, iPadOS | Needs a debugger once per launch. Built and tested against a stand-in debugger on a Mac, **not yet run on a device** | Always there. Needs no permission |

### On an iPhone or iPad

iOS gives an app executable memory only after a debugger has attached. [StikDebug](https://github.com/StikDebug/StikDebug) does that on the device. The app must be signed for development (`get-task-allow`), as sideloaded apps are.

1. Install and pair StikDebug.
2. Open the game's app. If StikDebug is installed, the launcher shows **Turn on JIT**. Tap it, and come back when StikDebug is done. The button goes away when the memory is ready.
3. Play. The log says `w64: jit: ready to compile code the program makes`, or that it will be interpreted.

In [LiveContainer](https://livecontainer.github.io/docs/guides/jit-support) use its own setting instead: turn on "Launch with JIT" for the app, and give it the script `universal.js` on iOS 26 and later.

The launcher opens `stikdebug://enable-jit?bundle-id=...&pid=...`. From iOS 26, on processors with a Trusted Execution Monitor, attaching is not enough and it adds `script-name=universal.js`. The app then asks for its memory with the breakpoint `brk #0xf00d`: `x16` is 1 to prepare memory (`x0` address or 0, `x1` size, the answer in `x0`) and 0 to let the debugger go. This is written from [StikDebug's description](https://raw.githubusercontent.com/StikDebug/StikJIT/main/INTEGRATION.md); none of its code is here. The app takes iOS 26 on an A15 or M2 and later, and iOS 27 on anything, to have the monitor. If nobody answers, code is interpreted.

Not known yet: whether an A20 with iOS 27.3 allows the second, writable view of memory a debugger prepared, and how long preparing 32 MB takes.

## What is missing

- **Instructions.** x87, AVX, MMX, SSE4.2 text and crc32. SSE to SSE4.1 is there except `mpsadbw`, `phminposuw`, `dppd`, `psign` and the saturating horizontal ones.
- **A block that changes an instruction further on in itself**, without a jump in between, runs the old one.
- **Another thread's registers**, asked for while it runs made code, are those from when it entered.
- 32-bit programs, and `--arch x86_64`.

## Test

`tests/jit/jit64.c` writes about 100,000 pieces of code and runs them, once as a Windows program through this engine and once as an Intel Mac program under Rosetta. The results must be the same compiled, interpreted, and compiled with 1 MB of memory that is emptied again and again. It covers single instructions, runs of them with jumps, rewritten and hooked functions of the program's own file, six threads that write code at once, calls in both directions, memory made executable later, and exceptions. `SEED=` gives other values. Three results follow Intel's manual where Rosetta does not: the flags of `cmpxchg` other than zero, the flags of `ptest` other than zero and carry, and `movsxd` without REX.W. The test leaves those out.

`tests/jit/debugger.sh` runs the iPhone's half of `w64/jit_mem.c` on a Mac with lldb in StikDebug's place, and without any debugger.
