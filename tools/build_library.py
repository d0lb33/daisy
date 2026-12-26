#!/usr/bin/env python3
"""One Transplant app that holds many games, and the packages it takes.

  build_library.py app <outdir> [--sdk iphonesimulator] [--ipa <new.ipa>]
        The app without any game. Install it as any other unsigned IPA.
  build_library.py game <folder made by build_ios.py> <new.transplant>
        A package of a 32-bit game that is already translated for that SDK. Nothing in it is signed: the app does that on
        the device with the player's certificate (ios/GameSign.m).

A package fits the version of Transplant that it was made with (DAISY_ABI). ios/Library.h describes both sides."""
import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import re
import ssl
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_ios  # noqa: E402
import rebuild_ios  # noqa: E402

HERE = Path(build_ios.HERE)
SHARED = [*rebuild_ios.ABI32, HERE / "runtime/game_library.h"]      # what the app and a game's library have to agree on
KEYS = ("CFBundleIdentifier", "CFBundleDisplayName", "CFBundleShortVersionString", "CFBundleVersion", "CFBundleName",
        "DaisyTouchInput", "DaisyMenuEscape", "DaisyTapPointer")
ENDING = ".transplant"


def abi():
    return rebuild_ios.digest(*SHARED)[:16]


def apple_issuers(dest):
    """Apple's public certificates that developers' ones are issued with, from this Mac's keychains."""
    found = set()
    for name in ("Apple Worldwide Developer Relations Certification Authority", "Apple Root CA"):
        for chain in ([], ["/System/Library/Keychains/SystemRootCertificates.keychain"]):
            r = subprocess.run(["security", "find-certificate", "-a", "-p", "-c", name, *chain], capture_output=True, text=True)
            found |= {ssl.PEM_cert_to_DER_cert(pem) for pem in re.findall(r"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----\n?", r.stdout, re.S)}
    dest.write_bytes(b"".join(sorted(found)))
    print(f"Apple's certificates in the app: {len(found)}", flush=True)
    return [(str(dest), False)] if found else []


def build_app(args):
    out = args.out.absolute()
    out.mkdir(parents=True, exist_ok=True)
    env, _ = build_ios.xcode_env(args.sdk)
    name = "Transplant"
    info = Path(build_ios.write_info_plist(str(out), name, args.bundle_id, 0, build_number=args.build_number, app_version=args.app_version,
                                           catalyst=args.sdk == "maccatalyst"))
    plist = plistlib.loads(info.read_bytes())
    plist["UTExportedTypeDeclarations"] = [{
        "UTTypeIdentifier": "local.transplant.game", "UTTypeDescription": "Transplant game", "UTTypeConformsTo": ["public.data"],
        "UTTypeTagSpecification": {"public.filename-extension": [ENDING[1:]]}}]
    info.write_bytes(plistlib.dumps(plist))
    ios = HERE / "ios"
    sources = build_ios.host32(False) + [(str(ios / f), "-O2") for f in ("Library.m", "GameSign.m")]
    build_ios.write_xcodeproj(
        str(out), name, args.bundle_id, args.min_ios, "universal", "", sources, apple_issuers(out / "AppleIssuers.der") + build_ios.extra_resources(None, args.asset_catalog), None,
        str(HERE / "runtime"), str(ios), supported_platforms=args.sdk, sdkroot=args.sdk, build_number=args.build_number, app_version=args.app_version,
        preproc_defs=["PE2_IOS_GDI=1", "DAISY_EXTERNAL_GUEST_WINDOW=1", "DAISY_LIBRARY_HOST=1", f"DAISY_ABI=0x{abi()}ull"],
        build_settings={"GCC_PREFIX_HEADER": "$(SRCROOT)/" + os.path.relpath(HERE / "runtime/game_library.h", out), "GCC_PRECOMPILE_PREFIX_HEADER": "NO"})
    if args.sdk == "maccatalyst":       # for tests: signed for this Mac only, so without a team, and so are its games
        (out / "Mac.entitlements").write_bytes(plistlib.dumps(
            build_ios.CATALYST_ENTITLEMENTS | {"com.apple.security.cs.disable-library-validation": True}))
    build_ios.run_xcode(str(out), name, None, args.sdk, env, True, quiet=True)
    if args.ipa:
        app = out / "Derived/Build/Products" / f"Release-{args.sdk}" / f"{name}.app"
        subprocess.run([sys.executable, "-I", "-B", str(HERE / "tools/package_ios.py"), app, args.ipa, "--no-game", "--symbols"], check=True, env=env)


def link(build, game, to):
    """The game's translated code and manifest as a library that needs nothing of the app."""
    rebuild_ios.load(build, False)      # refuses objects made with other headers
    env, sdk = build_ios.xcode_env(game.sdk)
    archives = list(build.glob("lib*Guest.a"))
    if len(archives) != 1:
        raise SystemExit(f"Expected one archive of translated code in {build}")
    cc = build_ios._ios_cc((game.sdk, sdk), game.min_ios)
    r = subprocess.run(cc + [
        "-O2", "-w", "-fvisibility=hidden", f"-DDAISY_ABI=0x{abi()}ull", f"-I{HERE / 'runtime/arm64'}", f"-I{HERE / 'runtime'}",
        "-dynamiclib", "-o", str(to), "-install_name", "@rpath/game.dylib", str(HERE / "runtime/arm64/game_library.c"), str(build / "ios_manifest.c"),
        f"-Wl,-force_load,{archives[0]}", "-Wl,-exported_symbol,_daisy_game_entry", "-Wl,-headerpad,0x1000", "-Wl,-no_adhoc_codesign"],
        capture_output=True, text=True, env=env)
    if r.returncode:
        raise SystemExit("The game's library did not link:\n" + r.stderr[-6000:])
    sig = subprocess.run(["codesign", "-d", to], capture_output=True, text=True)
    if "not signed at all" not in sig.stderr:
        raise SystemExit("The game's library has a signature already")


def resources(build, game):
    """(name in the package, file or folder) of what the game's own app would have, found where build_ios.py puts it."""
    found = [(n, build / n) for n in ("GameFiles.plist", build_ios.RUNTIME, build_ios.VIDEOS, game.movies) if n and (build / n).exists()]
    if not (build / "GameFiles.plist").exists():
        found.append(("data", (build / "data").resolve()))
    found += [(p.name, p) for p in sorted(build.glob("LauncherArt.*"))]
    project = next(build.glob("*.xcodeproj")) / "project.pbxproj"
    shaders = re.search(r'path = "?([^";]*shaders\.metallib)"?;', project.read_text())
    if shaders:
        found.append(("shaders.metallib", (build / shaders[1]).resolve()))
    return found


def build_game(args):
    build = args.build.absolute()
    if args.package.suffix != ENDING or os.path.lexists(args.package):
        raise SystemExit(f"Choose a new file that ends in {ENDING}")
    if not (build / "ios_manifest.c").exists():
        raise SystemExit(f"{build} is not a 32-bit build of tools/build_ios.py. 64-bit games are not supported here yet")
    if (build / "launcher").exists():
        raise SystemExit("A game with a launcher of its own is not supported here yet")
    game = rebuild_ios.Guest32(build)
    if build_ios.uses_guest_api(game.steam, game.regs):
        raise SystemExit("A game that uses its own steam_api.dll is not supported here yet")
    app = plistlib.loads((build / "Info.plist").read_bytes())
    info = {k: app[k] for k in KEYS if k in app and "$(" not in str(app[k])}
    # No CFBundleExecutable: codesign would take the folder for a signed bundle and ask for a seal of its resources
    info |= {"CFBundleIdentifier": game.bundle_id, "CFBundlePackageType": "BNDL",
             "CFBundleName": game.app, "TransplantABI": abi(), "TransplantSDK": game.sdk}
    args.package.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.package.parent) as tmp:
        lib, part = Path(tmp) / "game.dylib", Path(tmp) / "part.zip"
        link(build, game, lib)
        with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            z.writestr("Info.plist", plistlib.dumps(info))
            z.write(lib, "game.dylib")
            for name, path in resources(build, game):
                for f in [path] if path.is_file() else sorted(path.rglob("*")):
                    if f.is_file() and f.name != ".DS_Store" and not f.name.startswith("._"):
                        z.write(f, name if f == path else f"{name}/{f.relative_to(path).as_posix()}")
        os.replace(part, args.package)
    digest = hashlib.sha256(args.package.read_bytes()).hexdigest()
    print(f"{digest}  {args.package}\n{game.bundle_id} for {game.sdk}, unsigned, made for version {abi()}", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    a = sub.add_parser("app")
    a.add_argument("out", type=Path)
    a.add_argument("--sdk", choices=["iphoneos", "iphonesimulator", "maccatalyst"], default="iphoneos")
    a.add_argument("--ipa", type=Path)
    a.add_argument("--bundle-id", default="local.transplant.library", type=build_ios.check_bundle_id)
    a.add_argument("--min-ios", default="18.0")
    a.add_argument("--app-version", default="1.0")
    a.add_argument("--build-number", type=int, default=1)
    a.add_argument("--asset-catalog", help="An .xcassets folder containing AppIcon")
    g = sub.add_parser("game")
    g.add_argument("build", type=Path)
    g.add_argument("package", type=Path)
    args = p.parse_args()
    if args.what == "app" and args.ipa and args.sdk != "iphoneos":
        p.error("--ipa needs --sdk iphoneos")
    (build_app if args.what == "app" else build_game)(args)


if __name__ == "__main__":
    main()
