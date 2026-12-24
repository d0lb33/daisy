# Games

Build presets and test results for this fork. Each entry identifies where it ran. Bring your own installed game files and build on a Mac with Xcode.

| Game | Settings | On a device | Known limits |
|---|---|---|---|
| L.A. Noire (32-bit, Direct3D 9) | [la-noire.args](la-noire.args) | Plays on iPhone, 20 to 30 fps. That build used a modified copy with a hand-picked DLL list; **these settings, for an unmodified Steam copy, are untested** | Slows down in busy streets. Newer builds need about 40% fewer processor cycles on the start screens on a Mac; **their speed on a device is untested** |
| Lawn Mowing Simulator (64-bit, Unity 2021.1 IL2CPP, Direct3D 11) | [lawn-mowing-simulator.args](lawn-mowing-simulator.args) | Menus run at 50 to 58 fps on iPhone, and a level starts at 27 to 28 fps and falls to 13 to 23 as the phone lowers its processor speed. The processor is the limit there, not graphics. Newer builds keep the program's registers in the processor's own, call and return directly, and hold an even frame rate. On a Mac, mowing at 30 fps went from about 950 to 250 million instructions a frame; **their speed on a device is untested** | Uses about 2.8 GB of memory in a level. Career asks for a company name: use the keyboard button beside the gear |

### Simulator testing

| Game | Settings | Verified | Still to test |
|---|---|---|---|
| The Simpsons: Hit & Run (32-bit, Direct3D 8) | [simpsons-hit-and-run.args](simpsons-hit-and-run.args) | ARM64 Mac and iPhone Duo simulator reached the first outdoor objective. The virtual DirectInput pad selected New Game, dismissed the tutorial, moved, jumped and paused. Tested menu taps and [Xbox icons](../docs/IOS-MODS.md#controller-button-icons) through the first interaction. | Physical iPhone and iPad, paired controller, driving and later missions |

The PC tutorial still displays keyboard prompts. On the tested controller layout, use **A** to confirm, the **left stick** to move and **Y** to jump. Tap the keyboard icon for keys such as F1. See the [DirectInput settings](../docs/IOS.md#touch-controller).

## Build one

Run these from the root of the repository. `work` is any new folder outside the game's.

```sh
py=/Applications/DAISY.app/Contents/Resources/py/arm64/bin/python3
"$py" -I -B tools/build_ios.py "/path/to/game" work/Project @games/la-noire.args \
  --sdk iphoneos --game-zip work/Game.zip --ipa work/Game.ipa
```

L.A. Noire's settings check the Steam copy during the build, so have Steam open and signed in on the Mac.

Sign and install the IPA, then choose the zip when the app first opens. Later builds leave out `--game-zip`, and the app keeps the files it has.

A 64-bit Unity game needs its shaders converted first ([why](../docs/IOS.md#direct3d-11-shaders)). Then add `--d3d11-shaders work/shaders` to the command above.

```sh
"$py" -I -B tools/unity_shaders.py "/path/to/game/Lawn Mowing Simulator_Data" work/dxbc
"$py" -I -B tools/build_dx11lib.py work/dxbc work/shaders --sdk iphoneos --jobs 8
"$py" -I -B tools/convert_learned_stages.py /path/to/mac/learn work/shaders/sc --sdk iphoneos --stages work/dxbc
```

The last step needs the `learn` folder of a run on the Mac. Lawn Mowing Simulator draws its grass with those shaders.

The [porting guide](../docs/WINDOWS-GAME-PORTING.md) covers installing a game to a folder, signing and problems.

### The Simpsons: Hit & Run

Start with a private copy of a working PC installation containing `Simpsons.exe`. Follow the [Direct3D 8 staging instructions](../docs/WINDOWS-GAME-PORTING.md#direct3d-8-on-pe32) to supply the x86 d3d8to9 bridge and its Visual C++ dependencies. This game also needed the x86 `d3dx9_43.dll` and `D3DCompiler_43.dll` for shaders. Verify the installation on Mac first. The initial disc executable stopped during startup in our test. Another PC executable reached gameplay.

```sh
"$py" -I -B tools/build_ios.py "/path/to/staged-game" work/HitAndRun @games/simpsons-hit-and-run.args \
  --d3d8to9 "/path/to/x86/d3d8.dll" --shader-recipes "/path/to/learn/d3d9" \
  --sdk iphoneos --game-zip work/HitAndRun-files.zip --ipa work/HitAndRun.ipa
```

Use the recipes captured during Mac play. Keep game files and recipes private. For a simulator build use `--sdk iphonesimulator --build` in a separate output directory and omit `--ipa` and `--game-zip`.

The preset maps virtual Menu to Escape for pause and resume. On the Duo simulator, tapping the arrows selected New Game and Load Game, and tapping Options opened its submenu. The iOS host forwards mouse messages through subclassed window procedures. For controller prompts use the [Controller Button Icons conversion](../docs/IOS-MODS.md#controller-button-icons) with `--action-a`. A interacts and Y jumps with the tested PC bindings. The tutorial still contains keyboard text. On the Duo simulator the converted ZIP also imported directly from [Documents/mods](../docs/IOS-MODS.md#import-without-a-files-picker) with the Files picker closed.

## Add or update a game

1. Copy an `.args` file: one argument per line, starting with the EXE and then its DLLs or `--auto`. No comments, no blank lines and no paths from your own computer.
2. Add a row above. Say what ran, on what, and what does not work yet. Keep simulator results in their own section until a physical device has been tested. Identify any settings that differ from the tested build.
3. Run `python3 -B -m unittest discover -s tests/ios -p test_games.py`.

Never add game files, IPAs, shaders, recipes, logs or saves, and list only DLLs that come with the unmodified game.
