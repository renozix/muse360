"""Lector de .mub y .mue. Solo sigue engine/data/FORMAT.md: no usa nada de lo que los escribe, y por eso sirve para comprobarlo.

    m = Mub(ruta)
    for s in m.series:
        data = m.data(s)
        for o in s.objects:
            one = data[o.offset:o.offset + o.size]
"""
import struct
import zlib
from collections import namedtuple

from ..errors import need

BLOCK = 65536
OP_STRING, OP_BYTES, OP_ARRAY, OP_STRUCT, OP_PPTR = 12, 13, 14, 15, 16
SCALARS = {1: "B", 2: "b", 3: "H", 4: "h", 5: "I", 6: "i", 7: "Q", 8: "q", 9: "f", 10: "d", 11: "?"}
STRUCTS = {op: struct.Struct(">" + c) for op, c in SCALARS.items()}
SCENE, SHARED_ASSETS = 1, 2                 # marcas de una serie
FROM_BUNDLE, SCENE_BUNDLE = 1, 2            # marcas del archivo
PACKED = 0x8000                             # marca de un recurso: va en tramos LZ4

Node = namedtuple("Node", "op level flags count size name type")
Series = namedtuple("Series", "name flags objects types externals first_block blocks size main")
Object = namedtuple("Object", "path_id offset size type flags resource")
Type = namedtuple("Type", "class_id flags key script_id script_path script_file assembly namespace name")
External = namedtuple("External", "guid kind path file")
Resource = namedtuple("Resource", "kind at size crc path_id series format flags params full_size")
Entry = namedtuple("Entry", "name hash file series path_id preload preloads")


def text(b, at):
    return bytes(b[at:b.index(b"\0", at)]).decode()


def unpack_block(b, full, packed):
    if packed:
        import lz4.block
        b = lz4.block.decompress(b, uncompressed_size=full)
    need(len(b) == full, "bloque mal descomprimido")
    return b


class Schemas:
    """tipos.mue: .types es {clave: (clase de Unity, [Node])}."""

    def __init__(self, path):
        with open(path, "rb") as f:
            d = f.read()
        magic, version, size, crc, count, at, _, nodes, strings, length, _, _ = struct.unpack_from(">4s11I", d)
        need(magic == b"MUE1" and version == 1 and size == len(d) == strings + length, path, "no es un archivo de esquemas")
        need(zlib.crc32(d[:12] + bytes(4) + d[16:]) == crc, path, "está dañado")
        names, self.types, last = d[strings:], {}, -1
        for i in range(count):
            key, class_id, first, n, _ = struct.unpack_from(">QiIII", d, at + 24 * i)
            need(key > last, "claves sin ordenar")
            rows = (struct.unpack_from(">4B2H2I", d, nodes + 16 * j) for j in range(first, first + n))
            self.types[key] = class_id, [Node(op, level, flags, sub, fixed, text(names, a), text(names, b)) for op, level, flags, _, sub, fixed, a, b in rows]
            last = key


def value(nodes, i, b, p):
    """Lee el nodo i en la posición p de un objeto. Devuelve (valor, posición siguiente)."""
    n, start = nodes[i], p
    if n.op in STRUCTS:
        v, = STRUCTS[n.op].unpack_from(b, p)
        p += STRUCTS[n.op].size
    elif n.op == OP_PPTR:
        v = struct.unpack_from(">iq", b, p)
        p += 12
    elif n.op == OP_STRUCT:
        v, j = {}, i + 1
        while j < i + n.count:
            v[nodes[j].name], p = value(nodes, j, b, p)
            j += nodes[j].count
    else:
        count, = struct.unpack_from(">i", b, p)
        p += 4
        need(0 <= count <= len(b), "longitud imposible en", n.name)
        if n.op == OP_ARRAY:
            item, v = nodes[i + 1], []
            if item.op in STRUCTS and not item.flags:
                v = list(struct.unpack_from(">%d%s" % (count, SCALARS[item.op]), b, p))
                p += count * STRUCTS[item.op].size
            else:
                for _ in range(count):
                    x, p = value(nodes, i + 1, b, p)
                    v.append(x)
        else:
            need(n.op in (OP_STRING, OP_BYTES) and p + count <= len(b), "campo que no se entiende:", n.name)
            v = bytes(b[p:p + count])
            p += count
            if n.op == OP_STRING:
                v = v.decode("utf-8", "surrogateescape")
    if n.flags & 1:
        end = p + 3 & ~3
        need(end <= len(b) and not any(b[p:end]), "relleno en", n.name)
        p = end
    need(n.size == 0xFFFF or start % 4 or p - start == n.size, "tamaño de", n.name)
    return v, p


class Mub:
    """Un archivo .mub. Las tablas se leen al abrirlo; los datos y los recursos, al pedirlos."""

    def __init__(self, path):
        with open(path, "rb") as f:
            d = self.bytes = f.read()
        magic, version, size, meta, crc, self.flags, self.md5 = struct.unpack_from(">4s5I16s", d)
        need(magic == b"MUB1" and version == 1 and size == len(d), path, "no es un .mub")
        need(zlib.crc32(d[:16] + bytes(4) + d[20:meta]) == crc, path, "está dañado")
        series, series_n, blocks, blocks_n, resources, resources_n, entries, entries_n, preload, preload_n, strings, length, name, _ = struct.unpack_from(">14I", d, 40)
        self._strings = d[strings:strings + length]
        self.name = self.text(name)
        self._blocks = [struct.unpack_from(">II", d, blocks + 8 * i) for i in range(blocks_n)]
        self.series = [self._series(series + 64 * i) for i in range(series_n)]
        self.resources = [Resource(*r[:8], r[8:19], r[19]) for r in (struct.unpack_from(">4sIIIqHHI12I", d, resources + 80 * i) for i in range(resources_n))]
        self.container = [Entry(self.text(e[0]), *e[1:]) for e in (struct.unpack_from(">IIiIqII", d, entries + 32 * i) for i in range(entries_n))]
        self.preload = [struct.unpack_from(">iIq", d, preload + 16 * i) for i in range(preload_n)]
        need(self.container == sorted(self.container, key=lambda e: (e.hash, e.name)), path, "tiene el contenedor sin ordenar")

    def text(self, at):
        return text(self._strings, at)

    def _series(self, at):
        name, lower, flags, objects, objects_n, types, types_n, externals, externals_n, block, blocks, size, main, _ = struct.unpack_from(">12IiI", self.bytes, at)
        need(self.text(lower) == self.text(name).lower(), "nombre de serie")
        unpack, d = struct.unpack_from, self.bytes
        o = [Object(*unpack(">qIIHHi", d, objects + 24 * i)) for i in range(objects_n)]
        need([x.path_id for x in o] == sorted(x.path_id for x in o), "objetos sin ordenar")
        t = [Type(*x[:6], *map(self.text, x[6:])) for x in (unpack(">iIQ16sqiIII", d, types + 56 * i) for i in range(types_n))]
        e = [External(g, kind, self.text(p), self.text(f)) for g, kind, p, f, _ in (unpack(">16siIII", d, externals + 32 * i) for i in range(externals_n))]
        return Series(self.text(name), flags, o, t, e, block, blocks, size, main)

    def data(self, series):
        """Los datos sueltos de una serie."""
        out, left = [], series.size
        for at, size in self._blocks[series.first_block:series.first_block + series.blocks]:
            full = min(BLOCK, left)
            out.append(unpack_block(self.bytes[at:at + (size & 0x7FFFFFFF)], full, size >> 31))
            left -= full
        need(left == 0, "faltan bloques de", series.name)
        return b"".join(out)

    def resource(self, i):
        """Los bytes sueltos de un recurso."""
        r = self.resources[i]
        d = self.bytes[r.at:r.at + r.size]
        need(r.at % 2048 == 0 and len(d) == r.size and zlib.crc32(d) == r.crc, "recurso dañado en", self.name)
        if r.flags & PACKED:
            out, left, p = [], r.full_size, 0
            while left:
                size, = struct.unpack_from(">I", d, p)
                n, full = size & 0x7FFFFFFF, min(BLOCK, left)
                out.append(unpack_block(d[p + 4:p + 4 + n], full, size >> 31))
                p += 4 + (n + 3 & ~3)
                left -= full
            need(p == len(d), "sobran bytes en un recurso de", self.name)
            d = b"".join(out)
        need(len(d) == r.full_size, "tamaño de un recurso de", self.name)
        return d
