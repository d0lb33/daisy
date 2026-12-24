"""The Android build (docs/ANDROID.md): a Windows program built for a shell, run there when a device is given, and the
unpacking of DXT textures for the phones that cannot read them."""
import os, re, shutil, struct, subprocess, sys, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]; sys.path[:0] = [str(ROOT / 'tools')]


def has_ndk():
    try: import build_android; build_android.toolchain(); return True
    except (ImportError, SystemExit): return False


def text_between(path, start, end):
    t = (ROOT / path).read_text(); i = t.index(start); return t[i:t.index(end, i)]


class Dxt(unittest.TestCase):
    """Blocks worked out by hand from Microsoft's description of the format."""
    def unpack(self, fmt, w, h, data):
        code = text_between('runtime/portable/d3d9_gl.c', 'static void dxt_block(', 'static void send_sub(')
        main = 'int main(int c, char **v) { static uint8_t in[4096], out[65536]; int w = atoi(v[2]), h = atoi(v[3]); fread(in, 1, sizeof in, stdin); dxt_unpack(in, atoi(v[1]), w, h, 1, out); fwrite(out, 4, w * h, stdout); }'
        with tempfile.TemporaryDirectory() as t:
            src = Path(t, 'dxt.c'); src.write_text('#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\nenum { BC1 = 1, BC2, BC3 };\ntypedef struct fmtinfo fmtinfo;\n' + code + main)
            r = subprocess.run(['cc', '-w', '-fsanitize=address,undefined', '-o', t + '/dxt', str(src)], capture_output=True, text=True); self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([t + '/dxt', str(fmt), str(w), str(h)], input=data, capture_output=True); self.assertEqual(r.returncode, 0, r.stderr); return [tuple(r.stdout[i:i + 4]) for i in range(0, len(r.stdout), 4)]

    RED, BLUE = 0xf800, 0x001f

    def test_dxt1(self):
        four = struct.pack('<HHI', self.RED, self.BLUE, 0b11100100)              # the first row: colours 0, 1, 2, 3
        self.assertEqual(self.unpack(1, 4, 4, four)[:4], [(255, 0, 0, 255), (0, 0, 255, 255), (170, 0, 85, 255), (85, 0, 170, 255)])
        three = struct.pack('<HHI', self.BLUE, self.RED, 0b11100100)             # the smaller first: a middle colour and a clear one
        self.assertEqual(self.unpack(1, 4, 4, three)[:4], [(0, 0, 255, 255), (255, 0, 0, 255), (127, 0, 127, 255), (0, 0, 0, 0)])

    def test_dxt3_and_dxt5(self):
        colour = struct.pack('<HHI', self.BLUE, self.RED, 0b11100100)            # always four colours here
        row = self.unpack(2, 4, 4, bytes([0x10, 0xf8]) + bytes(6) + colour)[:4]
        self.assertEqual(row, [(0, 0, 255, 0), (255, 0, 0, 17), (85, 0, 170, 136), (170, 0, 85, 255)])
        row = self.unpack(3, 4, 4, bytes([255, 0]) + (0 | 1 << 3 | 2 << 6 | 7 << 9).to_bytes(6, 'little') + colour)[:4]
        self.assertEqual([p[3] for p in row], [255, 0, 218, 36])
        row = self.unpack(3, 4, 4, bytes([0, 255]) + (2 | 5 << 3 | 6 << 6 | 7 << 9).to_bytes(6, 'little') + colour)[:4]
        self.assertEqual([p[3] for p in row], [51, 204, 0, 255])

    def test_small_and_odd_sizes(self):
        block = struct.pack('<HHI', self.RED, self.BLUE, 0)
        self.assertEqual(self.unpack(1, 1, 1, block), [(255, 0, 0, 255)]); self.assertEqual(self.unpack(1, 6, 2, block * 2), [(255, 0, 0, 255)] * 12)


@unittest.skipUnless(has_ndk(), "needs Android's SDK and NDK")
class Program(unittest.TestCase):
    """Set ANDROID_SERIAL (adb devices) to run the program too."""
    def test_program(self):
        try: import capstone
        except ImportError: self.skipTest('needs Capstone')
        with tempfile.TemporaryDirectory() as t:
            exe = ROOT / 'tests/ipados/data/loader-test.exe'; r = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/build_android.py'), str(exe), t, '--auto', '--shell'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr); game = Path(t, 'shell/libgame.so').read_bytes(); self.assertEqual(game[:5], b'\x7fELF\2')
            at, size, count = struct.unpack_from('<Q', game, 32)[0], *struct.unpack_from('<HH', game, 54)
            load = [struct.unpack_from('<IIQQQQQQ', game, at + i * size) for i in range(count)]; self.assertTrue(all(p[7] >= 16384 for p in load if p[0] == 1), 'pages of 16 KB')
            serial = os.environ.get('ANDROID_SERIAL')
            if not serial: return
            import build_android
            adb = [os.path.join(os.path.dirname(os.path.dirname(build_android.toolchain()[1])), 'platform-tools', 'adb'), '-s', serial]; d = '/data/local/tmp/transplant-test'
            try:
                for c in (['shell', f'mkdir -p {d}/root/data'], ['push', t + '/shell/boot', d], ['push', t + '/shell/libgame.so', d], ['push', str(exe), d + '/root/data/']): subprocess.run(adb + c, check=True, capture_output=True)
                r = subprocess.run(adb + ['shell', f"PE2_TRACE_NAT='*' {d}/boot {d}/libgame.so {d}/root"], capture_output=True, text=True, timeout=60)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr); self.assertIn('SetLastError(0x1234', r.stdout + r.stderr); self.assertIn('SetLastError(0x1235', r.stdout + r.stderr)
            finally: subprocess.run(adb + ['shell', 'rm -r ' + d], capture_output=True)

def windows_program(src, imports, out, include=()):
    """a 64-bit Windows program from one C file, with clang, lld-link and no SDK; False where this computer lacks them"""
    import build_android
    bin_ = build_android.toolchain()[0]; lld = shutil.which('lld-link')
    if not lld: return False
    d = Path(out).parent; d.mkdir(exist_ok=True); w = Path(tempfile.mkdtemp(dir=d.parent)); libs = []
    for dll, names in imports.items():
        (w / (dll + '.def')).write_text(f'LIBRARY {dll}.dll\nEXPORTS\n' + '\n'.join(names.split()) + '\n'); libs.append(str(w / (dll + '.lib')))
        subprocess.run([os.path.join(bin_, 'llvm-dlltool'), '-m', 'i386:x86-64', '-d', str(w / (dll + '.def')), '-l', libs[-1]], check=True)
    subprocess.run([os.path.join(bin_, 'clang'), '-target', 'x86_64-pc-windows-msvc', '-O1', '-w', '-fno-stack-protector', '-mno-stack-arg-probe', *('-I' + str(i) for i in include), '-c', str(src), '-o', str(w / 'p.obj')], check=True)
    subprocess.run([lld, '/nologo', '/nodefaultlib', '/subsystem:console', '/entry:start', '/dynamicbase', '/out:' + str(out), str(w / 'p.obj'), *libs], check=True); return True


@unittest.skipUnless(has_ndk(), "needs Android's SDK and NDK")
class Program64(unittest.TestCase):
    """64-bit programs. Set ANDROID_SERIAL to run them too: each says ok or FAIL for what it tries, and ends with code 3."""
    def play(self, src, imports, shaders=False):
        try: import capstone
        except ImportError: self.skipTest('needs Capstone')
        with tempfile.TemporaryDirectory() as t:
            exe = Path(t, 'game', src + '.exe'); more = []; inc = []
            if shaders:
                if not shutil.which('glslangValidator') or not shutil.which('spirv-opt'): self.skipTest('needs glslang and spirv-tools')
                for c in ([sys.executable, '-B', str(ROOT / 'tests/ios/dxbc_asm.py'), t + '/dxbc'], [sys.executable, '-B', str(ROOT / 'tools/build_vulkan_lib.py'), t + '/dxbc', t + '/spk']):
                    r = subprocess.run(c, capture_output=True, text=True); self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn('0 not', r.stdout); more = [t + '/spk/shaders.spk']; inc = [t + '/dxbc']
            if not windows_program(ROOT / 'tests/ios' / (src + '.c'), imports, exe, inc): self.skipTest('needs lld-link')
            r = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/build_android.py'), str(exe), t + '/out', '--auto', '--shell'], capture_output=True, text=True); self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            serial = os.environ.get('ANDROID_SERIAL')
            if not serial: return
            import build_android
            adb = [os.path.join(os.path.dirname(os.path.dirname(build_android.toolchain()[1])), 'platform-tools', 'adb'), '-s', serial]; d = '/data/local/tmp/transplant-test64'; files = '/sdcard/transplant-test64'
            try:
                for c in (['shell', f'mkdir -p {d} {files}'], ['push', t + '/out/shell/boot', t + '/out/shell/libgame.so', d], ['push', str(exe), *more, files]): subprocess.run(adb + c, check=True, capture_output=True)
                r = subprocess.run(adb + ['shell', f'{d}/boot {d}/libgame.so {files}'], capture_output=True, text=True, timeout=120); said = r.stdout + r.stderr
                self.assertEqual(r.returncode, 3, said); self.assertNotIn('FAIL', said); self.assertGreater(said.count('ok   '), 10, said)
            finally: subprocess.run(adb + ['shell', f'rm -r {d} {files}'], capture_output=True)

    def test_windows(self):
        user = 'RegisterClassExW CreateWindowExW DefWindowProcW ShowWindow PeekMessageW GetClientRect DispatchMessageW SendMessageW PostMessageW SetTimer DestroyWindow GetSystemMetrics'
        lines = [l for l in (ROOT / 'tests/ios/android64.c').read_text().split('\n') if l.startswith('I ')]
        names = {n for l in lines for n in re.findall(r'(?:\*|\s)(\w+)\((?!\*)', l)} - set(user.split()) - {'int'}
        self.play('android64', {'kernel32': ' '.join(sorted(names)), 'user32': user, 'msvcrt': '__C_specific_handler'})

    def test_direct3d_11(self):
        self.play('android_d3d11', {'kernel32': 'GetStdHandle WriteFile ExitProcess Sleep', 'user32': 'GetClientRect CreateWindowExW PeekMessageW RegisterClassExW DefWindowProcW DispatchMessageW', 'd3d11': 'D3D11CreateDeviceAndSwapChain'}, shaders=True)


if __name__ == '__main__': unittest.main()
