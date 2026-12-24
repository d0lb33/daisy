# Games

Recommended settings for games that have run on an iPhone or iPad with this fork. There are no game files here: bring your own copy, installed on Windows or in Wine, and build on a Mac with Xcode.

| Game | Settings | On a device | Known limits |
|---|---|---|---|
| L.A. Noire (32-bit, Direct3D 9) | [la-noire.args](la-noire.args) | Plays on iPhone, 20 to 30 fps. That build used a modified copy with a hand-picked DLL list; **these settings, for an unmodified Steam copy, are untested** | Slows down in busy streets |
| Lawn Mowing Simulator (64-bit, Unity 2021.1 IL2CPP, Direct3D 11) | [lawn-mowing-simulator.args](lawn-mowing-simulator.args) | Menus and touch controller run on iPhone. **Levels are not confirmed on a device**: the first tries ran out of memory; the fix loads Free Mow on a Mac | Needs about 3 GB of memory (estimate). Career asks for a company name: use the keyboard button beside the gear |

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

## Add or update a game

1. Copy an `.args` file: one argument per line, starting with the EXE and then its DLLs or `--auto`. No comments, no blank lines and no paths from your own computer.
2. Add a row above. Say what ran, on what, and what does not work yet. List a game once it has run on a device, and mark any part of its settings that was not what ran.
3. Run `python3 -B -m unittest discover -s tests/ios -p test_games.py`.

Never add game files, IPAs, shaders, recipes, logs or saves, and list only DLLs that come with the unmodified game.
