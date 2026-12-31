"""Pasa un programa DXBC de vértices o de píxeles a GLSL 450, para glslang y el compilador de sombreadores de xsdk.

DXBC trabaja con registros de cuatro componentes sin tipo. Aquí cada escritura crea una variable nueva y cada componente lleva su
clase: "f" decimal, "b" máscara de comparación (cero o todos los bits), "i" entero, "l" literal en bits. Así las máscaras y las
selecciones salen como comparaciones, que la consola sabe hacer, y no como operaciones de bits, que no tiene.

Interfaz del resultado:
    entradas de vértice   location = orden entre los registros de entrada que se leen
    interpoladores        location = orden del registro en la firma, sin contar SV_Position
    constantes            un bloque (set 0, binding 0) solo con los vec4 usados; constants() dice de dónde sale cada uno, y table, los
                          que tienen un valor fijo porque son de la tabla de constantes inmediata
    texturas              set 1, binding = orden de las parejas (textura, muestreador)
"""
import struct

from . import dxbc


class Unsupported(Exception):
    """El programa usa algo que la consola no tiene o que aquí no se traduce."""


XYZW = "xyzw"
ONE, ALL = 0x3F800000, 0xFFFFFFFF
SMALLEST = 0x00800000   # por debajo, los bits de un literal son un entero y no un decimal
FLOATS, INTEGERS = ("float", "vec"), ("int", "ivec")
UNARY = {"frc": "fract", "sqrt": "sqrt", "rsq": "inversesqrt", "exp": "exp2", "log": "log2", "round_ni": "floor", "round_pi": "ceil",
         "round_z": "trunc", "deriv_rtx": "dFdx", "deriv_rty": "dFdy"}
BINARY = {"add": "+", "mul": "*", "div": "/"}
COMPARE = {"lt": ("<", "lessThan"), "ge": (">=", "greaterThanEqual"), "eq": ("==", "equal"), "ne": ("!=", "notEqual")}
COMPARE_INTEGERS = {"ilt": "<", "ige": ">=", "ieq": "==", "ine": "!=", "uge": ">=", "ult": "<"}
DOTS = {"dp2": 2, "dp3": 3, "dp4": 4}
COORDINATES = {"1d": 1, "2d": 2, "3d": 3, "cube": 3, "2darray": 3}
SAMPLERS = {"2d": "sampler2D", "3d": "sampler3D", "cube": "samplerCube"}
TWO_RESULTS = ("sincos", "imul", "umul", "udiv")
REFUSED = ("switch", "call", "callc", "continue", "continuec", "retc", "ld_ms", "ld", "resinfo", "break")
POSITION, VERTEX_ID, INSTANCE_ID = 1, 6, 8   # valores de sistema


class Value:
    """Un componente: nombre de la variable (o bits, si es literal), componente (None si es escalar), clase y comparación."""
    __slots__ = ("name", "part", "kind", "test")

    def __init__(self, name, part, kind, test=None):
        self.name, self.part, self.kind, self.test = name, part, kind, test

    def text(self):
        return self.name if self.part is None else "%s.%s" % (self.name, XYZW[self.part])

    def condition(self):
        return self.test or self.text() + " > 0.5"


class If:
    def __init__(self, instruction):
        self.instruction, self.then, self.other = instruction, [], []


class Loop:
    def __init__(self):
        self.body = []


def literal(bits):
    return Value(bits, None, "l")


def as_float(bits):
    return struct.unpack("<f", struct.pack("<I", bits & ALL))[0]


def as_integer(bits):
    return bits - (1 << 32) if bits >> 31 else bits


def float_text(x):
    if x != x:
        raise Unsupported("literal NaN")
    if x in (float("inf"), float("-inf")):
        return "%s3.402823466e+38" % ("-" if x < 0 else "")
    text = "%.9g" % x
    return text if "." in text or "e" in text else text + ".0"


def typed(names, size):
    return names[0] if size == 1 else names[1] + str(size)


def opposite(condition):
    for a, b in ((" >= ", " < "), (" <= ", " > "), (" == ", " != "), (" != ", " == "), (" < ", " >= "), (" > ", " <= ")):
        if condition.count(a) == 1 and not condition.startswith("!"):
            return condition.replace(a, b)
    return "!(%s)" % condition


def tree(instructions):
    root = []
    stack = [(None, root)]
    for i in instructions:
        block = stack[-1][1]
        if i.op == "if":
            node = If(i)
            block.append(node)
            stack.append((node, node.then))
        elif i.op == "else":
            node, _ = stack.pop()
            stack.append((node, node.other))
        elif i.op == "loop":
            node = Loop()
            block.append(node)
            stack.append((node, node.body))
        elif i.op in ("endif", "endloop"):
            stack.pop()
        elif i.op in REFUSED or i.op.startswith("op"):
            raise Unsupported("instrucción " + i.op)
        else:
            block.append(i)
    return root


# ---- Qué lee y qué escribe cada instrucción
def results(i):
    return 2 if i.op in TWO_RESULTS else 1


def read_parts(i, dimensions):
    out, operands = set(), i.operands

    def read(operand, parts):
        if operand.file in "rovx" and operand.index:
            for c in parts:
                out.add((operand.file, operand.index[0] if not isinstance(operand.index[0], tuple) else -1, operand.parts[c]))
        for x in operand.index:
            if isinstance(x, tuple):
                read(x[0], [0])
    if not operands:
        return out
    if i.op in ("discard", "breakc", "if"):
        read(operands[0], [0])
        return out
    targets, inputs = operands[:results(i)], operands[results(i):]
    for d in targets:
        for x in d.index:
            if isinstance(x, tuple):
                read(x[0], [0])
    written = sorted({c for d in targets if d.file != "null" for c in d.parts})
    for k, operand in enumerate(inputs):
        if operand.file in ("t", "s", "l"):
            continue
        if i.op.startswith("sample"):
            read(operand, range(COORDINATES.get(dimensions.get(operands[2].index[0]), 4)) if k == 0 else [0])
        else:
            read(operand, range(DOTS[i.op]) if i.op in DOTS else written)
    return out


def written_parts(i):
    if i.op in ("discard", "breakc", "ret", "nop"):
        return set()
    return {(d.file, d.index[0] if d.index else 0, c) for d in i.operands[:results(i)] if d.file != "null" for c in (d.parts or [0])}


def defined(block):
    out = set()
    for x in block:
        out |= defined(x.then) | defined(x.other) if isinstance(x, If) else defined(x.body) if isinstance(x, Loop) else written_parts(x)
    return out


class Translator:
    """env, en todos los métodos, es {(archivo, registro, componente): Value}; lines, las líneas de GLSL que se van sacando."""

    def __init__(self, data):
        self.program = dxbc.read(data)
        self.pixel = self.program["stage"] == "pixel"
        if self.program["stage"] == "other":
            raise Unsupported("etapa de geometría")
        self.dimensions, self.system, self.last = {}, {}, 0
        self.registers = {}          # {(búfer, vec4): registro del bloque C}
        self.inputs = {}             # {registro: componentes leídos}
        self.locations = {}          # {registro de entrada: location}
        self.samples = {}            # {(textura, muestreador): binding}
        self.shadows = set()         # las parejas que se muestrean con comparación
        self.integer_constants = set()
        self.table = {}              # {registro del bloque C: sus cuatro decimales}
        sizes, body, fixed = {}, [], ()
        for i in self.program["instructions"]:
            if i.op == "dcl_resource":
                self.dimensions[i.operands[0].index[0]] = dxbc.DIMENSIONS.get(i.control[0] & 31)
            elif i.op == "dcl_constantbuffer":
                sizes[i.operands[0].index[0]] = i.operands[0].index[1]
            elif i.op in ("dcl_input_sgv", "dcl_input_ps_sgv", "dcl_input_ps_siv", "dcl_input_siv"):
                self.system[i.operands[0].index[0]] = i.control[-1]
            elif i.op == "dcl_output_siv" and i.control[-1] != POSITION:
                raise Unsupported("salida de sistema %d" % i.control[-1])
            elif i.op == "dcl_indexable_temp":
                raise Unsupported("temporales con índice")
            elif i.op == "icb":
                fixed = i.control
            elif not i.op.startswith("dcl"):
                body.append(i)
        self.tree = tree(body)
        # Un búfer que se lee con índice variable se reserva entero; de los demás, solo los vec4 que se leen.
        whole, single = set(), set()
        for i in body:
            for o in i.operands:
                if o.file == "cb":
                    whole.add(o.index[0]) if isinstance(o.index[1], tuple) else single.add((o.index[0], o.index[1]))
        for place in [(b, k) for b in sorted(whole) for k in range(max(sizes[b], 1))] + sorted(single):
            self.registers.setdefault(place, len(self.registers))
        for k in range(0, len(fixed), 4):
            place = self.registers.setdefault(("icb", k // 4), len(self.registers))
            self.table[place] = tuple(map(as_float, fixed[k:k + 4]))
        entries = self.program["inputs" if self.pixel else "outputs"]
        self.interpolators = {r: k for k, r in enumerate(sorted({e["register"] for e in entries if e["system"] == 0}))}

    # ---- Valores
    def fresh(self, letter="t"):
        self.last += 1
        return "%s%d" % (letter, self.last)

    def value(self, operand, c, env):
        """El componente c, contado en el destino, de un operando sin sus modificadores."""
        if operand.file == "l":
            return literal(operand.bits[operand.parts[c]])
        part = operand.parts[c] if operand.parts else 0
        if operand.file in "ro":
            return env.get((operand.file, operand.index[0], part)) or literal(0)
        if operand.file == "v":
            register = operand.index[0]
            if isinstance(register, tuple):
                raise Unsupported("entrada con índice")
            if register in self.system:
                return self.system_value(self.system[register], part)
            self.inputs.setdefault(register, set()).add(part)
            return Value("v%d" % register, part, "f")
        if operand.file == "cb":
            buffer, x = operand.index
            if isinstance(x, tuple):
                return Value("c[%d + %s]" % (self.registers[(buffer, 0)] + x[1], self.integers(x[0], [0], env)), part, "f")
            return Value("c[%d]" % self.registers[(buffer, x)], part, "f")
        if operand.file == "icb":      # entre paréntesis: join no la toma por una constante del juego, que podría ser un entero
            x = operand.index[0]
            at = "%d + %s" % (self.registers[("icb", 0)] + x[1], self.integers(x[0], [0], env)) if isinstance(x, tuple) else str(self.registers[("icb", x)])
            return Value("(c[%s])" % at, part, "f")
        raise Unsupported("operando " + operand.file)

    def system_value(self, kind, part):
        if self.pixel and kind == POSITION:
            if part > 1:
                raise Unsupported("SV_Position.zw")
            return Value("gl_FragCoord", part, "f")
        if not self.pixel and kind == INSTANCE_ID:
            return Value("gl_InstanceIndex", None, "i")
        if not self.pixel and kind == VERTEX_ID:
            return Value("gl_VertexIndex", None, "i")
        raise Unsupported("valor de sistema %d" % kind)

    def join(self, values, kind="f"):
        """Expresión con los valores dados, todos de la misma clase."""
        def one(v):
            if v.kind == "l":
                return float_text(as_float(v.name)) if kind == "f" else str(as_integer(v.name))
            if v.kind == "b" and kind == "f":
                raise Unsupported("máscara leída como decimal")
            if kind == "i" and v.kind == "f" and v.name.startswith("c["):
                self.integer_constants.add((v.name, v.part))   # un entero en un búfer se sube como decimal
                return "int(%s)" % v.text()
            if v.kind != kind:
                raise Unsupported("clase %s leída como %s" % (v.kind, kind))
            return v.text()
        size = len(values)
        if size == 1:
            return one(values[0])
        kind_name = typed(FLOATS if kind == "f" else INTEGERS, size)
        if all(v.kind != "l" and v.part is not None for v in values) and len({v.name for v in values}) == 1:
            text = "%s.%s" % (values[0].name, "".join(XYZW[v.part] for v in values))
            return "ivec%d(%s)" % (size, text) if one(values[0]).startswith("int(") else text
        if len({(v.name, v.part, v.kind) for v in values}) == 1:
            return "%s(%s)" % (kind_name, one(values[0]))
        return "%s(%s)" % (kind_name, ", ".join(one(v) for v in values))

    @staticmethod
    def modified(operand, text):
        if operand.absolute:
            text = "abs(%s)" % text
        return "-" + text if operand.negate else text

    def floats(self, operand, parts, env):
        return self.modified(operand, self.join([self.value(operand, c, env) for c in parts]))

    def integers(self, operand, parts, env):
        text = self.join([self.value(operand, c, env) for c in parts], "i")
        return "(-%s)" % text if operand.negate else text

    def condition(self, operand, env, nonzero=True, c=0):
        v = self.value(operand, c, env)
        if v.kind == "l":
            return "true" if (v.name != 0) == nonzero else "false"
        if v.kind == "i":
            return "%s %s 0" % (v.text(), "!=" if nonzero else "==")
        if v.kind == "b":
            if v.test:
                return v.test if nonzero else "!(%s)" % v.test
            return "%s %s 0.5" % (v.text(), ">" if nonzero else "<=")
        return "%s %s 0.0" % (v.text(), "!=" if nonzero else "==")

    # ---- Instrucciones
    @staticmethod
    def place(target, part):
        return target.file, target.index[0] if target.index else 0, part

    def put(self, lines, env, target, parts, text, kind="f", saturate=False, tests=None):
        if not parts:
            return
        if saturate:
            text = "clamp(%s, 0.0, 1.0)" % text
        name, size = self.fresh(), len(parts)
        lines.append("%s %s = %s;" % (typed(INTEGERS if kind == "i" else FLOATS, size), name, text))
        for j, c in enumerate(parts):
            env[self.place(target, c)] = Value(name, None if size == 1 else j, kind, tests[j] if tests else None)

    def select(self, lines, env, target, parts, condition, a, b, kind="f", saturate=False):
        """condition ? a : b, escrito como if y else: el compilador de xsdk lo convierte en una selección exacta. El ?: y mix() los
        convierte en b + (a - b) * c, que pierde a cuando b es mucho mayor."""
        if condition in ("true", "false"):
            return self.put(lines, env, target, parts, a if condition == "true" else b, kind, saturate)
        # Con un cero literal en la rama else ese compilador pierde la otra rama: se invierte la condición.
        if b in ("0", "0.0", "vec2(0.0)", "vec3(0.0)", "vec4(0.0)"):
            condition, a, b = "!(%s)" % condition, b, a
        name, size = self.fresh(), len(parts)
        lines.append("%s %s; if (%s) %s = %s; else %s = %s;" % (typed(INTEGERS if kind == "i" else FLOATS, size), name, condition, name, a, name, b))
        if saturate:
            return self.put(lines, env, target, parts, name, kind, True)
        for j, c in enumerate(parts):
            env[self.place(target, c)] = Value(name, None if size == 1 else j, kind)

    def instruction(self, i, lines, env):
        op, n = i.operands, i.op
        if n in ("nop", "ret"):
            return
        if n == "discard":
            lines.append("if (%s) discard;" % self.condition(op[0], env, i.nonzero))
            return
        target = op[0]
        parts = list(target.parts) if target.parts else [0]
        size = len(parts)
        if target.file == "null" and n != "sincos":
            return

        def put(text, kind="f", **more):
            self.put(lines, env, target, parts, text, kind, i.saturate, **more)

        def floats(k):
            return self.floats(op[k], parts, env)

        def integers(k):
            return self.integers(op[k], parts, env)
        if n == "mov":
            if op[1].negate or op[1].absolute or i.saturate:
                put(floats(1))
            else:
                values = [self.value(op[1], c, env) for c in parts]
                env.update((self.place(target, c), v) for c, v in zip(parts, values))
        elif n in BINARY:
            put("%s %s %s" % (floats(1), BINARY[n], floats(2)))
        elif n == "mad":
            put("%s * %s + %s" % (floats(1), floats(2), floats(3)))
        elif n in ("min", "max"):
            put("%s(%s, %s)" % (n, floats(1), floats(2)))
        elif n in DOTS:
            every = range(DOTS[n])
            self.repeat(lines, env, target, parts, "dot(%s, %s)" % (self.floats(op[1], every, env), self.floats(op[2], every, env)), i.saturate)
        elif n in UNARY:
            put("%s(%s)" % (UNARY[n], floats(1)))
        elif n == "round_ne":
            put("floor(%s + %s)" % (floats(1), "0.5" if size == 1 else "vec%d(0.5)" % size))
        elif n == "sincos":
            self.sincos(i, lines, env)
        elif n in COMPARE:
            sign, function = COMPARE[n]
            tests = ["%s %s %s" % (self.floats(op[1], [c], env), sign, self.floats(op[2], [c], env)) for c in parts]
            put("(%s) ? 1.0 : 0.0" % tests[0] if size == 1 else "vec%d(%s(%s, %s))" % (size, function, floats(1), floats(2)), "b", tests=tests)
        elif n in COMPARE_INTEGERS:
            for c in parts:
                test = self.integer_test(n, op[1], op[2], c, env)
                self.put(lines, env, target, [c], "(%s) ? 1.0 : 0.0" % test, "b", tests=[test])
        elif n == "not":
            values = [self.value(op[1], c, env) for c in parts]
            if any(v.kind != "b" for v in values):
                raise Unsupported("not de enteros")
            for c, v in zip(parts, values):
                self.put(lines, env, target, [c], "1.0 - %s" % v.text(), "b")
        elif n in ("and", "or"):
            self.logic(i, lines, env, parts)
        elif n == "movc":
            self.choose(i, lines, env, parts)
        elif n in ("itof", "utof"):
            put("%s(%s)" % (typed(FLOATS, size), integers(1)))
        elif n in ("ftoi", "ftou"):
            put("%s(%s)" % (typed(INTEGERS, size), floats(1)), "i")
        elif n == "iadd":
            put("%s + %s" % (integers(1), integers(2)), "i")
        elif n == "imul":
            low = list(op[1].parts)
            self.put(lines, env, op[1], low, "%s * %s" % (self.integers(op[2], low, env), self.integers(op[3], low, env)), "i")
        elif n == "imad":
            put("%s * %s + %s" % (integers(1), integers(2), integers(3)), "i")
        elif n == "ishl":
            put("%s << %s" % (integers(1), integers(2)), "i")
        elif n in ("sample", "sample_l", "sample_b", "sample_c", "sample_c_lz", "sample_d"):
            self.sample(i, lines, env, parts)
        else:
            raise Unsupported("instrucción " + n)

    def repeat(self, lines, env, target, parts, text, saturate):
        """Un resultado escalar en todos los componentes del destino."""
        self.put(lines, env, target, [parts[0]], text, "f", saturate)
        for c in parts[1:]:
            env[self.place(target, c)] = env[self.place(target, parts[0])]

    def integer_test(self, n, left, right, c, env):
        a, b = self.value(left, c, env), self.value(right, c, env)
        if "b" not in (a.kind, b.kind):
            return "%s %s %s" % (self.integers(left, [c], env), COMPARE_INTEGERS[n], self.integers(right, [c], env))
        mask, other = (a, b) if a.kind == "b" else (b, a)
        if other.kind != "l" or n not in ("ieq", "ine"):
            raise Unsupported("comparación entera de máscaras")
        return "%s %s 0.5" % (mask.text(), ">" if (other.name != 0) == (n == "ieq") else "<=")

    def sincos(self, i, lines, env):
        # El seno de la consola solo es exacto cerca de [-pi, pi]: antes se reduce el ángulo.
        found = {}
        for target, function in zip(i.operands, ("sin", "cos")):
            if target.file == "null":
                continue
            parts = list(target.parts)
            angle, kind = self.floats(i.operands[2], parts, env), typed(FLOATS, len(parts))
            name, half = self.fresh(), "0.5" if len(parts) == 1 else "%s(0.5)" % kind
            lines.append("%s %s = (fract(%s * 0.159154943 + %s) - %s) * 6.28318531;" % (kind, name, angle, half, half))
            self.put(lines, found, target, parts, "%s(%s)" % (function, name), "f", i.saturate)
        env.update(found)

    def sample(self, i, lines, env, parts):
        op, n = i.operands, i.op
        pair = op[2].index[0], op[3].index[0]
        dimension, compared = self.dimensions.get(pair[0]), n.startswith("sample_c")
        if dimension not in SAMPLERS or compared and dimension != "2d":
            raise Unsupported("muestra de textura %s%s" % (dimension, " con comparación" if compared else ""))
        sampler, every = "s%d" % self.samples.setdefault(pair, len(self.samples)), range(COORDINATES[dimension])
        at = self.floats(op[1], every, env)
        if compared:
            self.shadows.add(pair)
            self.repeat(lines, env, op[0], parts, "texture(%s, vec3(%s, %s))" % (sampler, at, self.floats(op[4], [0], env)), i.saturate)
            return
        if n == "sample":
            text = "texture(%s, %s)" % (sampler, at) if self.pixel else "textureLod(%s, %s, 0.0)" % (sampler, at)
        elif n == "sample_d":
            text = "textureGrad(%s, %s, %s, %s)" % (sampler, at, self.floats(op[4], every, env), self.floats(op[5], every, env))
        else:
            text = "%s(%s, %s, %s)" % ("textureLod" if n == "sample_l" else "texture", sampler, at, self.floats(op[4], [0], env))
        name = self.fresh()
        lines.append("vec4 %s = %s;" % (name, text))
        for c in parts:
            env[self.place(op[0], c)] = Value(name, op[2].parts[c], "f")

    def logic(self, i, lines, env, parts):
        target, n = i.operands[0], i.op
        found, known, pending = {}, {}, []
        for c in parts:
            a, b = self.value(i.operands[1], c, env), self.value(i.operands[2], c, env)
            if a.kind != "b":
                a, b = b, a
            if a.kind != "b":
                raise Unsupported("%s de clases %s y %s" % (n, a.kind, b.kind))
            bits = b.name if b.kind == "l" else None
            if n == "or":
                if b.kind == "b":
                    pending.append((c, "max(%s, %s)" % (a.text(), b.text()), "b"))
                elif bits == 0:
                    known[c] = a
                else:
                    raise Unsupported("or de clases %s y %s" % (a.kind, b.kind))
            elif bits == ONE:
                known[c] = Value(a.name, a.part, "f")
            elif bits == 0:
                known[c] = literal(0)
            elif bits == ALL:
                known[c] = a
            elif bits is not None and bits < SMALLEST:
                pending.append((c, "(%s) ? %d : 0" % (a.condition(), bits), "i"))
            elif b.kind == "b":
                pending.append((c, "%s * %s" % (a.text(), b.text()), "b"))
            elif b.kind == "i":
                pending.append((c, "(%s) ? %s : 0" % (a.condition(), b.text()), "i"))
            else:
                self.select(lines, found, target, [c], a.condition(), float_text(as_float(bits)) if bits is not None else b.text(), "0.0")
        for c, text, kind in pending:
            self.put(lines, found, target, [c], text, kind)
        env.update(found)
        env.update((self.place(target, c), v) for c, v in known.items())

    def choose(self, i, lines, env, parts):
        target, test, yes, no = i.operands

        def kind_of(a, b):
            kinds = {a.kind, b.kind} - {"l"}
            if len(kinds) > 1:
                raise Unsupported("movc de clases mezcladas")
            if kinds:
                return kinds.pop()
            if {a.name, b.name} == {0, ALL} and not yes.negate:
                return "b"
            return "i" if any(0 < x < SMALLEST for x in (a.name, b.name)) else "f"

        def text(operand, v, kind):
            if kind == "b":
                return ("1.0" if v.name else "0.0") if v.kind == "l" else v.text()
            return self.modified(operand, self.join([v])) if kind == "f" else ("-" if operand.negate else "") + self.join([v], "i")
        pairs = [(self.value(yes, c, env), self.value(no, c, env)) for c in parts]
        kinds = [kind_of(a, b) for a, b in pairs]
        tests = [self.value(test, c, env) for c in parts]
        if set(kinds) == {"f"} and len({(v.name, v.part) for v in tests}) == 1:
            a, b = self.floats(yes, parts, env), self.floats(no, parts, env)
            self.select(lines, env, target, parts, self.condition(test, env, True, parts[0]), a, b, "f", i.saturate)
            return
        found = {}
        for c, (a, b), kind in zip(parts, pairs, kinds):
            self.select(lines, found, target, [c], self.condition(test, env, True, c), text(yes, a, kind), text(no, b, kind), kind, i.saturate and kind == "f")
        env.update(found)

    # ---- Bloques y vida de los registros
    def live(self, block, after, leave=None):
        """Componentes que hacen falta antes de block; after son los de detrás y leave, los de la salida del bucle."""
        out = set(after)
        for x in reversed(block):
            if isinstance(x, If):
                out = self.live(x.then, out, leave) | self.live(x.other, out, leave) | read_parts(x.instruction, self.dimensions)
            elif isinstance(x, Loop):
                outside, inside = out, set(out)
                while True:
                    more = self.live(x.body, inside, outside)
                    if more <= inside:
                        break
                    inside |= more
                out = inside
            else:
                if x.op == "breakc":
                    out = out | (leave or set())
                out = (out - written_parts(x)) | read_parts(x, self.dimensions)
        return out

    def block(self, block, lines, env, after, leave=None, flush=None):
        """flush(lines, env) escribe las variables del bucle antes de salir de él o de repetirlo."""
        for k, x in enumerate(block):
            if isinstance(x, If):
                self.branch(x, lines, env, self.live(block[k + 1:], after, leave), leave, flush)
            elif isinstance(x, Loop):
                self.loop(x, lines, env, self.live(block[k + 1:], after, leave))
            elif x.op == "breakc":
                inner = []
                flush(inner, env)
                lines.append("if (%s) {" % self.condition(x.operands[0], env, x.nonzero))
                lines.extend("  " + z for z in inner)
                lines.extend(["  break;", "}"])
            else:
                self.instruction(x, lines, env)

    def branch(self, node, lines, env, after, leave, flush):
        needed = sorted((defined(node.then) | defined(node.other)) & after)
        condition, sides = self.condition(node.instruction.operands[0], env, node.instruction.nonzero), []
        for side in (node.then, node.other):
            inner, inner_env = [], dict(env)
            self.block(side, inner, inner_env, after, leave, flush)
            sides.append((inner, inner_env))
        groups = {}
        for w in needed:
            a, b = (e.get(w) or literal(0) for _, e in sides)
            kinds = {a.kind, b.kind} - {"l"}
            if len(kinds) > 1:
                raise Unsupported("clases distintas en las ramas de un if")
            bits = (a.name, b.name)
            kind = kinds.pop() if kinds else "b" if ALL in bits else "i" if any(0 < z < SMALLEST for z in bits) else "f"
            groups.setdefault((w[0], w[1], kind), []).append(w)
        found = {}
        for (_, _, kind), places in groups.items():
            name, size = self.fresh("p"), len(places)
            lines.append("%s %s;" % (typed(INTEGERS if kind == "i" else FLOATS, size), name))
            for inner, inner_env in sides:
                values = [inner_env.get(w) or literal(0) for w in places]
                inner.append("%s = %s;" % (name, self.carried(values, kind)))
            for j, w in enumerate(places):
                found[w] = Value(name, None if size == 1 else j, kind)
        (then, _), (other, _) = sides
        lines.append("if (%s) {" % condition)
        lines.extend("  " + z for z in then)
        if other:
            lines.append("} else {")
            lines.extend("  " + z for z in other)
        lines.append("}")
        env.update(found)

    def carried(self, values, kind):
        """Los valores que salen de una rama o de una vuelta. Una máscara viaja como 0.0 o 1.0."""
        if kind == "b":
            values = [Value(v.name, v.part, "f") if v.kind == "b" else literal(ONE if v.name else 0) for v in values]
        return self.join(values, "i" if kind == "i" else "f")

    def loop(self, node, lines, env, after):
        inside = self.live([node], after)
        needed, last, trial = sorted(defined(node.body) & (inside | after)), self.last, dict(env)
        self.block(node.body, [], trial, inside, after, lambda *_: None)   # pasada de prueba, para saber las clases
        self.last, state = last, {}
        for w in needed:
            a, b = env.get(w) or literal(0), trial.get(w) or literal(0)
            kinds = {a.kind, b.kind} - {"l"}
            if len(kinds) > 1:
                raise Unsupported("clases distintas en un bucle")
            kind, name = kinds.pop() if kinds else "f", self.fresh("m")
            lines.append("%s %s = %s;" % ("int" if kind == "i" else "float", name, self.carried([a], kind)))
            state[w] = Value(name, None, kind)
        env.update(state)

        def flush(inner, now):
            changed = [(v, self.carried([now[w]], v.kind)) for w, v in state.items() if now[w].name != v.name]
            changed = [(v, self.fresh(), text) for v, text in changed]
            inner.extend("%s %s = %s;" % ("int" if v.kind == "i" else "float", name, text) for v, name, text in changed)
            inner.extend("%s = %s;" % (v.name, name) for v, name, _ in changed)
        # Si el bucle empieza por su condición de salida, va en la cabecera: el compilador de xsdk la quiere ahí.
        head, body = ";", node.body
        if len(body) > 1 and not any(isinstance(x, (If, Loop)) for x in body[:2]) and (body[0].op in COMPARE or body[0].op in COMPARE_INTEGERS) and body[1].op == "breakc":
            start = dict(env)
            self.instruction(body[0], [], start)
            head, body = " %s; " % opposite(self.condition(body[1].operands[0], start, body[1].nonzero)), body[2:]
        inner, now = [], dict(env)
        self.block(body, inner, now, inside, after, flush)
        flush(inner, now)
        lines.append("for (;%s) {" % head)
        lines.extend("  " + z for z in inner)
        lines.append("}")

    # ---- El programa entero
    def glsl(self):
        outputs = self.program["outputs"]
        wanted = {("o", e["register"], c) for e in outputs if e["register"] != ALL for c in range(4) if e["mask"] >> c & 1}
        if any(e["register"] == ALL for e in outputs):
            wanted.add(("oDepth", 0, 0))
        lines, env = [], {}
        self.block(self.tree, lines, env, wanted)
        head = ["#version 450"]
        if self.registers:
            head.append("layout(set = 0, binding = 0, std140) uniform C { vec4 c[%d]; };" % len(self.registers))
        for pair, k in self.samples.items():
            head.append("layout(set = 1, binding = %d) uniform %s s%d;" % (k, "sampler2DShadow" if pair in self.shadows else SAMPLERS[self.dimensions[pair[0]]], k))
        for k, r in enumerate(sorted(self.inputs)):
            self.locations[r] = self.interpolators[r] if self.pixel else k
            head.append("layout(location = %d) in vec4 v%d;" % (self.locations[r], r))

        def whole(register):
            values = [env.get(("o", register, c)) or literal(ONE if c == 3 and register not in self.interpolators else 0) for c in range(4)]
            return self.join([Value(v.name, v.part, "f") if v.kind == "b" else v for v in values])
        for e in outputs:
            r = e["register"]
            if r == ALL:
                lines.append("gl_FragDepth = %s;" % self.join([env[("oDepth", 0, 0)]]))
                continue
            if not self.pixel and e["system"] == POSITION:
                lines.append("gl_Position = %s;" % whole(r))
                continue
            if not self.pixel and e["system"]:
                raise Unsupported("salida de sistema")
            declaration = "layout(location = %d) out vec4 o%d;" % (r if self.pixel else self.interpolators[r], r)
            if declaration not in head:
                head.append(declaration)
                lines.append("o%d = %s;" % (r, whole(r)))
        return "\n".join(head + ["void main()", "{"] + ["\t" + z for z in lines] + ["}", ""])


def constants(program, registers):
    """De dónde sale cada constante: (registro, componente, nombre, desplazamiento en decimales, cuántos decimales).

    program son las tablas que el Shader guarda junto al programa; registers, Translator.registers."""
    slots, out = {b["name"]: b["m_Index"] for b in program["bindings"]}, []
    for buffer in program["buffers"]:
        for p in buffer["m_MatrixParams"] + buffer["m_VectorParams"]:
            rows, count, base = p.get("m_RowCount"), max(p["m_ArraySize"], 1), p["m_Index"] // 4
            for k in range(count * (rows or 1)):
                at = base + 4 * k
                register = registers.get((slots.get(buffer["name"]), at // 4))
                if register is not None:
                    out.append((register, at % 4, p["name"], 4 * k, 4 if rows else p["m_Dim"]))
    return out
