#!/usr/bin/env python3
"""Package the static Xbox 360 option of Colou's Controller Button Icons 1.0.
Only this exact, known revision contains the two plain P3D records below.
No script execution, generic LMLM parsing, game files or network access.
"""
import argparse
import hashlib
import json
import struct
import subprocess
import zipfile
from pathlib import Path

RAR = "6b08e74bbb190a65a0f1e9c6b9fb3c159d6de7248b22a905ecf01c53cb487fa3"
LMLM = "4b8765aed87ef8bf9712c7fcb7ea59212861284bd502a179e2064fb50acad634"
RECORDS = {"frontend": (40960, 4826259), "ingame": (33817600, 1116304)}


def convert(source, output, action_a=False):
    if source.stat().st_size > 42_000_000:
        raise ValueError("Unexpected package size")
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() == RAR:
        data = subprocess.run(["/usr/bin/tar", "-xOf", "-", "ControllerButtonIcons.lmlm"],
                              input=data, stdout=subprocess.PIPE, check=True).stdout
    if hashlib.sha256(data).hexdigest() != LMLM:
        raise ValueError("Expected the original Controller Button Icons 1.0 RAR or LMLM")
    info = {"name": "Controller Button Icons · Xbox 360", "version": "1.0",
            "description": "Colou’s Hit & Run icons. Cosmetic only. Some PC prompts and action bindings can differ."}
    if action_a:
        info["name"] += " (A for action)"
        info["description"] = "Colou’s Xbox 360 icons with A for action. Tutorial text still uses keyboard names."
    with zipfile.ZipFile(output, "x", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("manifest.json", json.dumps(info))
        for name, (offset, size) in RECORDS.items():
            record = data[offset:offset+size]
            if struct.unpack_from("<4sII", record) != (b"P3D\xff", 12, size) or len(record) != size:
                raise ValueError("Invalid P3D record")
            if name == "ingame" and action_a:
                # Scrooby resource reference only. Both names have the same byte length.
                action = rb"images\action.png"
                accept = rb"images\accept.png"
                if record.count(action) != 1 or accept not in record:
                    raise ValueError("Unexpected action prompt layout")
                record = record.replace(action, accept)
            archive.writestr(f"files/art/frontend/scrooby/{name}.p3d", record)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--action-a", action="store_true", help="Use the A icon for the PC action binding")
    args = parser.parse_args()
    convert(args.source, args.output, args.action_a)
