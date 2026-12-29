"""Nombres del C++ generado que necesitan nuestros encabezados, sin escribirlos en el repositorio.

il2cpp añade a cada método una huella de 40 cifras. Un encabezado de hooks/ que llama a uno lo declara así, con sus tipos:

    #include "muse_names.gen.h"
    IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR bool MUSE_NAME(Clase_Metodo) (Type_t*, const RuntimeMethod*);

y lo llama con MUSE_NAME(Clase_Metodo). write() busca en el C++ generado el único método con ese nombre y esos tipos, y deja su nombre
completo en muse_names.gen.h, dentro de la carpeta de trabajo.
"""
import re

from .errors import need

FILE = "muse_names.gen.h"
WANTED = re.compile(r"^IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR ([^\n]*?)\bMUSE_NAME\((\w+)\)\s*\(([^\n)]*)\);", re.M)


def types(text):
    """Los tipos de una lista de parámetros, sin sus nombres ni espacios de más."""
    return tuple(re.sub(r"\s+", "", re.sub(r"\b(?:___\w+|__this|method)\b", "", p).replace("const ", "const#")) for p in text.split(","))


def find(texts, wanted):
    """{nombre: nombre completo}. wanted es {nombre: (resultado, parámetros)} y texts, el C++ generado."""
    declared = re.compile(r"^IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR ([^\n;(]*?)\b((%s)_m[0-9A-F]{40}) \(([^\n)]*)\)" % "|".join(map(re.escape, wanted)), re.M)
    found = {name: set() for name in wanted}
    for text in texts:
        for result, full, name, parameters in declared.findall(text):
            if (types(result), types(parameters)) == tuple(map(types, wanted[name])):
                found[name].add(full)
    for name, full in found.items():
        need(len(full) == 1, "en el C++ generado se esperaba un método", name, "con los tipos que declara hooks/, y hay", len(full))
    return {name: full.pop() for name, full in found.items()}


def write(hooks, cpp, folder):
    """Deja en folder los nombres que piden los encabezados de hooks, sacados del C++ de cpp."""
    wanted = {m.group(2): (m.group(1), m.group(3)) for p in sorted(hooks.glob("*.h")) for m in WANTED.finditer(p.read_text(encoding="utf-8"))}
    names = find((p.read_text(encoding="utf-8-sig") for p in sorted(cpp.glob("*.cpp"))), wanted) if wanted else {}
    text = "// Archivo generado por tools/port/muse_port/names.py en el equipo de cada uno. No se edita ni se versiona.\n#pragma once\n#define MUSE_NAME(name) MUSE_NAME_##name\n"
    text += "".join("#define MUSE_NAME_%s %s\n" % item for item in sorted(names.items()))
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / FILE
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8", newline="\n")
    return len(names)
