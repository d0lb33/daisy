from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(sys.platform == "darwin", "needs Metal")
class PipelineCacheTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / "pipeline_cache"
        subprocess.run(["clang", "-w", "-g", "-fno-objc-arc", "-fsanitize=address,undefined", "-DDAISY_IOS_D3D9",
                        "-I", ROOT / "runtime", "-o", cls.exe, ROOT / "tests/ios/pipeline_cache.m",
                        ROOT / "runtime/d3d9_shader.c", ROOT / "runtime/d3d9_ff.c",
                        "-framework", "Foundation", "-framework", "Metal", "-framework", "QuartzCore",
                        "-Wl,-undefined,dynamic_lookup"], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def play(self, root, run):
        r = subprocess.run([self.exe, root, run], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stderr

    def test_second_run_makes_nothing_while_drawing(self):
        with tempfile.TemporaryDirectory() as root:
            self.assertIn("compiled", self.play(root, "first"))
            self.assertIn("4 of 4 pipelines ready", self.play(root, "again"))

    def test_damaged_records_are_dropped(self):
        with tempfile.TemporaryDirectory() as root:
            self.play(root, "first")
            cache = Path(root) / "pipelines.cache"
            whole = cache.read_bytes()
            size = len(whole) // 4
            # one flipped byte, then a write cut short by the app being killed
            cache.write_bytes(whole[:40] + bytes([whole[40] ^ 1]) + whole[41:] + whole[:size // 2])
            self.assertIn("preparing 3 pipelines", self.play(root, "damaged"))
            self.assertEqual(len(cache.read_bytes()), 4 * size)

    def test_damaged_recipe_is_not_used(self):
        with tempfile.TemporaryDirectory() as root:
            self.play(root, "first")
            for recipe in (Path(root) / "learn/d3d9").glob("*.recipe"):
                recipe.write_bytes(recipe.read_bytes()[:-8])
            self.assertIn("0 of 4 pipelines ready", self.play(root, "damaged"))


if __name__ == "__main__":
    unittest.main()
