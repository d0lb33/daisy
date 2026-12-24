# Rebuilding a sandboxed ARM64 Mac app

A native Windows x64 conversion can take much longer than a change to its Mac runtime. Save a private build snapshot during conversion, then use the current checkout to recompile the runtime and link it with the saved ARM64 guest objects. The snapshot contains game code. Keep it outside version control.

## First build

Use a converter kit staged from this revision, with the matching converter script, tools, runtime and headers. Follow [the sandboxed conversion guide](WINDOWS-GAME-PORTING.md) to prepare a private working copy, set the variables below and choose a fresh output directory. Select an absolute cache path that doesn't exist yet. Keep it outside the game, temporary build tree and installed app. Allow space for translated C, module images and object files alongside the working build.

```bash
cache="$work/arm64-cache"
DAISY_ARCH=arm64 DAISY_FULL_ACCESS=0 DAISY_MAC64_CACHE="$cache" \
DAISY_EXE="$exe" DAISY_TITLE="$name" DAISY_APPS="$work/MacApps" DAISY_GAMES="$work/MacData" \
  bash "$resources/convert.sh" "$game"
app="$work/MacApps/$name.app"
```

Use the actual app path printed by the converter. This option is for plain native PE32+ apps. Plug-ins, Unity AOT, Steam, LuaJIT and Chromium bridge builds, universal binaries and custom post-processing sources need their own build and packaging steps. Leave the option unset for those builds.

## Runtime iteration

From the checkout root, point the tool at the trusted snapshot and the **original** sandboxed wrapper. A successful rebuild prints a new app path under the snapshot. The original stays in place. Both copies use the same writable data and saves, so back them up before testing.

```bash
"$py" -I -B tools/rebuild_mac64.py "$cache" --check
"$py" -I -B tools/rebuild_mac64.py "$cache" --app "$app"
```

- The tool checks the guest files, object hashes, compiler, SDK and guest CPU headers. It regenerates the runtime entry points, links the cached translated blocks between the dispatcher's markers, copies the original sandbox entitlements, signs the new app and verifies it.
- The snapshot freezes translation. Use a fresh conversion after changes to the game, translator, module selection, launch options or guest ABI. A cache check cannot detect later edits to an external game directory.
- The rebuilt app keeps module images under `Contents/Resources/GuestImages`. Its loader reserves the preferred guest ranges without overwriting mappings and reads the images into non-executable memory. This reduces pressure on guest addresses. A conflicting allocation can still stop startup.
- If dispatch stops with exit 73, the log reports the module and whether up to 16 target bytes match the signed resource. It saves no byte contents. A difference alone does not identify what changed them. The diagnostic never executes unknown instructions.

Run `bash tests/w64/mac64_cache.sh` on an Apple silicon Mac with the installed converter, LLVM's llvm-dlltool and lld-link. The test builds its own tiny Windows program. It checks virtual padding, an early DLL opening a later DLL, startup before and after a cached rebuild, and rejection of a damaged object. The resource layout is Mac-only. The device path remains ahead-of-time.
