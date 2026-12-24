# In a browser (experimental)

**Experimental.** This lives on the `experimental/web` branch and is not part of a normal build. A 32-bit Windows game is translated ahead of time and compiled to WebAssembly, so it plays on a web page with nothing installed. The Simpsons: Hit & Run plays this way in Chrome on a Mac at 60 fps. No other game has been tried.

## Build and play

You need Emscripten (`brew install emscripten`), the Python of the DAISY app and your own copy of the game.

```sh
py=/Applications/DAISY.app/Contents/Resources/py/arm64/bin/python3
"$py" -I -B tools/build_web.py "/path/to/game/Game.exe" work/Web --auto --name "My Game"
python3 tools/serve_web.py work/Web/site --data "/path/to/game"
```

Open `http://localhost:8080/`, copy the game's files in, and press **Play**. Without `--data` the page asks for a zip or a folder instead. The files stay in the browser's private store for that address, and so do saves. **Remove game files** deletes both.

The page needs two headers that let it run threads, which `serve_web.py` sends and an ordinary file server does not. It answers only to your own computer.

Before you put a page online: `site` holds the game's translated program, which is the publisher's work as much as the EXE is.

## How it differs from the iPhone build

| Part | In a browser |
|---|---|
| Processor | The same translated C (`pe2mac/lift_a64.py`), compiled by Emscripten. `runtime/wasm/pinned.h` gives its macros their WebAssembly meaning |
| Memory | One 2 GB block, and a guest address is an address in it. The game's modules and heap are below 1 GB, Emscripten's own data above |
| Threads | Workers with shared memory. A thread cannot give up its processor, so `Sleep(0)` hands a released lock to the thread waiting for it (`runtime/k32_core.c`) |
| Direct3D 9 | WebGL 2 (`runtime/portable/d3d9_gl.c`). The shader translator writes GLSL there and Metal's language elsewhere, from the same code. Direct3D 8 goes through a d3d8to9 bridge, as on iOS |
| Windows and input | `runtime/portable/user32.c`, and the page's `page.js` for keys, the pointer and controllers |
| Sound | DirectSound mixes as usual, and an audio worklet plays it |
| Files | Emscripten's WASMFS over the browser's origin private file system |

`runtime/portable/host.h` stands in for the few Mac functions the shared runtime calls.

## Controls

Keyboard and mouse work as on a PC. A controller presses keys, the same ones as the touch controls of a [keyboard game on iOS](IOS.md). In full screen the game also gets Escape; hold it to leave.

## Limits

- 32-bit programs with Direct3D 8 or 9. No 64-bit programs and no Direct3D 11 or 12.
- No border colours for textures, and occlusion queries always say visible.
- Only the thread that made the device can draw. Others can load.
- No network and no video files played through Windows. Bink films in the game's own DLL work.
- Tested in desktop Chrome only. Phones and other browsers are untested.

## Finding a problem

**Save log** on the page has the runtime's messages, with a line on frame rate and time every five seconds. Switches go in the address: `http://localhost:8080/?PE2_TRACE=1`. `PE2_DRAWLOG_FRAME=600` lists every draw of frame 600, `PE2_SHOW_SHADERS=1` prints the GLSL, and `PE2_TRACE_NAT=*&PE2_TRACE_FRAMES=400,401` lists every Windows call in two frames.

A browser slows down a page that is out of sight, and the game pauses when its tab is hidden. Measure with the page in view.

`--node` builds the same program for Node, which has no graphics but starts in a second. It is the quick way to test the processor and the Windows functions.
