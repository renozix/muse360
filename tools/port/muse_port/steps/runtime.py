"""La biblioteca de ejecución de il2cpp: se copia de Unity, se le aplican los cambios de tools/port/runtime/edits y se compila."""
import shutil

from .. import edits
from ..errors import need

TITLE = "libil2cpp y su recolector para la consola"
NEEDS = []
FOLDERS = ["libil2cpp", "external/bdwgc", "external/google", "external/xamarin-android", "external/xxHash", "external/zlib"]


def here(ctx):
    return ctx.tools / "runtime"


def sources(ctx):
    linux = [ctx.env.get(n, "") for n in ("MUSE_WSL", "MUSE_LINUX_WORK", "XSDK_ROOT", "XSDK_TOOLCHAIN")]
    return [here(ctx), ctx.tools / "muse_port" / "edits.py", *(ctx.unity / "il2cpp" / f for f in FOLDERS), *linux, ctx.toolchain]


def outputs(ctx):
    return [ctx.runtime / "src" / "libil2cpp", ctx.runtime / "objects.rsp"]


def sync(origin, target, changed):
    """Deja en target las carpetas de FOLDERS con los cambios puestos. Solo escribe lo que no es ya igual: así no se recompila de más."""
    wanted, written = set(), 0
    for folder in FOLDERS:
        need((origin / folder).is_dir(), "falta", origin / folder, "en la instalación de Unity")
        for path in (origin / folder).rglob("*"):
            if path.is_file():
                name = path.relative_to(origin).as_posix()
                data = changed[name][1].encode("utf-8") if name in changed else path.read_bytes()
                place = target / name
                wanted.add(name)
                if not place.is_file() or place.read_bytes() != data:
                    place.parent.mkdir(parents=True, exist_ok=True)
                    place.write_bytes(data)
                    written += 1
    for path in list(target.rglob("*")):
        if path.is_file() and path.relative_to(target).as_posix() not in wanted:
            path.unlink()
    return written


def run(ctx):
    origin, target = ctx.unity / "il2cpp", ctx.runtime / "src"
    # Los cambios se calculan sobre los archivos de Unity, que no se tocan: por eso no hace falta guardar los originales.
    changed = edits.plan(origin, edits.load(here(ctx) / "edits"))
    ctx.log("%d archivos con cambios, %d escritos" % (len(changed), sync(origin, target, changed)))
    ctx.log(ctx.script(here(ctx) / "build.sh", target, ctx.runtime / "objects.rsp").strip().replace("\n", "\n    "))


def doctor(ctx):
    out = ctx.script(here(ctx) / "check.sh", check=False).strip().splitlines()
    return [(name, state == "1", detail) for name, state, detail in (line.split("|", 2) for line in out if line.count("|") >= 2)]
