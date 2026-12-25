#!/usr/bin/env python3
"""What the Transplant desktop app (app/transplant) runs: look at a game folder, keep its settings, build it.

  port_setup.py scan <game folder> [--exe <program>]    one JSON object: programs, files to translate, Steam, advice
  port_setup.py save <port folder> < settings.json      port.json, modules.args and options.args
  port_setup.py build <port folder> --for mac|iphone    runs build_ios.py with those files

The game folder is only read. The .args files are the ones tools/build_ios.py takes, so a port can move between the app
and a terminal. Lines that start with "@P " (stage, fraction, words) and "@DONE " (JSON) are for the app."""
import argparse
import fcntl
import glob
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE / "tools"))
import build as daisy_build  # noqa: E402
import build_ios  # noqa: E402

PORT = "port.json"
STEAM = ("none", "account", "game")
STEAM_API = "steam_api.dll"
STEAM_FILES = {STEAM_API, "steamclient.dll", "steam.dll", "tier0_s.dll", "vstdlib_s.dll"}   # the last two are the client's
# What play does not need, by name. They start switched off. The person sees each group and can switch it on.
TOOLS = re.compile(r"^(adminserver|serverplugin.*|matchmaking_ds.*|bugreporter.*|crashhandler.*|crashrpt.*|trackernet|trackerui|"
                   r"filesystemopendialog|filesystem_steam|unitlib|rdmwin32|haptics|libmysql|parsifal|unicows)\.dll$")
BROWSER = re.compile(r"^(libcef|chrome_elf|icudt\w*|awesomium|libegl|libglesv2|widevinecdm\w*)\.dll$")
GROUPS = (   # id, title, what it is for, on to begin with
    ("game", "Game files", "The program's libraries", True),
    ("sound", "Sound add-ons", "Play MP3 and speech files", True),
    ("browser", "In-game web browser", "News pages and overlays. Large, and rarely needed to play", False),
    ("tools", "Server, editor and crash tools", "Not needed for normal play", False),
)
SOURCE_ARGS = ["-noip", "-nomaster", "-processheap"]   # off the network and one heap: how Portal 2 was tested


class Problem(SystemExit):
    """A message for the person, without a traceback."""


def game_folder(path):
    p = Path(path).expanduser()
    if p.is_file():
        p = p.parent
    if not p.is_dir():
        raise Problem(f"The game folder is missing: {p}")
    return p.resolve()


def intake(*args):
    r = subprocess.run([sys.executable, "-I", "-B", str(HERE / "tools" / "intake.py"), *map(str, args)],
                       capture_output=True, text=True)
    return r.returncode, r.stdout.strip(), r.stderr.strip()


def programs(folder):
    """The folder's programs, best first. A launcher behind which the game itself stands in the list goes after it."""
    rc, out, err = intake("--list", folder)
    try:
        rows = json.loads(out.splitlines()[-1])
    except (IndexError, ValueError):
        raise Problem(f"Could not read this folder: {err.splitlines()[-1] if err else 'no answer'}")
    if rows.get("kind") == "linux":
        raise Problem("This is a Linux program. Use the DAISY app for it")
    rows = [{"exe": c["exe"].replace("\\", "/"), "why": c.get("why", "")} for c in rows["candidates"]]
    if not rows:
        raise Problem("No Windows program was found in this folder")

    def launcher(row):
        return "launcher" in os.path.basename(row["exe"]).lower()
    if launcher(rows[0]):
        kind = rows[0]["why"].split(",")[0]
        for i, row in enumerate(rows[1:], 1):
            if not launcher(row) and row["why"].split(",")[0] == kind and "/" not in row["exe"]:
                rows.insert(0, rows.pop(i))
                break
    return rows


def title(folder, exe):
    """The game's own name: from a Source game's settings, else what intake makes of the program and the folder."""
    if (folder / "bin" / "engine.dll").is_file():
        for info in sorted(folder.glob("*/gameinfo.txt")):
            m = re.search(r'^\s*"?game"?\s+"([^"\n]+)"', info.read_text("utf-8", "replace"), re.M | re.I)
            if m and info.parent.name.lower() == Path(exe).stem.lower():
                return m[1].strip()
    rc, out, _ = intake("--title", folder, exe, folder, "0")
    return out.splitlines()[-1].strip() if rc == 0 and out else Path(exe).stem


def preset(exe):
    """games/<title>.args for this program, tested on a device. Its lines, or None."""
    for path in sorted((HERE / "games").glob("*.args")):
        lines = path.read_text().splitlines()
        if lines and lines[0].lower() == os.path.basename(exe).lower():
            return path.stem, lines
    return None


def preset_values(lines):
    p = argparse.ArgumentParser(add_help=False)
    for flag in ("--auto", "--touch-menu-escape", "--provision-steam", "--external-data", "--offline"):
        p.add_argument(flag, action="store_true")
    for flag in ("--name", "--display-name", "--device-family", "--steam-appid", "--steam", "--touch-input", "--args"):
        p.add_argument(flag, default="")
    p.add_argument("files", nargs="*")
    return p.parse_known_args(lines[1:])[0]


def answered_by_transplant():
    """Library names the 32-bit runtime has its own version of, which it uses before a translated one."""
    names = set()
    for path, _ in build_ios.host32(False):
        names.update(re.findall(r"^\s*(?:NATIVE|CDECL|NATIVE_ORD)\((\w+),", Path(path).read_text("utf-8", "replace"), re.M))
    # runtime/loader.c, pe2_load_library: for these the game's copy wins
    return {n.lower() + ".dll" for n in names if not n.lower().startswith(("d3dx", "d3dcompiler", "x3daudio", "xactengine"))}


def imported(path):
    """The libraries a module asks for when it starts."""
    try:
        return set(daisy_build.os_imports([path]))
    except (OSError, ValueError, struct.error, IndexError, KeyError):
        return set()


def is_pe32(path):
    try:
        with open(path, "rb") as f:
            b = f.read(4096)
        return b[:2] == b"MZ" and struct.unpack_from("<H", b, struct.unpack_from("<I", b, 0x3C)[0] + 4)[0] == 0x14C
    except (OSError, struct.error):
        return False


def group_of(name):
    if name.endswith(".asi"):
        return "sound"
    return "browser" if BROWSER.match(name) else "tools" if TOOLS.match(name) else "game"


def files32(folder, exe, listed):
    """(groups, Steam files, whether it asks for Direct3D 8) of a 32-bit game. listed: the libraries of a tested preset, or None."""
    index = daisy_build.lib_index(str(folder))
    base = os.path.basename(exe).lower()
    if base not in index:
        raise Problem(f"{exe} is too deep inside the game folder")
    need, optional = daisy_build.auto_modules(str(folder), base)
    found = [n for n in need + optional if n != base]
    found += sorted(n for n, p in index.items() if n in STEAM_FILES and n not in found and is_pe32(p))
    if listed:
        listed = [n.lower() for n in listed if n.lower() in index]
        found = listed + [n for n in found if n not in listed]
    own = answered_by_transplant()
    asked = {}
    for name in [base, *found]:
        for dep in imported(index[name]):
            asked.setdefault(dep, []).append(name)

    def row(name, on):
        path = Path(index[name])
        return {"name": path.name, "path": path.relative_to(folder).as_posix(), "bytes": path.stat().st_size, "on": on,
                "asked_by": asked.get(name, []), "own": name in own}
    steam = [row(n, n == STEAM_API) for n in found if n in STEAM_FILES]
    groups = []
    for gid, name, detail, on in GROUPS:
        rows = [row(n, on or (listed is not None and n in listed)) for n in found if group_of(n) == gid and n not in STEAM_FILES]
        if rows:
            groups.append({"id": gid, "title": name, "detail": detail, "files": rows})
    return groups, steam, "d3d8.dll" in asked


def scan(folder, exe=None):
    folder = game_folder(folder)
    rows = programs(folder)
    if exe is None:
        exe = rows[0]["exe"]
    path = Path(build_ios.find_exe(str(folder), exe))
    exe = path.relative_to(folder).as_posix()
    if exe not in [r["exe"] for r in rows]:
        rows.append({"exe": exe, "why": "chosen by you"})
    bits = 64 if build_ios.is_pe64(str(path)) else 32
    known = preset(exe)
    tested = preset_values(known[1]) if known else None
    source = bits == 32 and (path.parent / "bin" / "engine.dll").is_file()
    name = tested.display_name if tested and tested.display_name else title(folder, exe)
    size = count = 0
    for root, _, names in os.walk(folder):
        for n in names:
            if n != ".DS_Store":
                count += 1
                size += os.lstat(os.path.join(root, n)).st_size
    notes = []
    if bits == 32:
        groups, steam, direct3d8 = files32(folder, exe, tested.files if tested and tested.files else None)
        if direct3d8:
            notes.append("This game uses Direct3D 8. It needs the d3d8to9 bridge, which this app cannot set up yet. "
                         "See docs/WINDOWS-GAME-PORTING.md")
    else:
        groups, steam = [], []
        notes.append("Transplant picks the files of a 64-bit game by itself. This app builds 64-bit games for iPhone and iPad only")
        if (path.parent / "UnityPlayer.dll").is_file():
            notes.append("A Unity game needs its shaders converted first, which this app cannot do yet. See games/README.md")
    rc, stop, err = intake("--packer-stop", folder, exe)
    if rc:
        stop = "The check for packed or protected programs failed" + (f": {err.splitlines()[-1]}" if err else "")
    app_id = build_ios.detect_steam_appid(str(folder))
    if tested and tested.steam_appid.isdigit() and int(tested.steam_appid):
        app_id = int(tested.steam_appid)
    choice = "account" if tested and (tested.provision_steam or int(tested.steam_appid or 0)) else "none"
    args = tested.args.split(",") if tested and tested.args else SOURCE_ARGS if source and not tested else []
    return {
        "folder": str(folder), "title": name, "bits": bits, "engine": "Source engine" if source else "",
        "bytes": size, "count": count, "exe": exe, "programs": rows, "groups": groups,
        "stop": stop, "notes": notes, "preset": known[0] if known else "",
        "steam": {"files": steam, "app_id": app_id or 0, "choices": steam_choices(bits, steam)},
        "suggested": {
            "steam": choice if bits == 32 else "none", "launch": shlex.join(args),
            "touch": (tested.touch_input if tested else "") or "xinput",
            "menu_escape": tested.touch_menu_escape if tested else source,
        },
    }


def steam_choices(bits, steam):
    """The three choices, each with the reason it cannot be used here, or ''."""
    has = any(f["name"].lower() == STEAM_API for f in steam)
    wide = "Only for 32-bit games so far" if bits == 64 else ""
    return {"none": "", "account": wide, "game": wide or ("" if has else "This game folder has no steam_api.dll")}


# ---- settings ------------------------------------------------------------------------------------------------------

def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-") or "game"


def app_name(text):
    return re.sub(r"[^A-Za-z0-9]", "", text)[:40] or "Game"


def launch_args(text):
    try:
        args = shlex.split(text)
    except ValueError as e:
        raise Problem(f"Launch options: {e}")
    bad = [a for a in args if "," in a or "\n" in a]
    if bad:
        raise Problem(f"Launch options: {bad[0]} has a comma, which separates options in the build settings")
    return args


def module_list(port, before=()):
    """The program, then the files that are on. Files a build already had keep their places, because a module's address
    depends on those before it and a new address means translating it again."""
    on = []
    for name in port["files"]:
        if name.lower() not in on and name.lower() != STEAM_API:
            on.append(name.lower())
    before = [b.lower() for b in before]
    order = [b for b in before if b in on]
    order += [n for n in on if n not in order]
    if port["steam"] == "game":
        order.append(STEAM_API)
    return [os.path.basename(port["exe"]), *order]


def options(port):
    out = ["--name", app_name(port["title"]), "--display-name", port["title"], "--device-family", "universal"]
    if port["bits"] == 32:
        out += ["--steam", port["steam"], "--touch-input", port["touch"]]
        if port["steam"] == "account":
            out += ["--steam-appid", str(port["steam_app_id"])]
        if port["menu_escape"]:
            out.append("--touch-menu-escape")
    if port["external_data"]:
        out.append("--external-data")
    args = launch_args(port["launch"])
    if args:
        out.append("--args=" + ",".join(args))
    return out


def checked(port):
    """The settings with every value of the kind the build needs, or a Problem."""
    want = {"folder": str, "exe": str, "title": str, "bits": int, "files": list, "steam": str, "steam_app_id": int,
            "launch": str, "touch": str, "menu_escape": bool, "external_data": bool}
    for key, kind in want.items():
        if not isinstance(port.get(key), kind):
            raise Problem(f"The settings have no usable {key}")
    port["title"] = port["title"].strip()
    if not port["title"] or not port["title"].isprintable() or port["title"].startswith("-"):
        raise Problem("Give the game a name")
    if port["steam"] not in STEAM or port["touch"] not in ("xinput", "dinput", "keyboard") or port["bits"] not in (32, 64):
        raise Problem("The settings have an unknown choice")
    if port["steam"] == "account" and port["steam_app_id"] <= 0:
        raise Problem("Enter the game's Steam App ID to use your Steam account")
    if not all(isinstance(f, str) and re.fullmatch(r"[^/\\\n\-@][^/\\\n]*", f) for f in port["files"]):
        raise Problem("A file to translate has an unusable name")
    launch_args(port["launch"])
    return port


def save(dest, port):
    """Write the three files and return the port folder. It must be outside the game folder, which stays as it is."""
    port, dest = checked(port), Path(dest).expanduser().resolve()
    folder = game_folder(port["folder"])
    if dest.is_relative_to(folder):
        raise Problem("Keep the port's files outside the game folder")
    dest.mkdir(parents=True, exist_ok=True)
    old = dest / "modules.args"
    before = old.read_text().splitlines()[1:] if old.is_file() else ()
    lines = module_list(port, before) if port["bits"] == 32 else [port["exe"], "--auto"]
    for name, text in (("modules.args", "\n".join(lines)), ("options.args", "\n".join(options(port))),
                       (PORT, json.dumps(port, indent=1, ensure_ascii=False))):
        part = dest / (name + ".part")
        part.write_text(text + "\n")
        os.replace(part, dest / name)
    return dest


def port_folder(folder, name):
    """Where a new port of this game goes: in its folder under private/games if it has one, else a new one there."""
    games = Path(os.environ.get("TRANSPLANT_GAMES") or HERE / "private" / "games").resolve()   # another place, for tests
    folder = Path(folder).resolve()
    home = games / folder.relative_to(games).parts[0] if folder.is_relative_to(games) and folder != games else games / slug(name)
    return home / "work" / "app"


# ---- building ------------------------------------------------------------------------------------------------------

def free_jobs(cores=None, free=None):
    """Compile jobs that fit in the memory that is free now. One large module can take 8 GB, and a Mac that runs out of
    memory restarts."""
    if os.environ.get("DAISY_JOBS"):
        return int(os.environ["DAISY_JOBS"])
    if free is None:
        out = subprocess.run(["vm_stat"], capture_output=True, text=True).stdout
        page = int(re.search(r"page size of (\d+)", out)[1])
        pages = {k: int(v) for k, v in re.findall(r"^Pages (free|inactive|speculative|purgeable):\s+(\d+)", out, re.M)}
        free = page * (pages.get("free", 0) + pages.get("inactive", 0) + pages.get("speculative", 0))
    return max(1, min(cores or os.cpu_count() or 4, int(free * 0.75) // (8 << 30)))


def say(stage, fraction, words):
    print(f"@P {stage} {fraction:.3f} {words}", flush=True)


def runtime_libraries(port):
    """Microsoft's C++ libraries that the files need and the game does not have."""
    index = daisy_build.lib_index(port["folder"])
    names = [os.path.basename(port["exe"]).lower(), *map(str.lower, port["files"])]
    asked = set().union(*(imported(index[n]) for n in names if n in index))
    return sorted(d for d in asked if d in daisy_build.VC32 and d not in index)


def with_runtime(dest, port):
    """The folder to build from. A game that lacks Microsoft's C++ libraries gets them in a copy, never in its own folder."""
    lacks = runtime_libraries(port) if port["bits"] == 32 else []
    if not lacks:
        return port["folder"], []
    os.environ.setdefault("DAISY_SYS32", "/Applications/DAISY.app/Contents/Resources/kit/sys32")
    if not os.path.isdir(os.environ["DAISY_SYS32"]):
        raise Problem(f"The game needs {', '.join(lacks)}, which comes with DAISY. Install the DAISY app first")
    copy = dest / "Game"
    if not copy.exists():
        part = dest / "Game.part"
        shutil.rmtree(part, ignore_errors=True)
        subprocess.run(["cp", "-Rc", port["folder"], str(part)], check=True)
        part.rename(copy)
    daisy_build.lib_index.cache_clear()
    daisy_build.add_vc32(str(copy))
    daisy_build.lib_index.cache_clear()
    index = daisy_build.lib_index(str(copy))
    added = sorted(d for d in daisy_build.VC32 if d in index and d not in daisy_build.lib_index(port["folder"]))
    print(f"Added to a copy of the game: {', '.join(added)}", flush=True)
    return str(copy), added


def fingerprint(folder):
    """Changes when a file of the game does, so a zip that no longer matches is not offered."""
    count = size = newest = 0
    for root, _, names in os.walk(folder):
        for n in names:
            if n != ".DS_Store":
                st = os.stat(os.path.join(root, n))
                count, size, newest = count + 1, size + st.st_size, max(newest, st.st_mtime_ns)
    return [count, size, newest]


def game_zip(dest, port, folder):
    """(zip, True if the build must write it). Kept from build to build while the game folder stays the same."""
    home = dest.parent.parent if dest.parent.name == "work" else dest
    marks = dest / "zip.json"
    mark = fingerprint(folder)
    try:
        last = json.loads(marks.read_text())
        if last["game"] == mark and Path(last["zip"]).is_file():
            return Path(last["zip"]), False
    except (OSError, ValueError, KeyError, TypeError):
        pass
    name, n = app_name(port["title"]), 1
    while True:
        path = home / "zips" / (f"{name}-files.zip" if n == 1 else f"{name}-files-{n}.zip")
        if not os.path.lexists(path):
            path.parent.mkdir(parents=True, exist_ok=True)
            return path, True
        n += 1


def next_ipa(dest, port):
    home = dest.parent.parent if dest.parent.name == "work" else dest
    name, folder = app_name(port["title"]), home / "ipas"
    folder.mkdir(parents=True, exist_ok=True)
    used = [int(m[1]) for f in os.listdir(folder) if (m := re.match(re.escape(name) + r"-(\d+)\.ipa", f))]
    n = max(used, default=0) + 1
    return folder / f"{name}-{n}.ipa", n


class Progress:
    """Turns the builder's lines, and the objects it has written so far, into stages."""

    def __init__(self, out, modules, zipping):
        self.out, self.modules, self.zipping = out, max(1, modules), zipping
        self.lifted = self.total = 0
        self.began = time.time()
        self.stop = threading.Event()

    def line(self, text):
        if re.match(r"\S.*: (32-bit|64-bit|up to date)", text):
            self.lifted += 1
            name = text.rsplit("/", 1)[-1].split(":")[0]
            say("translate", 0.02 + 0.28 * min(1, self.lifted / self.modules), f"Translated {name}")
        elif m := re.match(r"Compiling (\d+) lifted C files", text):
            self.total = int(m[1])
            threading.Thread(target=self.count, daemon=True).start()
        elif text.startswith("Archived guest code"):
            self.stop.set()
            say("app", 0.82, "Checking the game files" if self.zipping else "Building the app")
        elif text.startswith("Generated Xcode project"):
            self.stop.set()
            say("app", 0.88, "Building the app")
        elif text.startswith("Built "):
            say("app", 0.96, "Checking the app")

    def count(self):
        while not self.stop.wait(2):
            done = 0
            for path in glob.glob(str(self.out / "m_*.a64" / "*.ios.o")):
                try:
                    done += os.stat(path).st_mtime >= self.began
                except OSError:
                    pass
            done = min(done, self.total)
            say("compile", 0.30 + 0.50 * done / self.total, f"Compiled {done} of {self.total} parts")


ERRORS = (
    (r"Needed module failed to lift/compile: (.+)", "Could not translate {0}. Switch it off if the game can do without it, then build again"),
    (r"Steam helper stopped: Steam initialization failed", "Open Steam on this Mac and sign in, then build again. Steam has to confirm that you own this game"),
    (r"Steam helper stopped: (.+)", "Steam could not confirm that you own this game: {0}"),
    (r"^error: (.+)", "{0}"),
)


def explain(lines):
    for text in reversed(lines):
        for pattern, words in ERRORS:
            if m := re.search(pattern, text):
                return words.format(m[1].strip())
    for text in reversed(lines):
        if text.strip() and not text.startswith((" ", "Traceback", "@P")):
            return text.strip()[:400]
    return "The build stopped without saying why"


def build(dest, target):
    dest = Path(dest).expanduser().resolve()
    try:
        port = checked(json.loads((dest / PORT).read_text()))
    except (OSError, ValueError) as e:
        raise Problem(f"The port's settings cannot be read: {e}")
    if target == "mac" and port["bits"] == 64:
        raise Problem("64-bit games build for iPhone and iPad only here. Use the DAISY app for the Mac")
    rc, stop, _ = intake("--packer-stop", port["folder"], port["exe"])
    if rc or stop:
        raise Problem(stop or "The check for packed or protected programs failed")
    lock = open(dest / "build.lock", "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        raise Problem("This game is already being built")
    say("start", 0.0, "Reading the game")
    folder, added = with_runtime(dest, port)
    out = dest / target
    if (out / "data").is_symlink() and os.path.realpath(out / "data") != os.path.realpath(folder):
        (out / "data").unlink()   # the game folder moved, or a copy took its place
    modules = (dest / "modules.args").read_text().splitlines()
    if port["bits"] == 32 and added:
        have = {m.lower() for m in modules}
        steam = [m for m in modules if m.lower() == STEAM_API]
        modules = [m for m in modules if m not in steam] + [a for a in added if a not in have] + steam
    command = [sys.executable, "-I", "-B", "-u", str(HERE / "tools" / "build_ios.py"), folder, str(out), *modules,
               f"@{dest / 'options.args'}"]
    name = app_name(port["title"])
    ipa = zipped = None
    make = False
    if port["external_data"]:
        zipped, make = game_zip(dest, port, folder)
        if make:
            command += ["--game-zip", str(zipped)]
    if target == "mac":
        # its own bundle ID, so its files and saves are apart from other builds
        command += ["--sdk", "maccatalyst", "--bundle-id", f"local.daisy.{name}Mac", "--build"]
    else:
        ipa, number = next_ipa(dest, port)
        command += ["--sdk", "iphoneos", "--build-number", str(number), "--ipa", str(ipa)]
    jobs = free_jobs()
    env = dict(os.environ, DAISY_JOBS=str(jobs))
    print("$ " + shlex.join(command), flush=True)
    print(f"Compile jobs: {jobs}, for the memory that is free now", flush=True)
    mark = fingerprint(folder)
    tail = []
    progress = Progress(out, len(modules), make)
    child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                             env=env, start_new_session=True)

    def cancel(*_):
        try:
            os.killpg(child.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        print("Stopped", flush=True)
        os._exit(130)
    signal.signal(signal.SIGTERM, cancel)
    signal.signal(signal.SIGINT, cancel)
    with open(dest / f"{target}.log", "w") as log:
        for text in child.stdout:
            log.write(text)
            log.flush()
            text = text.rstrip("\n")
            print(text, flush=True)
            tail = (tail + [text])[-200:]
            progress.line(text)
    progress.stop.set()
    if child.wait():
        raise Problem(explain(tail))
    if make:
        (dest / "zip.json").write_text(json.dumps({"zip": str(zipped), "game": mark}))
    app = out / "Derived" / "Build" / "Products" / "Release-maccatalyst" / f"{name}.app"
    done = {"for": target, "app": str(app) if target == "mac" else "", "ipa": str(ipa or ""), "zip": str(zipped or ""),
            "steam": next((t[7:] for t in tail_of(dest / f"{target}.log") if t.startswith("Steam: ")), ""), "added": added}
    if not Path(done["app"] or done["ipa"]).exists():
        raise Problem("The build finished without making the app")
    say("done", 1.0, "Done")
    print("@DONE " + json.dumps(done), flush=True)


def tail_of(path):
    return Path(path).read_text(errors="replace").splitlines()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("scan")
    s.add_argument("folder")
    s.add_argument("--exe")
    s = sub.add_parser("save")
    s.add_argument("port")
    s = sub.add_parser("build")
    s.add_argument("port")
    s.add_argument("--for", dest="target", choices=["mac", "iphone"], required=True)
    args = p.parse_args()
    if args.cmd == "scan":
        found = scan(args.folder, args.exe)
        found["port"] = str(port_folder(found["folder"], found["title"]))
        print(json.dumps(found, ensure_ascii=False))
    elif args.cmd == "save":
        print(save(args.port, json.load(sys.stdin)))
    else:
        build(args.port, args.target)


if __name__ == "__main__":
    build_ios.ensure_capstone()
    main()
