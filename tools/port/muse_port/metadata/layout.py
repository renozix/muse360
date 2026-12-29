"""Las tablas de global-metadata.dat, leídas de las cabeceras de libil2cpp de la instalación: aquí no hay ninguna tabla copiada."""
import re
from collections import namedtuple

from ..errors import need

INTEGERS = {"int8_t": "b", "uint8_t": "B", "char": "b", "int16_t": "h", "uint16_t": "H", "int32_t": "i", "uint32_t": "I", "int64_t": "q", "uint64_t": "Q"}
WIDTH = {"b": 1, "h": 2, "i": 4, "q": 8}
# Secciones cuyo comentario no dice qué estructura guardan. Sin estructura son bytes.
UNNAMED = {"stringLiteral": "Il2CppStringLiteral", "stringLiteralData": None, "string": None, "fieldAndParameterDefaultValueData": None}
HEADERS = "il2cpp-metadata.h", "il2cpp-runtime-metadata.h"

# format: un código de struct por campo, sin orden de bytes; fields: {campo: posición}. Los dos vacíos si la sección son bytes.
Section = namedtuple("Section", "name format fields")


def without_mono(text):
    """Quita las ramas que solo valen para el otro motor de C# de Unity."""
    out, stack = [], []
    for line in text.split("\n"):
        word = line.strip()
        if word.startswith("#if"):
            stack.append(bool(re.match(r"#if\s+RUNTIME_MONO\b", word)))
        elif word.startswith("#else"):
            stack[-1] = False
        elif word.startswith("#endif"):
            stack.pop()
        elif not any(stack):
            out.append(line)
    return "\n".join(out)


class Types:
    """Los enteros con nombre, enumeraciones, estructuras y uniones de las cabeceras."""

    def __init__(self, texts):
        self.names, self.sizes, self.structs, self.unions = {}, {}, {}, {}
        for text in texts:
            text = re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", " ", text, flags=re.S))
            self.names.update((new, old) for old, new in re.findall(r"typedef\s+(u?int(?:8|16|32|64)_t)\s+(\w+)\s*;", text))
            self.names.update((name, "int32_t") for name in re.findall(r"\benum\s+(\w+)\s*\{", text))
            self.sizes.update((name, int(n)) for name, n in re.findall(r"^#define\s+(\w+)\s+(\d+)\s*$", text, re.M))
            for kind, body, name in re.findall(r"typedef\s+(struct|union)\s*\w*\s*\{([^{}]*)\}\s*(\w+)\s*;", text):
                fields = [re.fullmatch(r"([\w ]+?)\s+(\w+)(?:\[(\w+)\])?", f.strip()) for f in body.split(";") if f.strip()]
                if all(fields):     # las que llevan punteros o campos de bits no van en el archivo
                    (self.structs if kind == "struct" else self.unions)[name] = [(f.group(2), f.group(1), f.group(3)) for f in fields]

    def fields(self, name, prefix=""):
        """[(campo, código)] de una estructura, con las de dentro desplegadas."""
        name = self.names.get(name, name)
        if name in INTEGERS:
            return [(prefix, INTEGERS[name])]
        if name in self.unions:
            options = [self.fields(kind, prefix) for _, kind, _ in self.unions[name]]
            need(all(len(o) == 1 and WIDTH[o[0][1].lower()] == WIDTH[options[0][0][1].lower()] for o in options), "unión con miembros distintos:", name)
            return options[0]
        need(name in self.structs, "las cabeceras de libil2cpp no describen", name)
        out = []
        for field, kind, size in self.structs[name]:
            field = prefix + "." + field if prefix else field
            count = 1 if size is None else int(size) if size.isdigit() else self.sizes[size]
            for i in range(count):
                out += self.fields(kind, field if size is None else "%s.%d" % (field, i))
        return out


def packed(name, codes):
    """La estructura no puede llevar relleno: el archivo se lee campo a campo."""
    at = 0
    for c in codes:
        need(at % WIDTH[c.lower()] == 0, "estructura con relleno:", name)
        at += WIDTH[c.lower()]
    need(at % max(WIDTH[c.lower()] for c in codes) == 0, "estructura con relleno:", name)


def parse(texts):
    """[Section] en el orden de la cabecera del archivo. Detrás de la firma y la versión, cada una ocupa ahí dos enteros: principio y bytes."""
    types = Types([without_mono(t) for t in texts])
    body = re.search(r"typedef\s+struct\s+Il2CppGlobalMetadataHeader\s*\{(.*?)\}", texts[0], re.S)
    need(body, "las cabeceras de libil2cpp no describen el archivo de metadatos")
    header = re.findall(r"^\s*int32_t\s+(\w+)\s*;[ \t]*(?://[ \t]*(\w*))?", body.group(1), re.M)
    need([n for n, _ in header[:2]] == ["sanity", "version"] and len(header) % 2 == 0, "cabecera de metadatos inesperada")
    out = []
    for (offset, element), (size, _) in zip(header[2::2], header[3::2]):
        name = offset.removesuffix("Offset")
        need(name != offset and size in (name + "Count", name + "Size"), "cabecera de metadatos inesperada:", offset, size)
        element = UNNAMED.get(name, element)
        fields = types.fields(element) if element else []
        if fields:
            packed(element, [c for _, c in fields])
        else:
            need(name in UNNAMED, "no se sabe qué guarda la sección", name)
        out.append(Section(name, "".join(c for _, c in fields), {f: i for i, (f, _) in enumerate(fields)}))
    return out


def load(libil2cpp):
    return parse([(libil2cpp / h).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n") for h in HEADERS])
