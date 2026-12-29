"""Enlaza el programa, junta las funciones idénticas que repite il2cpp (sin eso no cabe con los datos), lo comprueba y escribe el .xex."""
import re

from ..errors import need

TITLE = "enlaza el programa y junta las funciones iguales"
NEEDS = ["compile", "engine", "runtime"]


def sources(ctx):
    here = ctx.tools / "build"
    return [here / "fold.sh", here / "fold.py", ctx.tools / "runtime" / "stubs.sh", ctx.settings["title"], ctx.settings["title_id"]]


def program(ctx):
    return ctx.temp / "fold" / "default.xex"


def outputs(ctx):
    return [program(ctx)]


def run(ctx):
    title, title_id = ctx.settings["title"], ctx.settings["title_id"]
    need(re.fullmatch(r"[0-9A-F]{8}", title_id), "title_id tiene que ser ocho cifras hexadecimales en mayúsculas")
    program(ctx).parent.mkdir(parents=True, exist_ok=True)
    program(ctx).unlink(missing_ok=True)
    for line in ctx.script(ctx.tools / "build" / "fold.sh", title_id, title, program(ctx), log="fold").strip().splitlines():
        ctx.log(line)
