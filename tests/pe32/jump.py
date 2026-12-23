"""Check that 16- and 32-bit indirect jumps assemble with the correct target width."""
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
cmd = ['clang', '-target', 'x86_64-apple-macos13', '-x', 'assembler', '-c', '-', '-o', '/dev/null']
subprocess.run(cmd, input='\n'.join(lines) + '\n', text=True, check=True)
bad = subprocess.run(cmd, input='.intel_syntax noprefix\nmov r11d, si\n', text=True, capture_output=True)
assert bad.returncode and 'invalid operand' in bad.stderr, bad.stderr
print('PASS: indirect jumps and invalid-width control')
