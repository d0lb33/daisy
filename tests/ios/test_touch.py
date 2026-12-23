"""Exercise the XInput snapshot without requiring UIKit or a controller."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class ControllerTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "needs a C compiler")
    def test_sampling(self):
        source = Path(__file__).with_name("touch.c")
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "touch"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", source,
                            "-o", exe, "-lm"], check=True)
            subprocess.run([exe], check=True)
