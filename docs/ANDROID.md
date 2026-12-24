# On Android (experimental)

**Experimental.** This lives on the `experimental/android` branch and is not part of a normal build. A 32-bit Windows game is translated ahead of time to native ARM64 code and packed in an APK. Two games have run this way in Android's emulator: The Simpsons: Hit & Run plays its films and first level, and L.A. Noire reaches its first case and can be driven around the city. Nothing has been measured on a phone yet.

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

The APK is signed with this computer's debug key. It holds the game's translated program, which is the publisher's work as much as the EXE is, so do not publish it.

## How it differs from the iPhone build

| Part | On Android |
|---|---|
| Processor | The same translated C and the same registers (`runtime/arm64/pinned.h`), compiled by the NDK for ARMv8.2, which phones have had since about 2018. Without the A15's FPCR.AH mode, results that are not a number are put right in code |
| Memory | A Mac maps the program's image a second time inside the 4 GB guest window. Android cannot, so a small library (`runtime/android/boot.c`) reserves the window and has the system load `libgame.so` inside it, at `PE2_HOSTALIAS` |
| Threads | `Sleep(0)` hands a released lock to the thread waiting for it, as in the browser build (`runtime/k32_core.c`). Without this Hit & Run's loading thread hardly runs |
| Direct3D 9 | OpenGL ES 3 (`runtime/portable/d3d9_gl.c`), shared with the browser build. Any thread may draw: the context passes from one to the next, because OpenGL gives it to one thread at a time. DXT textures are unpacked in memory where the graphics chip cannot read them. Direct3D 8 goes through a d3d8to9 bridge, as on iOS |
| Windows and input | `runtime/portable/user32.c`, shared with the browser build |
| App, screen, sound, log | `runtime/android/android_host.c` and `runtime/android/java`. Sound goes to AAudio |

`runtime/portable/host.h` stands in for the few Mac functions the shared runtime calls. The library works with 4 KB and 16 KB memory pages.

## Controls

A stick appears where a finger rests, left or right. The **•••** button hides the controls, opens the keyboard, presses Escape and quits. A touch between the controls is the mouse: tap to click, two fingers for the right button. Real controllers, keyboards and mice work, and Back is Escape.

When the app is out of sight the game and its sound wait.

## Limits

- 32-bit programs with Direct3D 8 or 9. No 64-bit programs and no Direct3D 10 to 12: those need a Vulkan renderer.
- The game's files are always unpacked. Playing from the zip, mods, the layout editor and the performance display are iPhone features for now.
- No border colours for textures, and occlusion queries always say visible. Shaders are compiled when a scene first needs them, which can hold a frame up.
- No network check, and no video files played through Windows. Bink films in the game's own DLL work.

## Finding a problem

The log is `files/game/logs/Current.log` in the app's folder, and the run before it is `Previous.log`. It has a line on frame rate and time every five seconds and a report after a crash. `adb logcat -s transplant` shows it live. Switches go in the start command:

```sh
adb shell am start -n app.transplant.game/app.transplant.Game --ez play true --es switches "'PE2_TRACE_D3D=1 PE2_GL_CHECK=1'"
```

`PE2_GL_CHECK=1` names each draw OpenGL refuses. The others are the same as in [the browser build](WEB.md). `OUT/lib/libgame.so` keeps the symbols of the last build: give its addresses to the NDK's `llvm-symbolizer`.

The emulator shows whether a game works, not how fast a phone runs it: with thousands of draws in a frame most of the time goes to the emulator itself. A large game needs a virtual device with a large disk (`disk.dataPartition.size` in its `config.ini`). `ANDROID_SERIAL=emulator-5554 python3 -B -m unittest discover -s tests/ios -p test_android.py` runs a small Windows program there.
