"""Junta los ensamblados que entran a la conversión y les quita lo que nadie usa, con el UnityLinker de la instalación de Unity."""
import shutil

from .. import managed
from ..errors import need

TITLE = "recorta el código C# del juego"
NEEDS = ["copy", "content"]


def folders(ctx):
    """Bibliotecas de .NET para compilar por adelantado y la variante de UnityEngine para il2cpp."""
    aot = ctx.unity / "MonoBleedingEdge" / "lib" / "mono" / "unityaot"
    return aot, aot / "Facades", ctx.unity / "PlaybackEngines" / "windowsstandalonesupport" / "Variations" / "il2cpp" / "Managed"


def linker(ctx):
    return ctx.unity / "il2cpp" / "build" / "deploy" / "net471" / "UnityLinker.exe"


def descriptors(ctx):
    return ctx.unity / "il2cpp" / "LinkerDescriptors" / "Default"


def lists(ctx):
    """Lo que hay que conservar aunque nadie lo llame desde C#. Lo que solo llama el motor se averigua en run."""
    return [ctx.game_port / "preserve.xml",                                 # lo que el juego crea por nombre
            ctx.streaming / "aa" / "AddressablesLink" / "link.xml"]         # lo que se crea desde el catálogo de datos


def sources(ctx):
    return [ctx.game_data / "Managed", ctx.tools / "managed" / "boundary", ctx.tools / "muse_port" / "managed.py", linker(ctx), descriptors(ctx), *folders(ctx), *lists(ctx),
            "trim_unlisted %s" % ctx.settings.get("trim_unlisted")]


def outputs(ctx):
    return [ctx.linked / "mscorlib.dll", ctx.linked / "Assembly-CSharp.dll"]


def doctor(ctx):
    missing = [str(p) for p in (linker(ctx), linker(ctx).with_name("il2cpp.exe"), descriptors(ctx), *folders(ctx)) if not p.exists()]
    return [("Conversor de C# a C++ de Unity", not missing, "falta " + ", ".join(missing) if missing else str(linker(ctx).parent))]


def libraries(folder):
    return {p.name.lower(): p for p in folder.glob("*.dll")}


def choose(game, aot, facades, engine):
    """(todos los ensamblados que entran, los que son del juego). Los de .NET y UnityEngine de la copia son los del reproductor con Mono y
    se cambian por los de il2cpp; de UnityEngine, solo los módulos que el juego trae."""
    system = {**aot, **facades}
    own = {n: p for n, p in game.items() if n not in system and n not in engine}
    return {**own, **{n: engine[n] for n in game if n in engine and n not in system}, **system}, sorted(own.values(), key=lambda p: p.name.lower())


def whole(ctx, name):
    """Si se conserva lo público de un ensamblado del juego. Con trim_unlisted en game.json, solo el de los que nombra preserve.xml y los dos
    de Sirenix: los demás quedan en lo que alguien use."""
    return not ctx.settings.get("trim_unlisted") or name in ("Sirenix.Serialization", "Sirenix.Utilities") or '<assembly fullname="%s" preserve="all"/>' % name in (ctx.game_port / "preserve.xml").read_text(encoding="utf-8")


def trim(ctx, own, keep):
    """Una pasada de UnityLinker sobre ctx.input. own son los ensamblados del juego y keep, las listas de lo que se conserva."""
    temp = ctx.temp / "link"
    for folder in (ctx.linked, temp):
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
    ctx.call([linker(ctx), "--out=%s" % ctx.linked, "--search-directory=%s" % ctx.input, "--dotnetruntime=il2cpp", "--dotnetprofile=unityaot",
              "--platform=WindowsDesktop", "--architecture=x64", "--use-editor-options", "--rule-set=Conservative", "--disable-engine-module-support",
              "--descriptor-directory=%s" % descriptors(ctx), *("--include-link-xml=%s" % p for p in keep),
              *("--include-public-assembly=%s" % (ctx.input / p.name) for p in own if whole(ctx, p.stem))], log="link", env={"TEMP": temp, "TMP": temp})
    shutil.rmtree(temp, ignore_errors=True)


def run(ctx):
    for path in (linker(ctx), descriptors(ctx), *folders(ctx)):
        need(path.exists(), "a la instalación de Unity le falta", path, "\nInstala el módulo Windows Build Support (IL2CPP) de esa versión")
    for path in lists(ctx):
        need(path.is_file(), "falta", path, "\nSi está en la carpeta de trabajo, lo deja el paso content; si no, el repositorio está incompleto")
    everything, own = choose(*map(libraries, (ctx.game_data / "Managed", *folders(ctx))))
    need(own, "no hay ensamblados del juego en", ctx.game_data / "Managed")
    shutil.rmtree(ctx.input, ignore_errors=True)
    ctx.input.mkdir(parents=True)
    for path in everything.values():
        shutil.copyfile(path, ctx.input / path.name)
    # El recorte no ve lo que solo llama el motor y lo quita. La primera pasada dice qué es y la segunda lo conserva.
    calls = ctx.temp / "engine_calls"
    calls.mkdir(parents=True, exist_ok=True)
    trim(ctx, own, lists(ctx))
    managed.run(ctx, "boundary", ctx.linked, ctx.input, calls, calls / "engine_calls.xml")
    trim(ctx, own, [calls / "engine_calls.xml", *lists(ctx)])
    ctx.log("%d ensamblados, %d del juego; quedan %d" % (len(everything), len(own), len(list(ctx.linked.glob("*.dll")))))
