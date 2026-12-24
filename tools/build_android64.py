"""The 64-bit half of build_android.py: Windows programs of the PE32+ kind, which run on the runtime in w64/.

The translated code is C that any ARM64 compiler takes. What a Mac's linker and assembler want of it is rewritten for
Android's here (adapt), which also moves the modules: an Android process has its libraries anywhere in the upper
addresses, and nothing of its own between 4 GB and them."""
import concurrent.futures as cf, glob, os, re, struct, subprocess, sys, time
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path[:0] = [HERE, os.path.join(HERE, 'tools'), os.path.join(HERE, 'pe2mac')]
import build_ios

CPU = ['-march=armv8.4-a', '-mtune=cortex-x2']           # the translated code loads as those since 2022 can
BASE = 0x200000000                                         # where the modules go
# parts of w64/ with no counterpart here: the Mac's windows, drawing, fonts, .NET, Windows Media Player, D3D9 and Steam's own library
SKIP = re.compile(r'^(wpf|wmpn|d9|managed|dwrite|wic|cert|steam64|a64glue|seh\.s)|\.m$')
OBJC = ('sys.m', 'more.m', 'game.m')                       # these have a plain C part, which is all that is built


def modules(src):
    """[(prefix, base, size, entry, name)] of a folder of translated code"""
    out = []
    for s in sorted(glob.glob(os.path.join(src, 'm*.s')), key=lambda p: int(re.search(r'm(\d+)\.s$', p)[1])):
        t = open(s).read(); base, size, entry = (int(x, 0) for x in re.search(r'_mod:\n\.quad (\S+), (\S+), (\S+)', t).groups())
        out.append((os.path.basename(s)[:-2], base, size, entry, bytes(int(x) for x in re.search(r'\.byte (.*)', t)[1].split(',')).rstrip(b'\0').decode('utf-8', 'surrogateescape')))
    return out


def adapt_c(job):
    """one file of translated code: the modules' addresses moved, sections by the names ELF has"""
    src, dst, spans, delta = job; t = open(src).read(); name = os.path.basename(src)
    if delta:
        def move(m):
            a = int(m[1], 16); return f'{a - delta:x}' if any(lo <= a <= hi for lo, hi in spans) else m[1]
        t = re.sub(r'(?<=0x)([0-9a-f]{9,12})(?=u?l*\b)', move, t); t = re.sub(r'(?<=_B)([0-9a-f]{9,12})\b', move, t)
    t = re.sub(r'^\s*/\* [0-9a-f]+ .*\*/\n', '', t, flags=re.M)                                    # the Windows code in comments
    t = re.sub(r'#define A64_ROWS "__TEXT,__(\w+)"', r'#define A64_ROWS "\1rows,\\"a\\""', t)
    t = re.sub(r'__asm__\("section\$(start|end)\$__TEXT\$__(\w+)"\)', lambda m: f'__asm__("__{"start" if m[1] == "start" else "stop"}_{m[2]}rows") __attribute__((weak, visibility("hidden")))', t)
    open(dst, 'w').write(t)


def adapt(src, out, mods):
    """OUT holds SRC as Android's tools take it; made again only when it changed. Returns the C files in order, and the assembly."""
    here = __file__; high = [(b, b + n) for _, b, n, _, _ in mods if b >= 1 << 36]; delta = (min(high)[0] & ~0xffffffff) - BASE if high else 0; os.makedirs(out, exist_ok=True); jobs, files, asm = [], [], []
    for p, base, size, entry, name in mods:
        d = os.path.join(out, p + '_a64'); os.makedirs(d, exist_ok=True)
        for f in sorted(os.listdir(os.path.join(src, p + '_a64'))):
            a, b = os.path.join(src, p + '_a64', f), os.path.join(d, f)
            if f.endswith('.c'): files.append((b, d))
            if not os.path.exists(b) or os.path.getmtime(b) < max(os.path.getmtime(a), os.path.getmtime(here)): jobs.append((a, b, high, delta))
        img, s = os.path.join(out, p + '.img'), os.path.join(out, p + '.s'); asm.append(s)
        if not os.path.exists(s) or os.path.getmtime(s) < max(os.path.getmtime(os.path.join(src, p + '.img')), os.path.getmtime(here)):
            d = bytearray(open(os.path.join(src, p + '.img'), 'rb').read()); by = delta if base >= 1 << 36 else 0; rebase(d, base, size, by); open(img, 'wb').write(d); nm = name.encode('utf-8', 'surrogateescape') + b'\0'
            open(s, 'w').write(f'.section .rodata.{p}img,"a"\n.p2align 14\n.globl {p}_img\n.hidden {p}_img\n{p}_img:\n.incbin "{img}"\n.data\n.p2align 3\n{p}_slot:\n.quad 0\n.section .data.rel.ro,"aw"\n.p2align 3\n.globl {p}_mod\n.hidden {p}_mod\n{p}_mod:\n'
                               f'.quad {base - by:#x}, {size:#x}, {entry:#x}\n.quad {p}_slot\n.byte {", ".join(map(str, nm))}\n.section .note.GNU-stack,"",%progbits\n')
    if jobs:
        t0 = time.time()
        with cf.ProcessPoolExecutor(max(1, (os.cpu_count() or 4) - 2)) as ex: list(ex.map(adapt_c, jobs, chunksize=2))
        print(f'{len(jobs)} files of translated code made ready for Android{f", and moved by {delta:#x}" if delta else ""}, in {time.time() - t0:.0f} s', flush=True)
    return files, asm


def rebase(d, base, size, delta):
    """the addresses inside an image, which its own table lists"""
    if not delta: return
    pe = struct.unpack_from('<I', d, 0x3c)[0]; at, n = struct.unpack_from('<II', d, pe + 24 + 112 + 40); end = at + n
    while at < end:
        page, k = struct.unpack_from('<II', d, at)
        if not k: break
        for i in range(at + 8, at + k, 2):
            e = struct.unpack_from('<H', d, i)[0]
            if e >> 12 == 10:
                v, = struct.unpack_from('<Q', d, page + (e & 4095))
                if base <= v <= base + size: struct.pack_into('<Q', d, page + (e & 4095), v - delta)
        at += k


def translate(gamedir, exe_path, dlls, auto, src, jobs):
    order, files, _ = build_ios.modules64(gamedir, exe_path, dlls, auto); print('modules:', ' '.join(order), flush=True); os.makedirs(src, exist_ok=True); at, work = BASE, []
    from pe2mac import pe64
    for i, f in enumerate(order):
        n = pe64.PE64(files[f]).size; s = os.path.join(src, f'm{i}.s'); tools = [os.path.join(HERE, 'pe2mac', x) for x in os.listdir(os.path.join(HERE, 'pe2mac')) if x.endswith('.py')]
        if not os.path.exists(s) or os.path.getmtime(s) < max(map(os.path.getmtime, tools + [files[f]])) or f'{at:#x}' not in open(s).read(): work.append((files[f], f'm{i}', at, src))
        at = (at + n + 0x2ffffff) & ~0xffffff
    with cf.ProcessPoolExecutor(min(jobs, 4)) as ex:
        for _, msg, _, _ in ex.map(build_ios._lift64, work): print(msg, flush=True)


def thunk(job):
    f, o, cc = job; newest = max(os.path.getmtime(p) for p in [f, os.path.join(HERE, 'tools', 'a64thunks.py'), *glob.glob(os.path.join(HERE, 'w64', '*.h')), *glob.glob(os.path.join(HERE, 'runtime', 'portable', '**', '*.h'), recursive=True)])
    if os.path.exists(o) and os.path.getmtime(o) > newest: return
    r = subprocess.run([sys.executable, '-I', '-B', os.path.join(HERE, 'tools', 'a64thunks.py'), f, o, *(['-x', 'c'] if f.endswith('.m') else []), *cc[1:]], capture_output=True, text=True, env=dict(os.environ, PATH=os.path.dirname(cc[0]) + os.pathsep + os.environ['PATH']))
    if r.returncode: raise SystemExit(f'thunks of {f}: {r.stdout[-1500:]}{r.stderr[-3000:]}')


def units(gamedir, exe_path, a, out, ndk, common):
    """[(source, object, flags)] in the order they are linked in, the modules' files, and more for the linker"""
    src = os.path.abspath(a.translated) if a.translated else os.path.join(out, 'src64'); w = os.path.join(HERE, 'w64'); rt = os.path.join(HERE, 'runtime'); port = os.path.join(rt, 'portable64'); obj = os.path.join(out, 'obj')
    if not a.translated: translate(gamedir, exe_path, a.dlls, a.auto, src, a.jobs)
    mods = modules(src); exe = os.path.basename(exe_path).lower()
    if not mods or mods[-1][4] != exe: raise SystemExit(f'{src} is not a translation of {exe}')
    files, asm = adapt(src, os.path.join(out, 'code'), mods); gen = os.path.join(out, 'gen'); os.makedirs(gen, exist_ok=True)
    inc = ['-I' + HERE, '-I' + w, '-I' + os.path.join(rt, 'arm64')]
    host = ['-include', os.path.join(rt, 'portable', 'host64.h'), '-fblocks', '-I' + os.path.join(rt, 'portable', 'include'), *inc, '-I' + rt, '-I' + port, '-I' + os.path.join(rt, 'android'), '-DDAISY_EXTERNAL_W64_IMAGES=1']
    sub = os.path.relpath(os.path.dirname(exe_path), gamedir); sub = '' if sub == '.' else sub
    q = lambda s: '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'
    def write(n, t):
        p = os.path.join(gen, n)
        if not os.path.exists(p) or open(p).read() != t: open(p, 'w').write(t)
        return p
    mark = '__attribute__((used, aligned(16))) void a64lift_%s(void) { __asm__ volatile("nop"); }\n'
    lifted = [(write('mark_a.c', mark % 'begin'), []), *((f, ['-I' + d]) for f, d in files), (write('mark_z.c', mark % 'end'), [])]
    out_units = [(f, os.path.join(obj, '64_' + os.path.basename(f) + '.o'), ['-O2', *CPU, *more, *inc]) for f, more in lifted]
    text = build_ios.mods_source([m[0] for m in mods], []) + f'const char *app_sub64 = {q(sub)}, *app_args64 = {q(a.args)};\nint w64_offline = {int(a.offline)};\n'
    natives = [os.path.join(w, f) for f in sorted(os.listdir(w)) if f.endswith(('.c', '.m')) and (f in OBJC or not SKIP.search(f))] + sorted(glob.glob(os.path.join(port, '*.c'))); cc = [os.path.join(ndk, 'clang'), '-target', 'aarch64-linux-android29', *CPU, *host]
    jobs = [(f, os.path.join(gen, os.path.splitext(os.path.basename(f))[0] + '.a64.c'), cc) for f in natives if 'W64(' in open(f).read() or os.path.dirname(f) == w]
    with cf.ThreadPoolExecutor(max(1, a.jobs)) as ex: list(ex.map(thunk, jobs))
    made = {j[0]: j[1] for j in jobs}
    plain = [made.get(f, f) for f in natives] + [os.path.join(w, 'a64glue.c'), os.path.join(rt, 'android', 'android_host.c'), os.path.join(rt, 'android', 'host64.c')]
    out_units += [(f, os.path.join(obj, 'rt_' + os.path.basename(f) + '.o'), ['-O2', *CPU, *(['-x', 'c'] if f.endswith('.m') else []), *host]) for f in plain]
    out_units += [(write('mods.c', text), os.path.join(obj, 'mods.o'), [*CPU, *inc, '-I' + rt])] + [(s, os.path.join(obj, os.path.basename(s) + '.o'), []) for s in asm]
    return out_units, [(m[4], m[0], m[1], m[4]) for m in mods]
