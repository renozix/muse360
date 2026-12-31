"""Ejecuta un programa DXBC en el procesador, sin pasar por GLSL: registros de 32 bits, como los define Direct3D 11.

Es la referencia con la que check compara el microcódigo de la consola.
"""
import math
import struct

from .translate import COORDINATES, DOTS, If, Loop, as_float, as_integer

ALL = 0xFFFFFFFF


def to_bits(x):
    x = float(x)
    if math.isfinite(x) and abs(x) > 3.4028234e38:
        x = math.copysign(math.inf, x)
    return struct.unpack("<I", struct.pack("<f", x))[0]


def divide(a, b):
    if b == 0:
        return math.nan if a == 0 or a != a else math.copysign(math.inf, a) * math.copysign(1, b)
    return a / b


def guarded(function, otherwise):
    def run(x):
        try:
            return function(x)
        except (ValueError, OverflowError, ZeroDivisionError):
            return otherwise(x)
    return run


def same(x):
    """Redondear un infinito o un NaN lo deja como está."""
    return x


# frc, sincos y los redondeos aceptan cualquier decimal en Direct3D 11; las funciones de Python lanzan ante los infinitos.
UNARY = {"mov": lambda x: x, "frc": guarded(lambda x: x - math.floor(x), lambda x: math.nan), "round_ni": guarded(math.floor, same),
         "round_pi": guarded(math.ceil, same), "round_z": guarded(math.trunc, same),
         "round_ne": guarded(lambda x: math.floor(x + 0.5), same),   # la diferencia en los empates es deliberada: translate hace lo mismo
         "sqrt": guarded(math.sqrt, lambda x: math.nan), "rsq": guarded(lambda x: 1 / math.sqrt(x), lambda x: math.inf if x == 0 else math.nan),
         "exp": guarded(lambda x: 2.0 ** x, lambda x: math.inf), "log": guarded(math.log2, lambda x: -math.inf if x == 0 else math.nan),
         "deriv_rtx": lambda x: 0.0, "deriv_rty": lambda x: 0.0}
SINE, COSINE = guarded(math.sin, lambda x: math.nan), guarded(math.cos, lambda x: math.nan)
BINARY = {"add": lambda a, b: a + b, "mul": lambda a, b: a * b, "div": divide, "min": min, "max": max}
COMPARE = {"lt": lambda a, b: a < b, "ge": lambda a, b: a >= b, "eq": lambda a, b: a == b, "ne": lambda a, b: a != b}
COMPARE_INTEGERS = {"ilt": COMPARE["lt"], "ige": COMPARE["ge"], "ieq": COMPARE["eq"], "ine": COMPARE["ne"]}
LOGIC = {"and": lambda a, b: a & b, "or": lambda a, b: a | b, "ishl": lambda a, b: a << (b & 31)}


def run(translator, inputs, constant, texture, shift=0.0):
    """({(archivo, registro, componente): bits}, si se descarta el píxel).

    inputs es {registro: cuatro decimales}; constant(búfer, vec4, componente) da bits; texture(pareja, coordenadas, dimensión, nivel,
    referencia), cuatro decimales. shift se suma al seno y al coseno, para medir cuánto depende el resultado de su precisión."""
    registers, killed = {}, False

    def bits(operand, k):
        c = operand.parts[k] if operand.parts else 0
        if operand.file == "l":
            return operand.bits[c]
        if operand.file == "v":
            return to_bits(inputs.get(operand.index[0], [0] * 4)[c])
        if operand.file == "cb":
            x = operand.index[1]
            return constant(operand.index[0], x[1] + as_integer(bits(x[0], 0)) if isinstance(x, tuple) else x, c)
        if operand.file == "icb":
            x = operand.index[0]
            place = translator.registers.get(("icb", x[1] + as_integer(bits(x[0], 0)) if isinstance(x, tuple) else x))
            return to_bits(translator.table[place][c]) if place is not None else 0
        return registers.get((operand.file, operand.index[0] if operand.index else 0, c), 0)

    def number(operand, k):
        x = as_float(bits(operand, k))
        x = abs(x) if operand.absolute else x
        return -x if operand.negate else x

    def integer(operand, k):
        x = as_integer(bits(operand, k))
        return -x if operand.negate else x

    def results(i, target, function, raw=False):
        out = {}
        for c in target.parts or [0]:
            x = function(c)
            if not raw:
                if i.saturate:
                    x = 0.0 if x != x else min(max(x, 0.0), 1.0)
                x = to_bits(x)
            out[(target.file, target.index[0] if target.index else 0, c)] = x & ALL
        return out

    def sample(i):
        op, compared = i.operands, i.op.startswith("sample_c")
        pair = op[2].index[0], op[3].index[0]
        dimension = translator.dimensions[pair[0]]
        at = [number(op[1], c) for c in range(COORDINATES[dimension])]
        found = texture(pair, at, dimension, number(op[4], 0) if i.op in ("sample_l", "sample_b") else None, number(op[4], 0) if compared else None)
        return results(i, op[0], lambda c: found[0 if compared else op[2].parts[c]])

    def instruction(i):
        n, op = i.op, i.operands
        if n == "imul":
            return results(i, op[1], lambda c: integer(op[2], c) * integer(op[3], c), True)
        if n == "sincos":
            out = {}
            for target, function in zip(op, (SINE, COSINE)):
                if target.file != "null":
                    out.update(results(i, target, lambda c: function(number(op[2], c)) + shift))
            return out
        if n.startswith("sample"):
            return sample(i)
        if n == "mov" and not (op[1].negate or op[1].absolute or i.saturate):
            return results(i, op[0], lambda c: bits(op[1], c), True)
        if n in UNARY:
            return results(i, op[0], lambda c: UNARY[n](number(op[1], c)))
        if n in BINARY:
            return results(i, op[0], lambda c: BINARY[n](number(op[1], c), number(op[2], c)))
        if n == "mad":
            return results(i, op[0], lambda c: number(op[1], c) * number(op[2], c) + number(op[3], c))
        if n in DOTS:
            total = sum(number(op[1], k) * number(op[2], k) for k in range(DOTS[n]))
            return results(i, op[0], lambda c: total)
        if n in COMPARE:
            return results(i, op[0], lambda c: ALL if COMPARE[n](number(op[1], c), number(op[2], c)) else 0, True)
        if n in COMPARE_INTEGERS:
            return results(i, op[0], lambda c: ALL if COMPARE_INTEGERS[n](integer(op[1], c), integer(op[2], c)) else 0, True)
        if n in LOGIC:
            return results(i, op[0], lambda c: LOGIC[n](bits(op[1], c), bits(op[2], c)), True)
        if n == "not":
            return results(i, op[0], lambda c: ~bits(op[1], c), True)
        if n == "movc":
            raw = not (i.saturate or any(o.negate or o.absolute for o in op[2:]))
            read = bits if raw else number
            return results(i, op[0], lambda c: read(op[2] if bits(op[1], c) else op[3], c), raw)
        if n in ("itof", "utof"):
            return results(i, op[0], lambda c: float(integer(op[1], c)))
        if n in ("ftoi", "ftou"):
            return results(i, op[0], lambda c: int(number(op[1], c)), True)
        if n == "iadd":
            return results(i, op[0], lambda c: integer(op[1], c) + integer(op[2], c), True)
        if n == "imad":
            return results(i, op[0], lambda c: integer(op[1], c) * integer(op[2], c) + integer(op[3], c), True)
        raise NotImplementedError(n)

    def block(items):
        """True si hay que salir del bucle."""
        nonlocal killed
        for x in items:
            if isinstance(x, If):
                if block(x.then if (bits(x.instruction.operands[0], 0) != 0) == x.instruction.nonzero else x.other):
                    return True
            elif isinstance(x, Loop):
                for _ in range(300):
                    if block(x.body):
                        break
            elif x.op == "breakc":
                if (bits(x.operands[0], 0) != 0) == x.nonzero:
                    return True
            elif x.op == "discard":
                killed = killed or (bits(x.operands[0], 0) != 0) == x.nonzero
            elif x.op not in ("ret", "nop"):
                registers.update(instruction(x))
        return False
    block(translator.tree)
    return registers, killed
