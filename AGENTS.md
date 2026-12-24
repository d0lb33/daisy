# Working on the DAISY iOS and iPadOS fork

## Goal

Make it practical to take a legally owned Windows game from a working Mac baseline to a playable, diagnosable native ARM64 iPhone or iPad app. DAISY translates PE32 and PE32+ guest code ahead of time. Keep the device path independent of Wine, a VM, CPU JIT and a tethered debugger.

A successful port should be reproducible from a clean checkout, a private game directory and a short options file. L.A. Noire was the first end-to-end test for this integration. Recommended settings and test results of games that have run on a device are public, in [games](games/README.md). Account configuration, local paths and everything else about a port belong in the private port record. Prefer fixes based on Windows API behavior, shader state or host capabilities. Verify them with small independent fixtures.

## Start here

- Read [the porting guide](docs/WINDOWS-GAME-PORTING.md) for intake, sandboxed Mac testing, conversion, signing and troubleshooting. Copy [the port record](docs/PORT-RECORD.md) into the private workspace for each title.
- Read [the platform notes](docs/IOS.md) for architecture, supported APIs, ownership verification, touch controls and logs.
- Check `git status -sb` and `git remote -v`. The destination for this integration is `d0lb33/daisy`, branch `main`. In the original workspace `fork` points there, `origin` points to nullmoth and `ipad` points to orisson003. Verify the destination before publishing. Keep upstream contributions separate and only submit them when requested.
- Keep this file authoritative. `CLAUDE.md` is a relative symlink to `AGENTS.md`.

## Where to change behavior

| Area | Starting points |
|---|---|
| Recommended settings per game, and what was tested | `games/`, `tests/ios/test_games.py` |
| Intake, dependency discovery and Mac baseline | `tools/intake.py`, `tools/build.py`, `tools/daisy64.py` |
| Guest translation, imports and memory layout | `pe2mac/`, `runtime/arm64/glue.c`, `runtime/k32_core.c`, `w64/` |
| Xcode projects, SDK selection, build identity and export | `tools/build_ios.py`, `tools/ios_shaderlib.py`, `tools/package_ios.py` |
| Launch, writable data and crash evidence | `ios/AppHost.m`, `ios/AppHost64.m`, `ios/seed_data.m`, `ios/Diagnostics.m` |
| Asset overrides, profiles and adapters | `docs/IOS-MODS.md`, `runtime/ModFS.h`, `ios/Mods.m`, `ios/ModPackage.m`, `ios/ModsUI.m`, `tests/ios/test_mods.py` |
| Slim apps, game zip and first-launch import | `tools/game_data.py`, `ios/game_import.m`, `ios/ImportUI.m` |
| Unity and D3D11 shaders for iOS | `tools/unity_shaders.py`, `tools/build_dx11lib.py`, `tools/convert_learned_stages.py`, `pe2mac/dxbc.py` |
| Addresses a 64-bit game reserves | `w64/k32.c` (`VirtualAlloc`), `w64/vm_free.h`, `tools/unity_regions.py` |
| D3D9, Metal and audio | `runtime/d3d9_device.m`, `runtime/d3d9_draw.m`, `runtime/d3d9_shader.c`, `runtime/d3d9_ff.c`, `runtime/dsound.c` |
| Performance HUD, frame logs and their report | `ios/PerfMonitor.m`, `tools/perf_report.py` |
| Virtual pad, physical controllers and pointer input | `ios/TouchController.m`, `ios/TouchState.h`, `ios/user32_uikit.m`, `w64/xpad_state.h` |

Fix shared sources or the generator. Regenerate projects in a fresh output directory to catch hidden dependencies on hand-edited projects. Preserve the Mac sandbox and the platform's existing ownership and provisioning paths. Keep game files, extracted code, recipes, profiles, credentials, logs, saves, IPAs and debug symbols out of Git.

## Build and test

Use Apple silicon, Xcode and Python with Capstone. IPA export needs Python 3.11+. The installed DAISY app includes a compatible interpreter. A trusted `port.args` contains one argument per line, starting with the EXE and either the complete DLL list or `--auto`. Run from the checkout root.

```bash
py=/Applications/DAISY.app/Contents/Resources/py/arm64/bin/python3
"$py" -I -B tools/build_ios.py --help
python3 -B -m unittest discover -s tests/ios -v
PYTHON="$py" tests/ios/ports.sh
```

The SDK smoke test builds both PE formats for both SDKs, checks the device archives and rejects simulator packaging. Use `tests/ios/touch_ui.sh <booted-UDID>` for UIKit routing, simultaneous input and log recovery. For shared PE32 runtime changes run the Mac fixtures listed at the end of the porting guide. Use the bundled 64-bit Counter demo for a standalone GUI check.

- Compile with the correct SDK for each target. PE32 `--sdk both` emits separate projects. PE32+ emits one dual-SDK project. `--device-family universal` controls phone and tablet support.
- Use `--external-data` for repeated device installs of a large game. Keep the bundle ID, signing team and `--name` so the imported files survive.
- Use `--shader-recipes` for captured PE32 D3D9 workloads. Keep on-demand compilation for unseen variants. Preserve the encoder and earlier transient allocations when a draw fills a buffer.
- Preserve XInput player one when the overlay fades. Route touches between controls to the game. Confirm the guest reads input and changes state. Test a physical controller separately.
- Use a fresh simulator or unique bundle ID for experiments. Preserve existing installs, settings and saves. Compare the same interactive scene on a real device before drawing performance conclusions.
- Report project generation, compilation, archive verification, simulator launch and physical gameplay as separate milestones. Keep build IDs and matching dSYMs for crash reports. An unsigned IPA needs local signing.

## Current performance question

The reference game runs on a physical phone and holds 30 fps in quiet scenes. Busy outdoor scenes fall to 20-25 fps. There the GPU has time to spare. The render thread waits in a loop for the main thread, and the processor's speed drops as the phone warms. The runtime now rests threads that wait in such loops, and logs where every busy thread is. Hardware results for that build are still missing. Read the next device log with `tools/perf_report.py` and its build's symbols, compare **Rest Waiting Threads** on and off over the same scene, then follow the functions that take the most time in the slow stretches. Keep the experiment general and preserve a baseline for comparison.
