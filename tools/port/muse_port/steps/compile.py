"""Compila para la consola el C++ generado del juego. Un archivo solo se repite si cambia algo de lo que entra en él."""
import hashlib
import json
import re
import threading

from .. import stamps
from ..errors import need

TITLE = "compila el código del juego (de 5 a 40 minutos la primera vez)"
NEEDS = ["convert", "runtime"]
DEFINITION = re.compile(r"^// \S+ (\S+?)::[^\n]*\nIL2CPP_EXTERN_C IL2CPP_METHOD_ATTR [^\n;]*\n\{", re.M)
INCLUDE = re.compile(rb'^\s*#\s*include\s*"([^"]+)"', re.M)


def script(ctx):
    return ctx.tools / "build" / "compile.sh"


def common(ctx):
    """Lo que cambia todos los objetos."""
    here = ctx.tools / "runtime"
    return [script(ctx), here / "cc.sh", here / "dot64.sed", here / "flags.sh", here / "flags" / "generated.flags", here / "include"]


def own_folders(ctx):
    """Donde están los encabezados que los cambios añaden al C++ generado."""
    return [ctx.game_code, ctx.game_port / "hooks", ctx.names]


def sources(ctx):
    own = {p.resolve() for folder in own_folders(ctx)[:2] for p in folder.glob("*.h")}
    for path in list(own):
        included(path.read_bytes(), own_folders(ctx), own)      # y lo que incluyen de otras carpetas, como engine/
    return [*common(ctx), *sorted(own), json.dumps(ctx.settings["compile"], sort_keys=True)]


def outputs(ctx):
    return [ctx.temp / "compile" / "files.txt"]


def owner(name, assemblies):
    """Ensamblado del que sale un archivo: il2cpp los llama Nombre.cpp, Nombre1.cpp, Nombre2.cpp... y Nombre_CodeGen.c."""
    stem = name.rsplit(".", 1)[0].removesuffix("_CodeGen")
    fits = [a for a in assemblies if stem == a or stem.startswith(a) and stem[len(a):].isdigit()]
    return max(fits, key=len, default=stem.rstrip("0123456789"))


def level(name, text, assemblies, rules):
    """-O2 para lo que corre en cada fotograma y -Os para lo demás: entero con -O2, el programa no deja memoria para los datos."""
    if name.endswith(".c"):
        return "-Os"
    who = owner(name, assemblies)
    if who == "Generics":          # copias de clases genéricas para cada tipo: mezclan ensamblados y se eligen por la clase
        fast = any(t.startswith(tuple(rules["fast_generics"])) for t in DEFINITION.findall(text()))
    else:
        fast = who in rules["fast"]
    return "-O2" if fast else "-Os"


def included(data, folders, seen):
    """Huellas de los encabezados nuestros que incluye un archivo, también a través de otros."""
    out = []
    for name in INCLUDE.findall(data):
        for path in ((f / name.decode("utf-8", "replace")).resolve() for f in folders):
            if path.is_file() and path not in seen:
                seen.add(path)
                inner = path.read_bytes().replace(b"\r\n", b"\n")
                out += [hashlib.sha256(inner).hexdigest(), *included(inner, [path.parent, *folders], seen)]
                break
    return out


def headers(folder):
    h = hashlib.sha256()
    for path in sorted(p for p in folder.rglob("*") if p.suffix in (".h", ".inc", ".inl")):
        h.update(path.relative_to(folder).as_posix().encode() + b"\0" + hashlib.sha256(path.read_bytes()).digest())
    return h.hexdigest()


def plan(ctx):
    """[(tamaño, huella, archivo, optimización)] de todo lo que hay que compilar."""
    files = sorted(p for p in ctx.cpp.iterdir() if p.suffix in (".cpp", ".c"))
    assemblies = {p.stem.removesuffix("_CodeGen") for p in files if p.stem.endswith("_CodeGen")}
    need(files and assemblies, "falta el C++ convertido: corre antes el paso convert")
    unknown = [a for a in ctx.settings["compile"]["fast"] if a not in assemblies and a != "GenericMethods"]
    need(not unknown, "el C++ no tiene ensamblados que se esperaban:", ", ".join(unknown), "\n¿Es otra versión del juego?")
    base, out = stamps.digest(ctx, common(ctx)) + headers(ctx.runtime / "src"), []
    for path in files:
        data = path.read_bytes()
        option = level(path.name, lambda: data.decode("utf-8", "replace").replace("\r\n", "\n"), assemblies, ctx.settings["compile"])
        parts = [base, option, hashlib.sha256(data).hexdigest(), *included(data, own_folders(ctx), set())]
        out.append((len(data), hashlib.sha256("\n".join(parts).encode()).hexdigest(), path.name, option))
    return sorted(out, reverse=True)           # los grandes primero: así no queda uno solo al final


def watch(ctx, stop, every=60):
    """Dice cada minuto por dónde va."""
    log = ctx.logs / "compile.txt"
    while not stop.wait(every):
        lines = log.read_text(encoding="utf-8", errors="replace").splitlines() if log.is_file() else []
        total = next((l.split()[-1] for l in lines if l.startswith("por compilar: ")), None)
        if total:
            ctx.log("%d de %s" % (sum(l.startswith(("hecho ", "FALLO ")) for l in lines), total))


def run(ctx):
    todo, folder = plan(ctx), ctx.temp / "compile"
    folder.mkdir(parents=True, exist_ok=True)
    stop = threading.Event()
    thread = threading.Thread(target=watch, args=(ctx, stop), daemon=True)
    (ctx.logs / "compile.txt").unlink(missing_ok=True)
    pending = folder / "pending.txt"
    pending.write_text("".join("%s\t%s\t%s\n" % t[1:] for t in todo), encoding="utf-8", newline="\n")
    thread.start()
    try:
        out = ctx.script(script(ctx), pending, log="compile",
                         env={"CPP": ctx.cpp, "SOURCE": ctx.runtime / "src", "GAME_CODE": ctx.game_code, "HOOKS": ctx.game_port / "hooks", "NAMES": ctx.names})
    finally:
        stop.set()
        thread.join()
    pending.replace(folder / "files.txt")
    ctx.log(out.strip().splitlines()[-1], "(%d con -O2)" % sum(t[3] == "-O2" for t in todo))
