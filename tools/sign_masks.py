#!/usr/bin/env python3
"""Compile translated C for arm64 without a constant that the program's floating-point mode spoils.

Clang makes an integer mask such as 0x7fffffffffffffff by negating a NaN: movi.2d v0, #0xffffffffffffffff, then
fneg.2d v0, v0. The program's code runs with FPCR.AH (runtime/arm64/pinned.h), where a NaN keeps its sign, so the mask
stays all ones and clearing a number's sign does nothing. x86 code does this with psllq 1 and psrlq 1, as Microsoft's
C library does in its maths functions. Clang has no option against it, and C that hides one form leaves others.

So an object that holds a vector negation is made again through assembly, where the sign of such a constant is changed
with integer instructions. Everything else is compiled as before."""
import os, re, subprocess, sys

# fneg.{2s,4s,2d,4h,8h}, little endian. A match across two instructions only costs the second look
NEGATION = re.compile(rb'[\x00-\xff][\xf8-\xfb](?:[\xa0\xf8][\x2e\x6e]|\xe0\x6e)')
WIDTH = {'2s': 32, '4s': 32, '2d': 64, '4h': 16, '8h': 16}
FRACTION = {16: 10, 32: 23, 64: 52}
MIXED = 'mixed'
FNEG = re.compile(r'\s*fneg\.(2s|4s|2d|4h|8h)\s+v(\d+), v(\d+)\s*(?:;.*)?$')
CONST = re.compile(r'\s*(movi|mvni)(?:\.(\w+))?\s+[vd](\d+), #(-?\w+)(?:, (lsl|msl) #(\d+))?')
DEST = re.compile(r'\s*(?!st|cmp|fcmp|b\b|cb|tb)[a-z][\w.]*\s+(.*)')
LABEL = re.compile(r'[\w$.]+:')
BRANCH = re.compile(r'\s*(b|b\.\w+|cbn?z|tbn?z|ret|br|brk)(?:\s+(.*))?$')


def constant(line):
    """The 128 bits a movi or mvni leaves, or None for any other instruction."""
    m = CONST.match(line)
    if not m: return None
    op, arr, _, imm, kind, n = m.groups()
    v, n = int(imm, 0) if not re.fullmatch(r'0\d+', imm) else int(imm, 16), int(n or 0)
    lane = {None: 64, '2d': 64, '16b': 8, '8b': 8, '4s': 32, '2s': 32, '8h': 16, '4h': 16}[arr]
    v = v << n | ((1 << n) - 1 if kind == 'msl' else 0)
    if op == 'mvni': v = ~v
    v &= (1 << lane) - 1
    # a constant for half a register clears the other half
    return sum(v << k for k in range(0, 64 if arr in (None, '2s', '8b', '4h') else 128, lane))


def writes(line, reg):
    """Whether an instruction may write vector register reg (its first operands name it)."""
    m = DEST.match(line)
    if not m: return False
    ops = m[1].split(', ')
    pair = re.match(r'\s*(ld|swp)', line)
    return any(re.match(r'\{?\s*[vqdshb]%s(?![\w])' % reg, o) for o in (ops if pair else ops[:1]))


def nan_sign(bits, width, size=128):
    """The sign bit of the constant's NaN lanes, None if no lane is one, or MIXED if the lanes are not alike."""
    f = FRACTION[width]; signs = set()
    for k in range(0, size, width):
        v = bits >> k & (1 << width) - 1
        if v >> f & (1 << width - 1 - f) - 1 == (1 << width - 1 - f) - 1 and v & (1 << f) - 1: signs.add(v >> width - 1)
        else: signs.add(None)
    return signs.pop() if len(signs) == 1 else MIXED


def negated(bits, width, size, reg, name):
    """Instructions that load the constant with every lane's sign changed, from beside them. They need no other register."""
    bits = (bits ^ sum(1 << k + width - 1 for k in range(0, size, width))) & (1 << size) - 1
    words = ', '.join(f'0x{bits >> k & 0xffffffffffffffff:x}' for k in range(0, size, 64))
    return [f'\tb\t{name}_end', f'\t.p2align\t{4 if size == 128 else 3}', f'{name}:', f'\t.quad\t{words}', f'{name}_end:',
            f"\tldr\t{'q' if size == 128 else 'd'}{reg}, {name}"]


def reaching(lines, at, reg):
    """The constants (None: something else) that register reg can hold at a line, along every way there."""
    first = at
    while first and not re.match(r'_[\w$.]+:', lines[first]): first -= 1
    last = at
    while last + 1 < len(lines) and not re.match(r'_[\w$.]+:', lines[last + 1]): last += 1
    into = {}
    for i in range(first, last + 1):
        m = BRANCH.match(lines[i])
        if m and m[2]: into.setdefault(m[2].split(', ')[-1].split(';')[0].strip(), []).append(i)
    found, seen, todo = set(), set(), [at - 1]
    while todo:
        i = todo.pop()
        while i >= first and i not in seen:
            seen.add(i); l = lines[i]
            if writes(l, reg): found.add(constant(l)); break
            m = LABEL.match(l)
            if m:
                todo += into.get(m[0][:-1], [])
                k = i - 1                                   # does the line before run on into the label?
                while k > first and (not lines[k].strip() or re.match(r'\s*[;.]|\s+\.', lines[k]) and not LABEL.match(lines[k])): k -= 1
                if re.match(r'\s*(b|ret|br|brk)(\s|$)', lines[k]): break
            i -= 1
        else:
            if i < first: found.add(None)                   # an argument
    return found


def fix(asm):
    """Assembly with the negated NaN constants made another way, and how many there were."""
    lines, count = asm.split('\n'), 0
    out = list(lines)
    for i, l in enumerate(lines):
        m = FNEG.match(l)
        if not m: continue
        arr, d, s = m.groups(); w = WIDTH[arr]; size = 128 if arr in ('4s', '2d', '8h') else 64
        held = reaching(lines, i, s)
        signs = {nan_sign(c, w, size) if c is not None else None for c in held}
        if signs == {None}: continue
        if len(signs) > 1: raise ValueError(f'line {i + 1}: {l.strip()} negates a NaN constant on one way there only')
        if signs == {MIXED}:
            if len(held) > 1: raise ValueError(f'line {i + 1}: {l.strip()} negates different constants with unlike lanes')
            out[i] = '\n'.join(negated(held.pop(), w, size, d, f'Lsign_mask_{i}'))
            count += 1
            continue
        whole = '16b' if size == 128 else '8b'
        clear = [f'\tshl.{arr}\tv{d}, v{{}}, #1', f'\tushr.{arr}\tv{d}, v{d}, #1']
        if signs == {1}: out[i] = '\n'.join(clear).format(s)
        else: out[i] = '\n'.join([f'\tmvn.{whole}\tv{d}, v{s}', *clear, f'\tmvn.{whole}\tv{d}, v{d}']).format(d)
        count += 1
    return '\n'.join(out), count


def compile(cc, src, obj, **kw):
    """Run cc (a compiler command with its options) for one C file. Returns the CompletedProcess that ends it."""
    r = subprocess.run([*cc, '-c', src, '-o', obj], capture_output=True, text=True, encoding='utf-8', errors='replace', **kw)
    if r.returncode: return r
    with open(obj, 'rb') as f:
        if not NEGATION.search(f.read()): return r
    s = obj + '.s'
    try:
        r = subprocess.run([*cc, '-S', src, '-o', s], capture_output=True, text=True, encoding='utf-8', errors='replace', **kw)
        if r.returncode: return r
        with open(s, encoding='utf-8', errors='surrogateescape', newline='') as f: text = f.read()
        try: text, n = fix(text)
        except ValueError as e:
            os.remove(obj)
            return subprocess.CompletedProcess(cc, 1, '', f'{src}: {e}')
        if not n: return r
        with open(s, 'w', encoding='utf-8', errors='surrogateescape', newline='') as f: f.write(text)
        return subprocess.run([*cc, '-c', s, '-o', obj], capture_output=True, text=True, encoding='utf-8', errors='replace', **kw)
    finally:
        if os.path.exists(s): os.remove(s)


if __name__ == '__main__':
    if len(sys.argv) < 4: sys.exit('sign_masks.py <source.c> <object.o> <compiler> [options...]')
    r = compile(sys.argv[3:], sys.argv[1], sys.argv[2])
    sys.stdout.write(r.stdout); sys.stderr.write(r.stderr); sys.exit(r.returncode)
