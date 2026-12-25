#!/usr/bin/env python3
"""Copies of a game's Windows Media videos that Apple's systems can play.

  movies.py <game folder> <folder for the copies>

macOS and iOS do not decode Windows Media (WMV, VC-1, WMA). The app plays H.264 copies in its place, through its own
wmvcore.dll (ios/WmvReader.m). ffmpeg makes them. The game folder is only read, and a copy is kept from build to build.
A copy is named after the start of its video and the video's size, so the app finds it for a file that the game reads
itself. key() and copy_of() in ios/WmvReader.m have to agree.
"""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

KEYED = 65536
ASF = bytes.fromhex("3026b2758e66cf11a6d900aa0062ce6c")       # how every Windows Media file starts
ENDS = (".wmv", ".asf", ".wm")
READER = re.compile(rb"wmvcore|w\0m\0v\0c\0o\0r\0e", re.I)     # a program that plays them this way names the library
PLACES = ("/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg", "/opt/local/bin/ffmpeg")
WITHOUT = "Videos: {n} will not play, because ffmpeg is not on this Mac. Install it with: brew install ffmpeg. Then build again"


def key(path):
    with open(path, "rb") as f:
        start = f.read(KEYED)
    h = 0xcbf29ce484222325
    for b in start:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return f"{h:016x}-{os.path.getsize(path):x}"


def find(folder):
    """The Windows Media videos of a game folder."""
    found = []
    for root, _, names in os.walk(folder):
        for n in names:
            path = os.path.join(root, n)
            if n.lower().endswith(ENDS) and os.path.isfile(path):
                with open(path, "rb") as f:
                    if f.read(16) == ASF:
                        found.append(path)
    return sorted(found)


def plays_them(programs):
    """True if one of these EXE and DLL files uses Windows Media's reader."""
    return any(READER.search(Path(p).read_bytes()) for p in programs if os.path.isfile(p))


def ffmpeg():
    """ffmpeg's path, or ''. An app that Finder opened does not have the terminal's PATH, so the shell is asked last."""
    for path in (os.environ.get("DAISY_FFMPEG"), shutil.which("ffmpeg"), *PLACES):
        if path and os.access(path, os.X_OK):
            return path
    try:
        out = subprocess.run(["/bin/zsh", "-lic", "command -v ffmpeg"], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=10).stdout
    except (OSError, subprocess.TimeoutExpired):
        return ""
    lines = [t for t in out.splitlines() if t.startswith("/") and os.access(t, os.X_OK)]
    return lines[-1] if lines else ""


def command(tool, source, to, threads):
    return [tool, "-nostdin", "-v", "error", "-y", "-threads", str(threads), "-i", str(source), "-map", "0:v:0?", "-map", "0:a?",
            "-vf", "crop=trunc(iw/2)*2:trunc(ih/2)*2:0:0", "-c:v", "libx264", "-preset", "veryfast", "-crf", "18", "-g", "60",
            "-pix_fmt", "yuv420p", "-threads", str(threads), "-c:a", "aac", "-b:a", "192k", "-af", "aformat=channel_layouts=mono|stereo", "-f", "mp4", str(to)]


def convert(videos, dest, say=lambda done, count: None):
    """Make the copies that dest lacks. Returns ({video: its copy}, {video: why it has none})."""
    dest = Path(dest)
    copies = {v: dest / f"{key(v)}.mp4" for v in videos}
    todo = {c: v for v, c in copies.items() if not c.is_file()}
    if not todo:
        return copies, {}
    tool = ffmpeg()
    if not tool:
        return {v: c for v, c in copies.items() if c.is_file()}, {v: "ffmpeg is not on this Mac" for v in todo.values()}
    dest.mkdir(parents=True, exist_ok=True)
    cores = os.cpu_count() or 4
    at_once = max(1, min(4, cores // 4))
    failed, running, done = {}, set(), 0

    def one(item):
        nonlocal done
        copy, video = item
        part = copy.with_suffix(".part")
        child = subprocess.Popen(command(tool, video, part, max(1, cores // at_once)), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, errors="replace")
        running.add(child)
        words = child.communicate()[1].strip().splitlines()
        running.discard(child)
        if child.returncode or not part.is_file() or not part.stat().st_size:
            part.unlink(missing_ok=True)
            failed[video] = words[-1][:300] if words else "ffmpeg stopped"
        else:
            part.rename(copy)
        done += 1
        say(done, len(todo))

    say(0, len(todo))
    pool = ThreadPoolExecutor(at_once)
    try:
        list(pool.map(one, sorted(todo.items(), key=lambda i: -os.path.getsize(i[1]))))
    except BaseException:       # stopped: leave no ffmpeg behind
        pool.shutdown(wait=False, cancel_futures=True)
        for child in list(running):
            child.terminate()
        raise
    pool.shutdown()
    return {v: c for v, c in copies.items() if c.is_file()}, failed


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    made, bad = convert(find(sys.argv[1]), sys.argv[2], lambda n, of: print(f"{n} of {of} videos converted", flush=True))
    for video, copy in made.items():
        print(f"{copy.name}  {os.path.getsize(video)} -> {copy.stat().st_size}  {os.path.relpath(video, sys.argv[1])}")
    for video, why in bad.items():
        print(f"No copy of {os.path.relpath(video, sys.argv[1])}: {why}")
    sys.exit(bool(bad))
