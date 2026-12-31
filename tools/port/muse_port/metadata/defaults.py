"""De qué anchura es cada valor por defecto de los metadatos.

El archivo los guarda seguidos y sin decir su tipo. El de una constante sale de la tabla de tipos del C++ generado; el de una matriz
constante, de cómo la usa el código, que lo dice managed/rvascan.
"""
import re
import struct

from ..errors import need

HAS_DATA = 0x0100           # atributo de un campo: sus datos van dentro del ensamblado
SCALARS = {"BOOLEAN": 1, "I1": 1, "U1": 1, "CHAR": 2, "I2": 2, "U2": 2, "I4": 4, "U4": 4, "R4": 4, "I8": 8, "U8": 8, "R8": 8}
ELEMENTS = {"Boolean": 1, "SByte": 1, "Byte": 1, "Char": 2, "Int16": 2, "UInt16": 2, "Int32": 4, "UInt32": 4, "Single": 4, "Int64": 8, "UInt64": 8, "Double": 8}
# Tres tablas de caracteres de mscorlib se leen con más de una anchura.
UNICODE = {"System.Globalization.CharUnicodeInfo." + field: kind for field, kind in
           (("s_pCategoryLevel1Index", "levels"), ("s_pNumericLevel1Index", "levels"), ("s_pNumericValues", 8))}
TYPE = re.compile(r"^const Il2CppType (\w+) = \{ .+, (\d+), IL2CPP_TYPE_(\w+), \d+, \d+, \d+ \};")


def type_table(lines):
    """[(atributos, clase de tipo)] por índice, de Il2CppTypeDefinitions.c."""
    known, table, inside = {}, [], False
    for line in lines:
        if inside:
            if line.startswith("}"):
                break
            if line.strip().startswith("&"):
                table.append(known[line.strip()[1:].rstrip(",")])
        elif m := TYPE.match(line):
            known[m.group(1)] = int(m.group(2)), m.group(3)
        else:
            inside = line.startswith("const Il2CppType* const  g_Il2CppTypeTable[")
    need(table, "el C++ generado no trae la tabla de tipos")
    return table


def constant_arrays(text):
    """{(ensamblado, token): (bytes, anchura)} de la salida de rvascan. La anchura es "levels" en las tablas de unicode_levels."""
    out = {}
    for line in text.splitlines():
        assembly, token, size, elements, other, kept = line.split("\t")
        if not elements and other == "0":               # nadie la lee: quedó en el ensamblado sin código que la use
            out[assembly, int(token)] = int(size), 1
            continue
        widths = {ELEMENTS.get(e) for e in elements.split(",")}
        need(len(widths) == 1 and None not in widths and other == "0", "no se sabe la anchura de una matriz constante de", assembly)
        out[assembly, int(token)] = int(size), UNICODE.get(kept, widths.pop())
    return out


def unicode_levels(table):
    """Posiciones de los enteros de 16 bits de una tabla de tres niveles de CharUnicodeInfo. Los dos primeros niveles son índices; el
    tercero son pares de bytes, que no se tocan."""
    u, indices, pairs = struct.unpack("<%dH" % (len(table) // 2), table), set(), set()
    for block in range(0x110000 >> 8):
        for middle in range(u[block], u[block] + 16):
            indices |= {block, middle}
            pairs |= set(range(u[middle], u[middle] + 8))
    need(not indices & pairs, "una tabla de CharUnicodeInfo usa el mismo sitio como índice y como dato")
    return sorted(2 * i for i in indices)


def spans(tables, types, arrays):
    """[(principio, bytes, anchura)] de lo que hay que cambiar de orden en los valores por defecto, sin repetir y en orden."""
    values, strings = tables["fieldAndParameterDefaultValueData"], tables["string"]
    images, classes, fields = tables["images"], tables["typeDefinitions"], tables["fields"]
    assembly_of = {}
    for image in images:
        name = strings[image.nameIndex:strings.index(b"\0", image.nameIndex)].decode()
        for c in classes[image.typeStart:image.typeStart + image.typeCount]:
            assembly_of.update(dict.fromkeys(range(c.fieldStart, c.fieldStart + c.field_count), name))
    out = {}

    def add(at, size, width):
        need(out.setdefault(at, (size, width)) == (size, width), "un valor por defecto con dos tipos")

    def constant(at, kind):
        need(kind in SCALARS or kind == "STRING", "valor por defecto de un tipo inesperado:", kind)
        width = SCALARS.get(kind, 4)    # de un texto solo cambia su longitud, que va delante
        add(at, width, width)

    for v in tables["fieldDefaultValues"]:
        if v.dataIndex < 0:
            continue
        field = fields[v.fieldIndex]
        if not types[field.typeIndex][0] & HAS_DATA:
            constant(v.dataIndex, types[v.typeIndex][1])
            continue
        key = assembly_of[v.fieldIndex], field.token
        need(key in arrays, "el código no usa una matriz constante de", key[0])
        size, width = arrays[key]
        if width == "levels":
            for at in unicode_levels(values[v.dataIndex:v.dataIndex + size]):
                add(v.dataIndex + at, 2, 2)
        else:
            add(v.dataIndex, size // width * width, width)
    for v in tables["parameterDefaultValues"]:
        if v.dataIndex >= 0:
            constant(v.dataIndex, types[v.typeIndex][1])
    result, end = sorted((at, size, width) for at, (size, width) in out.items()), 0
    for at, size, _ in result:
        need(at >= end and at + size <= len(values), "valores por defecto que se pisan")
        end = at + size
    return result
