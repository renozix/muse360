"""Comprueba que la copia del juego es la de la versión elegida, entera, y que Steam tiene el juego instalado en este equipo."""
import json

from ..context import steam_libraries
from ..errors import PortError, need

TITLE = "comprobar tu copia del juego"
NEEDS = []
HOW = "docs/PORT_BUILD.md explica cómo descargarla"


def check_steam(ctx):
    """La consola no puede preguntar a Steam, así que la copia se comprueba aquí, al convertir."""
    steam_libraries()                                       # deja a mano el paquete del conversor
    from muse_convert import errors, locate
    need(ctx.settings["steam"]["app"] == locate.APP_ID, "la comprobación de Steam es de otro juego")
    try:
        locate.require_steam_copy()
    except errors.InstallNotFound as e:
        raise PortError(str(e))


def check(ctx):
    """Mira la copia del juego sin escribir en ella. Devuelve lo que se guarda en copy.json."""
    from ..data.unity import engine_version
    want, data = ctx.settings["copy"], ctx.game_data
    found = data / "globalgamemanagers"
    need(found.is_file(), "a la copia le falta globalgamemanagers;", HOW)
    version = engine_version(found)
    need(version == ctx.settings["unity_data"], "la copia es de Unity", version, "y tiene que ser de", ctx.settings["unity_data"] + ": es otra versión del juego;", HOW)
    need(not (ctx.game / "GameAssembly.dll").exists(), "la copia es una compilación IL2CPP y tiene que ser la de Mono;", HOW)
    need((data / "Managed" / "Assembly-CSharp.dll").is_file(), "a la copia le falta Managed/Assembly-CSharp.dll;", HOW)
    sizes = [p.stat().st_size for p in ctx.game.rglob("*") if p.is_file()]
    have = {"files": len(sizes), "bytes": sum(sizes)}
    need(have == want, "la copia tiene %d archivos y %d bytes, y tiene que tener %d y %d. Está a medias o alguien la cambió: bórrala y vuelve a descargarla;"
         % (have["files"], have["bytes"], want["files"], want["bytes"]), HOW)
    return {"unity": version, **have}


def sources(ctx):
    try:
        check_steam(ctx)
        steam = "instalado"
    except PortError as e:
        steam = str(e)
    return [steam, json.dumps([ctx.settings[k] for k in ("steam", "unity_data", "copy")]), ctx.game]


def outputs(ctx):
    return [ctx.work / "copy.json"]


def run(ctx):
    check_steam(ctx)
    result = check(ctx)
    ctx.work.mkdir(parents=True, exist_ok=True)
    (ctx.work / "copy.json").write_text(json.dumps(result, indent=1) + "\n", encoding="utf-8")


def doctor(ctx):
    out = []
    for title, test in (("Juego instalado en Steam", lambda: check_steam(ctx) or "instalado"),
                        ("Copia de la versión " + ctx.version, lambda: "%(files)d archivos" % check(ctx))):
        try:
            out.append((title, True, test()))
        except PortError as e:
            out.append((title, False, str(e)))
    return out
