"""Pasa los ensamblados recortados a C++ con el il2cpp de la instalación de Unity y le aplica los cambios de este juego."""
import shutil

from .. import edits, names, stamps
from ..errors import need

TITLE = "convierte el código C# en C++ y aplica los cambios"
NEEDS = ["link"]
MARK = "converted.txt"      # huella de lo que se convirtió: si solo cambian los cambios, no hace falta repetirlo


def converter(ctx):
    return ctx.unity / "il2cpp" / "build" / "deploy" / "net471" / "il2cpp.exe"


def sources(ctx):
    return [converter(ctx), ctx.game_port / "edits", ctx.game_port / "hooks", ctx.tools / "muse_port" / "edits.py", ctx.tools / "muse_port" / "names.py"]


def outputs(ctx):
    return [ctx.cpp / "Data" / "Metadata" / "global-metadata.dat", ctx.cpp / MARK, ctx.cpp_original, ctx.names / names.FILE]


def convert(ctx):
    mark = stamps.digest(ctx, [ctx.linked, converter(ctx)])
    if (ctx.cpp / MARK).is_file() and (ctx.cpp / MARK).read_text(encoding="utf-8") == mark:
        ctx.log("el C++ ya estaba convertido; solo se aplican los cambios")
        return
    temp = ctx.temp / "convert"
    for folder in (ctx.cpp, ctx.cpp_original, temp):
        shutil.rmtree(folder, ignore_errors=True)
    for folder in (ctx.cpp, temp):
        folder.mkdir(parents=True)
    ctx.call([converter(ctx), "--convert-to-cpp", "--emit-null-checks", "--enable-array-bounds-check", "--enable-divide-by-zero-check", "--dotnetprofile=unityaot",
              "--directory=%s" % ctx.linked, "--generatedcppdir=%s" % ctx.cpp], log="convert", env={"TEMP": temp, "TMP": temp})
    shutil.rmtree(temp, ignore_errors=True)
    (ctx.cpp / MARK).write_text(mark, encoding="utf-8")


def run(ctx):
    need(converter(ctx).is_file(), "a la instalación de Unity le falta", converter(ctx), "\nInstala el módulo Windows Build Support (IL2CPP) de esa versión")
    need(ctx.linked.is_dir(), "faltan los ensamblados recortados: corre antes el paso link")
    convert(ctx)
    changed = edits.apply(ctx.cpp, edits.load(ctx.game_port / "edits"), ctx.cpp_original)
    names.write(ctx.game_port / "hooks", ctx.cpp, ctx.names)
    ctx.log("%d archivos, %d cambiados" % (len(list(ctx.cpp.glob("*.c*"))), len(changed)))
