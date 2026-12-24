"""A few Direct3D 11 shaders, put together from their instructions, for tests that need bytecode and have no compiler for it."""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "pe2mac"))
from dxbc import OPS  # noqa: E402

TEMP, IN, OUT, IMM, SAMP, RES, CB, UAV, TID = 0, 1, 2, 4, 6, 7, 8, 30, 32
f = lambda *v: list(struct.unpack(f"<{len(v)}I", struct.pack(f"<{len(v)}f", *v)))


def reg(kind, *idx, mask=None, swz="xyzw"):
    if mask is not None:
        sel = sum(1 << "xyzw".index(c) for c in mask) << 4
    else:
        sel = 1 << 2 | sum("xyzw".index(c) << 2 * k for k, c in enumerate((swz * 4)[:4])) << 4
    return [2 | sel | kind << 12 | len(idx) << 20, *idx]


def flat(kind, *idx):
    return [kind << 12 | len(idx) << 20, *idx]


def imm(*v):
    return [2 | IMM << 12, *v]


def op(name, *args, bits=0):
    words = [w for a in args for w in (a if isinstance(a, list) else [a])]
    return [(OPS.index(name) if isinstance(name, str) else name) | bits | (1 + len(words)) << 24, *words]


def signature(tag, rows):
    names, at = b"", 8 + 24 * len(rows)
    body = struct.pack("<II", len(rows), 8)
    for name, idx, sv, r, mask in rows:
        body += struct.pack("<6I", at + len(names), idx, sv, 3, r, mask | mask << 8)
        names += name.encode() + b"\0"
    body += names + bytes(-len(names) % 4)
    return tag + struct.pack("<I", len(body)) + body


def shader(kind, inputs, outputs, *code):
    words = [w for c in code for w in c] + op("ret")
    body = struct.pack("<II", kind << 16 | 0x50, 2 + len(words)) + struct.pack(f"<{len(words)}I", *words)
    parts = [signature(b"ISGN", inputs), signature(b"OSGN", outputs), b"SHEX" + struct.pack("<I", len(body)) + body]
    at, offs = 32 + 4 * len(parts), []
    for p in parts:
        offs.append(at)
        at += len(p)
    return b"DXBC" + bytes(16) + struct.pack("<III", 1, at, len(parts)) + struct.pack(f"<{len(parts)}I", *offs) + b"".join(parts)


POS, UV, COL = ("SV_Position", 0, 1, 0, 15), ("TEXCOORD", 0, 0, 1, 3), ("SV_Target", 0, 0, 0, 15)
VOUT = op("dcl_output_siv", reg(OUT, 0, mask="xyzw"), 1) + op("dcl_output", reg(OUT, 1, mask="xy"))
PIN = op("dcl_input_ps", reg(IN, 1, mask="xy"), bits=2 << 11)
TEX = op("dcl_sampler", flat(SAMP, 0)) + op("dcl_resource", flat(RES, 0), 0x5555, bits=3 << 11)
SHADERS = {
    # a position and a place in a picture, as they are
    "vs": shader(1, [("POSITION", 0, 0, 0, 15), ("TEXCOORD", 0, 0, 1, 3)], [POS, UV], op("dcl_input", reg(IN, 0, mask="xyzw")), op("dcl_input", reg(IN, 1, mask="xy")), VOUT,
                 op("mov", reg(OUT, 0, mask="xyzw"), reg(IN, 0)), op("mov", reg(OUT, 1, mask="xy"), reg(IN, 1))),
    # the picture
    "ps_tex": shader(0, [POS, UV], [COL], TEX, PIN, op("dcl_output", reg(OUT, 0, mask="xyzw")), op("sample", reg(OUT, 0, mask="xyzw"), reg(IN, 1), reg(RES, 0), flat(SAMP, 0))),
    # a colour from a constant buffer
    "ps_cb": shader(0, [POS, UV], [COL], op("dcl_constantbuffer", reg(CB, 0, 2)), op("dcl_output", reg(OUT, 0, mask="xyzw")), op("mov", reg(OUT, 0, mask="xyzw"), reg(CB, 0, 1))),
    # a square as wide as the constant says around each point, and none around one that is far away
    "gs_square": shader(2, [POS, UV], [POS, UV], op("dcl_constantbuffer", reg(CB, 0, 1)), op("dcl_input_siv", reg(IN, 1, 0, mask="xyzw"), 1), op("dcl_input", reg(IN, 1, 1, mask="xy")), op("dcl_temps", 1),
                        op("dcl_inputprimitive", bits=1 << 11), op("dcl_outputtopology", bits=5 << 11), VOUT, op("dcl_maxout", 4), op("ge", reg(TEMP, 0, mask="x"), imm(*f(.9, .9, .9, .9)), reg(IN, 0, 0, swz="z")), op("if", reg(TEMP, 0, swz="x"), bits=1 << 18),
                        *(w for x, y in ((-.5, .5), (.5, .5), (-.5, -.5), (.5, -.5)) for w in (op("mad", reg(OUT, 0, mask="xyzw"), imm(*f(x, y, 0, 0)), reg(CB, 0, 0, swz="x"), reg(IN, 0, 0)), op("mov", reg(OUT, 1, mask="xy"), reg(IN, 0, 1)), op("emit"))), op("endif")),
    # a triangle as it is, in the slice the constant says
    "gs_slice": shader(2, [POS, UV], [POS, UV, ("SV_RenderTargetArrayIndex", 0, 4, 2, 1)], op("dcl_constantbuffer", reg(CB, 0, 1)), op("dcl_input_siv", reg(IN, 3, 0, mask="xyzw"), 1), op("dcl_input", reg(IN, 3, 1, mask="xy")), op("dcl_temps", 1),
                       op("dcl_inputprimitive", bits=3 << 11), op("dcl_outputtopology", bits=5 << 11), VOUT, op("dcl_output_siv", reg(OUT, 2, mask="x"), 4), op("dcl_maxout", 3), op("ftou", reg(TEMP, 0, mask="x"), reg(CB, 0, 0, swz="y")),
                       *(w for k in range(3) for w in (op("mov", reg(OUT, 0, mask="xyzw"), reg(IN, k, 0)), op("mov", reg(OUT, 1, mask="xy"), reg(IN, k, 1)), op("mov", reg(OUT, 2, mask="x"), reg(TEMP, 0, swz="x")), op("emit"))), op("cut")),
    # out[i] = i * 3 + a constant
    "cs": shader(5, [], [], op("dcl_constantbuffer", reg(CB, 0, 1)), op("dcl_uav_structured", flat(UAV, 0), 4), op("dcl_input", reg(TID, mask="x")), op("dcl_temps", 1), op("dcl_thread_group", 64, 1, 1),
                 op("imad", reg(TEMP, 0, mask="x"), reg(TID, swz="x"), imm(3, 3, 3, 3), reg(CB, 0, 0, swz="x")), op("store_structured", reg(UAV, 0, mask="x"), reg(TID, swz="x"), imm(0, 0, 0, 0), reg(TEMP, 0, swz="x"))),
}


def header():
    return "".join(f"static const unsigned char {n}[] = {{{','.join(map(str, b))}}};\n" for n, b in SHADERS.items())


if __name__ == "__main__":
    os.makedirs(sys.argv[1], exist_ok=True)
    for n, b in SHADERS.items():
        with open(os.path.join(sys.argv[1], f"{n.split('_')[0]}_{n}.dxbc"), "wb") as h:
            h.write(b)
    with open(os.path.join(sys.argv[1], "shaders.h"), "w") as h:
        h.write(header())
