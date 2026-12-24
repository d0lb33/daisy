#!/usr/bin/env python3
"""Prepare Metal resources from a Mac w64 learn folder without rebuilding the executable."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def convert(learn, output, kit):
    if output.exists():
        raise SystemExit(f"Choose a fresh output directory. Already exists: {output}")
    files = [p for p in learn.iterdir() if p.is_file() and p.suffix in
             {".dxc", ".rts", ".req", ".reqg", ".reqx", ".reqm"}]
    if not any(p.suffix.startswith(".req") for p in files):
        raise SystemExit(f"No recorded Direct3D stage requests in {learn}")
    env = os.environ.copy()
    for name, path in {"DXC": "bin/dxc", "DXASM": "bin/dxasm", "DXBC2DXIL": "bin/dxbc2dxil",
                       "DXLIB": "lib/libdxcompiler.dylib", "CONV12": "bin/conv12"}.items():
        tool = env.setdefault("DAISY_" + name, str(kit / "sc" / path))
        if not Path(tool).is_file():
            raise SystemExit(f"Missing shader tool: {tool}. Set --kit or DAISY_{name}.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        scratch = Path(tmp)
        # gsmerge rewrites DXBC inputs in place. Never pass the live capture.
        for path in files:
            shutil.copyfile(path, scratch / path.name)
        out = scratch / "out"
        out.mkdir()
        subprocess.run([sys.executable, "-I", "-B", Path(__file__).with_name("gsmerge.py"), scratch],
                       env=env, check=True)
        subprocess.run([env["DAISY_CONV12"], scratch, out], env=env, check=True)
        libraries = list(out.glob("*.metallib"))
        if not libraries:
            raise SystemExit("No Metal libraries produced")
        for lib in libraries:
            if not lib.stat().st_size or not json.loads(lib.with_suffix(".json").read_bytes()).get("EntryPoint"):
                raise SystemExit(f"Incomplete Metal function: {lib.name}")
            if lib.name.startswith("vx_") and not lib.with_suffix(".pull").is_file():
                raise SystemExit(f"Missing vertex layout: {lib.name}")
        for req in scratch.glob("*.reqx"):
            if (out / f"vx_{req.stem}.metallib").exists():
                continue
            # A passthrough GS can be folded directly into the vertex stage.
            vs, gs, *_ = req.read_text().splitlines()[0].split()
            if gs != "-" and not gs.startswith("p"):
                folded = ((int(vs, 16) * 31) % (1 << 64)) ^ int(gs, 16)
                rs = req.stem.split("_")[-1]
                if (out / f"vs_{folded:016x}_{rs}.metallib").exists():
                    continue
            raise SystemExit(f"Unresolved geometry or tessellation request: {req.name}")
        out.rename(output)
        print(f"Prepared {len(libraries)} Metal libraries in {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("learn", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--kit", type=Path, default=Path("/Applications/DAISY.app/Contents/Resources/kit"))
    args = parser.parse_args()
    convert(args.learn.resolve(), args.output.absolute(), args.kit.resolve())
