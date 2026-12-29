"""Compila el motor (engine/), el programa de este juego (games/<juego>/) y lo generado que une los dos con el C# convertido."""
from ..errors import need

TITLE = "compila el motor"
NEEDS = ["boundary", "shaders", "runtime"]


def script(ctx):
    return ctx.tools / "build" / "engine.sh"


def sources(ctx):
    pieces = [p for p in sorted(ctx.engine.iterdir()) if p.is_dir() and any(p.glob("*.[ch]*"))] if ctx.engine.is_dir() else []
    return [script(ctx), script(ctx).with_name("engine.mk"), *pieces, *sorted(ctx.game_code.glob("*.cpp")), *sorted(ctx.game_code.glob("*.h"))]


def outputs(ctx):
    return [ctx.logs / "engine.txt"]


def run(ctx):
    need((ctx.engine / "include" / "muse_game.h").is_file(), "falta engine/, el motor: descarga el repositorio completo")
    out = ctx.script(script(ctx), log="engine", env={"ENGINE": ctx.engine, "GAME_CODE": ctx.game_code, "GEN": ctx.gen, "SOURCE": ctx.runtime / "src"})
    warnings = [line for line in out.splitlines() if "warning" in line]
    ctx.log(out.strip().splitlines()[-1], *(["; avisos en logs/engine.txt: %d" % len(warnings)] if warnings else []))


def doctor(ctx):
    ok = (ctx.engine / "include" / "muse_game.h").is_file()
    return [("Motor (carpeta engine)", ok, "presente" if ok else "descarga el repositorio completo")]
