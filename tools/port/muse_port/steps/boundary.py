"""Declaraciones de C++ que unen el motor con el código convertido y con los datos: gen/muse_*.gen.*"""
import re
import struct

from .. import managed
from ..data import reader
from ..errors import need

TITLE = "genera la frontera entre el motor y el código del juego"
NEEDS = ["convert", "bake"]
FILES = ["muse_types.gen.h", "muse_icalls.gen.h", "muse_icalls_stub.gen.cpp", "muse_calls.gen.h", "muse_calls.gen.cpp", "muse_fields.gen.h", "muse_fields.gen.cpp",
         "muse_gaps.gen.cpp", "muse_native_keys.gen.h"]
SCRIPT, FLARE_LAYER = 114, 124      # clases de Unity: MonoBehaviour no tiene un esquema fijo, y FlareLayer lleva el de su base


def sources(ctx):
    return [ctx.tools / "managed" / "boundary", ctx.tools / "muse_port" / "managed.py", ctx.tools / "muse_port" / "data" / "reader.py", ctx.engine / "tools" / "gaps.py", ctx.engine / "include"]


def outputs(ctx):
    return [ctx.gen / name for name in FILES]


def object_types(path):
    """{(clase de Unity, clave de su esquema)} de los objetos de un .mub. Solo lee sus tablas, que van al principio."""
    with open(path, "rb") as f:
        head = f.read(96)
        need(head[:4] == b"MUB1", path, "no es un .mub")
        d = head + f.read(struct.unpack_from(">I", head, 12)[0] - len(head))
    found = set()
    at, count = struct.unpack_from(">II", d, 40)
    for s in range(at, at + 64 * count, 64):
        objects, objects_n, types, types_n = struct.unpack_from(">4I", d, s + 12)
        kinds = [struct.unpack_from(">i4xQ", d, types + 56 * i) for i in range(types_n)]
        found |= {kinds[struct.unpack_from(">H", d, objects + 24 * i + 16)[0]] for i in range(objects_n)}
    return found


def native_keys(found, names):
    """Encabezado con las clases de Unity de los datos y la clave del esquema de cada una."""
    keys = dict(sorted((c, k) for c, k in found if c != SCRIPT))
    need(len(keys) == sum(c != SCRIPT for c, _ in found), "una clase de Unity aparece en los datos con dos esquemas")
    rows = " \\\n".join("\tX(%d, %s, 0x%016xull)" % (c, names[c], k) for c, k in keys.items())
    return """// Archivo generado por tools/port/muse_port/steps/boundary.py a partir de los datos convertidos. No se edita a mano.
// Clave del esquema de cada clase nativa que aparece en los datos.
#pragma once
#include <stdint.h>
#define MUSE_NATIVE_CLASSES(X) \\
%s
enum MuseClassId
{
	MUSE_CLASS_Object = 0, MUSE_CLASS_Component = 2, MUSE_CLASS_Behaviour = 8, MUSE_CLASS_Renderer = 25, MUSE_CLASS_Texture = 27, MUSE_CLASS_MonoBehaviour = 114,
#define X(id, name, key) MUSE_CLASS_##name = id,
	MUSE_NATIVE_CLASSES(X)
#undef X
};
""" % rows


def internal_calls(text):
    """Llamadas internas que el C++ convertido busca por su nombre."""
    return set(re.findall(r'il2cpp_codegen_resolve_icall \("([^"]+)"\)', text))


def run(ctx):
    need(ctx.linked.is_dir() and ctx.input.is_dir(), "faltan los ensamblados recortados: corre antes el paso link")
    need((ctx.baked / "tipos.mue").is_file(), "faltan los datos convertidos: corre antes el paso bake")
    ctx.gen.mkdir(parents=True, exist_ok=True)
    lost = ctx.temp / "boundary" / "engine_calls.xml"
    lost.parent.mkdir(parents=True, exist_ok=True)
    ctx.log(managed.run(ctx, "boundary", ctx.linked, ctx.input, ctx.gen, lost))
    need("<method" not in lost.read_text(encoding="utf-8"), "el recorte quitó métodos que llama el motor; están en", lost, "\nRepite el paso link")
    declared = set(re.findall(r'^\t\{ "([^"]+)"', (ctx.gen / "muse_icalls_stub.gen.cpp").read_text(encoding="utf-8"), re.M))
    called = set().union(*(internal_calls(p.read_text(encoding="utf-8-sig")) for p in ctx.cpp.glob("UnityEngine.*.cpp")))
    need(called == declared, "el C++ convertido y los ensamblados recortados no son de la misma pasada: repite los pasos link y convert")
    ctx.call([ctx.python, ctx.engine / "tools" / "gaps.py", ctx.gen])
    names = {FLARE_LAYER: "FlareLayer"}
    for class_id, nodes in reader.Schemas(ctx.baked / "tipos.mue").types.values():
        names.setdefault(class_id, nodes[0].type)
    found = set().union(*map(object_types, ctx.baked.rglob("*.mub")))
    path, text = ctx.gen / "muse_native_keys.gen.h", native_keys(found, names)
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8", newline="\n")
    ctx.log("%d clases de Unity en los datos" % len({c for c, _ in found}))
