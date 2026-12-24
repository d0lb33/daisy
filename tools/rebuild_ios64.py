#!/usr/bin/env python3
"""Build a 64-bit iOS project again from what tools/build_ios.py left in its output folder, without translating the game.

  rebuild_ios64.py <outdir> record                          note what the finished build is made of (once, right after it)
  rebuild_ios64.py <outdir> build [--ipa NEW.ipa] [--build-number N]
        after a change in w64/, ios/ or runtime/: regenerate the thunks that differ, run Xcode, pack the IPA
  rebuild_ios64.py <outdir> module <name.dll> <new file> <gamedir> [--ipa ...]
        after a change to one DLL: translate and compile that one, relink the guest archive with the other modules'
        objects, list the game's files again, then as build
  rebuild_ios64.py <outdir> add <gamedir/path/name.dll> <gamedir> [--ipa ...]
        translate a DLL of the game that the build lacks, at a free address, and relink; the other modules stay as they are

src64, obj64_<sdk>, w64_thk, the guest archive and Derived in <outdir> are the inputs: keep them.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(HERE / "tools"), str(HERE)]
import build_ios  # noqa: E402

build_ios.ensure_capstone()
from pe2mac import pe64  # noqa: E402

STATE = "guest64.json"
ABI = [HERE / "runtime/arm64" / h for h in ("x86cpu.h", "pinned.h")]   # the headers of the fork that translated code includes

FULL = "build again with tools/build_ios.py"


def digest(*paths):
    return hashlib.sha256(b"".join(Path(p).read_bytes() for p in paths)).hexdigest()


def modules(src, state=None):
    """(prefix, name, base, size) of each translated module, in load order."""
    out = []
    for pfx in state["modules"] if state else sorted((p.stem for p in src.glob("m[0-9]*.s")), key=lambda p: int(p[1:])):
        t = (src / f"{pfx}.s").read_text()
        base, size = re.search(r"\.quad (0x[0-9a-f]+), (0x[0-9a-f]+), 0x", t).groups()
        name = bytes(int(x) for x in t.rsplit(".byte ", 1)[1].split(",")).rstrip(b"\0").decode("utf-8", "surrogateescape")
        out.append((pfx, name, int(base, 16), int(size, 16)))
    return out


def project(out):
    found = list(out.glob("*.xcodeproj"))
    if len(found) != 1:
        raise SystemExit(f"{out} has no finished Xcode project; let tools/build_ios.py finish first")
    return found[0]


def record(out):
    objs = [d for d in out.glob("obj64_*") if d.is_dir()]
    if len(objs) != 1:
        raise SystemExit("Expected the objects of one SDK")
    src, obj = out / "src64", objs[0]
    order = ["mark_a.c"] + [f"{m[0]}_a64/{c.name}" for m in modules(src) for c in sorted((src / f"{m[0]}_a64").glob("*.c"))] + ["mark_z.c"]
    # tools/build_ios.py numbers the objects in this order
    rows = [[c, f"lift_{i:05d}.o"] for i, c in enumerate(order)]
    have = sorted(p.name for p in obj.glob("lift_[0-9]*.o"))
    if have != [o for _, o in rows]:
        raise SystemExit(f"{len(have)} objects for {len(rows)} sources: this build did not finish")
    late = [c for c, o in rows if (obj / o).stat().st_mtime < (src / c).stat().st_mtime]
    if late:
        raise SystemExit(f"Objects older than their source: {late[:3]}")
    built = min((obj / o).stat().st_mtime for _, o in rows)
    for h in ABI:
        if h.stat().st_mtime > built:
            raise SystemExit(f"{h.name} changed after the objects were compiled")
    archive = list(out.glob("lib*Guest64.a"))
    if len(archive) != 1:
        raise SystemExit("Expected one guest archive")
    info = plistlib.loads((out / "Info.plist").read_bytes())
    state = {"sdk": obj.name[6:], "min_ios": info["MinimumOSVersion"] if "$" not in info.get("MinimumOSVersion", "$") else None,
             "abi": digest(*ABI), "archive": archive[0].name, "modules": [m[0] for m in modules(src)], "objects": rows}
    if not state["min_ios"]:
        text = (project(out) / "project.pbxproj").read_text()
        state["min_ios"] = re.search(r'IPHONEOS_DEPLOYMENT_TARGET = "?([0-9.]+)', text)[1]
    (out / STATE).write_text(json.dumps(state, indent=1))
    print(f"Recorded {len(rows)} objects of {len(modules(src))} modules for {state['sdk']}")


def load(out):
    if not (out / STATE).exists():
        raise SystemExit(f"Run: {Path(__file__).name} {out} record")
    state = json.loads((out / STATE).read_text())
    if state["abi"] != digest(*ABI):
        raise SystemExit("a header of translated code changed since the game was compiled, so its objects do not fit the runtime any more. "
                         "Restore the header, or build again with tools/build_ios.py")
    return state


def thunks(out, state):
    """Regenerate every thunk file, and touch only those that differ so Xcode compiles only those."""
    env, sdk = build_ios.xcode_env("iphoneos")
    thk, new = out / "w64_thk", out / "w64_thk.new"
    shutil.rmtree(new, ignore_errors=True)
    new.mkdir()
    names = [f for f in sorted(os.listdir(HERE / "w64")) if f.endswith((".c", ".m")) and f not in build_ios.W64_SKIP and f != "a64glue.c"]
    jobs = [(str(HERE / "w64" / f), str(new / f"{Path(f).stem}.a64{Path(f).suffix}"), sdk, state["min_ios"], env.get("DEVELOPER_DIR")) for f in names]
    with ProcessPoolExecutor(max_workers=min(len(jobs), 8)) as ex:
        for src, _, rc, so, se in ex.map(build_ios._gen_thunk64, jobs):
            if rc:
                raise SystemExit(f"a64thunks failed on {src}:\n{so}\n{se}")
    added = {p.name for p in new.iterdir()} ^ {p.name for p in thk.iterdir()}
    if added:
        raise SystemExit(f"w64 files were added or removed ({', '.join(sorted(added))}): the project does not list them")
    changed = [p.name for p in new.iterdir() if p.read_bytes() != (thk / p.name).read_bytes()]
    for n in changed:
        shutil.copyfile(new / n, thk / n)
    shutil.rmtree(new)
    print(f"Thunks: {len(changed)} of {len(names)} differ{': ' + ', '.join(sorted(changed)) if changed else ''}", flush=True)


def archive(out, state):
    env, sdk = build_ios.xcode_env(state["sdk"])
    obj = out / f"obj64_{state['sdk']}"
    combined, lib = obj / "lifted_all.o", out / state["archive"]
    run = ["xcrun", "--sdk", state["sdk"]]
    subprocess.run(run + ["clang", "-target", triple(state), "-isysroot", sdk, "-r", "-nostdlib", "-o", combined]
                   + [obj / o for _, o in state["objects"]], check=True, env=env)
    fresh = lib.with_suffix(".new.a")
    subprocess.run(run + ["libtool", "-static", "-o", fresh, combined] + [obj / f"{m}.s.o" for m in state["modules"]] + [obj / "mods.o"],
                   check=True, env=env)
    os.replace(fresh, lib)
    print(f"Archived the guest code: {lib}", flush=True)


def triple(state):
    return f"arm64-apple-ios{state['min_ios']}" + ("-simulator" if state["sdk"] == "iphonesimulator" else "")


def translate(out, state, pfx, base, path):
    """Translate and compile one module in a folder of its own: the finished build is untouched until this has worked."""
    env, sdk = build_ios.xcode_env(state["sdk"])
    tmp = out / "module.new"
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir()
    _, msg, cs, asm = build_ios._lift64((str(path), pfx, base, str(tmp)))
    print(msg, flush=True)
    dev, t = env.get("DEVELOPER_DIR"), triple(state)
    flags = ["-O2", "-fno-strict-aliasing", "-I", str(HERE), "-I", str(HERE / "w64"), "-I", str(HERE / "runtime/arm64")]
    jobs = [(c, str(tmp / f"{pfx}_{n:05d}.o"), state["sdk"], sdk, t, dev, flags) for n, c in enumerate(cs)]
    jobs.append((asm, str(tmp / f"{pfx}.s.o"), state["sdk"], sdk, t, dev, [f"-Wa,-I{tmp}"]))
    with ProcessPoolExecutor(max_workers=build_ios.build_jobs(len(jobs))) as ex:
        for c, rc, se in ex.map(build_ios._compile_obj64, jobs):
            if rc:
                raise SystemExit(f"Compile failed for {c}:\n{se[:3000]}")
    return tmp, [[f"{pfx}_a64/{Path(c).name}", f"{pfx}_{n:05d}.o"] for n, c in enumerate(cs)]


def install(out, state, pfx, tmp, rows):
    """Put a translated module in the build, in place of the one with its prefix if there is one."""
    src, obj = out / "src64", out / f"obj64_{state['sdk']}"
    for c, o in state["objects"]:
        if c.startswith(f"{pfx}_a64/"):
            (obj / o).unlink()
    kept = [r for r in state["objects"] if not r[0].startswith(f"{pfx}_a64/")]
    state["objects"] = kept[:-1] + rows + kept[-1:]   # mark_z stays last; between the marks the order is free
    for o in [o for _, o in rows] + [f"{pfx}.s.o"]:
        os.replace(tmp / o, obj / o)
    shutil.rmtree(src / f"{pfx}_a64", ignore_errors=True)
    for n in (f"{pfx}_a64", f"{pfx}.img", f"{pfx}.s"):
        os.replace(tmp / n, src / n)
    shutil.rmtree(tmp)
    (out / STATE).write_text(json.dumps(state, indent=1))


def list_files(out, gamedir, added=None):
    listed = out / build_ios.game_data.MANIFEST
    if listed.exists():
        old = plistlib.loads(listed.read_bytes())
        build_ios.game_data.write_manifest(gamedir, listed, old["name"], [f["path"] for f in old["files"] if f["code"]] + ([added] if added else []))
        print("Listed the game's files again: the app will ask for files it does not have yet", flush=True)


def module(out, state, name, path, gamedir):
    mods = modules(out / "src64", state)
    m = next((m for m in mods if m[1] == name.lower()), None)
    if m is None:
        raise SystemExit(f"{name} is not in this build ({', '.join(m[1] for m in mods)}). To add it, use: add")
    if path.name.lower() != name.lower():
        raise SystemExit(f"{path} must be called {name}")
    pfx, _, base, _ = m
    above = min((m[2] for m in mods if m[2] > base), default=base + (1 << 32))
    if base + pe64.PE64(str(path)).size > above:
        raise SystemExit(f"{name} grew past the next module: {FULL}")
    install(out, state, pfx, *translate(out, state, pfx, base, path))
    archive(out, state)
    list_files(out, gamedir)


def imported(img):
    """The DLLs a translated module's image imports."""
    pe = pe64.PE64.__new__(pe64.PE64)
    pe.img, pe.is64 = bytearray(img), True
    d = struct.unpack_from("<I", pe.img, 0x3c)[0] + 24 + 112
    pe.dirs = [struct.unpack_from("<II", pe.img, d + 8 * i) for i in range(16)]
    return {dll for dll, _ in pe.imports()}


def load_position(name, needs, order):
    """Where name goes among order, [(module, what it imports)] with the program last: after what it needs, before what needs it."""
    after = max((i + 1 for i, (n, _) in enumerate(order) if n in needs), default=0)
    before = min((i for i, (_, imports) in enumerate(order) if name in imports), default=len(order) - 1)
    if after > before:
        raise SystemExit(f"{name} and a module of this build need each other: {FULL}")
    return before


def free_base(size, mods, sdk):
    """An address for one more module that moves none of the others."""
    room = (size + 0x2ffffff) & ~0xffffff
    if sdk == "iphonesimulator":
        return max([build_ios.SIMULATOR_BASE64] + [(b + n + 0x2ffffff) & ~0xffffff for b, n in mods])
    floor = build_ios.DEVICE_FLOOR64
    base = (min([build_ios.DEVICE_TOP64] + [b for b, _ in mods if b >= floor]) - room) & ~0xffffff
    if base < floor:
        raise SystemExit(f"No room for {size:#x} bytes below the other modules: {FULL}")
    return base


def add(out, state, path, gamedir):
    name, mods = path.name.lower(), modules(out / "src64", state)
    if gamedir not in path.parents:
        raise SystemExit(f"Put {path.name} in the game folder first: the app loads it by its place there")
    if not name.endswith(".dll") or not build_ios.is_pe64(str(path)):
        raise SystemExit(f"{path.name} is not a 64-bit DLL")
    if name in build_ios.STEAM64:
        raise SystemExit(f"{path.name} is not translated: w64/steam_none.c answers for Steam on iOS")
    if name in [m[1] for m in mods]:
        raise SystemExit(f"{path.name} is already in this build. To replace it, use: module")
    pe = pe64.PE64(str(path))
    needs = {d for d, _ in pe.imports() if d not in build_ios.STEAM64 and not d.startswith(build_ios.NATIVE64)}
    absent = needs & {os.path.basename(f).lower() for f in build_ios.unbuilt64(gamedir, {m[1] for m in mods} | {name})}
    if absent:   # as for the first build, a DLL is loaded after the ones it needs
        raise SystemExit(f"{path.name} needs {', '.join(sorted(absent))}, which this build does not have either. Add that first")
    at = load_position(name, needs, [(m[1], imported((out / "src64" / f"{m[0]}.img").read_bytes())) for m in mods])
    base = free_base(pe.size, [m[2:] for m in mods], state["sdk"])
    pfx = f"m{max(int(m[0][1:]) for m in mods) + 1}"
    tmp, rows = translate(out, state, pfx, base, path)
    regs = [m[0] for m in mods]
    regs.insert(at, pfx)
    env, sdk = build_ios.xcode_env(state["sdk"])
    mods_c = out / "src64/mods.c"
    lines, old = build_ios.mods_source(regs).splitlines(True), mods_c.read_text().splitlines(True)
    lines[1] = old[1]   # app_standins
    (tmp / "mods.c").write_text("".join(lines))
    _, rc, se = build_ios._compile_obj64((str(tmp / "mods.c"), str(tmp / "mods.o"), state["sdk"], sdk, triple(state), env.get("DEVELOPER_DIR"),
                                         ["-O1", "-I", str(HERE), "-I", str(HERE / "w64"), "-I", str(HERE / "runtime/arm64")]))
    if rc:
        raise SystemExit(f"Compile failed for mods.c:\n{se[:3000]}")
    os.replace(tmp / "mods.c", mods_c)
    os.replace(tmp / "mods.o", out / f"obj64_{state['sdk']}" / "mods.o")
    state["modules"] = regs
    install(out, state, pfx, tmp, rows)
    archive(out, state)
    list_files(out, gamedir, path.relative_to(gamedir).as_posix())


def build(out, state, ipa, number):
    proj = project(out)
    thunks(out, state)
    if number:
        info = plistlib.loads((out / "Info.plist").read_bytes())
        info["CFBundleVersion"] = str(number)
        (out / "Info.plist").write_bytes(plistlib.dumps(info))
    env, _ = build_ios.xcode_env(state["sdk"])
    derived, name = out / "Derived", proj.stem
    where = "iOS Simulator" if state["sdk"] == "iphonesimulator" else "iOS"
    subprocess.run(["xcodebuild", "-quiet", "-project", proj, "-scheme", name, "-configuration", "Release", "-sdk", state["sdk"],
                    "-destination", "generic/platform=" + where, "-derivedDataPath", derived, "ARCHS=arm64", "CODE_SIGNING_ALLOWED=NO"]
                   + ([f"CURRENT_PROJECT_VERSION={number}"] if number else []) + ["build"], check=True, env=env)
    app = derived / "Build/Products" / f"Release-{state['sdk']}" / f"{name}.app"
    print(f"Built {app}", flush=True)
    if ipa:
        subprocess.run([sys.executable, "-I", "-B", HERE / "tools/package_ios.py", app, (out / "data").resolve(), ipa, "--symbols"],
                       check=True, env=env)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("outdir", type=Path)
    sub = p.add_subparsers(dest="what", required=True)
    sub.add_parser("record")
    for what in ("build", "module", "add"):
        s = sub.add_parser(what)
        if what == "module":
            s.add_argument("name")
        if what != "build":
            s.add_argument("file", type=Path)
            s.add_argument("gamedir", type=Path)
        s.add_argument("--ipa", type=Path)
        s.add_argument("--build-number", type=int)
    a = p.parse_args()
    out = a.outdir.resolve()
    if a.what == "record":
        return record(out)
    if a.ipa and any(os.path.lexists(str(a.ipa) + e) for e in ("", ".sha256", ".symbols")):
        raise SystemExit("Archive or sidecar already exists. Choose a new --ipa name")
    state = load(out)
    if a.what == "module":
        module(out, state, a.name, a.file.resolve(), a.gamedir.resolve())
    elif a.what == "add":
        add(out, state, a.file.resolve(), a.gamedir.resolve())
    build(out, state, a.ipa, a.build_number)


if __name__ == "__main__":
    main()
