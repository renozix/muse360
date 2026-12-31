import argparse
import importlib
import shutil
import sys
import time
from pathlib import Path

from . import stamps
from .context import VERSIONS, Context
from .errors import PortError, need
from .steps import ORDER


def step(name):
    return importlib.import_module("muse_port.steps." + name)


def ready(ctx):
    """Linux hace falta a media construcción: mejor saber antes de empezar que no responde."""
    from . import requirements
    title, ok, detail = requirements.linux(ctx)[0]
    need(ok, title + ":", detail)


def own_folder(ctx, write=False):
    """La carpeta de trabajo es de una sola versión del juego: con dos, los sellos y el resultado de una pasarían por los de la otra."""
    mark = ctx.work / "version.txt"
    found = mark.read_text(encoding="utf-8").strip() if mark.is_file() else next(iter(VERSIONS)) if ctx.stamps.is_dir() else ctx.version     # sin marca es de antes de haber dos
    need(found == ctx.version, ctx.work, "guarda la versión %s del juego y has elegido la %s. Cambia MUSE_VERSION, o indica otra carpeta en MUSE_WORK y otra en MUSE_LINUX_WORK" % (found, ctx.version))
    if write and not mark.is_file():
        ctx.work.mkdir(parents=True, exist_ok=True)
        mark.write_text(ctx.version + "\n", encoding="utf-8")


def build(ctx, only=None, since=None):
    names, checked = [only] if only else ORDER[ORDER.index(since):] if since else ORDER, False
    for name in names:
        module = step(name)
        if not only and not since and stamps.fresh(ctx, name, module):
            print("%-9s al día" % name)
            continue
        if not checked:
            ready(ctx)
            checked = True
        print("%-9s %s" % (name, module.TITLE), flush=True)
        begin = time.monotonic()
        stamps.drop(ctx, name)
        used = stamps.current(ctx, name, module)           # antes de empezar: lo que cambie mientras corre no está en el resultado
        module.run(ctx)
        missing = [p for p in module.outputs(ctx) if not p.exists()]
        need(not missing, "el paso", name, "no dejó", ", ".join(map(str, missing)))
        stamps.save(ctx, name, used)
        print("%-9s hecho en %d s" % (name, time.monotonic() - begin), flush=True)


def doctor(ctx):
    from . import requirements
    bad = 0
    for title, ok, detail in requirements.check(ctx):
        print("%s %-34s %s" % ("bien " if ok else "FALTA", title, detail))
        bad += not ok
    print("Todo listo." if not bad else "Faltan %d cosas: docs/PORT_BUILD.md explica cómo conseguir cada una." % bad)
    return 1 if bad else 0


def main(argv=None):
    parser = argparse.ArgumentParser(prog="muse360_port.py", description="Construye el port de Xbox 360 a partir de tu copia del juego.")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("doctor", help="comprueba qué falta en el equipo")
    p = commands.add_parser("build", help="construye el port")
    g = p.add_mutually_exclusive_group()
    g.add_argument("--only", choices=ORDER, help="solo este paso, aunque esté al día")
    g.add_argument("--from", dest="since", choices=ORDER, help="este paso y todos los que siguen, aunque estén al día")
    commands.add_parser("status", help="qué pasos están al día")
    p = commands.add_parser("usb", help="copia el resultado a una memoria USB")
    p.add_argument("drive", help="letra de la unidad")
    p = commands.add_parser("symbols", help="traduce la pila de un registro de la consola a funciones")
    p.add_argument("log", type=Path, help="el default.log de la consola")
    o = parser.parse_args(argv)
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")       # una consola con otra codificación no debe parar la construcción
    try:
        ctx = Context()
        if o.command == "doctor":
            return doctor(ctx)
        own_folder(ctx, write=o.command == "build")
        if o.command == "status":
            pending = set()
            for name in ORDER:
                if pending & set(step(name).NEEDS) or not stamps.fresh(ctx, name, step(name)):
                    pending.add(name)
                print("%-9s %s" % (name, "pendiente" if name in pending else "al día"))
        elif o.command == "usb":
            step("package").copy_to_usb(ctx, o.drive)
        elif o.command == "symbols":
            need(o.log.is_file(), "no está", o.log)
            ctx.temp.mkdir(parents=True, exist_ok=True)
            copy = shutil.copyfile(o.log, ctx.temp / "symbols.log")     # Linux no ve las memorias USB que se conectan después de arrancarlo
            print(ctx.script(ctx.tools / "build" / "symbols.py", copy), end="")
        else:
            build(ctx, o.only, o.since)
            print("Listo en", ctx.run)
    except PortError as e:
        print("error:", e)
        return 1
    return 0
