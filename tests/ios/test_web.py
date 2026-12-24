"""The WebAssembly build (docs/WEB.md): the bundled Windows program reads its data and calls Windows, in Node."""
import shutil, subprocess, sys, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which('emcc') and shutil.which('node'), 'needs Emscripten and Node')
class Web(unittest.TestCase):
    def test_program_runs(self):
        try: import capstone
        except ImportError: self.skipTest('needs Capstone')
        with tempfile.TemporaryDirectory() as t:
            game = Path(t) / 'root/data'; game.mkdir(parents=True); shutil.copy(ROOT / 'tests/ipados/data/loader-test.exe', game)
            r = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/build_web.py'), str(game / 'loader-test.exe'), t + '/out', '--auto', '--node'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            js = "import create from '%s'; await create({arguments: ['%s'], preRun: [m => { m.ENV.PE2_TRACE_NAT = '*'; }]});" % (Path(t, 'out/node/game.mjs').as_uri(), Path(t, 'root'))
            start = Path(t, 'start.mjs'); start.write_text(js)
            r = subprocess.run(['node', str(start)], capture_output=True, text=True, timeout=30)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn('SetLastError(0x1234', r.stdout + r.stderr); self.assertIn('SetLastError(0x1235', r.stdout + r.stderr)


if __name__ == '__main__': unittest.main()
