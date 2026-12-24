#!/usr/bin/env python3
"""Build a Windows program for Android phones and tablets: its code is translated ahead of time to native ARM64.

    build_android.py GAME/Program.exe OUT --auto            OUT/<name>.apk: the app, without the game's files
    build_android.py GAME/Program.exe OUT --auto --shell    OUT/shell: the same program for adb shell, with no app and no screen

Needs Android's SDK (build-tools and a platform), its NDK r27 or newer, and a JDK. Android Studio has all but the NDK.
Only what changed is made again. The APK is signed with a key made for this computer (~/.android/debug.keystore)."""
import argparse, concurrent.futures as cf, glob, os, re, shutil, subprocess, sys, time, zipfile
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path[:0] = [HERE, os.path.join(HERE, 'tools')]
import build as daisy_build
import build_android64
import build_ios
from build_web import SKIP, compile_all, layout, lift, rt_name

API = 29                                                   # Android 10
ENV = dict(os.environ, DAISY_A64_ORDER='light', DAISY_LIFT_JOBS='4')
CPU = ['-march=armv8.2-a+rcpc', '-mtune=cortex-a76']       # the big cores of 2018 and later
COMMON = ['-w', '-fPIC', '-fno-strict-aliasing', '-fno-delete-null-pointer-checks', '-fno-stack-protector', '-g1', *CPU]


def latest(pattern):
    found = glob.glob(pattern); key = lambda p: [int(n) for n in re.findall(r'\d+', os.path.basename(p))]
    return max(found, key=key) if found else None


def toolchain():
    sdk = os.environ.get('ANDROID_HOME') or os.path.expanduser('~/Library/Android/sdk')
    ndk = os.environ.get('ANDROID_NDK_HOME') or latest(os.path.join(sdk, 'ndk', '*')); tools = latest(os.path.join(sdk, 'build-tools', '*')); platform = latest(os.path.join(sdk, 'platforms', 'android-*'))
    if not ndk or not tools or not platform: raise SystemExit(f'an Android SDK with an NDK, build-tools and a platform is needed; looked in {sdk}')
    java = os.environ.get('JAVA_HOME') or '/Applications/Android Studio.app/Contents/jbr/Contents/Home'
    if not os.path.exists(os.path.join(java, 'bin', 'javac')): raise SystemExit('a JDK is needed: set JAVA_HOME')
    return glob.glob(os.path.join(ndk, 'toolchains/llvm/prebuilt/*/bin'))[0], tools, platform, java


def run(cmd, **k):
    r = subprocess.run(cmd, capture_output=True, text=True, **k)
    if r.returncode: raise SystemExit(f'{os.path.basename(cmd[0])} failed\n{r.stdout[-3000:]}{r.stderr[-12000:]}')
    return r.stdout


def package_app(a, out, game, android, port, regs, exe, name, package, cc, strip, page, tools, platform, java, wide):
    d = os.path.join(out, 'app'); shutil.rmtree(d, ignore_errors=True); libs = os.path.join(d, 'lib', 'arm64-v8a'); os.makedirs(libs); os.makedirs(os.path.join(d, 'classes')); env = dict(os.environ, JAVA_HOME=java, PATH=os.path.join(java, 'bin') + os.pathsep + os.environ['PATH'])
    jar = os.path.join(platform, 'android.jar'); target = re.search(r'\d+', os.path.basename(platform))[0]; x = lambda s: s.replace('&', '&amp;').replace('<', '&lt;').replace('"', '&quot;')
    run([strip, '-o', os.path.join(libs, 'libgame.so'), game])
    run([*cc, '-O2', '-fPIC', '-shared', os.path.join(android, 'boot.c'), '-o', os.path.join(libs, 'libboot.so'), page, '-Wl,-soname,libboot.so', '-ldl', *(['-DBOOT_PLAIN'] if wide else [])])
    sources = glob.glob(os.path.join(android, 'java', '**', '*.java'), recursive=True)
    run([os.path.join(java, 'bin', 'javac'), '-nowarn', '-encoding', 'UTF-8', '--release', '11', '-cp', jar, '-d', os.path.join(d, 'classes'), *sources])
    run([os.path.join(tools, 'd8'), '--release', '--min-api', str(API), '--lib', jar, '--output', d, *glob.glob(os.path.join(d, 'classes', '**', '*.class'), recursive=True)], env=env)
    manifest = os.path.join(d, 'AndroidManifest.xml'); open(manifest, 'w', encoding='utf-8').write(f'''<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="{package}" android:versionCode="{a.build_number}" android:versionName="1.0 ({a.build_number})">
  <uses-sdk android:minSdkVersion="{API}" android:targetSdkVersion="{target}"/>
  {'<uses-feature android:name="android.hardware.vulkan.version" android:version="0x401000" android:required="true"/>' if wide else '<uses-feature android:glEsVersion="0x00030000" android:required="true"/>'}
  <uses-feature android:name="android.hardware.touchscreen" android:required="false"/>
  <application android:label="{x(name)}" android:icon="@drawable/icon" android:theme="@android:style/Theme.DeviceDefault.NoActionBar" android:extractNativeLibs="true" android:appCategory="game" android:allowBackup="false" android:largeHeap="true"
      android:debuggable="true" android:hardwareAccelerated="true"{' android:allowNativeHeapPointerTagging="false"' if wide else ''}>
    <activity android:name="app.transplant.Game" android:exported="true" android:launchMode="singleTask" android:screenOrientation="sensorLandscape" android:resizeableActivity="true"
        android:configChanges="orientation|screenSize|smallestScreenSize|screenLayout|density|keyboard|keyboardHidden|navigation|uiMode|touchscreen|fontScale|layoutDirection|locale">
      <intent-filter><action android:name="android.intent.action.MAIN"/><category android:name="android.intent.category.LAUNCHER"/></intent-filter>
    </activity>
  </application>
</manifest>
''')
    assets = os.path.join(d, 'assets'); os.makedirs(assets); esc = lambda s: s.replace('\\', '\\\\')
    open(os.path.join(assets, 'game.txt'), 'w', encoding='utf-8').write(''.join(f'{k}={esc(v)}\n' for k, v in (('name', name), ('exe', exe), ('touch', a.touch_input), ('escape', '1' if a.touch_menu_escape else '0'), ('files', '|'.join(r[3] for r in regs)), ('fills', '1' if wide else '0'))))
    res = os.path.join(d, 'res.zip'); raw = os.path.join(d, 'raw.apk'); aapt = os.path.join(tools, 'aapt2')
    run([aapt, 'compile', '--dir', os.path.join(android, 'res'), '-o', res]); run([aapt, 'link', '-o', raw, '-I', jar, '--manifest', manifest, '-A', assets, res])
    with zipfile.ZipFile(raw, 'a', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        z.write(os.path.join(d, 'classes.dex'), 'classes.dex')
        for f in ('libboot.so', 'libgame.so'): z.write(os.path.join(libs, f), 'lib/arm64-v8a/' + f)
        if a.shaders: z.write(a.shaders, 'assets/shaders.spk', zipfile.ZIP_STORED)
    key = os.path.expanduser('~/.android/debug.keystore')                                  # the one Android Studio makes, with its well-known password
    if not os.path.exists(key):
        os.makedirs(os.path.dirname(key), exist_ok=True); run([os.path.join(java, 'bin', 'keytool'), '-genkeypair', '-keystore', key, '-storepass', 'android', '-keypass', 'android', '-alias', 'androiddebugkey', '-dname', 'CN=Android Debug,O=Android,C=US', '-keyalg', 'RSA', '-keysize', '2048', '-validity', '10000'])
    aligned = os.path.join(d, 'aligned.apk'); run([os.path.join(tools, 'zipalign'), '-f', '-P', '16', '4', raw, aligned])
    apk = os.path.join(out, f'{re.sub(r"[^A-Za-z0-9]+", "", name) or "Game"}.apk'); run([os.path.join(tools, 'apksigner'), 'sign', '--ks', key, '--ks-pass', 'pass:android', '--out', apk, aligned], env=env); return apk


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('exe'); p.add_argument('outdir'); p.add_argument('dlls', nargs='*')
    p.add_argument('--auto', action='store_true', help='find the libraries of its own the program uses')
    p.add_argument('--shell', action='store_true', help='for adb shell, for tests')
    p.add_argument('--name', help='shown under the icon (default: the name of the program)')
    p.add_argument('--package', help='the app\'s ID (default: app.transplant.<program>)')
    p.add_argument('--touch-input', choices=['xinput', 'dinput', 'keyboard'], default='xinput', help='what the controls on the screen, and a real controller, are to the game (default xinput)')
    p.add_argument('--touch-menu-escape', action='store_true', help='Start presses Escape too')
    p.add_argument('--args', default='', help='command-line arguments for a 64-bit program, separated by commas')
    p.add_argument('--shaders', metavar='SPK', help='for a 64-bit program that uses Direct3D 11: the shaders.spk tools/build_vulkan_lib.py made')
    p.add_argument('--offline', action='store_true', help='a 64-bit program gets no network')
    p.add_argument('--translated', metavar='SRC64', help='for a 64-bit program: the src64 folder of a project build_ios.py made, instead of translating again. It is only read')
    p.add_argument('--build-number', type=int, default=1)
    p.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 4) - 2))
    a = p.parse_args()
    gamedir, exe = os.path.split(os.path.abspath(a.exe)); dlls = list(a.dlls); wide = build_ios.is_pe64(os.path.abspath(a.exe))
    if a.auto and not wide:
        need, opt = daisy_build.auto_modules(gamedir, exe); dlls += [d for d in need + opt if d not in dlls]
    ndk, tools, platform, java = toolchain(); cc = [os.path.join(ndk, f'aarch64-linux-android{API}-clang')]
    out = os.path.abspath(a.outdir); src, obj, lib = (os.path.join(out, d) for d in ('src', 'obj', 'lib'))
    for d in (src, obj, lib): os.makedirs(d, exist_ok=True)
    stem = re.sub(r'[^A-Za-z0-9]', '', os.path.splitext(exe)[0]) or 'Game'; name = a.name or os.path.splitext(exe)[0]; package = a.package or 'app.transplant.' + stem.lower()
    rt = os.path.join(HERE, 'runtime'); port, android = os.path.join(rt, 'portable'), os.path.join(rt, 'android')
    if wide:
        units, regs = build_android64.units(gamedir, os.path.abspath(a.exe), a, out, ndk, COMMON); regs = [(r[0], r[1], r[2], os.path.basename(build_ios.find_exe(gamedir, r[3]))) for r in regs[-1:]]
    else: units, regs = units32(a, gamedir, exe, dlls, out, src, obj, name, rt, port, android)
    compile_all(units, a.jobs, [*cc, *COMMON])

    # both kinds of memory page Android has: 4 KB, and 16 KB on newer devices
    game = os.path.join(lib, 'libgame.so'); rsp = os.path.join(out, 'objects.txt'); open(rsp, 'w').write('\n'.join(f'"{u[1]}"' for u in units)); page = '-Wl,-z,max-page-size=16384'
    if not os.path.exists(game) or os.path.getmtime(game) < max(os.path.getmtime(u[1]) for u in units):
        t0 = time.time(); run([*cc, '@' + rsp, '-shared', '-o', game, '-Wl,-soname,libgame.so', page, '-Wl,--no-undefined', '-Wl,-Bsymbolic', '-Wl,--build-id', '-Wl,--error-limit=0', *(['-lvulkan', '-lz', '-Wl,--pack-dyn-relocs=relr', '-Wl,--use-android-relr-tags'] if wide else ['-lEGL', '-lGLESv3']), '-laaudio', '-landroid', '-llog', '-ldl', '-lm'])
        print(f'linked in {time.time() - t0:.0f} s', flush=True)
    boot = os.path.join(android, 'boot.c'); strip = os.path.join(ndk, 'llvm-strip')
    if a.shell:
        d = os.path.join(out, 'shell'); os.makedirs(d, exist_ok=True); shutil.copy(game, d)
        run([*cc, '-O2', '-DBOOT_TOOL', *(['-DBOOT_PLAIN'] if wide else []), boot, '-o', os.path.join(d, 'boot'), page, '-ldl']); print(d); return
    apk = package_app(a, out, game, android, port, regs, exe, name, package, cc, strip, page, tools, platform, java, wide)
    print(f'{apk}, {os.path.getsize(apk) / 1e6:.0f} MB; {package}; symbols in {game}')


def units32(a, gamedir, exe, dlls, out, src, obj, name, rt, port, android):
    mods = layout(gamedir, exe, dlls)
    print('modules:', ' '.join(os.path.basename(m[0]) for m in mods), flush=True)
    with cf.ThreadPoolExecutor(8) as ex: list(ex.map(lambda m: lift(m, src, ENV), mods))
    regs = [(os.path.basename(m[0]), m[1], m[3], os.path.relpath(m[0], gamedir)) for m in mods]
    new = build_ios.write_manifest(out, name, 'android', exe, regs, mods, 0, '')
    man = os.path.join(src, 'manifest.c'); text = open(new).read(); os.remove(new)
    if not os.path.exists(man) or open(man).read() != text: open(man, 'w').write(text)

    inc = ['-I' + os.path.join(rt, 'arm64'), '-I' + rt]; host = ['-include', os.path.join(port, 'host.h'), '-I' + os.path.join(port, 'include'), *inc, '-DDAISY_IOS_D3D9']
    units = []
    for _, pfx, _, _ in mods:
        d = os.path.join(src, pfx + '.a64')
        units += [(os.path.join(d, f), os.path.join(obj, f + '.o'), ['-O2', '-I' + d, *inc]) for f in sorted(os.listdir(d)) if f.endswith('.c')]
    files = [os.path.join(rt, f) for f in sorted(os.listdir(rt)) if f.endswith('.c') and f not in SKIP]
    files += [os.path.join(rt, 'arm64', 'glue.c'), os.path.join(rt, 'd3d9_api.m'), os.path.join(rt, 'xinput.m'), man, os.path.join(android, 'android_host.c')] + [os.path.join(port, f) for f in sorted(os.listdir(port)) if f.endswith('.c')]
    units += [(f, os.path.join(obj, rt_name(f) + '.o'), ['-O2', *(['-x', 'c'] if f.endswith('.m') else []), *host]) for f in files]
    return units, regs


if __name__ == '__main__': main()
