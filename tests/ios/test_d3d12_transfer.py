"""Direct3D 12 subresource transfers preserve row and slice padding on Metal."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class Transfers(unittest.TestCase):
    def test_texture_transfers(self):
        with tempfile.TemporaryDirectory() as tmp:
            probe = Path(tmp) / "probe"
            subprocess.run(["clang", "-arch", "arm64", "-O1", "-g", "-Wno-everything", *(f"-I{ROOT / d}" for d in ("w64", "runtime", "runtime/arm64")),
                            "-undefined", "dynamic_lookup", *(x for f in ("Cocoa", "Metal", "QuartzCore") for x in ("-framework", f)),
                            Path(__file__).with_name("d3d12_transfer.m"), "-o", probe], check=True)
            run = subprocess.run([probe], capture_output=True, text=True, timeout=60, env={"MTL_DEBUG_LAYER": "1"})
            self.assertEqual((run.returncode, run.stdout), (0, "texture transfers ok\n"), run.stderr[-2000:])


if __name__ == "__main__":
    unittest.main()
