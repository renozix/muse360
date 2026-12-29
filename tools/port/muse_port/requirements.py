"""Lo que hace falta en el equipo para construir el port. Lo que solo usa un paso lo comprueba su doctor."""
import importlib
import shutil
import sys

from .errors import PortError
from .steps import ORDER

WINDOWS_SPACE, LINUX_SPACE = 8e9, 3e9               # lo que ocupa todo, con margen


def python(ctx):
    version = "%d.%d.%d" % sys.version_info[:3]
    if sys.version_info < (3, 11) or sys.maxsize < 2 ** 32:
        return False, "este es %s; hace falta Python 3.11 o posterior, de 64 bits" % version
    return True, version


def system(ctx):
    return sys.platform == "win32", "Windows" if sys.platform == "win32" else "la conversión usa programas de Unity para Windows"


def unity(ctx):
    tools = ctx.unity / "il2cpp" / "build" / "deploy" / "net471"
    missing = [n for n in ("il2cpp.exe", "UnityLinker.exe") if not (tools / n).is_file()]
    return not missing, "falta %s en %s: instala el módulo Windows Build Support (IL2CPP)" % (", ".join(missing), tools) if missing else str(ctx.unity)


def windows_space(ctx):
    free = shutil.disk_usage(next(p for p in (ctx.work, *ctx.work.parents) if p.is_dir())).free
    ok = free >= WINDOWS_SPACE or (ctx.run / "default.xex").exists()
    return ok, "%.0f GB libres%s" % (free / 1e9, "" if ok else "; hacen falta %.0f, o indica otro disco en MUSE_WORK" % (WINDOWS_SPACE / 1e9))


def linux(ctx):
    """Las dos comprobaciones de Linux juntas: arrancar la distribución tarda."""
    title, space = "Linux (WSL)", "Espacio en Linux"
    try:
        out = ctx.script(ctx.tools / "build" / "check.sh", check=False).strip().splitlines()
    except (PortError, OSError) as e:
        return [(title, False, "%s\nInstala WSL con wsl --install Debian, o indica la distribución en MUSE_WSL" % e)]
    if len(out) < 2 or out[-2] != "listo":
        which = "la distribución " + ctx.env["MUSE_WSL"] if ctx.env.get("MUSE_WSL") else "la distribución predeterminada de WSL"
        return [(title, False, "%s no sirve (%s). Indica la buena en MUSE_WSL; wsl -l las enumera" % (which, " ".join(out[-1:]) or "no responde"))]
    free = int(out[-1]) * 1024
    ok = free >= LINUX_SPACE or (ctx.run / "default.xex").exists()
    return [(title, True, ctx.linux["MUSE_LINUX_WORK"]), (space, ok, "%.0f GB libres%s" % (free / 1e9, "" if ok else "; hacen falta %.0f" % (LINUX_SPACE / 1e9)))]


def guarded(title, test, ctx):
    try:
        return (title, *test(ctx))
    except (PortError, OSError) as e:
        return title, False, str(e)


def check(ctx):
    """[(nombre, bien, detalle)] de todo lo que hace falta."""
    out = [guarded("Python", python, ctx), guarded("Windows", system, ctx), guarded("Unity", unity, ctx), guarded("Espacio en Windows", windows_space, ctx), *linux(ctx)]
    for name in ORDER:
        try:
            test = getattr(importlib.import_module("muse_port.steps." + name), "doctor", None)
            out += test(ctx) if test else []
        except ImportError as e:
            out.append(("Paso " + name, False, "falta un paquete de Python (%s): python -m pip install -r tools/port/requirements.txt" % e.name))
        except (PortError, OSError) as e:
            out.append(("Paso " + name, False, str(e)))
    return out
