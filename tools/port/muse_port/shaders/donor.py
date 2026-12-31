"""Programas de Direct3D 11 para los Shader de una copia de macOS, que solo los trae de Metal.

Salen del mismo Shader de una copia de Windows: la de MUSE_GAME_WINDOWS o, si no se indica, la que Steam tiene instalada. Dos Shader son
el mismo si coincide su descripción entera (nombre, propiedades, subsombreadores, pases, estado y palabras clave de cada variante) y, en
cada variante que tiene programa de Metal, los nombres de las constantes y de las texturas que lee. Lo que no coincide es un error.

Steam puede cambiar la copia instalada por otra versión. Para no depender de ella se guarda lo que se usa en una carpeta, que también
vale para MUSE_GAME_WINDOWS:

    PYTHONPATH=tools/port python -m muse_port.shaders.donor <carpeta>

La carpeta lleva shaders.json, con las descripciones, y dxbc/, con un archivo por programa. Son del juego: no se comparten.
"""
import hashlib
import json
import sys
from pathlib import Path

from ..context import Context, steam_libraries
from ..data.unity import engine_version
from ..errors import PortError, need
from . import extract, pack

SAVED, FORMAT = "shaders.json", 1
WINDOWS = (5, 19)                          # BuildTarget de Windows, de 32 y de 64 bits
# Shader que Unity solo pone en macOS: el que pasa los fotogramas de vídeo del sistema a una textura.
ONLY_MACOS = {"Hidden/VideoDecodeOSX"}


# ---- La copia de Windows
def needed(ctx):
    return ctx.settings["data_platform"] not in WINDOWS


def place(ctx):
    """La carpeta de donde salen los programas: una guardada, o la *_Data de una copia de Windows. Solo lectura."""
    given = ctx.env.get("MUSE_GAME_WINDOWS")
    if given and (Path(given) / SAVED).is_file():
        return Path(given)
    steam_libraries()                      # deja a mano el paquete del conversor
    from muse_convert import errors, locate
    try:
        return locate.find_game(given or None, use_env=False).data_dir
    except errors.InstallNotFound as e:
        raise PortError("no encuentro la copia de Windows de donde salen los programas de los sombreadores; indica su carpeta en MUSE_GAME_WINDOWS (%s)" % e)


def load(ctx):
    """({sha1: sombreador}, {sha: DXBC}) de la copia de Windows."""
    source, want = place(ctx), ctx.settings["unity_data"]
    ctx.log("los programas de Direct3D 11 salen de", source)
    if not (source / SAVED).is_file():
        unity = engine_version(source / "globalgamemanagers")
        need(unity == want, "la copia de Windows es de Unity", unity, "y la del juego, de", want)
        shaders, codes, foreign, _ = extract.folder(ctx, source)
        need(not foreign, "la copia de Windows tiene sombreadores sin programas de Direct3D 11")
        return shaders, codes
    saved = json.loads((source / SAVED).read_text(encoding="utf-8"))
    need(saved.get("format") == FORMAT, source / SAVED, "es de otra versión de esta herramienta: vuelve a guardarla")
    need(saved["unity"] == want, "los sombreadores guardados son de Unity", saved["unity"], "y los del juego, de", want)
    codes = {}
    for sha in {one["sha"] for shader in saved["shaders"].values() for sub in shader["subs"] for p in sub["passes"] for one in p["programs"]}:
        path = source / "dxbc" / (sha + ".dxbc")
        need(path.is_file(), "falta", path)
        codes[sha] = path.read_bytes()
        need(hashlib.sha1(codes[sha]).hexdigest()[:12] == sha, path, "está dañado")
    return saved["shaders"], codes


def save(ctx, folder):
    """Guarda en folder los programas de la copia de Windows con su descripción."""
    shaders, codes = load(ctx)
    (folder / "dxbc").mkdir(parents=True, exist_ok=True)
    for sha, code in codes.items():
        (folder / "dxbc" / (sha + ".dxbc")).write_bytes(code)
    text = json.dumps({"format": FORMAT, "unity": ctx.settings["unity_data"], "shaders": shaders}, ensure_ascii=False, separators=(",", ":"))
    (folder / SAVED).write_text(text, encoding="utf-8")            # al final: sin él la carpeta no vale
    ctx.log("%d sombreadores y %d programas en %s" % (len(shaders), len(codes), folder))


# ---- Casar los sombreadores
def words(one):
    return tuple(sorted(one["keywords"]))


def description(shader):
    """Lo que tienen que tener igual los dos, por partes y en texto."""
    parts = {"propiedades": shader["props"], "sombreador de reserva": shader["fallback"], "subsombreadores": [[sub["tags"], sub["lod"], len(sub["passes"])] for sub in shader["subs"]]}
    for i, sub in enumerate(shader["subs"]):
        for j, p in enumerate(sub["passes"]):
            parts["pase %d.%d" % (i, j)] = {k: v for k, v in p.items() if k != "programs"}
            for stage in ("vertex", "pixel"):
                parts["variantes de %s del pase %d.%d" % (stage, i, j)] = sorted({words(one) for one in p["programs"] if one["stage"] == stage})
    return {k: json.dumps(v, sort_keys=True) for k, v in parts.items()}


def reads(one):
    """Las constantes y texturas de una variante. Metal no apunta las texturas de varias muestras."""
    names = {(p["name"], p.get("m_RowCount"), p.get("m_Dim"), p["m_ArraySize"]) for b in one["buffers"] for p in b["m_VectorParams"] + b["m_MatrixParams"]}
    return names, {(x["name"], x["m_Dim"]) for x in one["textures"] if not x["m_MultiSampled"]}


def by_variant(shader, only=lambda one: True):
    return {(i, j, one["stage"], words(one)): one for i, sub in enumerate(shader["subs"]) for j, p in enumerate(sub["passes"]) for one in p["programs"] if only(one)}


def metal(shader):
    """Las variantes con programa de Metal que la consola puede dibujar. Las de estéreo son distintas en cada sistema y no se usan."""
    return by_variant(shader, lambda one: one["metal"] and not pack.SKIPPED_KEYWORDS & set(one["keywords"]))


def difference(shader, donor):
    """En qué no coinciden, o None."""
    a, b = description(shader), description(donor)
    for part in sorted(set(a) | set(b)):
        if a.get(part) != b.get(part):
            return part
    others = by_variant(donor)
    for key, one in metal(shader).items():
        if reads(one) != reads(others[key]):
            return "constantes o texturas de la variante %s" % (key,)
    return None


def shas(shader):
    return [[[(one["stage"], one["sha"], one["keywords"]) for one in p["programs"]] for p in sub["passes"]] for sub in shader["subs"]]


def match(shader, donors):
    """El Shader de Windows que es el mismo que este, de los que comparten su nombre."""
    why, good = [], []
    for other in donors:
        reason = difference(shader, other)
        if reason:
            why.append(reason)
        else:
            good.append(other)
    need(good, "el sombreador", shader["name"], "de la copia de Windows no es el de esta versión: cambia", " / ".join(why))
    need(all(shas(other) == shas(good[0]) for other in good), "hay dos sombreadores", shader["name"], "iguales con programas distintos en la copia de Windows")
    return good[0]


def fill(ctx, shaders, codes, foreign):
    """Pone los programas de Windows en los sombreadores de foreign. Devuelve los nombres de los que se quedan sin ellos."""
    others, programs = load(ctx)
    named, empty, compared = {}, [], 0
    for other in others.values():
        named.setdefault(other["name"], []).append(other)
    lost = sorted({shaders[digest]["name"] for digest in foreign} - set(named) - ONLY_MACOS)
    need(not lost, "la copia de Windows no tiene estos sombreadores:", ", ".join(lost))
    for digest in sorted(foreign):
        shader = shaders[digest]
        other = match(shader, named[shader["name"]]) if shader["name"] in named else None
        compared += len(metal(shader)) if other else 0
        if other is None:
            empty.append(shader["name"])
        for i, sub in enumerate(shader["subs"]):
            for j, p in enumerate(sub["passes"]):
                p["programs"] = other["subs"][i]["passes"][j]["programs"] if other else []
                codes.update((one["sha"], programs[one["sha"]]) for one in p["programs"])
    ctx.log("%d sombreadores casados con los de Windows; %d variantes leen las mismas constantes y texturas. Sin equivalente: %s"
            % (len(foreign) - len(empty), compared, ", ".join(empty) or "ninguno"))
    return empty


if __name__ == "__main__":
    try:
        need(len(sys.argv) == 2, "uso: python -m muse_port.shaders.donor <carpeta>")
        save(Context(), Path(sys.argv[1]))
    except PortError as e:
        sys.exit("error: %s" % e)
