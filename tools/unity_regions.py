#!/usr/bin/env python3
"""Make a Unity player reserve addresses in 32 MB regions instead of 256 MB ones.

  unity_regions.py <UnityPlayer.dll> <new file>

Every allocator of a 64-bit Unity player takes its memory from regions of 256 MB on a 256 MB boundary, and a table maps
an address to its allocator by the address's upper bits. The engine starts about twenty allocators, most of them nearly
empty, so it takes about 5 GB of addresses before the first frame. Windows and macOS have plenty; an iPhone app has a few
GB in all, in pieces, and the engine crashed when a region was refused. With 32 MB regions the same start takes 0.6 GB.

The size is a constant in a few instructions of the allocator: shifts by 28, masks and roundings. This finds the table's
lookup function by its code and changes those instructions and nothing else; their lengths stay the same. A player whose
instructions are not the known set is refused. The game's own file is not changed: the output is only what gets translated.
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))

OLD, NEW = 28, 25
# the lookup: and rdx,-1<<28; mov r10,rcx; mov r8,rdx; shr r8,28; movsxd rax,r8d; shr rax,12
LOOKUP = bytes.fromhex("4881e2000000f0" "4c8bd1" "4c8bc2" "49c1e81c" "4963c0" "48c1e80c")
BEFORE, AFTER = 0x2000, 0x8000                 # the allocator's code around it
KNOWN = {"shift": 7, "mask": 4, "round": 3, "align": 1, "size": 1}


class Unknown(Exception):
    pass


def sites(code):
    """[(offset of the constant, its new bytes, kind)] in the allocator's code around the lookup function in `code`."""
    at = code.find(LOOKUP)
    if at < 0 or code.find(LOOKUP, at + 1) >= 0:
        raise Unknown("this player has no allocator table of the known kind")
    lo, hi = max(0, at - BEFORE), min(len(code), at + AFTER)
    le = lambda v: (v & 0xffffffff).to_bytes(4, "little")
    size, mask, rnd = le(1 << OLD), le(-(1 << OLD)), le((1 << OLD) - 1)
    out = []
    for i in range(lo, hi - 11):
        b = code[i:i + 11]
        if b[0] in (0x48, 0x49) and b[1] == 0xc1 and b[2] & 0xc0 == 0xc0 and b[2] >> 3 & 7 in (4, 5) and b[3] == OLD:
            out.append((i + 3, bytes([NEW]), "shift"))                                # shl/shr r64, 28
        elif b[0] in (0x48, 0x49) and b[1] == 0x81 and b[2] & 0xf8 == 0xe0 and b[3:7] == mask:
            out.append((i + 3, le(-(1 << NEW)), "mask"))                              # and r64, -1 << 28
        elif b[0] in (0x48, 0x49) and b[1] == 0x81 and b[2] & 0xf8 == 0xc0 and b[3:7] == rnd:
            out.append((i + 3, le((1 << NEW) - 1), "round"))                          # add r64, (1 << 28) - 1
        elif b[0] & 0xf8 == 0x48 and b[1] == 0x8d and b[2] & 0xc0 == 0x80 and b[2] & 7 != 4 and b[3:7] == rnd:
            out.append((i + 3, le((1 << NEW) - 1), "round"))                          # lea r64, [r64 + (1 << 28) - 1]
        elif b[0] == 0xb8 and b[1:5] == size and b[5] in (0x48, 0x49) and b[6] == 0xf7 and b[7] & 0xf8 == 0xf0:
            out.append((i + 1, le(1 << NEW), "align"))                                # mov eax, 1 << 28; div r64
        elif b[0] in (0x48, 0x49) and b[1] == 0xc7 and b[2] & 0xf8 == 0 and b[2] & 7 not in (4, 5) and b[3:7] == size:
            out.append((i + 3, le(1 << NEW), "size"))                                 # mov qword [r64], 1 << 28
    found = {k: sum(s[2] == k for s in out) for k in KNOWN}
    if found != KNOWN:
        raise Unknown(f"this player's allocator is not the known one: {found}, not {KNOWN}")
    return out


def patch(data):
    """The PE file's bytes with smaller regions. Raises Unknown when it is not a player this can change."""
    pe = int.from_bytes(data[60:64], "little")
    if data[:2] != b"MZ" or data[pe:pe + 4] != b"PE\0\0":
        raise Unknown("not a Windows program")
    n, opt = int.from_bytes(data[pe + 6:pe + 8], "little"), int.from_bytes(data[pe + 20:pe + 22], "little")
    for k in range(n):
        h = pe + 24 + opt + 40 * k
        if data[h:h + 8].rstrip(b"\0") == b".text":
            size, raw = int.from_bytes(data[h + 16:h + 20], "little"), int.from_bytes(data[h + 20:h + 24], "little")
            out = bytearray(data)
            for at, new, _ in sites(data[raw:raw + size]):
                out[raw + at:raw + at + len(new)] = new
            return bytes(out)
    raise Unknown("no code section")


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    src, dst = map(Path, sys.argv[1:])
    if dst.exists():
        raise SystemExit(f"{dst} exists already")
    try:
        new = patch(src.read_bytes())
    except Unknown as e:
        raise SystemExit(f"{src.name}: {e}")
    dst.write_bytes(new)
    print(f"{src.name}: regions of {1 << NEW >> 20} MB instead of {1 << OLD >> 20} MB ({sum(KNOWN.values())} instructions)")


if __name__ == "__main__":
    main()
