#!/usr/bin/env python3
"""Rewrite Direct3D 11 shaders as SPIR-V: one shaders.spk, which runtime/portable64/d3d11.c finds shaders in by the hash of their bytecode.

  build_vulkan_lib.py <folder of .dxbc> <output folder> [--jobs N]

Needs glslangValidator and spirv-opt. A folder of results beside the output keeps what is done, so a run after a change is short.
The file: "SPK1", a count, then entries in the order of their hashes: hash, hash of the geometry shader it stands in for too,
kind, words of the binding list, where that is, bytes packed and whole, where the code is (deflated). A geometry shader has no code of
its own: kind 3 picks a slice, kind 4 makes a strip from a point, of as many vertices as "whole" says."""
import sys; sys.dont_write_bytecode = True
import argparse, glob, hashlib, json, os, struct, subprocess, zlib
from concurrent.futures import ProcessPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [os.path.join(HERE, '..', 'pe2mac'), HERE]
import dxbc, dxbc_glsl
from build_dx11lib import fnv
KIND = {'vs': 0, 'ps': 1, 'cs': 2, 'gs': 3}; WHAT = {'cb': 0, 'tex': 1, 'buf': 2, 'img': 3, 'ubuf': 4, 'samp': 5}


def quiet_nans(b):
    """Direct3D's min and max give the number when the other is not one. GLSL has no name for that, SPIR-V does."""
    w = list(struct.unpack(f'<{len(b) // 4}I', b)); i = 5; std = None
    while i < len(w):
        n, op = w[i] >> 16, w[i] & 0xffff
        if op == 11: std = w[i + 1]
        if op == 12 and w[i + 3] == std: w[i + 4] = {37: 79, 40: 80, 43: 81}.get(w[i + 4], w[i + 4])
        i += n
    return struct.pack(f'<{len(w)}I', *w)


def binds(j):
    """number of bindings, then for each: what, slot, binding, dimension, type, more; number of inputs, then for each: register, index,
    type, name (8 words); a group's size; registers read, registers written"""
    w = [len(j['list'])]
    for what, slot, at, dim, T, more in j['list']: w += [WHAT[what], slot, at, dim, T, more]
    w.append(len(j['attr']))
    for name, idx, reg, T in j['attr']: w += [reg, idx, 'float int uint'.split().index(T), *struct.unpack('<8I', name.encode()[:31].ljust(32, b'\0'))]
    return w + (j['threads'] or [0, 0, 0]) + [j['in'], j['out'], sum({'float': 1, 'int': 2, 'uint': 3}[T] << 4 * i for i, T in j['targets'])]


def build(job):
    f, tmp, layer, gs = job[:4]; b = open(f, 'rb').read(); n = os.path.basename(f)[:-5]
    try:
        kind = dxbc.Shader(b).kind; h = fnv(b); n = f'{kind}_{h:016x}'; t, j = dxbc_glsl.merged(b, open(job[4], 'rb').read(), job[5]) if job[4:] else dxbc_glsl.rewrite(b, 'main', layer)
    except dxbc.Bad as e:
        r = dxbc.slice_gs(dxbc.Shader(b)) if str(e) == 'geometry shader' else None
        g = str(e) == 'geometry shader' and not r and dxbc.Shader(b); k = dxbc.points_gs(g) if g else 0; c = dxbc.copy_gs(g) if g else 0; return (n, h, 0, 'gs', None, None, r or (f, k)) if r or k or c else (n, 0, 0, str(e), None, None, None)
    out = os.path.join(tmp, hashlib.sha1(t.encode()).hexdigest() + '.spv')
    if not os.path.exists(out):
        src = f'{out}.{os.getpid()}.{dict(vs="vert", ps="frag", cs="comp")[kind]}'; open(src, 'w').write(t); a = src + '.a'
        r = subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.1', '-o', a, src], capture_output=True, text=True)
        if r.returncode: return n, h, 0, next((l for l in r.stdout.split('\n') if 'ERROR' in l), '?')[-160:], None, None, None
        r = subprocess.run(['spirv-opt', '-O', '--strip-debug', a, '-o', src + '.b'], capture_output=True, text=True)
        if r.returncode: return n, h, 0, r.stderr[-160:], None, None, None
        open(src + '.c', 'wb').write(quiet_nans(open(src + '.b', 'rb').read())); os.replace(src + '.c', out)
        for x in (src, a, src + '.b'): os.remove(x)
    d = open(out, 'rb').read(); return n, h, gs, kind, binds(j), (zlib.compress(d, 6), len(d)), None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); p.add_argument('src'); p.add_argument('out'); p.add_argument('--jobs', type=int, default=8); a = p.parse_args()
    tmp = os.path.join(a.out, 'spirv'); os.makedirs(tmp, exist_ok=True); files = sorted(glob.glob(glob.escape(a.src) + '/*.dxbc')); good, bad, slices, pts = [], [], [], []
    with ProcessPoolExecutor(a.jobs) as ex:
        def take(jobs):
            for n, h, gs, kind, b, code, s in ex.map(build, jobs, chunksize=16):
                if s and len(s) == 2: pts.append((h, s[0], not s[1])); good.append((h, 0, 4 if s[1] else 3, [], (b'', s[1])))
                elif s: slices.append((h, s)); good.append((h, 0, 3, [], (b'', 0)))
                elif b is None: bad.append((n, kind))
                else: good.append((h, gs, KIND[kind], b, code))
                if len(good) % 3000 == 0: print(len(good), 'done', flush=True)
        take([(f, tmp, None, 0) for f in files])
        vs = [(f, dxbc.Shader(open(f, 'rb').read())) for f in files if os.path.basename(f).startswith('vs_')] if slices or pts else []
        # a geometry shader that only passes on what it gets and names a slice becomes part of each vertex shader it can follow
        take([(f, tmp, (reg, comp), gh) for gh, (want, reg, comp) in list(slices) for f, s in vs if all(any(e['name'] == w['name'] and e['idx'] == w['idx'] and e['reg'] == w['reg'] for e in s.osgn) for w in want)])
        # one that makes triangles from points, or takes the slice from a constant, of each vertex shader it was compiled with. Without a list of those, of each it fits
        try: groups = [set(g) for g in json.load(open(os.path.join(a.src, 'stages.json')))]
        except OSError: groups = None
        name = lambda f: os.path.basename(f)[:-5]; fit = lambda s, w: all(any((e['name'], e['idx'], e['reg']) == (q['name'], q['idx'], q['reg']) for e in s.osgn) for q in w.isgn)
        take([(f, tmp, None, gh, g, each) for gh, g, each in list(pts) for w in [dxbc.Shader(open(g, 'rb').read())] for f, s in vs if (groups is None or any(name(f) in q and name(g) in q for q in groups)) and fit(s, w)])
    good = list({(g[0], g[1]): g for g in good}.values()); good.sort(key=lambda g: g[:2]); at = 8 + 48 * len(good); head = body = b''; parts = []
    for h, gs, kind, b, (z, n) in good:
        w = struct.pack(f'<{len(b)}I', *b); head += struct.pack('<QQIIQIIQ', h, gs, kind, len(b), at, len(z), n, at + len(w)); pad = -(len(w) + len(z)) % 4; parts += [w, z, b'\0' * pad]; at += len(w) + len(z) + pad
    with open(os.path.join(a.out, 'shaders.spk'), 'wb') as f: f.write(b'SPK1' + struct.pack('<I', len(good)) + head); f.writelines(parts)
    print(f'{len(good)} shaders in {at / 1e6:.0f} MB, {len(bad)} not:', bad[:12])


if __name__ == '__main__': main()
