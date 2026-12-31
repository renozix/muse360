"""Junta los sombreadores ya compilados en shaders.bin, la biblioteca que lee engine/xenos/xenos_shader.cpp.

Todo va en big-endian y en palabras de 32 bits, con los desplazamientos desde el principio, para que la consola lo lea en su sitio.
Un nombre es su número en la tabla de nombres, y NONE, ninguno. Las estructuras son las File* de xenos_shader.cpp.
"""
import struct
import zlib
from collections import namedtuple

from ..errors import need

NONE = 0xFFFFFFFF
# La consola dibuja por la vía directa: ni aplazado, ni horneado de luces, ni estéreo, ni instancias.
SKIPPED_MODES = {"deferred", "prepassbase", "prepassfinal", "meta"}
SKIPPED_KEYWORDS = {"STEREO_INSTANCING_ON", "STEREO_MULTIVIEW_ON", "UNITY_SINGLE_PASS_STEREO", "INSTANCING_ON", "PROCEDURAL_INSTANCING_ON"}
NORMAL_PASS, USE_PASS = 0, 1
QUEUES = {"background": 1000, "geometry": 2000, "alphatest": 2450, "geometrylast": 2500, "transparent": 3000, "overlay": 4000}
CHANNELS = {"POSITION": 0, "NORMAL": 1, "TANGENT": 2, "COLOR": 3, "TEXCOORD": 4}
STATE = [("blend", k) for k in ("srcBlend", "destBlend", "srcBlendAlpha", "destBlendAlpha", "blendOp", "blendOpAlpha", "colMask")] + \
    [(None, k) for k in ("zClip", "zTest", "zWrite", "culling", "offsetFactor", "offsetUnits", "alphaToMask", "stencilReadMask", "stencilWriteMask", "stencilRef")] + \
    [(s, k) for s in ("stencilOp", "stencilOpFront", "stencilOpBack") for k in ("comp", "pass", "fail", "zFail")]


# base: registro donde empieza el bloque de constantes; las posiciones de constants son relativas a él y las de literals no.
# loops: (registro, vueltas). inputs: (location, canal, máscara). textures: parejas (textura, muestreador) por su binding.
# samplers: {binding: registro de textura}.
Program = namedtuple("Program", "pixel container base constants literals loops inputs textures samplers")


def words(*values):
    return struct.pack(">%dI" % len(values), *(v & 0xFFFFFFFF for v in values))


def floats(*values):
    return struct.pack(">%df" % len(values), *values)


def program(translated, compiled, container, table=()):
    """Program con lo que dejaron translate y compile. table son los registros del bloque de constantes con un valor fijo."""
    pixel, constants, inputs, textures = translated
    literals = [need["literal"] for need in compiled["needs"] if "literal" in need]
    base, samplers = 0, {}
    for kind, group, binding, register in compiled["resources"]:
        if (kind, group, binding) == ("uniform", 0, 0):
            base = register
        elif kind == "comparison":   # el operador se lee de un registro: 1 si la referencia es menor que la profundidad
            literals.append((register, (1.0,)))
        elif kind.startswith("sampler"):
            samplers[binding] = register
    literals += [(base + register, value) for register, value in sorted(dict(table).items())]
    return Program(pixel, container, base, constants, literals, [need["loop"] for need in compiled["needs"] if "loop" in need], inputs, textures, samplers)


def light_mode(p):
    tags = {k.lower(): v for k, v in (p["state"] or {}).get("tags", []) + p["tags"]}
    return tags.get("lightmode", "").lower()


def drawn(p):
    """Los programas de un pase que la consola puede llegar a usar."""
    if p["type"] != NORMAL_PASS or light_mode(p) in SKIPPED_MODES:
        return []
    return [one for one in p["programs"] if not SKIPPED_KEYWORDS & set(one["keywords"])]


# Palabras clave que pone el propio motor en cada dibujo (keyword_active, engine/xenos/xenos_material.cpp).
ENGINE_KEYWORDS = {"UNITY_UI_CLIP_RECT", "ETC1_EXTERNAL_ALPHA", "DIRECTIONAL", "LIGHTPROBE_SH"}


def in_code(word, code):
    """Si word es una constante de texto de unos ensamblados: longitud en bytes más uno, y el texto en UTF-16 (ECMA-335, II.24.2.4)."""
    size = 2 * len(word) + 1
    return (bytes([size]) if size < 0x80 else struct.pack(">H", 0x8000 | size)) + word.encode("utf-16-le") in code


def reachable_words(shaders, materials, code):
    """Las palabras clave que se pueden llegar a activar: las del motor, las de algún material y las que nombra el código del juego."""
    every = {word for shader in shaders for sub in shader["subs"] for p in sub["passes"] for one in p["programs"] for word in one["keywords"]}
    return {word for word in every if word in ENGINE_KEYWORDS or word in materials or in_code(word, code)}


def prune(shaders, words):
    """Quita las variantes que no pueden salir y devuelve cuántas.

    variant_find (xenos_material.cpp) elige la que más palabras activas aprovecha y castiga cada palabra inactiva. Una variante que pide
    una palabra que nadie activa pierde siempre contra la misma sin esa palabra: si esa otra existe, la primera sobra."""
    gone, seen = 0, set()
    for p in (p for shader in shaders for sub in shader["subs"] for p in sub["passes"]):
        if id(p) in seen:                      # con UsePass, varios sombreadores comparten el pase
            continue
        seen.add(id(p))
        have = {(one["stage"], frozenset(one["keywords"])) for one in drawn(p)}
        kept = [one for one in p["programs"] if words.issuperset(one["keywords"]) or (one["stage"], frozenset(words.intersection(one["keywords"]))) not in have]
        gone += len(p["programs"]) - len(kept)
        p["programs"] = kept
    return gone


def queue(shader):
    for sub in shader["subs"]:
        text = {k.lower(): v for k, v in sub["tags"]}.get("queue")
        if text:
            name, _, more = text.replace(" ", "").replace("-", "+-").partition("+")
            return QUEUES[name.lower()] + int(more or 0)
    return QUEUES["geometry"]


def resolve_uses(shaders):
    """Cambia cada UsePass por el pase al que nombra, "SOMBREADOR/PASE"."""
    by_name = {}
    for shader in shaders:
        by_name.setdefault(shader["name"].upper(), shader)

    def used(p, depth=0):
        if p["type"] != USE_PASS:
            return p
        owner, _, name = p["use"].rpartition("/")
        need(owner.upper() in by_name and depth < 4, "un sombreador usa un pase de otro que no está en la copia del juego:", p["use"])
        for sub in by_name[owner.upper()]["subs"]:
            for other in sub["passes"]:
                if ((other["state"] or {}).get("name") or "").upper() == name.upper():
                    return used(other, depth + 1)
        need(False, "un sombreador usa un pase que no existe:", p["use"])
    for shader in shaders:
        for sub in shader["subs"]:
            sub["passes"] = [used(p) for p in sub["passes"]]


class Library:
    """programs es {sha: Program}: lo que salió de traducir y compilar cada uno. Los que faltan ahí no van a la biblioteca."""

    def __init__(self, programs):
        self.compiled, self.out, self.names = programs, bytearray(64), {}
        self.programs, self.numbers, self.shaders, self.gaps = [], {}, [], []

    def name(self, text):
        return NONE if text is None else self.names.setdefault(text, len(self.names))

    def put(self, data, align=4):
        self.out.extend(bytes(-len(self.out) % align))
        at = len(self.out)
        self.out.extend(data)
        return at

    def program(self, sha):
        if sha not in self.numbers:
            p, base = self.compiled[sha], self.compiled[sha].base
            constants = b"".join(struct.pack(">IIHBB", self.name(name), offset, base + register, part, width) for register, part, name, offset, width in p.constants)
            literals = b"".join(words(register) + floats(*(list(value) + [0.0] * 4)[:4]) for register, value in p.literals)
            registers = max([base + c[0] + 1 for c in p.constants] + [register + 1 for register, _ in p.literals] + [0])
            record = words(int(p.pixel), self.put(p.container, 16), len(p.container), registers, len(p.constants), self.put(constants), len(p.literals), self.put(literals),
                           len(p.loops), self.put(b"".join(words(*x) for x in p.loops)), len(p.inputs), self.put(b"".join(words(*x) for x in p.inputs)))
            self.numbers[sha] = len(self.programs)
            self.programs.append(record)
        return self.numbers[sha]

    def variants(self, programs, stage):
        out, missing = [], 0
        for one in programs:
            if one["stage"] != stage:
                continue
            if one["sha"] not in self.compiled:
                missing += 1
                continue
            number, p = self.program(one["sha"]), self.compiled[one["sha"]]
            by_slot, textures = {x["m_Index"]: x for x in one["textures"]}, b""
            for binding, (texture, _) in enumerate(p.textures):
                if binding in p.samplers:
                    x = by_slot.get(texture, {"name": "", "m_Dim": 2})
                    textures += words(self.name(x["name"]), p.samplers[binding], x["m_Dim"])
            out.append(words(number, len(one["keywords"]), self.put(words(*[self.name(k) for k in one["keywords"]])), len(textures) // 12, self.put(textures)))
        return out, missing

    def shader_pass(self, p):
        mode, at, vertex, pixel, missing = light_mode(p), 0, [], [], 0
        if p["type"] == NORMAL_PASS:
            state = p["state"]
            values = [state[group][k] if group else state[k] for group, k in STATE]
            at = self.put(b"".join(floats(v["value"]) + words(self.name(v["name"])) for v in values))
            (vertex, a), (pixel, b) = self.variants(drawn(p), "vertex"), self.variants(drawn(p), "pixel")
            missing = a + b
        record = words(self.name((p["state"] or {}).get("name", "")), self.name(mode), p["type"], self.name(p["grab"] or ""), at,
                       len(vertex), self.put(b"".join(vertex)), len(pixel), self.put(b"".join(pixel)))
        whole = p["type"] != NORMAL_PASS or mode in SKIPPED_MODES or vertex and pixel and not missing
        return record, bool(whole)

    def shader(self, digest, shader):
        props = b"".join(words(self.name(p["m_Name"]), p["m_Type"], p["m_Flags"], self.name(p["m_DefTexture"]["m_DefaultName"]), p["m_DefTexture"]["m_TexDim"]) +
                         floats(*(p["m_DefValue[%d]" % i] for i in range(4))) for p in shader["props"])
        subs, whole = [], True
        for sub in shader["subs"]:
            passes = [self.shader_pass(p) for p in sub["passes"]]
            whole = whole and all(ok for _, ok in passes)
            subs.append(words(sub["lod"], len(passes), self.put(b"".join(record for record, _ in passes))))
        if not whole:
            self.gaps.append(shader["name"])
        self.shaders.append(words(self.name(shader["name"]), queue(shader), len(shader["props"]), self.put(props), len(subs), self.put(b"".join(subs)),
                                  self.name(shader["fallback"] or None), int(digest[:8], 16), shader["bytes"]))

    def finish(self):
        shaders, programs = self.put(b"".join(self.shaders)), self.put(b"".join(self.programs))
        table = self.put(bytes(4 * len(self.names)))
        for i, text in enumerate(self.names):
            struct.pack_into(">I", self.out, table + 4 * i, self.put(text.encode() + b"\0", 1))
        self.out.extend(bytes(-len(self.out) % 16))
        struct.pack_into(">4s8I", self.out, 0, b"MXS1", 1, len(self.out), len(self.shaders), shaders, len(self.programs), programs, len(self.names), table)
        struct.pack_into(">I", self.out, 36, zlib.crc32(bytes(self.out[64:])))
        return bytes(self.out)


# ---- Los nuestros, que están en engine/xenos/shaders: (huella, nombre, vértices, píxeles) y la interfaz de cada programa
OWN = [("00000001", "Hidden/muse360/Clear", "clear.vert", "clear.frag"), ("00000002", "Hidden/muse360/Copy", "copy.vert", "copy.frag")]
OWN_PROGRAMS = {
    "clear.vert": (False, [], [(0, 0, 7)], []),
    "clear.frag": (True, [(0, 0, "_Color", 0, 4)], [], []),
    "copy.vert": (False, [(first + i, 0, name, 4 * i, 4) for first, name in ((0, "unity_ObjectToWorld"), (4, "unity_MatrixVP")) for i in range(4)], [(0, 0, 7), (1, 4, 3)], []),
    "copy.frag": (True, [], [], [(0, 0)])}


def own_shader(title, vertex, pixel):
    """Un sombreador nuestro con la forma de los del juego: un pase que lo pinta todo encima."""
    def fixed(x):
        return {"value": float(x), "name": None}
    side = {k: fixed(8 if k == "comp" else 0) for k in ("comp", "pass", "fail", "zFail")}
    state = {k: fixed({"zTest": 8, "zClip": 1, "stencilReadMask": 255, "stencilWriteMask": 255}.get(k, 0)) for group, k in STATE if group is None}
    state.update(name="", stencilOp=side, stencilOpFront=side, stencilOpBack=side,
                 blend={k: fixed({"srcBlend": 1, "srcBlendAlpha": 1, "colMask": 15}.get(k, 0)) for group, k in STATE if group == "blend"})
    textures = [{"name": "_MainTex", "m_Index": 0, "m_Dim": 2}] if OWN_PROGRAMS[pixel][3] else []
    programs = [{"stage": stage, "sha": name, "keywords": [], "textures": textures} for stage, name in (("vertex", vertex), ("pixel", pixel))]
    one = {"type": NORMAL_PASS, "tags": [], "grab": "", "state": state, "programs": programs}
    return {"name": title, "bytes": 0, "fallback": "", "props": [], "subs": [{"tags": [], "lod": 0, "passes": [one]}]}


def last_fallback(shader, named):
    """El sombreador de reserva, saltando los que no tienen ningún programa: el motor solo mira un paso (render_shader_load)."""
    name, seen = shader["fallback"], set()
    while name in named and name not in seen and not any(p["programs"] for sub in named[name]["subs"] for p in sub["passes"]):
        seen.add(name)
        name = named[name]["fallback"] or name
    return name


def pack(shaders, programs):
    """(shaders.bin, Library). shaders es {sha1: sombreador} y programs, {sha: Program}, con los nuestros por su archivo."""
    library = Library(programs)
    for name in OWN_PROGRAMS:
        library.program(name)
    for digest, title, vertex, pixel in OWN:
        library.shader(digest, own_shader(title, vertex, pixel))
    need(len({digest[:8] for digest in shaders}) == len(shaders), "dos sombreadores distintos empiezan por la misma huella")
    named = {shader["name"]: shader for shader in shaders.values()}
    for digest, shader in shaders.items():
        library.shader(digest, {**shader, "fallback": last_fallback(shader, named)})
    return library.finish(), library
