"""tools/rebuild_ios64.py: where an added DLL goes. The whole tool is covered by rebuild64.sh."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(HERE / "tools"), str(HERE)]
try:
    import capstone  # noqa: F401
    import rebuild_ios64 as r
except ImportError:
    r = None


@unittest.skipUnless(r, "needs Capstone")
class Add(unittest.TestCase):
    ORDER = [("unity.dll", {"kernel32.dll", "plug.dll"}), ("base.dll", set()), ("game.dll", {"base.dll"}), ("game.exe", {"unity.dll"})]

    def test_load_order(self):
        self.assertEqual(r.load_position("new.dll", {"kernel32.dll"}, self.ORDER), 3)   # last, before the program
        self.assertEqual(r.load_position("plug.dll", set(), self.ORDER), 0)             # before the module that needs it
        self.assertEqual(r.load_position("new.dll", {"game.dll"}, self.ORDER), 3)
        with self.assertRaises(SystemExit):
            r.load_position("plug.dll", {"game.dll"}, self.ORDER)

    def test_address(self):
        mods = [(0x716A000000, 0x1BB1000), (0x717C000000, 0xA5000), (0x140000000, 0x5000)]
        at = r.free_base(0x80000, mods, "iphoneos")
        self.assertTrue(r.build_ios.DEVICE_FLOOR64 <= at and at + 0x80000 <= 0x716A000000 and at % 0x1000000 == 0, hex(at))
        with self.assertRaises(SystemExit):
            r.free_base(6 << 30, mods, "iphoneos")
        with self.assertRaises(SystemExit):
            r.free_base(0x80000, [(0x7041000000, 0x1000)], "iphoneos")
        self.assertGreaterEqual(r.free_base(0x80000, [(1 << 40, 0x2345678)], "iphonesimulator"), (1 << 40) + 0x2345678)

    def test_imports_of_a_translated_image(self):
        with tempfile.TemporaryDirectory() as t:
            subprocess.run([sys.executable, HERE / "tests/ios/tiny_dll.py", Path(t) / "b.dll", "a.dll"], check=True)
            pe = r.pe64.PE64(str(Path(t) / "b.dll"))
            self.assertEqual(r.imported(pe.img[:pe.size]), {"a.dll"})


if __name__ == "__main__":
    unittest.main()
