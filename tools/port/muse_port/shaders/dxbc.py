"""Lector de DXBC (modelos 4 y 5): firmas, declaraciones e instrucciones. Formato: d3d11TokenizedProgramFormat.hpp del SDK de Windows."""
import struct
from collections import namedtuple

OPCODES = """add and break breakc call callc case continue continuec cut default deriv_rtx deriv_rty discard div dp2 dp3 dp4 else emit
emitthencut endif endloop endswitch eq exp frc ftoi ftou ge iadd if ieq ige ilt imad imax imin imul ine ineg ishl ishr itof label ld ld_ms
log loop lt mad min max customdata mov movc mul ne nop not or resinfo ret retc round_ne round_ni round_pi round_z rsq sample sample_c
sample_c_lz sample_l sample_d sample_b sqrt switch sincos udiv ult uge umul umad umax umin ushr utof xor dcl_resource dcl_constantbuffer
dcl_sampler dcl_index_range dcl_gs_output_topology dcl_gs_input_primitive dcl_maxout dcl_input dcl_input_sgv dcl_input_siv dcl_input_ps
dcl_input_ps_sgv dcl_input_ps_siv dcl_output dcl_output_sgv dcl_output_siv dcl_temps dcl_indexable_temp dcl_globalflags""".split()
FILES = {0: "r", 1: "v", 2: "o", 3: "x", 4: "l", 6: "s", 7: "t", 8: "cb", 9: "icb", 11: "vPrim", 12: "oDepth", 13: "null"}
DIMENSIONS = {1: "buffer", 2: "1d", 3: "2d", 4: "2dms", 5: "3d", 6: "cube", 7: "1darray", 8: "2darray", 9: "2dmsarray", 10: "cubearray"}
NO_OPERANDS = ("dcl_temps", "dcl_indexable_temp", "dcl_globalflags", "dcl_maxout", "dcl_gs_output_topology", "dcl_gs_input_primitive")
STAGES = {0: "pixel", 1: "vertex"}

# file: letra del registro. index: enteros o (Operand, desplazamiento). parts: componentes que se escriben, o las cuatro que se leen.
# bits: el valor de un literal.
Operand = namedtuple("Operand", "file index parts negate absolute bits")
# nonzero: la condición es "distinto de cero". control: los bits propios de la instrucción y las palabras que sobran.
Instruction = namedtuple("Instruction", "op saturate nonzero operands control")


def signature(data):
    count, out = struct.unpack_from("<I", data)[0], []
    for i in range(count):
        name, index, system, _, register, mask = struct.unpack_from("<6I", data, 8 + 24 * i)
        out.append({"semantic": data[name:data.index(b"\0", name)].decode(), "index": index, "system": system, "register": register, "mask": mask & 15})
    return out


def operand(words, at):
    first = token = words[at]
    at += 1
    count, file = first & 3, FILES.get(first >> 12 & 0xFF, "file%d" % (first >> 12 & 0xFF))
    negate = absolute = False
    while token >> 31:
        token = words[at]
        at += 1
        if token & 63 == 1:
            modifier = token >> 6 & 0xFF
            negate, absolute = modifier in (1, 3), modifier in (2, 3)
    parts, bits, index = [], None, []
    if count == 1:
        parts = [0]
    elif count == 2:
        mode = first >> 2 & 3
        if mode == 0:
            parts = [i for i in range(4) if first >> 4 + i & 1]
        elif mode == 1:
            parts = [first >> 4 + 2 * i & 3 for i in range(4)]
        else:
            parts = [first >> 4 & 3] * 4
    if file == "l":
        size = 4 if count == 2 else 1
        bits, parts = words[at:at + size], [0, 1, 2, 3] if size == 4 else [0] * 4
        at += size
    for dimension in range(first >> 20 & 3):
        kind, base = first >> 22 + 3 * dimension & 7, 0
        if kind in (0, 3):
            base = words[at]
            at += 1
        elif kind in (1, 4):
            base = words[at + 1]
            at += 2
        if kind >= 2:
            relative, at = operand(words, at)
            index.append((relative, base))
        else:
            index.append(base)
    return Operand(file, index, parts, negate, absolute, bits), at


def instructions(words):
    at, out = 2, []
    while at < words[1]:
        token = words[at]
        code = token & 0x7FF
        name = OPCODES[code] if code < len(OPCODES) else "op%d" % code
        if name == "customdata":
            out.append(Instruction("icb" if token >> 11 == 3 else "customdata", False, False, [], tuple(words[at + 2:at + words[at + 1]])))
            at += words[at + 1]
            continue
        end, position, extended = at + (token >> 24 & 0x7F), at + 1, token
        while extended >> 31:
            extended = words[position]
            position += 1
        declaration = name.startswith("dcl")
        limit = 0 if name in NO_OPERANDS else 1 if declaration else 99
        operands = []
        while position < end and len(operands) < limit:
            one, position = operand(words, position)
            operands.append(one)
        control = (token >> 11 & 0x1FFF,) + tuple(words[position:end])
        out.append(Instruction(name, bool(token >> 13 & 1) and not declaration, bool(token >> 18 & 1), operands, control))
        at = end
    return out


def read(data):
    """{stage, inputs, outputs, instructions} de un programa."""
    if data[:4] != b"DXBC":
        raise ValueError("no es DXBC")
    chunks = {}
    for at in struct.unpack_from("<%dI" % struct.unpack_from("<I", data, 28)[0], data, 32):
        chunks[data[at:at + 4]] = data[at + 8:at + 8 + struct.unpack_from("<I", data, at + 4)[0]]
    code = chunks.get(b"SHDR") or chunks[b"SHEX"]
    words = struct.unpack("<%dI" % (len(code) // 4), code)
    return {"stage": STAGES.get(words[0] >> 16, "other"), "inputs": signature(chunks[b"ISGN"]),
            "outputs": signature(chunks[b"OSGN"]) if b"OSGN" in chunks else [], "instructions": instructions(words)}
