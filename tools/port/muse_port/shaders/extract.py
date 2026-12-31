"""Lee los Shader de la copia del juego: lo que hace falta de cada uno y sus programas de Direct3D 11.

De cada Shader sale un dict que solo tiene datos sencillos:
    name, fallback, props    como los guarda Unity
    bytes                    el primer tamaño que guarda de sus bloques de programas; con el nombre, es como el motor lo reconoce
    subs                     [{tags, lod, passes}], y cada pase es {type, use, grab, tags, state, programs}
    programs                 [{stage, sha, keywords, textures, buffers, bindings}]; sha nombra al programa

Los datos de macOS no traen programas de Direct3D 11. Ahí sha es None, las tablas son las del programa de Metal, y donor pone después
los programas del mismo Shader de la copia de Windows.
"""
import hashlib
import multiprocessing
import struct

from ..data.unity import DEFAULT_RESOURCES
from ..errors import PortError, need

D3D11 = 4                       # ShaderCompilerPlatform
D3D11_PROGRAMS = range(15, 23)  # ShaderGpuProgramType: de Direct3D 11, vértices, píxeles, geometría y teselación
METAL_PROGRAMS = range(23, 25)  # de Metal, vértices y píxeles
STATE = ("zClip", "zTest", "zWrite", "culling", "offsetFactor", "offsetUnits", "alphaToMask", "stencilReadMask", "stencilWriteMask", "stencilRef")
STENCIL = ("stencilOp", "stencilOpFront", "stencilOpBack")
NOT_ASSETS = (".resS", ".resource", ".json", ".hash", ".info", ".config", ".xml", ".txt")


def asset_files(data):
    """Los archivos de la carpeta *_Data que pueden tener objetos de Unity, de mayor a menor."""
    out = []
    for path in data.rglob("*"):
        if path.is_file() and path.suffix not in NOT_ASSETS and not path.relative_to(data).parts[0].startswith(("Managed", "Plugins")):
            out.append((path.stat().st_size, str(path)))
    beside = data.parent / DEFAULT_RESOURCES                # en macOS van junto a la carpeta de datos
    if not (data / "Resources" / DEFAULT_RESOURCES).is_file() and beside.is_file():
        out.append((beside.stat().st_size, str(beside)))
    return [path for _, path in sorted(out, reverse=True)]


# ---- El bloque comprimido de programas
def program_blob(tree):
    """Los programas de Direct3D 11 de un Shader."""
    import lz4.block
    k, data, segments = tree["platforms"].index(D3D11), bytes(tree["compressedBlob"]), []
    places = [tree[name][k] for name in ("offsets", "compressedLengths", "decompressedLengths")]
    for at, packed, size in zip(*(x if isinstance(x, list) else [x] for x in places)):
        segments.append(lz4.block.decompress(data[at:at + packed], uncompressed_size=size))
    entries = []
    for i in range(struct.unpack_from("<i", segments[0])[0]):
        at, size, segment = struct.unpack_from("<iii", segments[0], 4 + 12 * i)
        entries.append(segments[segment][at:at + size])
    return entries


def block_size(tree):
    """El primer tamaño que no es cero de decompressedLengths, que es lo que mira el motor (read_shader, engine/render/material.cpp)."""
    sizes = [n for x in tree["decompressedLengths"] for n in (x if isinstance(x, list) else [x])]
    return next((n for n in sizes if n), 0)


def program_code(entry):
    """El DXBC de una entrada del bloque: detrás de la versión, el tipo, cuatro contadores y dos listas de palabras clave."""
    at = 24
    for _ in range(2):
        count = struct.unpack_from("<i", entry, at)[0]
        at += 4
        for _ in range(count):
            at = at + 4 + struct.unpack_from("<i", entry, at)[0] + 3 & ~3
    size = struct.unpack_from("<i", entry, at)[0]
    code = entry[at + 4:at + 4 + size]
    start = code.find(b"DXBC")
    return code[start:] if start >= 0 else None


# ---- El Shader
def value(v):
    """Un valor del estado: un número o el nombre de la propiedad del material que lo da."""
    return {"value": v["val"], "name": None if v["name"] in ("<noninit>", "") else v["name"]}


def state(s):
    out = {"name": s["m_Name"], "tags": s["m_Tags"]["tags"], "blend": {k: value(v) for k, v in s["rtBlend0"].items()}}
    out.update((k, value(s[k])) for k in STATE)
    out.update((k, {name: value(v) for name, v in s[k].items()}) for k in STENCIL)
    return out


def named(x, names):
    """Cambia cada m_NameIndex por name, con la tabla del pase."""
    if isinstance(x, dict):
        return {"name" if k == "m_NameIndex" else k: names.get(v) if k == "m_NameIndex" else named(v, names) for k, v in x.items()}
    return [named(v, names) for v in x] if isinstance(x, list) else x


def describe(tree):
    """(dict del Shader, {sha: DXBC}) a partir del objeto de Unity. Sin Direct3D 11, None en lugar de los programas."""
    form, codes, own = tree["m_ParsedForm"], {}, D3D11 in tree["platforms"]
    entries = program_blob(tree) if own else []
    shader = {"name": form["m_Name"], "fallback": form["m_FallbackName"], "props": form["m_PropInfo"]["m_Props"], "bytes": block_size(tree), "subs": []}
    for sub in form["m_SubShaders"]:
        passes = []
        for p in sub["m_Passes"]:
            names = {index: name for name, index in p["m_NameIndices"]}
            programs = []
            for stage in ("vertex", "pixel"):
                for one in p["progVertex" if stage == "vertex" else "progFragment"]["m_SubPrograms"]:
                    sha = None
                    if own:
                        code = program_code(entries[one["m_BlobIndex"]]) if one["m_GpuProgramType"] in D3D11_PROGRAMS else None
                        if code is None:
                            continue
                        sha = hashlib.sha1(code).hexdigest()[:12]
                        codes[sha] = code
                    program = {"stage": stage, "sha": sha, "keywords": [names[k] for k in one["m_GlobalKeywordIndices"] + one["m_LocalKeywordIndices"]],
                               "textures": named(one["m_TextureParams"], names), "buffers": named(one["m_ConstantBuffers"], names),
                               "bindings": named(one["m_ConstantBufferBindings"], names)}
                    if not own:
                        program["metal"] = one["m_GpuProgramType"] in METAL_PROGRAMS
                    programs.append(program)
            passes.append({"type": p["m_Type"], "use": p["m_UseName"], "grab": p["m_TextureName"], "tags": p["m_Tags"]["tags"],
                           "state": state(p["m_State"]) if p["m_Type"] == 0 else None, "programs": programs})
        shader["subs"].append({"tags": sub["m_Tags"]["tags"], "lod": sub["m_LOD"], "passes": passes})
    return shader, codes if own else None


# ---- Todo el juego
SEEN = set()   # lo que ya leyó este proceso


def scan(path):
    """(archivo, [(sha1 del objeto, sombreador y programas)], palabras clave de sus materiales).

    El sombreador va solo la primera vez que lo ve este proceso. Si el archivo no se puede leer, en lugar de la lista va el motivo."""
    import UnityPy
    out, words = [], set()
    try:
        for o in UnityPy.load(path).objects:
            if o.type.name == "Shader":
                digest = hashlib.sha1(o.get_raw_data()).hexdigest()
                out.append((digest, None if digest in SEEN else describe(o.read_typetree())))
                SEEN.add(digest)
            elif o.type.name == "Material":
                words.update(o.read_typetree()["m_ShaderKeywords"].split())
    except Exception as e:   # UnityPy lanza de todo ante un archivo que no entiende
        return path, "%s: %s" % (type(e).__name__, e), words
    return path, out, words


def folder(ctx, data):
    """({sha1: sombreador}, {sha: DXBC}, huellas de los que no traen Direct3D 11, palabras de los materiales) de una carpeta *_Data.

    Por orden de sha1, para que el resultado no dependa del orden de lectura."""
    try:
        import lz4.block  # noqa: F401
        import UnityPy  # noqa: F401
    except ImportError as e:
        raise PortError("falta un paquete de Python (%s): python -m pip install -r tools/port/requirements.txt" % e.name)
    files, shaders, codes, foreign, words = asset_files(data), {}, {}, set(), set()
    ctx.log("se buscan sombreadores en %d archivos" % len(files))
    with multiprocessing.get_context("spawn").Pool(max(1, min(ctx.jobs, 4))) as pool:
        for path, found, used in pool.imap_unordered(scan, files):
            need(not isinstance(found, str), "no se pudo leer", path, "(%s)" % found)
            words |= used
            for digest, described in found:
                if described:
                    shaders[digest] = described[0]
                    if described[1] is None:
                        foreign.add(digest)
                    else:
                        codes.update(described[1])
    need(shaders, "no hay sombreadores en", data)
    return dict(sorted(shaders.items())), codes, foreign, words


def extract(ctx):
    """({sha1: sombreador}, {sha: DXBC}, palabras de los materiales, nombres de los que se quedan sin programas)."""
    from . import donor
    shaders, codes, foreign, words = folder(ctx, ctx.game_data)
    empty = donor.fill(ctx, shaders, codes, foreign) if foreign else []
    need(codes, "la copia del juego no tiene sombreadores de Direct3D 11. ¿Es la versión de Windows?")
    known = {}
    for shader in shaders.values():
        same = known.setdefault((shader["name"], shader["bytes"]), shader)
        need(same["subs"] == shader["subs"], "el motor no puede distinguir dos sombreadores", shader["name"], "con el mismo tamaño y programas distintos")
    return shaders, codes, words, empty
