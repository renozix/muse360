"""Cambia el orden de bytes de global-metadata.dat y de los recursos de cada ensamblado."""
import struct
from collections import namedtuple

from ..errors import need

SANITY, VERSION = 0xFAB11BAF, 24


def places(sections, data):
    """{sección: (principio, fin)}."""
    header = struct.unpack_from("<Ii%di" % (2 * len(sections)), data)
    need(header[:2] == (SANITY, VERSION), "no son metadatos de il2cpp de la versión", VERSION)
    return {s.name: (header[2 + 2 * i], header[2 + 2 * i] + header[3 + 2 * i]) for i, s in enumerate(sections)}


def tables(sections, data):
    """{sección: filas con nombre, o bytes}."""
    out = {}
    for s in sections:
        begin, end = places(sections, data)[s.name]
        if s.format and s.name in NAMED:
            row = namedtuple(s.name, [f.replace(".", "_") for f in s.fields])
            out[s.name] = [row(*r) for r in struct.iter_unpack("<" + s.format, data[begin:end])]
        elif not s.format:
            out[s.name] = data[begin:end]
    return out


NAMED = {"images", "typeDefinitions", "fields", "fieldDefaultValues", "parameterDefaultValues"}     # las que hacen falta para defaults.spans


def swapped(data, spans):
    out = bytearray(data)
    for at, size, width in spans:
        if width > 1:
            for i in range(at, at + size, width):
                out[i:i + width] = data[i:i + width][::-1]
    return bytes(out)


def metadata(sections, data, spans):
    """El archivo entero en big-endian. spans, los de defaults.spans; los textos y el relleno se quedan igual."""
    out, header = bytearray(data), 2 + 2 * len(sections)
    struct.pack_into(">%di" % header, out, 0, *struct.unpack_from("<%di" % header, data))
    for s in sections:
        begin, end = places(sections, data)[s.name]
        if s.format:
            need((end - begin) % struct.calcsize("<" + s.format) == 0, "la sección", s.name, "no mide un número entero de filas")
            pack = struct.Struct(">" + s.format).pack
            out[begin:end] = b"".join(pack(*r) for r in struct.iter_unpack("<" + s.format, data[begin:end]))
        elif s.name == "fieldAndParameterDefaultValueData":
            out[begin:end] = swapped(data[begin:end], spans)
    return bytes(out)


def resources(data):
    """Un <ensamblado>-resources.dat: bytes de la lista, cuántos hay y, de cada uno, bytes de sus datos, bytes de su nombre y nombre."""
    size, count = struct.unpack_from("<ii", data)
    spans, at, total = [(0, 8, 4)], 8, 0
    for _ in range(count):
        length, name = struct.unpack_from("<ii", data, at)
        spans.append((at, 8, 4))
        at += 8 + name
        total += length
    need(at == 4 + size and at + total == len(data), "archivo de recursos de formato desconocido")
    return swapped(data, spans)
