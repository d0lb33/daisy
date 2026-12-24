#!/usr/bin/env python3
"""Build a 32-bit Windows program for a desktop browser: its code is translated ahead of time and compiled to WebAssembly.

    build_web.py GAME/Program.exe OUT --auto            OUT/site: the page, the program and its workers
    build_web.py GAME/Program.exe OUT --auto --node     OUT/node/game.mjs: the same program for Node, for tests

The game's own files never go into OUT/site: the page asks for them and keeps them in the browser's private store.
Needs Emscripten (emcc on the PATH). Only what changed is made again."""
import argparse, concurrent.futures as cf, json, os, shutil, struct, subprocess, sys, time
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path[:0] = [HERE, os.path.join(HERE, 'tools')]
import build as daisy_build
import build_ios

ENV = dict(os.environ, DAISY_A64_ORDER='none', DAISY_A64_SAFEPOINTS='0', DAISY_LIFT_JOBS='4')   # one order for memory, and no signals to stop at
COMMON = ['-w', '-pthread', '-msimd128', '-mtail-call', '-fno-strict-aliasing', '-fno-delete-null-pointer-checks', '-sSUPPORT_LONGJMP=wasm']
SKIP = {'main.c', 'plughost.c', 'steam32.c'}


def layout(gamedir, exe, dlls):
    """[(path, prefix, base, size)]: the program where it was linked, its libraries one after another from 16 MB"""
    out, base = [], 0x01000000
    for i, name in enumerate([exe] + dlls):
        path = daisy_build.find(gamedir, name); b = open(path, 'rb').read(4096); pe = struct.unpack_from('<I', b, 0x3c)[0]
        size = struct.unpack_from('<I', b, pe + 24 + 56)[0]
        if not i:
            mb = struct.unpack_from('<I', b, pe + 24 + 28)[0]; lo, hi = mb, mb + size
        else:
            if base < hi and base + size > lo: base = (hi + 0xffff) & ~0xffff
            mb = base; base = (base + size + 0xffff) & ~0xffff
        out.append((path, daisy_build.prefix(name), mb, size))
    if base > 0x0f000000: raise SystemExit('the modules do not fit below 0x0f000000')
    return out


def rt_name(path): return 'rt_' + ('port_' if os.path.basename(os.path.dirname(path)) == 'portable' else '') + os.path.basename(path)


def newest(paths): return max(os.path.getmtime(p) for p in paths)


def lift(job, src, env=ENV):
    path, pfx, base, _ = job; d = os.path.join(src, pfx + '.a64'); stamp = d + '.stamp'
    tools = [os.path.join(HERE, 'pe2mac', f) for f in os.listdir(os.path.join(HERE, 'pe2mac')) if f.endswith('.py')]
    if os.path.exists(stamp) and open(stamp).read() == f'{base:#x}' and os.path.getmtime(stamp) > newest(tools + [path]): return
    shutil.rmtree(d, ignore_errors=True)
    r = subprocess.run([sys.executable, '-I', '-B', os.path.join(HERE, 'pe2mac', 'lift_a64.py'), path, pfx, d, '--base', hex(base)], env=env, capture_output=True, text=True)
    if r.returncode: raise SystemExit(f'could not translate {path}\n{r.stdout[-2000:]}{r.stderr[-3000:]}')
    open(stamp, 'w').write(f'{base:#x}'); print('translated', os.path.basename(path), flush=True)


def fresh(obj, cmd):
    """the object is newer than all it was made from, and was made by the same command"""
    try:
        if open(obj + '.cmd').read() != cmd: return False
        deps = open(obj + '.d').read().split(':', 1)[1].replace('\\\n', ' ').split()
        return os.path.getmtime(obj) >= newest(deps)
    except (OSError, IndexError): return False


def compile_all(units, jobs, cc=('emcc', *COMMON)):
    todo = []
    for src, obj, flags in units:
        cmd = [*cc, *flags, '-MMD', '-MF', obj + '.d', '-c', src, '-o', obj]
        if not fresh(obj, ' '.join(cmd)): todo.append((src, obj, cmd))
    if not todo: return
    print(f'compiling {len(todo)} of {len(units)} files', flush=True); t0 = time.time(); bad = []
    def one(t):
        src, obj, cmd = t; r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode: bad.append(f'{src}\n{r.stderr[-3000:]}')
        else: open(obj + '.cmd', 'w').write(' '.join(cmd))
    todo.sort(key=lambda t: -os.path.getsize(t[0]))
    with cf.ThreadPoolExecutor(jobs) as ex: list(ex.map(one, todo))
    if bad: raise SystemExit('\n'.join(bad))
    print(f'compiled in {time.time() - t0:.0f} s', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('exe'); p.add_argument('outdir'); p.add_argument('dlls', nargs='*')
    p.add_argument('--auto', action='store_true', help='find the libraries of its own the program uses')
    p.add_argument('--node', action='store_true', help='for Node, reading files where they are')
    p.add_argument('--name', help='shown on the page (default: the name of the program)')
    p.add_argument('-O', dest='opt', default='2', help='optimization of the translated code (default 2)')
    p.add_argument('--symbols', action='store_true', help='keep function names')
    p.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 4) - 2))
    a = p.parse_args()
    gamedir, exe = os.path.split(os.path.abspath(a.exe)); dlls = list(a.dlls)
    if a.auto:
        need, opt = daisy_build.auto_modules(gamedir, exe); dlls += [d for d in need + opt if d not in dlls]
    if not shutil.which('emcc'): raise SystemExit('Emscripten is needed: emcc is not on the PATH')
    out = os.path.abspath(a.outdir); src, obj = os.path.join(out, 'src'), os.path.join(out, 'obj' + ('' if a.opt == '2' else a.opt)); os.makedirs(src, exist_ok=True); os.makedirs(obj, exist_ok=True)
    mods = layout(gamedir, exe, dlls)
    print('modules:', ' '.join(os.path.basename(m[0]) for m in mods), flush=True)
    with cf.ThreadPoolExecutor(8) as ex: list(ex.map(lambda m: lift(m, src), mods))
    regs = [(os.path.basename(m[0]), m[1], m[3], os.path.relpath(m[0], gamedir)) for m in mods]
    name = a.name or os.path.splitext(exe)[0]
    new = build_ios.write_manifest(out, name, 'web', exe, regs, mods, 0, '')
    man = os.path.join(src, 'manifest.c'); text = open(new).read(); os.remove(new)
    if not os.path.exists(man) or open(man).read() != text: open(man, 'w').write(text)

    rt = os.path.join(HERE, 'runtime'); web, port = os.path.join(rt, 'wasm'), os.path.join(rt, 'portable')
    inc = ['-I' + os.path.join(rt, 'arm64'), '-I' + rt]; host = ['-include', os.path.join(port, 'host.h'), '-I' + os.path.join(port, 'include'), *inc, '-DDAISY_IOS_D3D9']
    units = []
    for _, pfx, _, _ in mods:
        d = os.path.join(src, pfx + '.a64')
        units += [(os.path.join(d, f), os.path.join(obj, f + '.o'), ['-O' + a.opt, '-I' + d, *inc]) for f in sorted(os.listdir(d)) if f.endswith('.c')]
    files = [os.path.join(rt, f) for f in sorted(os.listdir(rt)) if f.endswith('.c') and f not in SKIP]
    files += [os.path.join(rt, 'arm64', 'glue.c'), os.path.join(rt, 'd3d9_api.m'), man] + [os.path.join(d, f) for d in (port, web) for f in sorted(os.listdir(d)) if f.endswith('.c')]
    variant = [] if a.node else ['-DWEB_OPFS']
    for f in files:
        v = variant if f.endswith('web_host.c') else ['-x', 'c'] if f.endswith('.m') else []
        units.append((f, os.path.join(obj, rt_name(f) + ('.node' if a.node else '') + '.o'), ['-O2', *v, *host]))
    compile_all(units, a.jobs)

    # the program's addresses are the memory's own: below 1 GB is the program's, and what the C side uses is above
    site = os.path.join(out, 'node' if a.node else 'site'); os.makedirs(site, exist_ok=True); js = os.path.join(site, 'game.mjs' if a.node else 'game.js')
    rsp = os.path.join(out, 'objects.txt'); open(rsp, 'w').write('\n'.join(f'"{u[1]}"' for u in units))
    link = ['emcc', '@' + rsp, '-o', js, *COMMON, '-O1' if a.node else '-O2', '-sGLOBAL_BASE=1GB', '-sSTACK_SIZE=1MB', '-sINITIAL_MEMORY=2000MB', '-sALLOW_MEMORY_GROWTH=0',
            '-sPROXY_TO_PTHREAD', '-sPTHREAD_POOL_SIZE=16', '-sEXIT_RUNTIME=1', '-sDEFAULT_PTHREAD_STACK_SIZE=1MB', '-sASSERTIONS=' + ('1' if a.node else '0'),
            '-sEXPORTED_RUNTIME_METHODS=HEAPU32,UTF8ToString,ENV,PThread,wasmMemory', '-Wl,--error-limit=0', '-sMAX_WEBGL_VERSION=2', '-sMIN_WEBGL_VERSION=2']
    link += ['-sNODERAWFS', '-sENVIRONMENT=node,worker', '-sEXPORT_ES6', '--profiling-funcs'] if a.node else ['-sWASMFS', '-sENVIRONMENT=web,worker', '-sMODULARIZE', '-sEXPORT_NAME=createGame', '-lopfs.js']
    if a.symbols: link += ['--profiling-funcs']
    t0 = time.time(); r = subprocess.run(link, capture_output=True, text=True)
    if r.returncode: raise SystemExit(r.stderr[-20000:])
    wasm = js.rsplit('.', 1)[0] + '.wasm'; print(f'linked in {time.time() - t0:.0f} s: {js}, {os.path.getsize(wasm) / 1e6:.1f} MB of code', flush=True)
    if not a.node:
        page = os.path.join(web, 'page')
        for f in os.listdir(page): shutil.copy(os.path.join(page, f), site)
        json.dump({'name': name, 'exe': exe, 'files': [m[3] for m in regs]}, open(os.path.join(site, 'game.json'), 'w'))


if __name__ == '__main__': main()
