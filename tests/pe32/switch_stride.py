"""Exercise indexed indirect jumps in fixed and relocatable x86 images."""
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from pe2mac.rewrite import PE, Rewriter


def check(prefix, stride, relocated):
    pe = PE.__new__(PE)
    pe.base = 0x400000
    pe.b = bytearray(256)
    pe.sections = [('.text', 0, 256, 256, 0, 0x20000000)]
    pe.relocs = set()
    # jmp [ecx * 4 + table]. The pointer on the wrong side is also valid code.
    code = prefix + bytes.fromhex('ff 24 8d') + struct.pack('<I', pe.base + 128)
    pe.b[:len(code)] = code
    for i, target in enumerate([64, 68, 72, 76], -1):
        slot = 128 + i * stride
        struct.pack_into('<I', pe.b, slot, pe.base + target)
        pe.b[target] = 0xc3
        if relocated:
            pe.relocs.add(slot)
    rw = Rewriter(pe, 'probe')
    rw.commit(rw.decode_from(0))
    if relocated:
        rw.relocated_switch_tables()
    else:
        rw.switch_tables()
    assert rw.entries == {68, 72, 76}, rw.entries
    assert rw.entries <= rw.insns.keys()


for relocated in (False, True):
    check(bytes.fromhex('f7 d9'), -4, relocated)  # neg ecx
    check(bytes.fromhex('f7 d8'), 4, relocated)   # neg eax
    check(b'', 4, relocated)
print('PASS: both table directions with and without relocation records')


def check_callback(prefix, expected):
    pe = PE.__new__(PE)
    pe.base = 0x400000
    pe.b = bytearray(128)
    pe.sections = [('.text', 0, 128, 128, 0, 0x20000000)]
    pe.relocs = set()
    # and ecx, callback; ret
    code = prefix + bytes.fromhex('81 e1') + struct.pack('<I', pe.base + 64) + b'\xc3'
    pe.b[:len(code)] = code
    pe.b[64] = 0xc3
    rw = Rewriter(pe, 'probe')
    rw.commit(rw.decode_from(0))
    rw.switch_tables()
    assert (64 in rw.entries) == expected


check_callback(bytes.fromhex('31 c9 85 c0 0f 95 c1 49'), True)   # setne cl; dec ecx
check_callback(bytes.fromhex('19 c9'), True)                    # sbb ecx,ecx
check_callback(bytes.fromhex('19 c1'), False)                   # sbb ecx,eax
check_callback(bytes.fromhex('48'), False)                      # dec eax
check_callback(b'', False)
print('PASS: masked callbacks and plain AND controls')

# A tail jump has already decoded the same address that the caller pushes.
pe = PE.__new__(PE)
pe.base, pe.relocs, pe.b = 0x400000, set(), bytearray(128)
pe.sections = [('.text', 0, 128, 128, 0, 0x20000000)]
pe.b[:7] = bytes.fromhex('68 40 00 40 00 eb 39')
pe.b[64] = 0xc3
rw = Rewriter(pe, 'probe')
rw.commit(rw.decode_from(0))
assert 64 in rw.insns and 64 not in rw.entries
rw.switch_tables()
assert 64 in rw.entries
print('PASS: an already decoded callback enters the indirect call map')

# A compare against a previous value of EAX is unrelated to a newly
# loaded byte index. The default target is also reachable by a direct jump.
pe = PE.__new__(PE)
pe.base, pe.relocs, pe.b = 0x400000, set(), bytearray(256)
pe.sections = [('.text', 0, 256, 256, 0, 0x20000000)]
code = bytes.fromhex('83 f8 01 77 47 0f b6 83 a0 00 40 00 ff 24 85 80 00 40 00')
pe.b[:len(code)] = code
for i, target in enumerate([64, 68, 72, 76]):
    struct.pack_into('<I', pe.b, 128 + 4*i, pe.base + target)
    pe.b[target] = 0xc3
    pe.b[160 + i] = i
rw = Rewriter(pe, 'probe')
rw.commit(rw.decode_from(0))
rw.switch_tables()
assert rw.entries == {64, 68, 72, 76}, rw.entries
print('PASS: sparse table ignores a stale compare on the index register')

# An initializer that only a table in the data names, in a program without relocations. push offset x reads as text with a
# NUL when the program is at 0x400000, and nothing pads the import jump before it. Text that is text stays out.
pe = PE.__new__(PE)
pe.base, pe.relocs, pe.b = 0x400000, set(), bytearray(0x8200)
pe.sections = [('.text', 0, 0x8000, 0x8000, 0, 0x20000000), ('.rdata', 0x8000, 0x200, 0x200, 0x8000, 0x40000000)]
pe.entry_rva, pe.exports, pe.dirs = 0, {}, [(0, 0)] * 16
pe.b[0] = pe.b[0x7b00] = pe.b[0x7b60] = 0xc3
pe.b[0x7a2a:0x7a30] = bytes.fromhex('ff 25 00 81 40 00')
pe.b[0x7a30:0x7a3c] = bytes.fromhex('68 60 7b 40 00 e8') + struct.pack('<i', 0x7b00 - 0x7a3a) + bytes.fromhex('59 c3')
pe.b[0x7a44:0x7a4a] = b'hey@\0\0'
struct.pack_into('<4I', pe.b, 0x8010, 0, pe.base + 0x7a30, pe.base + 0x7a44, 0)
assert not pe.is_string_literal(0x7a30) and pe.is_string_literal(0x7a44)
rw = Rewriter(pe, 'probe')
rw.discover()
assert 0x7a30 in rw.entries and 0x7b00 in rw.insns and 0x7a44 not in rw.entries, rw.entries
print('PASS: an initializer that reads as text is code, and text is not')
