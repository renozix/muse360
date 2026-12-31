"""Esquemas: la descripción compacta de los campos de cada tipo. Con ella se cambia el orden de bytes de un objeto y se lee el original."""
import array
import struct
import zlib

from ..errors import need
from .typetree import REFERENCE, REGISTRY, md4
from .unity import ALIGN

U8, I8, U16, I16, U32, I32, U64, I64, F32, F64, BOOL, STRING, BYTES, ARRAY, STRUCT, PPTR = range(1, 17)
LEAVES = {"UInt8": U8, "char": U8, "SInt8": I8, "UInt16": U16, "unsigned short": U16, "SInt16": I16, "short": I16,
          "unsigned int": U32, "UInt32": U32, "Type*": U32, "int": I32, "SInt32": I32, "UInt64": U64, "unsigned long long": U64,
          "FileSize": U64, "SInt64": I64, "long long": I64, "float": F32, "double": F64, "bool": BOOL}
LETTER = {U8: "B", I8: "b", U16: "H", I16: "h", U32: "I", I32: "i", U64: "Q", I64: "q", F32: "f", F64: "d", BOOL: "B"}
# Los flotantes se invierten como enteros: pasar por float puede cambiar los bits de un NaN.
RAW = {**LETTER, F32: "I", F64: "Q"}
WIDTH = {op: struct.calcsize("<" + c) for op, c in LETTER.items()}
TERMINUS = {"class": "Terminus", "ns": "UnityEngine.DMAT", "asm": "FAKE_ASM"}      # clase que Unity escribe detrás del último objeto referido


class Node:
    """fixed: bytes que ocupa si empieza en múltiplo de 4; None si depende de los datos. pads: hay alineado dentro o detrás."""
    __slots__ = ("op", "name", "type", "align", "children", "fixed", "pads", "codec")

    def __init__(self, op, name, kind, align, children=()):
        self.op, self.name, self.type, self.align, self.children = op, name, kind, align, list(children)
        self.pads = align or any(c.pads for c in self.children)
        self.fixed, self.codec = self._fixed(), None

    def _fixed(self):
        size = WIDTH.get(self.op, 12 if self.op == PPTR else None)
        if self.op == STRUCT:
            size = 0
            for c in self.children:
                # Un hijo con alineado solo tiene tamaño fijo si empieza en múltiplo de 4.
                if c.fixed is None or size % 4 and c.pads:
                    return None
                size += c.fixed
        return size + 3 & ~3 if size is not None and self.align else size


def from_tree(tree):
    """Typetree de Unity -> Node. Desaparecen los Array y size; una cadena, un bloque de bytes y un PPtr son un solo nodo."""
    i = 0

    def read():
        nonlocal i
        level, kind, name, size, _, _, _, meta = tree[i]
        i += 1
        align = bool(meta & ALIGN)
        if kind in LEAVES:
            need(i >= len(tree) or tree[i][0] <= level, "hoja con hijos:", kind)
            need(size == WIDTH[LEAVES[kind]], "tamaño de", kind)
            return Node(LEAVES[kind], name, kind, align)
        if kind == "TypelessData":
            need([n[1] for n in tree[i:i + 2]] == ["int", "UInt8"], "TypelessData desconocido")
            i += 2
            return Node(BYTES, name, kind, True)
        if i < len(tree) and tree[i][0] == level + 1 and tree[i][1] == "Array":
            align = align or bool(tree[i][7] & ALIGN)
            need(tree[i + 1][:3] == (level + 2, "int", "size"), "matriz sin size")
            i += 2
            item = read()
            if kind == "string":
                need(item.op == U8 and align, "cadena desconocida")
                return Node(STRING, name, kind, True)
            if item.op in (U8, I8, BOOL) and not item.align:
                return Node(BYTES, name, kind, align)
            return Node(ARRAY, name, kind, align, [item])
        children = []
        while i < len(tree) and tree[i][0] > level:
            need(tree[i][0] == level + 1, "typetree con niveles saltados")
            children.append(read())
        if kind.startswith("PPtr<"):
            need([(c.op, c.name) for c in children] == [(I32, "m_FileID"), (I64, "m_PathID")], "PPtr desconocido")
            return Node(PPTR, name, kind, align)
        if kind == REGISTRY:
            # Solo se admite lo que comprueba referred: un objeto por campo, sin datos propios, y detrás el que cierra la lista.
            need(level == 1 and i == len(tree) and [c.name for c in children] == ["version", "00000000"], "SerializeReference en un sitio desconocido")
            version, one = children
            need([c.type for c in one.children] == ["ReferencedManagedType", "ReferencedObjectData"] and not one.children[1].children, "objetos referidos desconocidos")
            count = sum(n[1] == REFERENCE for n in tree)
            children = [version, *(Node(STRUCT, "%08d" % j, one.type, one.align, one.children[:1]) for j in range(count + 1))]
        return Node(STRUCT, name, kind, align, children)
    root = read()
    need(i == len(tree), "typetree con nodos de más")
    return root


# ---- Cambio del orden de bytes
def letters(n, at=0):
    """Formato de struct de un nodo de tamaño fijo, con una s por byte de relleno, y dónde acaba."""
    if n.op in RAW:
        out, end = RAW[n.op], at + WIDTH[n.op]
    elif n.op == PPTR:
        out, end = "iq", at + 12
    else:
        out, end = "", at
        for c in n.children:
            more, end = letters(c, end)
            out += more
    if n.align:
        out, end = out + "s" * (-end % 4), end + 3 & ~3
    return out, end


def codec(n):
    """(formato, lector little-endian, escritor big-endian) de un nodo de tamaño fijo."""
    if n.codec is None:
        form, end = letters(n)
        n.codec = form, struct.Struct("<" + form), struct.Struct(">" + form)
        need(end == n.fixed == n.codec[1].size, "tamaño fijo de", n.name)
    return n.codec


def reversal(form):
    """De qué byte del original sale cada byte del resultado."""
    out, at = [], 0
    for c in form:
        width = struct.calcsize("<" + c)
        out += range(at + width - 1, at - 1, -1)
        at += width
    return out


class Swapper:
    """Pasa objetos de un tipo a big-endian."""

    def __init__(self, root):
        self.root = root

    def run(self, b, take=(), mark=()):
        """Devuelve (objeto nuevo, {campo: bytes}, {campo: (posición, elementos o valor)}).

        take son campos de bytes que se sacan del objeto y quedan con longitud 0; mark, campos de los que hace falta la posición."""
        self.b, self.end, self.out, self.take, self.mark = bytes(b), len(b), bytearray(), take, mark
        self.taken, self.marks = {}, {}
        p = self._node(self.root, 0)
        need(p == self.end, "un objeto", self.root.type, "tiene", self.end, "bytes y se entienden", p)
        return self.out, self.taken, self.marks

    def _fits(self, p, size):
        need(p + size <= self.end, "un objeto", self.root.type, "está cortado")

    def _node(self, n, p):
        if n.fixed is not None and p % 4 == 0 and not self._marked(n):
            self._fits(p, n.fixed)
            _, little, big = codec(n)
            fields = little.unpack_from(self.b, p)
            self.out += big.pack(*fields)
            need(all(f == b"\0" for f in fields if type(f) is bytes), "relleno con datos en", self.root.type)
            return p + n.fixed
        if n.op in WIDTH:
            width = WIDTH[n.op]
            self._fits(p, width)
            if n.name in self.mark:
                self.marks[n.name] = len(self.out), int.from_bytes(self.b[p:p + width], "little")
            self.out += self.b[p:p + width][::-1]
            p += width
        elif n.op == PPTR:
            self._fits(p, 12)
            self.out += struct.pack(">iq", *struct.unpack_from("<iq", self.b, p))
            p += 12
        elif n.op == STRUCT:
            for c in n.children:
                p = self._node(c, p)
        else:
            p = self._counted(n, p)
        if n.align:
            # El alineado se mide en el original; el del resultado solo es otro detrás de un campo sacado.
            end = p + 3 & ~3
            self._fits(p, end - p)
            need(not any(self.b[p:end]), "relleno con datos en", self.root.type)
            if end != p:
                self.out += bytes(-len(self.out) % 4)
            p = end
        return p

    def _counted(self, n, p):
        self._fits(p, 4)
        count, = struct.unpack_from("<i", self.b, p)
        p += 4
        need(0 <= count <= self.end, "longitud imposible en", self.root.type)
        if n.op != ARRAY and n.name in self.take and count:
            need(n.name not in self.taken, "campo repetido:", n.name)
            self._fits(p, count)
            self.taken[n.name] = self.b[p:p + count]
            self.out += bytes(4)
            return p + count
        self.out += struct.pack(">i", count)
        if n.name in self.mark:
            need(n.name not in self.marks, "campo repetido:", n.name)
            self.marks[n.name] = len(self.out), count
        if n.op != ARRAY:
            self._fits(p, count)
            self.out += self.b[p:p + count]
            return p + count
        item = n.children[0]
        if item.fixed and (not item.pads or p % 4 == 0 and item.fixed % 4 == 0):
            size = count * item.fixed
            self._fits(p, size)
            self.out += swap_items(item, self.b[p:p + size], count)
            return p + size
        for _ in range(count):
            p = self._node(item, p)
        return p

    def _marked(self, n):
        return bool(self.mark) and (n.name in self.mark or any(self._marked(c) for c in n.children))


def swap_items(item, b, count):
    """Cambia count elementos seguidos de tamaño fijo."""
    form, little, big = codec(item)
    if len(form) == 1:
        a = array.array({1: "B", 2: "H", 4: "I", 8: "Q"}[item.fixed], b)
        a.byteswap()
        return a.tobytes()
    if count < 6:
        return b"".join(big.pack(*f) for f in little.iter_unpack(b))
    out = bytearray(len(b))
    for i, j in enumerate(reversal(form)):
        out[i::item.fixed] = b[j::item.fixed]
    return out


def read(n, b, p=0):
    """Lee un objeto original como diccionarios. Devuelve (valor, posición siguiente)."""
    if n.op in LETTER:
        v, = struct.unpack_from("<" + LETTER[n.op], b, p)
        p += WIDTH[n.op]
    elif n.op == PPTR:
        v = struct.unpack_from("<iq", b, p)
        p += 12
    elif n.op == STRUCT:
        v = {}
        for c in n.children:
            v[c.name], p = read(c, b, p)
    else:
        count, = struct.unpack_from("<i", b, p)
        p += 4
        if n.op == ARRAY:
            v = []
            for _ in range(count):
                x, p = read(n.children[0], b, p)
                v.append(x)
        else:
            v = bytes(b[p:p + count])
            p += count
            if n.op == STRING:
                v = v.decode("utf-8", "surrogateescape")
    return v, p + 3 & ~3 if n.align else p


def referred(root, v):
    """Clases de los objetos guardados con SerializeReference en v, un objeto leído con read; un conjunto vacío si no usa ninguno."""
    if not root.children or root.children[-1].type != REGISTRY:
        return set()
    found = v[root.children[-1].name]
    ids, objects = [v[c.name]["id"] for c in root.children if c.type == REFERENCE], [o["type"] for name, o in found.items() if name != "version"]
    need(found["version"] == 1 and sorted(ids) == list(range(len(ids))) and [o == TERMINUS for o in objects] == [False] * len(ids) + [True],
         "un objeto", root.type, "guarda sus referencias de otra forma")
    return {tuple(o.values()) for o in objects[:-1]}


# ---- tipos.mue
def rows(root):
    """Los nodos en preorden: (operación, nivel, marcas, nodos del subárbol, tamaño fijo o 0xFFFF, nombre, tipo)."""
    out = []

    def add(n, level):
        i = len(out)
        out.append(None)
        for c in n.children:
            add(c, level + 1)
        need(len(out) - i <= 0xFFFF and level < 256, "esquema demasiado grande")
        fixed = 0xFFFF if n.fixed is None else min(n.fixed, 0xFFFF)
        out[i] = n.op, level, int(n.align), len(out) - i, fixed, n.name, n.type
    add(root, 0)
    return out


def key(found):
    """Clave de un esquema: la primera mitad del MD4 de sus nodos."""
    h = md4(b"".join(struct.pack(">BBBHH", *r[:5]) + r[5].encode() + b"\0" + r[6].encode() + b"\0" for r in found))
    return int.from_bytes(h[:8], "big")


def write_types(found, path):
    """Escribe tipos.mue. found: {clave: (clase de Unity, nodos de rows)}."""
    strings, places, table, nodes, count = bytearray(b"\0"), {"": 0}, bytearray(), bytearray(), 0

    def place(s):
        if s not in places:
            places[s] = len(strings)
            strings.extend(s.encode() + b"\0")
        return places[s]
    for k in sorted(found):
        class_id, lines = found[k]
        table += struct.pack(">QiIII", k, class_id, count, len(lines), 0)
        for op, level, flags, sub, fixed, name, kind in lines:
            nodes += struct.pack(">BBBBHHII", op, level, flags, 0, sub, fixed, place(name), place(kind))
        count += len(lines)
    at_nodes = 48 + len(table)
    at_strings = at_nodes + len(nodes)
    d = bytearray(struct.pack(">4s11I", b"MUE1", 1, at_strings + len(strings), 0, len(found), 48, count, at_nodes, at_strings, len(strings), 0, 0))
    d += table + nodes + strings
    struct.pack_into(">I", d, 12, zlib.crc32(d))
    path.write_bytes(d)
