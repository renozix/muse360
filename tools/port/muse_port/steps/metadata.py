"""Metadatos y recursos del código convertido, en el orden de bytes de la consola."""
import shutil

from .. import managed
from ..errors import need
from ..metadata import convert, defaults, layout

TITLE = "pasa los metadatos a big-endian"
NEEDS = ["convert"]


def libil2cpp(ctx):
    return ctx.unity / "il2cpp" / "libil2cpp"


def sources(ctx):
    return [ctx.tools / "managed" / "rvascan", ctx.tools / "muse_port" / "managed.py", ctx.tools / "muse_port" / "metadata", *(libil2cpp(ctx) / h for h in layout.HEADERS)]


def outputs(ctx):
    return [ctx.metadata / "Metadata" / "global-metadata.dat", ctx.metadata / "Resources" / "mscorlib.dll-resources.dat", ctx.metadata / "etc"]


def run(ctx):
    data, types = ctx.cpp / "Data", ctx.cpp / "Il2CppTypeDefinitions.c"
    need(types.is_file() and data.is_dir(), "falta el C++ convertido: corre antes el paso convert")
    temp = ctx.temp / "metadata"
    temp.mkdir(parents=True, exist_ok=True)
    managed.run(ctx, "rvascan", ctx.linked, temp / "arrays.tsv")
    sections, original = layout.load(libil2cpp(ctx)), (data / "Metadata" / "global-metadata.dat").read_bytes()
    with open(types, encoding="utf-8-sig") as f:
        table = defaults.type_table(f)
    arrays = (temp / "arrays.tsv").read_text(encoding="utf-8")
    need(all("\t%s\n" % name in arrays for name in defaults.UNICODE), "mscorlib no trae las tablas de caracteres esperadas. ¿Es otra versión de Unity?")
    spans = defaults.spans(convert.tables(sections, original), table, defaults.constant_arrays(arrays))
    shutil.rmtree(ctx.metadata, ignore_errors=True)
    shutil.copytree(data, ctx.metadata)
    (ctx.metadata / "Metadata" / "global-metadata.dat").write_bytes(convert.metadata(sections, original, spans))
    files = sorted((data / "Resources").iterdir())
    for path in files:
        need(path.name.endswith("-resources.dat"), "recurso de formato desconocido:", path.name)
        (ctx.metadata / "Resources" / path.name).write_bytes(convert.resources(path.read_bytes()))
    shutil.rmtree(temp, ignore_errors=True)
    ctx.log("%d secciones, %d valores por defecto y %d archivos de recursos" % (len(sections), len(spans), len(files)))
