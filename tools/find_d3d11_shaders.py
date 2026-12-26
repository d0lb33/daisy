#!/usr/bin/env python3
"""Take the Direct3D 11 shaders out of a game's files, so a build has them before anyone has played.

  find_d3d11_shaders.py <game folder> <new folder>

Compiled Direct3D 11 bytecode is a container that starts with DXBC and says its own length, so it is found in any file:
as it is, in a ZIP member, in a zlib or LZMA stream inside an archive of the game's own, or in Unity's files
(tools/unity_shaders.py). Encrypted files, bytecode packed another way (Oodle, LZX) and Direct3D 12 shaders are not
found. The app makes a shader that is missing as it runs (docs/IOS.md). Writes <kind>_<hash>.dxbc for
tools/build_dx11lib.py. Reads the game only."""
import argparse
from concurrent.futures import ProcessPoolExecutor
import os
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import find_d3d9_shaders as files  # noqa: E402
import unity_shaders as unity  # noqa: E402

MOST = 25000                   # a build with more would take many minutes and hundreds of megabytes


def shaders(b, found):
    found.update(unity.programs(b))


def look(path):
    """the (kind, bytecode) of every shader in one file"""
    try:
        with open(path, "rb") as f:
            head = f.read(24)
        if head[:7] == b"UnityFS" or len(head) == 24 and 17 <= struct.unpack_from(">I", head, 8)[0] <= 22:
            found, objects, _, _ = unity.read(path)
            if objects or head[:7] == b"UnityFS":
                return {(kind, code) for code, kind in found.items()}
    except OSError as e:
        print(f"{path} cannot be searched: {e}", file=sys.stderr)
        return set()
    except (ValueError, IndexError, struct.error):    # it only looked like one of Unity's
        pass
    return files.look(path, shaders)


def write(found, out):
    out.mkdir(parents=True)
    with ProcessPoolExecutor(min(8, os.cpu_count() or 2)) as pool:
        for (kind, code), h in zip(found, pool.map(unity.fnv, [code for _, code in found], chunksize=64)):
            (out / f"{kind}_{h:016x}.dxbc").write_bytes(code)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("game", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--jobs", type=int, default=0)
    a = p.parse_args()
    if not a.game.is_dir():
        p.error(f"{a.game} is not a folder")
    if a.out.exists():
        p.error("Choose a new output folder")
    found = sorted(files.find(a.game, a.jobs, look))
    if len(found) > MOST:
        print(f"The game has {len(found)} Direct3D 11 shaders, too many to prepare them all")
        return
    write(found, a.out)
    print(f"Direct3D 11 shaders found in the game's files: {len(found)}")


if __name__ == "__main__":
    main()
