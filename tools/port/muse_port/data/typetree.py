"""Typetree de los tipos que no lo traen en los datos.

Los archivos sueltos de una compilación van sin typetree. El de las clases del motor sale del paquete público de tipos de UnityPy, y el
de los scripts, de sus ensamblados, con lo que escribe managed/schema. En los dos casos el hash del tipo dice si es el de esta compilación.
"""
import struct
from functools import lru_cache

from ..errors import need
from .unity import ALIGN, MONO_BEHAVIOUR

PADS_INSIDE = 0x8000            # marca de un nodo que tiene debajo otro con ALIGN
REFERENCE, REGISTRY = "managedReference", "ManagedReferencesRegistry"           # campo con [SerializeReference] y lista de sus objetos
# Campos de paquetes públicos de Unity que solo se compilan en el editor. No están en los datos ni en los ensamblados, pero el hash los cuenta.
EDITOR_FIELDS = {("Unity.InputSystem.dll", "UnityEngine.InputSystem", "InputSettings"): (
    (1, "C", "iOSSettings", "m_iOSSettings"), (2, "C", "PrivacyDataUsage", "m_MotionUsage"), (3, "P", "UInt8", "m_Enabled"), (3, "S", "string", "m_Description"))}
SIZES = {"UInt8": 1, "SInt8": 1, "UInt16": 2, "SInt16": 2, "int": 4, "unsigned int": 4, "SInt64": 8, "UInt64": 8, "float": 4, "double": 8}


# ---- Hash
def md4(data):
    """RFC 1320. hashlib no siempre lo trae."""
    mask, size = 0xFFFFFFFF, len(data)
    data = bytes(data) + b"\x80" + bytes((55 - size) % 64) + struct.pack("<Q", size * 8)
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    rounds = ((lambda x, y, z: x & y | ~x & z, 0, (3, 7, 11, 19), tuple(range(16))),
              (lambda x, y, z: x & y | x & z | y & z, 0x5A827999, (3, 5, 9, 13), (0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15)),
              (lambda x, y, z: x ^ y ^ z, 0x6ED9EBA1, (3, 9, 11, 15), (0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15)))
    for at in range(0, len(data), 64):
        words = struct.unpack_from("<16I", data, at)
        a, b, c, d = state
        for mix, constant, shifts, order in rounds:
            for i, k in enumerate(order):
                t = a + (mix(b, c, d) & mask) + words[k] + constant & mask
                s = shifts[i & 3]
                a, b, c, d = d, (t << s | t >> 32 - s) & mask, b, c
        state = [x + y & mask for x, y in zip(state, (a, b, c, d))]
    return struct.pack("<4I", *state)


def _hashed(tree):
    return b"".join(kind.encode() + name.encode() + struct.pack("<iiii", size, flags, version, meta & ALIGN)
                    for _, kind, name, size, _, flags, version, meta in tree)


def tree_hash(tree):
    return md4(_hashed(tree))


def script_hash(tree, unity, name=None):
    """El hash de un script cuenta además lo que solo existe en el editor: campos de MonoBehaviour, los de EDITOR_FIELDS y tangentMode,
    un entero que cada punto de una curva lleva detrás de outSlope."""
    base, own = len(engine_tree(MONO_BEHAVIOUR, unity)), []
    for node in tree[base:] + script_tree(EDITOR_FIELDS.get(name, ()), unity)[base:]:
        level, kind, label, size, *rest = node
        own.append((level, kind, label, size + 4, *rest) if kind == "Keyframe" else node)
        if kind == "float" and label == "outSlope":
            own.append((level, "int", "tangentMode", 4, 0, 0, 1, 0))
    return md4(_hashed(engine_tree(MONO_BEHAVIOUR, unity, editor=True)) + _hashed(own))


# ---- Clases del motor
@lru_cache(None)
def engine_tree(class_id, unity, editor=False):
    from UnityPy.helpers import Tpk
    from UnityPy.helpers.UnityVersion import UnityVersion
    pack, out = Tpk.get_typetree(), []

    def add(i, level):
        n = pack.NodeBuffer[i]
        out.append((level, pack.StringBuffer[n.TypeName], pack.StringBuffer[n.Name], n.ByteSize, len(out), n.TypeFlags, n.Version, n.MetaFlag))
        for c in n.SubNodes:
            add(c, level + 1)
    found = pack.ClassInformation[class_id].getVersionedClass(UnityVersion.from_str(unity))
    add(found.EditorRootNode if editor else found.ReleaseRootNode, 0)
    return tuple(out)


# ---- Scripts. Árbol de trabajo: (tipo, nombre, tamaño, marcas de tipo, versión, marcas, hijos)
def _leaf(kind, name, align=False):
    return kind, name, SIZES.get(kind, 1), 0, 1, ALIGN if align else 0, ()


def _struct(kind, name, children, version=1):
    size = sum(c[2] for c in children) if all(c[2] >= 0 for c in children) else -1
    return kind, name, size, 0, version, PADS_INSIDE if any(c[5] for c in children) else 0, children


def _array(kind, name, item, align, align_field=False):
    inside = PADS_INSIDE if item[5] else 0
    array = "Array", "Array", -1, 1, 1, (ALIGN if align else 0) | inside, (_leaf("int", "size"), item)
    return kind, name, -1, 0, 1, (PADS_INSIDE if align or inside else 0) | (ALIGN if align_field else 0), (array,)


def _string(name):
    return _array("string", name, _leaf("char", "data"), True)


def _pptr(kind, name):
    return _struct("PPtr<%s>" % kind, name, (_leaf("int", "m_FileID"), _leaf("SInt64", "m_PathID")))


def _floats(names):
    return [_leaf("float", n) for n in names]


# Estructuras del motor que un script puede llevar dentro: (tipo de Unity, versión, campos).
def _engine_struct(kind, name):
    simple = {"Vector2": ("Vector2f", 1, _floats("xy")), "Vector3": ("Vector3f", 1, _floats("xyz")), "Vector4": ("Vector4f", 1, _floats("xyzw")),
              "Quaternion": ("Quaternionf", 1, _floats("xyzw")), "Color": ("ColorRGBA", 1, _floats("rgba")),
              "Color32": ("ColorRGBA", 2, [_leaf("unsigned int", "rgba")]), "Rect": ("Rectf", 2, _floats(("x", "y", "width", "height"))),
              "Vector2Int": ("int2_storage", 1, [_leaf("int", "x"), _leaf("int", "y")]), "LayerMask": ("BitField", 2, [_leaf("unsigned int", "m_Bits")]),
              "Matrix4x4": ("Matrix4x4f", 1, _floats("e%d%d" % (i, j) for i in range(4) for j in range(4))),
              "RectOffset": ("RectOffset", 1, [_leaf("int", "m_" + s) for s in ("Left", "Right", "Top", "Bottom")])}
    if kind in simple:
        unity, version, children = simple[kind]
        return _struct(unity, name, children, version)
    if kind == "Bounds":
        return _struct("AABB", name, [_engine_struct("Vector3", "m_Center"), _engine_struct("Vector3", "m_Extent")])
    if kind == "AnimationCurve":
        frame = _struct("Keyframe", "data", [*_floats(("time", "value", "inSlope", "outSlope")), _leaf("int", "weightedMode"), *_floats(("inWeight", "outWeight"))], 3)
        return _struct("AnimationCurve", name, [_array("vector", "m_Curve", frame, True), *(_leaf("int", "m_" + s) for s in ("PreInfinity", "PostInfinity", "RotationOrder"))], 2)
    if kind == "Gradient":
        return _struct("Gradient", name, [*(_engine_struct("Color", "key%d" % i) for i in range(8)), *(_leaf("UInt16", "%stime%d" % (c, i)) for c in "ca" for i in range(8)),
                                          _leaf("int", "m_Mode"), _leaf("UInt8", "m_NumColorKeys"), _leaf("UInt8", "m_NumAlphaKeys", True)], 2)
    if kind == "GUIStyle":
        states = [_struct("GUIStyleState", "m_" + s, [_pptr("Texture2D", "m_Background"), _engine_struct("Color", "m_TextColor")])
                  for s in ("Normal", "Hover", "Active", "Focused", "OnNormal", "OnHover", "OnActive", "OnFocused")]
        return _struct("GUIStyle", name, [_string("m_Name"), *states, *(_engine_struct("RectOffset", "m_" + s) for s in ("Border", "Margin", "Padding", "Overflow")),
                                          _pptr("Font", "m_Font"), *(_leaf("int", "m_" + s) for s in ("FontSize", "FontStyle", "Alignment")),
                                          _leaf("bool", "m_WordWrap"), _leaf("bool", "m_RichText", True), _leaf("int", "m_TextClipping"), _leaf("int", "m_ImagePosition"),
                                          _engine_struct("Vector2", "m_ContentOffset"), *_floats(("m_FixedWidth", "m_FixedHeight")),
                                          _leaf("bool", "m_StretchWidth"), _leaf("bool", "m_StretchHeight", True)])
    need(False, "no se sabe cómo guarda Unity un", kind)


def _field(lines, i):
    """(especie, tipo, árbol) del campo de la línea i y la línea siguiente a él."""
    level, sort, kind, name = lines[i]
    i, children = i + 1, []
    while i < len(lines) and lines[i][0] > level:
        child, i = _field(lines, i)
        children.append(child)
    if sort == "P":
        tree = _leaf(kind, name, SIZES[kind] < 4)
    elif sort == "S":
        tree = _string(name)
    elif sort == "O":
        tree = _pptr(kind, name)
    elif sort == "B":
        tree = _engine_struct(kind, name)
    elif sort == "C":
        tree = _struct(kind, name, [c[2] for c in children])
    elif sort == "R":
        tree = REFERENCE, name, 4, 2, 1, 0, (_leaf("int", "id"),)
    else:
        need(sort == "A" and len(children) == 1, "campo que no se entiende:", name)
        item_sort, item_kind, item = children[0]
        small = item_sort == "P" and SIZES[item_kind] < 4
        # Los elementos de un número no se alinean uno a uno; con menos de 4 bytes se alinean la matriz y el campo.
        if item_sort == "P":
            item = _leaf(item_kind, "data")
        tree = _array(item_kind if item_sort == "C" else "vector", name, item, item_sort not in "CO", small)
    return (sort, kind, tree), i


def script_tree(lines, unity):
    """Typetree de un script. lines: los campos que escribe managed/schema, como (nivel, especie, tipo, nombre)."""
    out, i = list(engine_tree(MONO_BEHAVIOUR, unity)), 0

    def add(t, level):
        out.append((level, t[0], t[1], t[2], len(out), t[3], t[4], t[5]))
        for c in t[6]:
            add(c, level + 1)
    while i < len(lines):
        need(lines[i][0] == 1, "campos con niveles saltados")
        (_, _, tree), i = _field(lines, i)
        add(tree, 1)
    if any(sort == "R" for _, sort, _, _ in lines):
        # Los objetos van al final. El typetree solo describe uno; cuántos hay lo dicen los datos.
        kind = _struct("ReferencedManagedType", "type", [_string(s) for s in ("class", "ns", "asm")])
        one = _struct("ReferencedObject", "00000000", [kind, _struct("ReferencedObjectData", "data", ())])
        add((REGISTRY, "references", -1, 4, 1, PADS_INSIDE, (_leaf("int", "version"), one)), 1)
    return tuple(out)


def read_layouts(path):
    """{(ensamblado, espacio, clase): (motivo por el que no hay, líneas)} de la salida de managed/schema."""
    out = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line[0] == "#":
            *name, why = line[1:].split("|")
            lines = []
            out[tuple(name)] = why, lines
        else:
            level, sort, kind, label = line.split("\t")
            lines.append((int(level), sort, kind, label))
    return out
