# Port record for [title and edition]

Copy this file and the [build instructions](WINDOWS-GAME-PORTING.md) into your workflow. Store completed records with the private build. Use **untested**, **pass**, **partial**, **fail** or **blocked** in every row. Record what actually ran.

## Reproduction

| Field | Value |
|---|---|
| Revision, branch, dirty changes and patch files | |
| Mac model, macOS, Xcode, SDKs, Python, Capstone | |
| Source edition, version, installation method, required services | |
| Staging root, relative EXE, PE type, EXE hash, file count and bytes | |
| Working directory, arguments, runtime dependencies, DLLs by provider | |
| Bundle ID, target name, display name, version, build and device family | |
| Mac sandbox, wrapper, writable data, save and config locations | |
| Graphics and audio APIs, shader recipes, movie files, app icons | |
| Private `port.args`, exact invocations, logs, warnings | |
| Simulator model, OS, active display and app container | |
| Unsigned IPA, bytes, SHA-256 and CRC check | |
| Installed build ID, signing method, hardware, OS, executable UUID and dSYM | |

## Reproducible scene

Write down the starting save, launch state, input sequence, expected result, first unexpected result, time to reproduce and what a successful fix would change. Keep at least one earlier working build. Capture first-run and warmed-up measurements separately.

| Check | Mac sandbox | Simulator | Physical device | Evidence |
|---|---|---|---|---|
| Start, menu, first interactive 3D scene | | | | |
| Video, textures, post-processing and geometry | | | | |
| Music, voice, effects, device route changes | | | | |
| Player-one detection, prompts, multi-touch and physical pad | | | | |
| Canvas taps, auto-hide, settings and cancellation | | | | |
| Preferences, save, cold reload, upgrade | | | | |
| Background, resume, sustained play, peak memory and thermal state | | | | |
| Cold and warm frame times in the same scene | | | | |
| Crash evidence, exported logs, previous launch and symbols | | | | |

## Change log

| Date, build | Symptom and evidence | One change | Before and after | Regression fixture or issue |
|---|---|---|---|---|
| | | | | |

## Handoff

- List the last verified checkpoint and remaining blockers for each target.
- Link the exact settings, private artifacts and reproduction logs. Redact secrets and user paths before sharing excerpts.
- State which changes belong in DAISY and which are specific to this game or edition.
- Record a clean regeneration and an unrelated fixture test for each shared change.
