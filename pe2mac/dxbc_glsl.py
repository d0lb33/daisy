"""Build tool: Direct3D 10/11 shaders (DXBC) as Vulkan GLSL plus a binding list. The reading and the arithmetic are dxbc.py's, whose
Metal text becomes GLSL by a change of names; what the two languages do differently (resources, inputs and outputs) is here.
Descriptor sets: vertex 0, pixel 1, compute 0. A binding's number is its place in the list.
Phones may have no geometry shaders, so one that makes triangles from points becomes part of the vertex shader before it (merged). Each point is
an instance and each vertex it can make a vertex; what the geometry shader reads has 256 added to its place."""
import re
from dxbc import *

KIND = {'vs': 0, 'ps': 1, 'gs': 0, 'cs': 0}
#       dimension: name, components of a position, array
DIM = {1: ('Buffer', 1, 0), 2: ('2D', 1, 0), 3: ('2D', 2, 0), 4: ('2DMS', 2, 0), 5: ('3D', 3, 0), 6: ('Cube', 3, 0), 7: ('2DArray', 1, 1), 8: ('2DArray', 2, 1), 9: ('2DMSArray', 2, 1), 10: ('CubeArray', 3, 1)}
def over(ret, name, args, body, n=(1, 2, 3, 4)):
    """one GLSL function for each width"""
    T = {'F': ('float', 'vec'), 'U': ('uint', 'uvec'), 'I': ('int', 'ivec'), 'B': ('bool', 'bvec')}; t = lambda k, w: T[k][0] if w == 1 else f'{T[k][1]}{w}'
    return ''.join(f'{t(ret, w)} {name}({", ".join(f"{t(k, w)} {v}" for k, v in args)}) {{ {body if isinstance(body, str) else body[w > 1]} }}\n' for w in n)
CMP = {'<': ('d_lt', 'lessThan'), '>=': ('d_ge', 'greaterThanEqual'), '==': ('d_eq', 'equal'), '!=': ('d_ne', 'notEqual')}
HEAD = '#version 460\n#extension GL_EXT_samplerless_texture_functions : require\n#extension GL_EXT_texture_shadow_lod : require\n#extension GL_EXT_shader_image_load_formatted : require\n#extension GL_ARB_shader_viewport_layer_array : enable\n'
HELPERS = {
    'd_F': over('F', 'd_F', [('U', 'x')], 'return uintBitsToFloat(x);'),
    'd_U': over('U', 'd_U', [('F', 'x')], 'return floatBitsToUint(x);') + ''.join(over('U', 'd_U', [(k, 'x')], [f'return uint(x);', 'return x;']) if k == 'U' else ''.join(f'{"uint" if n == 1 else f"uvec{n}"} d_U({"int" if n == 1 else f"ivec{n}"} x) {{ return {"uint" if n == 1 else f"uvec{n}"}(x); }}\n' for n in (1, 2, 3, 4)) for k in 'UI'),
    'd_I': ''.join(f'{"int" if n == 1 else f"ivec{n}"} d_I({"uint" if n == 1 else f"uvec{n}"} x) {{ return {"int" if n == 1 else f"ivec{n}"}(x); }}\n' for n in (1, 2, 3, 4)),
    **{f: ''.join(over('B', f, [(k, 'a'), (k, 'b')], [f'return a {op} b;', f'return {v}(a, b);']) for k in 'FUI') for op, (f, v) in CMP.items()},
    'd_sat': over('F', 'd_sat', [('F', 'x')], 'return min(max(x, 0.0), 1.0);'),
    'd_ftoi': 'uint d_ftoi(float x) { return isnan(x) ? 0u : x <= -2147483648.0 ? 0x80000000u : x >= 2147483648.0 ? 0x7fffffffu : uint(int(x)); }\nuvec2 d_ftoi(vec2 x) { return uvec2(d_ftoi(x.x), d_ftoi(x.y)); }\nuvec3 d_ftoi(vec3 x) { return uvec3(d_ftoi(x.x), d_ftoi(x.y), d_ftoi(x.z)); }\nuvec4 d_ftoi(vec4 x) { return uvec4(d_ftoi(x.xy), d_ftoi(x.zw)); }\n',
    'd_ftou': 'uint d_ftou(float x) { return !(x > 0.0) ? 0u : x >= 4294967296.0 ? 0xffffffffu : uint(x); }\nuvec2 d_ftou(vec2 x) { return uvec2(d_ftou(x.x), d_ftou(x.y)); }\nuvec3 d_ftou(vec3 x) { return uvec3(d_ftou(x.x), d_ftou(x.y), d_ftou(x.z)); }\nuvec4 d_ftou(vec4 x) { return uvec4(d_ftou(x.xy), d_ftou(x.zw)); }\n',
    'd_div': 'uint d_div(uint a, uint b) { return b != 0u ? a / b : ~0u; }\n', 'd_mod': 'uint d_mod(uint a, uint b) { return b != 0u ? a % b : ~0u; }\n',
    'd_fbs': 'uint d_fbs(uint x) { return d_fbh(int(x) < 0 ? ~x : x); }\n',
    'd_fbh': 'uint d_fbh(uint x) { return x != 0u ? uint(31 - findMSB(x)) : ~0u; }\n', 'd_fbl': 'uint d_fbl(uint x) { return x != 0u ? uint(findLSB(x)) : ~0u; }\n',
    'd_ubfe': 'uint d_ubfe(uint w, uint o, uint v) { w &= 31u; o &= 31u; return w == 0u ? 0u : w + o < 32u ? (v << (32u - w - o)) >> (32u - w) : v >> o; }\n',
    'd_ibfe': 'uint d_ibfe(uint w, uint o, uint v) { w &= 31u; o &= 31u; return w == 0u ? 0u : w + o < 32u ? uint(int(v << (32u - w - o)) >> int(32u - w)) : uint(int(v) >> int(o)); }\n',
    'd_bfi': 'uint d_bfi(uint w, uint o, uint a, uint b) { w &= 31u; o &= 31u; uint m = ((1u << w) - 1u) << o; return ((a << o) & m) | (b & ~m); }\n',
    'd_f16': 'float d_f16(uint x) { return unpackHalf2x16(x & 0xffffu).x; }\n', 'd_t16': 'uint d_t16(float x) { return packHalf2x16(vec2(x, 0.0)); }\n',
    'd_mulhi': over('U', 'd_mulhi', [('U', 'a'), ('U', 'b')], ['uint h, l; umulExtended(a, b, h, l); return h;', None], (1,)) + ''.join(f'uvec{n} d_mulhi(uvec{n} a, uvec{n} b) {{ uvec{n} h, l; umulExtended(a, b, h, l); return h; }}\n' for n in (2, 3, 4))
             + 'int d_mulhi(int a, int b) { int h, l; imulExtended(a, b, h, l); return h; }\n' + ''.join(f'ivec{n} d_mulhi(ivec{n} a, ivec{n} b) {{ ivec{n} h, l; imulExtended(a, b, h, l); return h; }}\n' for n in (2, 3, 4)),
    'd_pop': 'uint d_pop(uint x) { return uint(bitCount(x)); }\n' + ''.join(f'uvec{n} d_pop(uvec{n} x) {{ return uvec{n}(bitCount(x)); }}\n' for n in (2, 3, 4)),
}
NAMES = [(r'as_type<uint\d?>\(', 'd_U('), (r'as_type<float\d?>\(', 'd_F('), (r'as_type<int\d?>\(', 'd_I('), (r'\buint([234])\b', r'uvec\1'), (r'\bfloat([234])\b', r'vec\1'), (r'\bint([234])\b', r'ivec\1'), (r'\bfmin\(', 'min('), (r'\bfmax\(', 'max('), (r'\bfabs\(', 'abs('),
         (r'\brsqrt\(', 'inversesqrt('), (r'\bdfdx\(', 'dFdx('), (r'\bdfdy\(', 'dFdy('), (r'\brint\(', 'roundEven('), (r'\bpopcount\(', 'd_pop('), (r'\breverse_bits\(', 'bitfieldReverse('), (r'\bmulhi\(', 'd_mulhi('), (r'\bdiscard_fragment\(\)', 'discard')]
def glsl(t):
    for a, b in NAMES: t = re.sub(a, b, t)
    return t


class GlslGen(Gen):
    lang = 'glsl'
    def __init__(g, sh, fname): super().__init__(sh, fname); g.decl = []; g.list = []; g.set = KIND.get(sh.kind, 3); g.part = ''; g.each = g.done = False; g.high = 0; g.emits = 0
    def add(g, kind, slot, dim=0, T='float', extra=0): g.list.append([kind, slot + g.high, len(g.list), dim, 'float int uint'.split().index(T), extra]); return f'set = {g.set}, binding = {len(g.list) - 1}'
    def pick(g, no, yes, a, op, b): return f'mix({no}, {yes}, {CMP[op][0]}({a}, {b}))'
    # ---- textures
    def pos(g, o, t, ref=None):
        """where to sample, in the one vector GLSL wants, with the reference of a comparison last"""
        nm, nc, arr = DIM[t['dim']]; p = [g.src(o, [0], 'float'), '0.5'] if t['dim'] in (2, 7) else [g.src(o, list(range(nc)), 'float')]; n = max(nc, 2)
        if arr: p.append(f'max(rint({g.src(o, [nc], "float")}), 0.0)'); n += 1
        if ref and n < 4: p.append(ref); n += 1; ref = None
        return (f'vec{n}({", ".join(p)})' if len(p) > 1 else p[0]) + (f', {ref}' if ref else '')
    def off(g, x, t):
        if not any(x.off): return ''
        if t['dim'] in (6, 10): raise Bad('offset on this texture kind')
        return f'ivec3{x.off}' if t['dim'] == 5 else f'ivec2({x.off[0]}, {0 if t["dim"] in (2, 7) else x.off[1]})'
    def sampler(g, t, k, cmp_): return f'sampler{DIM[t["dim"]][0]}{"Shadow" if cmp_ else ""}({t["n"]}, s{k})' if t['T'] == 'float' else f'{t["T"][0]}sampler{DIM[t["dim"]][0]}({t["n"]}, s{k})'
    def fetchpos(g, o, t, x=None):
        nm, nc, arr = DIM[t['dim']]; q = g.src(o, list(range(nc)), 'int')
        if x and any(x.off): q = f'({q} + {ty("int", nc)}({", ".join(map(str, x.off[:nc]))}))'
        if t['dim'] == 1: return q
        p = [q] + (['0'] if t['dim'] in (2, 7) else []) + ([g.src(o, [nc], 'int')] if arr else [])
        return f'ivec{max(nc, 2) + arr}({", ".join(p)})' if len(p) > 1 else q
    def body(g, x, epi):
        nm, o = x.name, x.ops; c = bits(o[0].mask) if o else []
        if g.done: return
        if nm in ('emit', 'emit_stream', 'emit_then_cut', 'emit_then_cut_stream'): g.w(g.give + ' return;' if g.each else f'if (gl_VertexIndex - gl_BaseVertex == {g.emits}) {{ {g.give} return; }}'); g.emits += 1; g.done = g.each
        elif nm in ('cut', 'cut_stream'): pass
        elif nm.startswith('sample') and nm not in ('samplepos', 'sampleinfo'):
            t = g.res(o[2]); k = o[3].idx[0][0]; of = g.off(x, t); O = 'Offset' if of else ''; a = f', {of}' if of else ''
            if nm.startswith('sample_c'):
                S = g.sampler(t, k, 1); p = g.pos(o[1], t, g.src(o[4], [0], 'float')); lod = nm == 'sample_c_lz' or g.s.kind != 'ps'; e = f'textureLod{O}({S}, {p}, 0.0{a})' if lod else f'texture{O}({S}, {p}{a})'; e = f'float4({e})'; t = dict(t, T='float')
            else:
                S = g.sampler(t, k, 0); p = g.pos(o[1], t)
                if nm == 'sample': e = f'texture{O}({S}, {p}{a})' if g.s.kind == 'ps' else f'textureLod{O}({S}, {p}, 0.0{a})'
                elif nm == 'sample_l': e = f'textureLod{O}({S}, {p}, {g.src(o[4], [0], "float")}{a})'
                elif nm == 'sample_b': e = f'texture{O}({S}, {p}{a}, {g.src(o[4], [0], "float")})'
                else:
                    z = [g.src(q, [0] if t['dim'] in (2, 7) else list(range(DIM[t['dim']][1])), 'float') for q in o[4:6]]
                    if t['dim'] in (2, 7): z = [f'float2({q}, 0.0)' for q in z]
                    e = f'textureGrad{O}({S}, {p}, {z[0]}, {z[1]}{a})'
            g.texres(o[0], o[2], e, dict(t, depth=0))
        elif nm in ('gather4', 'gather4_c', 'gather4_po', 'gather4_po_c'):
            po = '_po' in nm; ro = o[3] if po else o[2]; t = g.res(ro); so = o[4] if po else o[3]; of = g.src(o[2], [0, 1], 'int') if po else g.off(x, t); O = 'Offset' if of else ''; a = f', {of}' if of else ''
            if nm.endswith('_c'): e = f'textureGather{O}({g.sampler(t, so.idx[0][0], 1)}, {g.pos(o[1], t)}, {g.src(o[-1], [0], "float")}{a})'
            else: e = f'textureGather{O}({g.sampler(t, so.idx[0][0], 0)}, {g.pos(o[1], t)}{a}, {so.swz[0]})'
            g.texres(o[0], ro, e, dict(t, depth=0))
        elif nm in ('ld', 'ld_ms'):
            t = g.res(o[2]); e = f'texelFetch({t["n"]}, {g.fetchpos(o[1], t, x)}' + (')' if t['dim'] == 1 else f', {g.src(o[3], [0], "int") if nm == "ld_ms" else g.src(o[1], [3], "int")})'); g.texres(o[0], o[2], e, dict(t, depth=0))
        elif nm == 'ld_uav_typed':
            t = g.uav[o[2].idx[0][0]]; g.texres(o[0], o[2], f'uvec4({t["n"]}[{g.src(o[1], [0], "uint")}], 0u, 0u, 1u)' if t.get('typed') else f'imageLoad({t["n"]}, {g.fetchpos(o[1], t)})', dict(t, T='uint') if t.get('typed') else t)
        elif nm == 'store_uav_typed':
            t = g.uav[o[0].idx[0][0]]
            if t.get('typed'): g.w(f'{t["n"]}[{g.src(o[1], [0], "uint")}] = {g.src(o[2], [0], "uint")};')
            else: g.w(f'imageStore({t["n"]}, {g.fetchpos(o[1], t)}, {g.src(o[2], [0, 1, 2, 3], t["T"])});')
        elif 'atomic_' in nm:
            imm = nm.startswith('imm_'); q = o[1:] if imm else o; r = g.rawptr(q[0]); op = nm.split('atomic_')[1]
            if op in ('alloc', 'consume'): raise Bad('append/consume counters')
            F = {'iadd': 'Add', 'and': 'And', 'or': 'Or', 'xor': 'Xor', 'umax': 'Max', 'umin': 'Min', 'imax': 'Max', 'imin': 'Min', 'exch': 'Exchange'}; g.w('{')
            if 'T' in r and not r.get('typed'):
                T = r['T']
                if T == 'float': raise Bad('atomics on float images')
                at = f'{r["n"]}, {g.fetchpos(q[1], r)}'; e = f'imageAtomic{F[op]}({at}, {g.src(q[2], [0], T)})' if op in F else f'imageAtomicCompSwap({at}, {g.src(q[2], [0], T)}, {g.src(q[3], [0], T)})'; g.w(f'  uint q = uint({e});')
            else:
                a = g.src(q[1], [0], 'uint') if r.get('typed') else g.word(r, g.src(q[1], [0], 'uint'), g.src(q[1], [1], 'uint') if r.get('stride') else None); m = f'{r["n"]}[{a}]'
                if op in ('imax', 'imin'): f_ = op[1:]; g.w(f'  uint q = {m}, c_; do {{ c_ = q; q = atomicCompSwap({m}, c_, uint({f_}(int(c_), {g.src(q[2], [0], "int")}))); }} while (q != c_);')
                elif op in F: g.w(f'  uint q = atomic{F[op]}({m}, {g.src(q[2], [0], "uint")});')
                else: g.w(f'  uint q = atomicCompSwap({m}, {g.src(q[2], [0], "uint")}, {g.src(q[3], [0], "uint")});')
            if imm: g.put(o[0], 'q', 'uint')
            g.w('}')
        elif nm == 'sync':
            if g.s.kind == 'cs': g.w('memoryBarrier(); barrier();' if x.tok >> 11 & 1 else 'memoryBarrier();')
        elif nm == 'resinfo':
            ro = o[2]; u = ro.type == UAV; t = g.uav[ro.idx[0][0]] if u else g.res(ro); dn, nc, arr = DIM[t['dim']]; mode = x.tok >> 11 & 3; ms = t['dim'] in (4, 9); lv = '' if u or ms else f', {g.src(o[1], [0], "int")}'
            z = f'{"imageSize" if u else "textureSize"}({t["n"]}{lv})'; k = g.tmp; g.tmp += 1; n = 2 + (t['dim'] == 5 or arr); g.w(f'ivec{n} z{k} = {z};')
            h = [f'uint(z{k}.x)'] + ([f'uint(z{k}.y)'] if t['dim'] not in (2, 7) else []) + ([f'uint(z{k}.z)'] if t['dim'] == 5 or arr else [])
            h = (h + ['0u'] * 3)[:3] + ['1u' if u or ms else f'uint(textureQueryLevels({t["n"]}))']; e = [h[ro.swz[j]] for j in c]; idx = [ro.swz[j] for j in c]
            if mode == 2: g.put(o[0], f'{ty("uint", len(c))}({", ".join(e)})', 'uint')
            else: g.put(o[0], f'{ty("float", len(c))}({", ".join(("1.0 / float(" if mode == 1 and i < 3 else "float(") + q + ")" for i, q in zip(idx, e))})', 'float')
        elif nm == 'sampleinfo':
            n_ = f'textureSamples({g.res(o[1])["n"]})' if o[1].type == RES else '1'; k_ = 'uint' if x.tok >> 11 & 1 else 'float'; g.put(o[0], f'{ty(k_, len(c))}({", ".join(f"{k_}({n_})" if o[1].swz[j] == 0 else f"{k_}(0)" for j in c)})', k_)
        elif nm == 'lod':
            t = g.res(o[2]); u = g.src(o[1], list(range(DIM[t['dim']][1])), 'float'); k = g.tmp; g.tmp += 1; u = f'vec2({u}, 0.5)' if t['dim'] in (2, 7) else u
            g.w(f'vec2 z{k} = textureQueryLod({g.sampler(t, o[3].idx[0][0], 0)}, {u});'); h = [f'z{k}.x', f'z{k}.y', '0.0', '0.0']; g.put(o[0], f'{ty("float", len(c))}({", ".join(h[o[2].swz[j]] for j in c)})', 'float')
        elif nm == 'bufinfo':
            r = g.rawptr(o[1]); e = f'uint({"textureSize" if o[1].type == RES else "imageSize"}({r["n"]}))' if r.get('dim') == 1 else f'uint({r["n"]}.length())' + (f' / {r["stride"] // 4}u' if r.get('stride') else ' * 4u'); g.put(o[0], f'{ty("uint", len(c))}({e})', 'uint')
        else: super().body(x, epi)
    def run(g):
        s = g.s; kind = s.kind
        if kind in ('hs', 'ds') or (kind == 'gs' and not g.part): raise Bad({'gs': 'geometry', 'hs': 'hull', 'ds': 'domain'}[kind] + ' shader')
        cmp_t = {x.ops[3 if '_po' in x.name else 2].idx[0][0] for x in s.ins if x.name.startswith(('sample_c', 'gather4_c', 'gather4_po_c'))}; D = g.decl; temps = 0; interp = {}; rt = lambda v: {3: 'int', 4: 'uint'}.get(v & 15, 'float'); pf = {'float': '', 'int': 'i', 'uint': 'u'}
        for x in s.ins:
            nm = x.name
            if nm == 'customdata':
                if x.tok >> 11 == 3: g.icb = x.data
                continue
            if not nm.startswith('dcl_'): continue
            k = x.ops[0].idx[0][0] if x.ops and x.ops[0].idx else 0
            if nm == 'dcl_constantbuffer': n = max(x.ops[0].idx[1][0], 1); D.append(f'layout(std140, {g.add("cb", k, extra=n)}) uniform CB{k} {{ uvec4 cb{k}[{n}]; }};')
            elif nm == 'dcl_sampler': c_ = (x.tok >> 11 & 15) == 1; D.append(f'layout({g.add("samp", k, extra=int(c_))}) uniform {"samplerShadow" if c_ else "sampler"} s{k};')
            elif nm == 'dcl_resource': dim = x.tok >> 11 & 31; T = rt(x.rest[0]); g.tex[k] = dict(n=f't{k}', dim=dim, T=T); D.append(f'layout({g.add("tex", k, dim, T, int(k in cmp_t))}) uniform {pf[T]}texture{DIM[dim][0]} t{k};')
            elif nm in ('dcl_resource_raw', 'dcl_resource_structured'): st = x.rest[0] if nm.endswith('structured') else 0; g.tex[k] = dict(n=f't{k}.d', stride=st); D.append(f'layout(std430, {g.add("buf", k, T="uint", extra=st)}) readonly buffer T{k} {{ uint d[]; }} t{k};')
            elif nm == 'dcl_uav_typed':
                dim = x.tok >> 11 & 31; T = rt(x.rest[0]); at = any('atomic_' in y.name and any(z.type == UAV and z.idx[0][0] == k for z in y.ops[:2]) for y in s.ins); rd = at or any(y.name == 'ld_uav_typed' and y.ops[2].idx[0][0] == k for y in s.ins)
                if at and dim == 1: g.uav[k] = dict(n=f'u{k}.d', stride=4, typed=1, T=T); D.append(f'layout(std430, {g.add("ubuf", k, T="uint", extra=4)}) buffer U{k} {{ uint d[]; }} u{k};'); continue
                g.uav[k] = dict(n=f'u{k}', dim=dim, T=T); D.append(f'layout({g.add("img", k, dim, T, int(rd))}{", r32" + ("ui" if T == "uint" else "i") if at else ""}) uniform {"" if rd else "writeonly "}{pf[T]}image{DIM[dim][0]} u{k};')
            elif nm in ('dcl_uav_raw', 'dcl_uav_structured'): st = x.rest[0] if nm.endswith('structured') else 0; g.uav[k] = dict(n=f'u{k}.d', stride=st); D.append(f'layout(std430, {g.add("ubuf", k, T="uint", extra=st)}) buffer U{k} {{ uint d[]; }} u{k};')
            elif nm == 'dcl_tgsm_structured': g.tg[k] = dict(n=f'g{k}', stride=x.rest[0], words=x.rest[0] * x.rest[1] // 4)
            elif nm == 'dcl_tgsm_raw': g.tg[k] = dict(n=f'g{k}', stride=0, words=x.rest[0] // 4)
            elif nm == 'dcl_temps': temps = x.raw[0]
            elif nm == 'dcl_indexableTemp': g.xt[x.raw[0]] = x.raw[1]
            elif nm == 'dcl_thread_group': g.thread = x.raw[:3]
            elif nm.startswith('dcl_input_ps') and x.ops[0].type == INPUT: interp[x.ops[0].idx[0][0]] = x.tok >> 11 & 15
        for t in g.tg.values(): D.append(f'shared uint {t["n"]}[{t["words"]}];')
        # ---- what comes in and goes out
        pre, epi = [], []; svn = lambda e: e['name'].upper(); lo = lambda e: bits(e['mask']); regs = sorted({e['reg'] for e in s.isgn if e['reg'] < 64}); nv = max(regs, default=0) + 1; onr = max([e['reg'] for e in s.osgn if e['reg'] < 64], default=0) + 1; ext = []; g.bind['in'] = 0; g.bind['out'] = 0
        if kind == 'vs':
            for e in s.isgn:
                r, n = e['reg'], svn(e); sw = ''.join(C[k] for k in lo(e))
                if n == 'SV_VERTEXID': pre.append(f'v[{r}].{sw} = uint({"gl_InstanceIndex - gl_BaseInstance + gl_BaseVertex" if g.part and not g.each else "gl_VertexIndex - gl_BaseVertex"});')
                elif n == 'SV_INSTANCEID': pre.append(f'v[{r}].{sw} = {"0u" if g.part and not g.each else "uint(gl_InstanceIndex - gl_BaseInstance)"};')
                elif e['sv'] and n != 'SV_POSITION': raise Bad('vertex input ' + e['name'])
                else: T = {1: 'uint', 2: 'int'}.get(e['type'], 'float'); D.append(f'layout(location = {r}) in {T}4 a{r};'); pre.append(f'v[{r}] = as_type<uint4>(a{r});'); g.bind['attr'].append([e['name'], e['idx'], r, T])
        if g.part == 'vs': D.append(f'uint4 w[{onr}];'); epi += [f'w[{r}] = o[{r}];' for r in sorted({e['reg'] for e in s.osgn})]
        elif kind in ('vs', 'gs'):
            if kind == 'gs': pre += [f'v[{r}] = w[{r}];' for r in regs]
            done = set(); nclip = 0
            for e in s.osgn:
                r, n = e['reg'], svn(e)
                if n == 'SV_POSITION': epi.append(f'gl_Position = as_type<float4>(o[{r}]);'); D.append('invariant gl_Position;')
                elif n == 'SV_CLIPDISTANCE':
                    for k in lo(e): epi.append(f'gl_ClipDistance[{nclip}] = as_type<float>(o[{r}].{C[k]});'); nclip += 1
                elif n == 'SV_CULLDISTANCE': raise Bad('cull distance')
                elif n == 'SV_RENDERTARGETARRAYINDEX': epi.append(f'gl_Layer = int(o[{r}].{C[lo(e)[0]]});')
                elif n == 'SV_VIEWPORTARRAYINDEX': epi.append(f'gl_ViewportIndex = int(o[{r}].{C[lo(e)[0]]});')
                elif r not in done: done.add(r); isint = e['type'] in (1, 2); g.bind['out'] |= 1 << r; D.append(f'layout(location = {r}) {"flat " if isint else ""}out {"uint4" if isint else "float4"} b{r};'); epi.append(f'b{r} = {"o[%d]" % r if isint else "as_type<float4>(o[%d])" % r};')
            if nclip: D.append(f'out float gl_ClipDistance[{nclip}];')
            epi.append('gl_PointSize = 1.0;')
        if kind == 'ps':
            done = set()
            for e in s.isgn:
                r, n = e['reg'], svn(e); sw = ''.join(C[k] for k in lo(e))
                if n == 'SV_POSITION': pre.append(f'v[{r}] = as_type<uint4>(float4(gl_FragCoord.xyz, 1.0 / gl_FragCoord.w));')
                elif n == 'SV_ISFRONTFACE': pre.append(f'v[{r}].{sw} = gl_FrontFacing ? ~0u : 0u;')
                elif n == 'SV_PRIMITIVEID': pre.append(f'v[{r}].{sw} = uint(gl_PrimitiveID);')
                elif n == 'SV_SAMPLEINDEX': pre.append(f'v[{r}].{sw} = uint(gl_SampleID);')
                elif n in ('SV_RENDERTARGETARRAYINDEX', 'SV_VIEWPORTARRAYINDEX'): pre.append(f'v[{r}].{sw} = uint({"gl_Layer" if "TARGET" in n else "gl_ViewportIndex"});')
                elif n.startswith(('SV_CLIPDISTANCE', 'SV_CULLDISTANCE')): raise Bad('clip distance read in a pixel shader')
                elif r not in done:
                    done.add(r); isint = e['type'] in (1, 2); q = 'flat ' if isint else {1: 'flat ', 3: 'centroid ', 4: 'noperspective ', 5: 'noperspective centroid ', 6: 'sample ', 7: 'noperspective sample '}.get(interp.get(r), ''); g.bind['in'] |= 1 << r
                    D.append(f'layout(location = {r}) {q}in {"uint4" if isint else "float4"} b{r};'); pre.append(f'v[{r}] = {"b%d" % r if isint else "as_type<uint4>(b%d)" % r};')
            for e in s.osgn:
                r, n = e['reg'], svn(e)
                if n == 'SV_TARGET': T = {1: 'uint', 2: 'int'}.get(e['type'], 'float'); D.append(f'layout(location = {e["idx"]}) out {T}4 c{e["idx"]};'); epi.append(f'c{e["idx"]} = as_type<{T}4>(o[{r}]);'); g.bind['targets'].append([e['idx'], T])
                elif n in ('SV_DEPTH', 'SV_DEPTHGREATEREQUAL', 'SV_DEPTHLESSEQUAL'): epi.append('gl_FragDepth = oDepth;'); g.bind['flags'].append('depth'); D.append(f'layout({dict(SV_DEPTH="depth_any", SV_DEPTHGREATEREQUAL="depth_greater", SV_DEPTHLESSEQUAL="depth_less")[n]}) out float gl_FragDepth;')
                elif n == 'SV_COVERAGE': epi.append('gl_SampleMask[0] = int(oMask);')
                else: raise Bad('pixel output ' + e['name'])
            if any(x.name == 'dcl_globalFlags' and x.tok >> 13 & 1 for x in s.ins): D.append('layout(early_fragment_tests) in;')
        if kind == 'cs': D.append('layout(local_size_x = %d, local_size_y = %d, local_size_z = %d) in;' % tuple(g.thread))
        E = ' '.join(epi) + ' return;'
        if kind == 'gs': g.give = ' '.join(epi); E = 'gl_Position = float4(2.0, 2.0, 2.0, 1.0); return;'         # a point that makes nothing
        for x in s.ins:
            if x.name != 'customdata' and not x.name.startswith('dcl_'): g.body(x, E)
        for n, e in (('vTid', 'gl_GlobalInvocationID, 0'), ('vGid', 'gl_WorkGroupID, 0'), ('vTig', 'gl_LocalInvocationID, 0'), ('vTigf', 'gl_LocalInvocationIndex, 0, 0, 0'), ('vCov', 'gl_SampleMaskIn[0], 0, 0, 0'), ('vPrim', 'gl_PrimitiveID, 0, 0, 0')):
            if n in g.need: pre.append(f'uint4 {n} = uint4({e});')
        if g.icb: D.append(f'const uint4 icb[{len(g.icb) // 4}] = uint4[{len(g.icb) // 4}](' + ', '.join('uint4(%#xu, %#xu, %#xu, %#xu)' % tuple(g.icb[k:k+4]) for k in range(0, len(g.icb), 4)) + ');')
        T = 'void vs_() {\n' if g.part == 'vs' else 'void main() {\n    vs_();\n' if g.part else 'void main() {\n'
        if regs: T += f'    uint4 v[{nv}];\n' + ''.join(f'    v[{k}] = uint4(0u);\n' for k in regs)
        if epi: T += f'    uint4 o[{onr}];\n' + ''.join(f'    o[{k}] = uint4(0u);\n' for k in range(onr)) + '    float oDepth = 0.0; uint oMask = ~0u;\n'
        for k in range(temps): T += f'    uint4 r{k} = uint4(0u);\n'
        for k, n in g.xt.items(): T += f'    uint4 x{k}[{n}]; for (int i = 0; i < {n}; i++) x{k}[i] = uint4(0u);\n'
        T = glsl('\n'.join(dict.fromkeys(D)) + '\n' + T + ''.join(f'    {q}\n' for q in pre) + '\n'.join(g.out) + '\n}\n'); g.bind['list'] = g.list; g.bind['threads'] = list(g.thread or [])
        return T if g.part else g.finish(T)
    @staticmethod
    def finish(T):
        used = [h for h in HELPERS if h + '(' in T]
        if 'd_fbs' in used and 'd_fbh' not in used: used.append('d_fbh')
        return HEAD + ''.join(HELPERS[h] for h in sorted(used)) + T


def rewrite(b, name, layer=None):
    s = Shader(b)
    if layer:
        for e in s.osgn:
            if e['reg'] == layer[0] and e['mask'] >> layer[1] & 1: e['name'] = 'SV_RenderTargetArrayIndex'; e['sv'] = 4
    g = GlslGen(s, name); t = g.run(); return t, g.bind
def merged(vs, gs, each):
    """a vertex shader and the geometry shader after it, which points_gs (or, for each vertex on its own, copy_gs) says is of a simple kind, as one vertex shader"""
    a, b = GlslGen(Shader(vs), 'main'), GlslGen(Shader(gs), 'main'); a.part = 'vs'; b.part = 'gs'; a.each = b.each = each; b.high = 256; b.list = a.list; t = a.run(); u = re.sub(r'\b(cb|CB|t|T|s)(\d+)\b|\bicb\b', r'g_\g<0>', b.run())
    a.bind['out'] = b.bind['out']; return GlslGen.finish(t + u), a.bind
if __name__ == '__main__': print(rewrite(open(sys.argv[1], 'rb').read(), 'main')[0])
