# On Android (experimental)

**Experimental.** This lives on the `experimental/android` branch and is not part of a normal build. A Windows game, 32-bit or 64-bit, is translated ahead of time to native ARM64 code and packed in an APK. Three games have run this way in Android's emulator: The Simpsons: Hit & Run plays its films and first level, L.A. Noire reaches its first case and can be driven around the city, and Lawn Mowing Simulator (64-bit Unity, Direct3D 11) mows a lawn in Free Mow. Nothing has been measured on a phone yet.

## Build and play

You need Android Studio, which brings the SDK and Java, an NDK (r27 or newer, from Android Studio's SDK Manager), the Python of the DAISY app and your own copy of the game.

```sh
py=/Applications/DAISY.app/Contents/Resources/py/arm64/bin/python3
"$py" -I -B tools/build_android.py "/path/to/game/Game.exe" work/Android --auto --name "My Game"
~/Library/Android/sdk/platform-tools/adb install -r work/Android/MyGame.apk
```

Open the app and choose a zip of the game's folder. It is unpacked once into the app's own storage. A zip made for iPhone with `game_data.py` keeps its large files in Apple's compression, so make an ordinary one. Instead of a zip you can open the app once and then copy the folder yourself:

```sh
adb push "/path/to/game/." /sdcard/Android/data/app.transplant.game/files/game/data/
```

Removing the app removes the game's files and saves. The package name is `app.transplant.` and the program's name, or what `--package` says. Keep it and the app updates in place.

| Option | Meaning |
|---|---|
| `--touch-input xinput`, `dinput`, `keyboard` | What the touch controls and a real controller are to the game, as in the iPhone build |
| `--touch-menu-escape` | Start presses Escape too |
| `--build-number N` | A higher one installs over a lower one |
| `--shell` | A program for `adb shell`, with no app and no screen |

| `--args=-one,-two` | Arguments for a 64-bit game, separated by commas |
| `--shaders shaders.spk` | The shaders of a 64-bit Direct3D 11 game (below) |
| `--translated SRC64` | The `src64` folder of an iPhone project of the same game, instead of translating again. It is only read |
| `--offline` | A 64-bit game gets no network |

The APK is signed with this computer's debug key. It holds the game's translated program, which is the publisher's work as much as the EXE is, so do not publish it.

## A 64-bit game with Direct3D 11

Its shaders are turned into Vulkan's form on the Mac, before the APK is built. Collect their bytecode as for iPhone (`tools/unity_shaders.py` for a Unity game), then:

```sh
python3 tools/build_vulkan_lib.py work/Dxbc work/shaders
"$py" -I -B tools/build_android.py "/path/to/game/Game.exe" work/Android --auto --name "My Game" \
    --shaders work/shaders/shaders.spk --args=-force-d3d11,-screen-width,1280,-screen-height,720
```

This needs `glslangValidator` and `spirv-opt` (`brew install glslang spirv-tools`). Only new shaders are converted the next time. The first build of a large game can take half an hour or more; after that a change in the runtime takes seconds.

A shader the library does not have is written to `learned/` in the game's data folder, and what it draws is left out. Add those files to the bytecode folder and build the library again. The first visit to a scene is slow while the phone builds its pipelines. They are kept in `pipelines-*.bin` for the next start.

## How it differs from the iPhone build

| Part | On Android |
|---|---|
| Processor | The same translated C and the same registers (`runtime/arm64/pinned.h`), compiled by the NDK for ARMv8.2, which phones have had since about 2018. Without the A15's FPCR.AH mode, results that are not a number are put right in code |
| Memory | A Mac maps the program's image a second time inside the 4 GB guest window. Android cannot, so a small library (`runtime/android/boot.c`) reserves the window and has the system load `libgame.so` inside it, at `PE2_HOSTALIAS` |
| Threads | `Sleep(0)` hands a released lock to the thread waiting for it, as in the browser build (`runtime/k32_core.c`). Without this Hit & Run's loading thread hardly runs |
| Direct3D 9 | OpenGL ES 3 (`runtime/portable/d3d9_gl.c`), shared with the browser build. Any thread may draw: the context passes from one to the next, because OpenGL gives it to one thread at a time. DXT textures are unpacked in memory where the graphics chip cannot read them. Direct3D 8 goes through a d3d8to9 bridge, as on iOS |
| 64-bit programs | The iPhone's engine (`w64/`) with `runtime/android/host64.c` and `runtime/portable/host64.h` for what it asks of Apple. Windows and input are in `runtime/portable64/user64.c` |
| Direct3D 11 | Vulkan 1.1 (`runtime/portable64/d3d11.c`). State and COM objects are shared with the Metal renderer (`w64/d3d11_state.h`, `w64/d3d11_com.h`) |
| Geometry shaders | Few phones have them, so they are merged into the vertex shader when the library is built (`pe2mac/dxbc_glsl.py`). Two kinds are done: a triangle passed on, also to a chosen slice, and a point turned into a strip of fixed length, such as grass |
| Windows and input | `runtime/portable/user32.c`, shared with the browser build |
| App, screen, sound, log | `runtime/android/android_host.c` and `runtime/android/java`. Sound goes to AAudio |

`runtime/portable/host.h` stands in for the few Mac functions the shared runtime calls. The library works with 4 KB and 16 KB memory pages.

## Controls

A stick appears where a finger rests, left or right. The **•••** button hides the controls, opens the keyboard, presses Escape and quits. A touch between the controls is the mouse: tap to click, two fingers for the right button. Real controllers, keyboards and mice work, and Back is Escape.

When the app is out of sight the game and its sound wait.

## Limits

- 32-bit programs with Direct3D 8 or 9, and 64-bit programs with Direct3D 11. No Direct3D 10 or 12.
- Direct3D 11 has no tessellation, and other kinds of geometry shader are left out. Many phones with Mali graphics cannot read the BC textures PC games use. The log says `no BC textures` there, and the game will not look right.
- The game's files are always unpacked. Playing from the zip, mods, the layout editor and the performance display are iPhone features for now.
- No border colours for textures, and occlusion queries always say visible. Shaders are compiled when a scene first needs them, which can hold a frame up.
- No network check, and no video files played through Windows. Bink films in the game's own DLL work.

## Finding a problem

The log is `files/game/logs/Current.log` in the app's folder, and the run before it is `Previous.log`. It has a line on frame rate and time every five seconds and a report after a crash. `adb logcat -s transplant` shows it live. A Unity game moves its output to its own `Player.log` under `files/game/data/AppData` soon after it starts, so `Current.log` stops early. Switches go in the start command:

```sh
adb shell am start -n app.transplant.game/app.transplant.Game --ez play true --es switches "'PE2_TRACE_D3D=1 PE2_GL_CHECK=1'"
```

`PE2_GL_CHECK=1` names each draw OpenGL refuses. The others are the same as in [the browser build](WEB.md). For a 64-bit program `W64_MISSING=1` names the Windows functions it asks for and does not get, and `W64_EXC=1` its exceptions. `OUT/lib/libgame.so` keeps the symbols of the last build: give its addresses to the NDK's `llvm-symbolizer`.

The emulator shows whether a game works, not how fast a phone runs it: with thousands of draws in a frame most of the time goes to the emulator itself. A large game needs a virtual device with a large disk (`disk.dataPartition.size` in its `config.ini`). `ANDROID_SERIAL=emulator-5554 python3 -B -m unittest discover -s tests/ios -p test_android.py` runs a small Windows program there.
