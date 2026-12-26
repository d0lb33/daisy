#!/usr/bin/env python3
"""Take the Direct3D 9 shaders out of a game's files, so a build has them before anyone has played.

  find_d3d9_shaders.py <game folder> <recipe folder>

A game compiles its shaders when it is made and ships the bytecode. It starts with a version word and ends with a
fixed one, so it is found by its shape in any file: as it is, in a ZIP member, or in a zlib or LZMA stream inside an
archive of the game's own. Bytecode packed another way (LZX) is not found, nor is a shader the game makes as it runs:
playing on the Mac finds those (docs/IOS.md). Writes the recipes tools/ios_shaderlib.py compiles. Reads the game only."""
import argparse
from concurrent.futures import ProcessPoolExecutor
import lzma
import mmap
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

HERE = Path(__file__).resolve().parents[1]
VERSIONS = [struct.pack("<I", kind << 16 | v) for kind in (0xFFFF, 0xFFFE)
            for v in ((0x300, 0x201, 0x200, 0x104, 0x103, 0x102, 0x101) if kind == 0xFFFF else (0x300, 0x201, 0x200, 0x101))]
END, COMMENT, PHASE, DEF, DEFB, DEFI = 0xFFFF, 0xFFFE, 0xFFFD, 81, 47, 48
ZLIB = [bytes((0x78, level)) for level in (0x01, 0x5E, 0x9C, 0xDA)]
LZMA = re.compile(rb"\x5d\0(?:\0[\x01\x02\x04\x08\x10\x20\x40\x80]\0|\0\0[\x01\x02\x04\x08\x10])", re.S)     # the usual settings, and a window of 64 KB to 256 MB
LARGEST = 256 << 20            # of one packed piece, unpacked
MOST = 12000                   # a build with more would take many minutes and hundreds of megabytes


def length(b, i, major):
    """bytes of the shader that starts at i, or 0"""
    p, n = i + 4, 0
    while p + 4 <= len(b) and n < 1 << 16:
        token = int.from_bytes(b[p:p + 4], "little")
        op = token & 0xFFFF
        if token == END:
            return p + 4 - i if n else 0
        if token >> 31 or op > 96 and op not in (COMMENT, PHASE):
            return 0
        p += 4
        if op == COMMENT:
            p += 4 * (token >> 16)
        elif major >= 2:
            words = token >> 24 & 15
            for k in range(1 if op in (DEF, DEFB, DEFI) else words):    # each register is marked. Constants are plain numbers
                if b[p + 4 * k + 3:p + 4 * k + 4] < b"\x80":
                    return 0
            p += 4 * words
        elif op != PHASE and token & 0xBFFF0000:                        # only the bit for pairs may be set
            return 0
        elif op == DEF:
            p += 20
        else:                  # before 2.0 an instruction does not say its length, but the words after it are marked
            while p + 4 <= len(b) and b[p + 3] & 0x80:
                p += 4
        n += op not in (0, COMMENT)
    return 0


def shaders(b, found):
    for version in VERSIONS:
        i = b.find(version)
        while i >= 0:
            n = length(b, i, version[1])
            if n:
                found.add(bytes(b[i:i + n]))
            i = b.find(version, i + (n or 1))


def unpack(b, i):
    """(content, where it ends) of the zlib stream at i, or None"""
    d, parts, size, p = zlib.decompressobj(), [], 0, i
    try:
        while not d.eof and p < len(b) and size <= LARGEST:
            parts.append(d.decompress(b[p:p + (1 << 16)]))
            size += len(parts[-1])
            p += 1 << 16
    except zlib.error:
        return None
    return (b"".join(parts), min(p, len(b)) - len(d.unused_data)) if d.eof else None


def streams(b, found, shaders):
    at = {z: b.find(z) for z in ZLIB}
    while any(i >= 0 for i in at.values()):
        z = min((z for z in ZLIB if at[z] >= 0), key=at.get)
        got, after = unpack(b, at[z]), at[z] + 1
        if got:
            shaders(got[0], found)
            after = got[1]
        for y in ZLIB:
            if 0 <= at[y] < after:
                at[y] = b.find(y, after)


def unlzma(head, b, i):
    """what the LZMA stream whose data starts at i holds, as far as it unpacks. Its end is often not marked, and what
    follows it in the file then stops the decoder: the bytes before that are good."""
    d, parts, size, p, step = lzma.LZMADecompressor(lzma.FORMAT_ALONE), [], 0, i, 4096
    d.decompress(head)
    while not d.eof and p < len(b) and size <= LARGEST:
        try:
            parts.append(d.decompress(b[p:p + step]))
        except lzma.LZMAError:
            if step == 1:
                break
            d, step = lzma.LZMADecompressor(lzma.FORMAT_ALONE), 1       # a failed call keeps what it had: get here again, then go by bytes
            d.decompress(head)
            d.decompress(b[i:p])
            continue
        size += len(parts[-1])
        p += step
    return b"".join(parts)


def lzma_streams(b, found, shaders):
    for m in LZMA.finditer(b):
        i, unknown = m.end(), b"\xff" * 8
        size = b[i:i + 8]                       # an .lzma file says how much it holds. An archive of a game's own often leaves that out
        if b[i + 8:i + 9] == b"\0" and (size == unknown or 0 < int.from_bytes(size, "little") <= LARGEST):
            shaders(unlzma(m[0] + size, b, i + 8), found)
        if b[i:i + 1] == b"\0":                 # the data itself starts with a zero
            shaders(unlzma(m[0] + unknown, b, i), found)


def look(path, shaders=shaders):
    """the shaders in one file. shaders: adds those in some bytes to a set"""
    found = set()
    try:
        if not os.path.getsize(path):
            return found
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as z:
                for m in z.infolist():
                    if 0 < m.file_size <= LARGEST and not m.flag_bits & 1:
                        try:
                            b = z.read(m)
                        except (zipfile.BadZipFile, zlib.error, NotImplementedError, EOFError):
                            continue
                        shaders(b, found)
                        streams(b, found, shaders)
                        lzma_streams(b, found, shaders)
        else:
            with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as b:
                shaders(b, found)
                streams(b, found, shaders)
                lzma_streams(b, found, shaders)
    except (OSError, ValueError, zipfile.BadZipFile) as e:
        print(f"{path} cannot be searched: {e}", file=sys.stderr)
    return found


def find(folder, jobs=0, look=look):
    files = [os.path.join(root, n) for root, _, names in os.walk(folder) for n in names if os.path.isfile(os.path.join(root, n))]
    files.sort(key=os.path.getsize, reverse=True)
    found = set()
    with ProcessPoolExecutor(jobs or max(1, min(8, (os.cpu_count() or 2) - 2))) as pool:
        for some in pool.map(look, files):
            found |= some
    return found


def write(found, recipes):
    """How many of them are shaders. Their recipes go in the folder."""
    recipes = Path(recipes)
    recipes.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        tool = Path(tmp) / "d3d9_recipes"
        subprocess.run(["clang", "-O1", "-w", "-DDAISY_BUILDER", "-o", tool, HERE / "tools/d3d9_recipes.c",
                        HERE / "runtime/d3d9_shader.c", HERE / "runtime/d3d9_ff.c"], check=True)
        r = subprocess.run([tool, recipes], input=b"".join(struct.pack("<I", len(s) // 4) + s for s in sorted(found)),
                           stdout=subprocess.PIPE, check=True)
    return int(r.stdout)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("game", type=Path)
    p.add_argument("recipes", type=Path)
    p.add_argument("--jobs", type=int, default=0)
    args = p.parse_args()
    if not args.game.is_dir():
        p.error(f"{args.game} is not a folder")
    found = find(args.game, args.jobs)
    if len(found) > MOST:
        print(f"The game has {len(found)} shaders, too many to prepare them all")
    else:
        print(f"Shaders found in the game's files: {write(found, args.recipes) if found else 0}")
