"""Exercise indirect jump widths and short loop exits in the PE32 Intel rewriter."""
import pathlib
import subprocess
import sys
import types

import capstone

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from pe2mac import rewrite

cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
cs.detail = True
rewrite.REG = cs.reg_name
rw = rewrite.Rewriter.__new__(rewrite.Rewriter)
rw.prefix = 'probe'
rw.pe = types.SimpleNamespace(base=0x400000)
lines = ['.intel_syntax noprefix', '.text']
for pos, (raw, expected) in enumerate([
    ('66 ff e6', 'movzx r11d, si'),
    ('66 ff 20', 'movzx r11d, word ptr [eax + 0x0]'),
    ('ff e6', 'mov r11d, esi'),
    ('ff 20', 'mov r11d, dword ptr [eax + 0x0]'),
]):
    ins = next(cs.disasm(bytes.fromhex(raw), 0x400000 + pos * 8))
    seq = rw.emit_insn(pos * 8, ins, pos * 8 + ins.size)
    assert seq[0] == expected, seq
    lines.extend(seq)
# A loop to itself with no decoded fall-through must still link. The exit
# lands just before the normal fall-through trap, never at an undefined label.
for pos, opcode in enumerate((0xe0, 0xe1, 0xe2)):
    rva = 0x100 + pos * 8
    ins = next(cs.disasm(bytes([opcode, 0xfe]), rw.pe.base + rva))
    rw.insns = {rva: ins}
    seq = rw.emit_insn(rva, ins, rva + 2)
    assert seq[1].startswith('jecxz ') and seq[1].split()[1] + ':' == seq[-1], seq
    assert seq[2].split()[1] == rw.L(rva), seq
    lines.extend([rw.L(rva) + ':', *seq, 'ud2'])
cmd = ['clang', '-target', 'x86_64-apple-macos13', '-x', 'assembler', '-c', '-', '-o', '/dev/null']
subprocess.run(cmd, input='\n'.join(lines) + '\n', text=True, check=True)
bad = subprocess.run(cmd, input='.intel_syntax noprefix\nmov r11d, si\n', text=True, capture_output=True)
assert bad.returncode and 'invalid operand' in bad.stderr, bad.stderr
print('PASS: indirect jumps, loop exits and invalid-width control')
