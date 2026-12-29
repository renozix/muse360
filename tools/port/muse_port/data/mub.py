"""Escribe archivos .mub (engine/data/FORMAT.md)."""
import struct
import zlib

from ..errors import need

BLOCK = 65536
LZ4 = 0x80000000                # bit alto de un tamaño: esos bytes van en LZ4
PACKED = 0x8000                 # marca de un recurso: va en tramos
SECTOR = 2048


def fnv64(text):
    h = 0xCBF29CE484222325
    for c in text.encode():
        h = (h ^ c) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h


def fnv32(text):
    h = 0x811C9DC5
    for c in text.encode():
        h = (h ^ c) * 0x01000193 & 0xFFFFFFFF
    return h


def output_name(name):
    """Archivo de salida de un original, dada su ruta dentro de *_Data."""
    h = "%016x" % fnv64(name.lower())
    return "d/%s/%s.mub" % (h[0], h)


def file_name(path):
    return path.rsplit("/", 1)[-1].lower()


def pack(b):
    """(bytes, marca LZ4). Si no gana al menos un dieciseisavo, va sin comprimir."""
    import lz4.block
    c = lz4.block.compress(b, mode="high_compression", compression=9, store_size=False)
    return (c, LZ4) if len(c) < len(b) - len(b) // 16 else (b, 0)


def padded(b):
    return b + bytes(-len(b) % 4)


class Strings:
    def __init__(self):
        self.bytes, self.places = bytearray(b"\0"), {"": 0}

    def __call__(self, s):
        if s not in self.places:
            self.places[s] = len(self.bytes)
            self.bytes += s.encode() + b"\0"
        return self.places[s]


class Writer:
    def __init__(self):
        self.strings = Strings()
        self.series, self.objects, self.types, self.externals = [], bytearray(), bytearray(), bytearray()
        self.blocks, self.data = [], bytearray()
        self.resources, self.container, self.preload = [], [], bytearray()

    def add_type(self, class_id, flags, key, script_id, path_id, file, names):
        self.types += struct.pack(">iIQ16sqiIII", class_id, flags, key, script_id or bytes(16), path_id, file, *map(self.strings, names))

    def add_external(self, guid, kind, path):
        self.externals += struct.pack(">16siIII", guid, kind, self.strings(path), self.strings(file_name(path)), 0)

    def add_object(self, path_id, at, size, kind, resource):
        need(kind < 65536, "demasiados tipos")
        self.objects += struct.pack(">qIIHHi", path_id, at, size, kind, int(resource >= 0), resource)

    def add_resource(self, kind, path_id, form, flags, params, data):
        """Un recurso de la serie que se está escribiendo. Devuelve su índice."""
        need(len(params) <= 11 and flags < PACKED, "recurso con demasiados parámetros")
        size = len(data)
        if kind != b"AUDI":                 # el audio se lee en flujo
            out = bytearray()
            for i in range(0, size, BLOCK):
                b, mark = pack(data[i:i + BLOCK])
                out += struct.pack(">I", len(b) | mark) + padded(b)
            if len(out) < size - size // 8:
                data, flags = bytes(out), flags | PACKED
        self.resources.append((kind, path_id, len(self.series), form, flags, (*params, *[0] * (11 - len(params)), size), data))
        return len(self.resources) - 1

    def add_entry(self, name, file, series, path_id, preload=0, preloads=0):
        self.container.append((fnv32(name.lower()), name, file, series, path_id, preload, preloads))

    def add_preload(self, file, path_id):
        self.preload += struct.pack(">iIq", file, len(self.series), path_id)

    @property
    def preloads(self):
        return len(self.preload) // 16

    def end_series(self, name, flags, data, first, main):
        """Cierra una serie. first: cuántos bytes de objetos, tipos y externos había al empezarla."""
        block = len(self.blocks)
        for i in range(0, len(data), BLOCK):
            b, mark = pack(bytes(data[i:i + BLOCK]))
            self.blocks.append((len(self.data), len(b) | mark))
            self.data += padded(b)
        self.series.append((name, flags, first, (len(self.objects), len(self.types), len(self.externals)), block, len(self.blocks) - block, len(data), main))

    def bytes(self, name, flags, md5):
        name = self.strings(name)
        for s in self.series:
            self.strings(s[0])
            self.strings(s[0].lower())
        entries = b"".join(struct.pack(">IIiIqII", self.strings(e[1]), e[0], *e[2:]) for e in sorted(self.container))
        sizes = [64 * len(self.series), len(self.objects), len(self.types), len(self.externals), 8 * len(self.blocks), 80 * len(self.resources), len(entries), len(self.preload), len(self.strings.bytes)]
        places, at = [], 96
        for size in sizes:
            places.append(at + 7 & ~7)
            at = places[-1] + size
        series, objects, types, externals, blocks, resources, container, preload, strings = places
        meta, start = at, at + SECTOR - 1 & -SECTOR
        out = bytearray(start)
        for place, table in ((objects, self.objects), (types, self.types), (externals, self.externals), (container, entries), (preload, self.preload), (strings, self.strings.bytes)):
            out[place:place + len(table)] = table
        for i, (at, size) in enumerate(self.blocks):
            struct.pack_into(">II", out, blocks + 8 * i, start + at, size)
        for i, (label, marks, first, last, block, count, size, main) in enumerate(self.series):
            o, t, e = ((place + a, (b - a) // width) for place, a, b, width in zip((objects, types, externals), first, last, (24, 56, 32)))
            struct.pack_into(">12Ii", out, series + 64 * i, self.strings(label), self.strings(label.lower()), marks, *o, *t, *e, block, count, size, main)
        need(len(self.strings.bytes) == sizes[-1], "cadenas añadidas tarde")
        out += self.data
        for i, (kind, path_id, owner, form, marks, params, data) in enumerate(self.resources):
            out += bytes(-len(out) % SECTOR)
            struct.pack_into(">4sIIIqHHI12I", out, resources + 80 * i, kind, len(out), len(data), zlib.crc32(data), path_id, owner, form, marks, *params)
            out += data
        need(len(out) < 1 << 32, "un archivo pasa de 4 GiB")
        struct.pack_into(">4s5I16s14I", out, 0, b"MUB1", 1, len(out), meta, 0, flags, md5, series, len(self.series), blocks, len(self.blocks),
                         resources, len(self.resources), container, len(self.container), preload, self.preloads, strings, sizes[-1], name, 0)
        struct.pack_into(">I", out, 16, zlib.crc32(out[:meta]))
        return out
