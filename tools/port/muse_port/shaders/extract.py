"""Lee los Shader de la copia del juego: lo que hace falta de cada uno y sus programas de Direct3D 11.

De cada Shader sale un dict que solo tiene datos sencillos:
    name, fallback, props    como los guarda Unity
    bytes                    tamaño de su bloque de programas; con el nombre, es como el motor reconoce el sombreador
    subs                     [{tags, lod, passes}], y cada pase es {type, use, grab, tags, state, programs}
    programs                 [{stage, sha, keywords, textures, buffers, bindings}]; sha nombra al programa
"""
import hashlib
import multiprocessing
import struct

from ..errors import PortError, need

D3D11 = 4                       # ShaderCompilerPlatform
D3D11_PROGRAMS = range(15, 23)  # ShaderGpuProgramType: de Direct3D 11, vértices, píxeles, geometría y teselación
STATE = ("zClip", "zTest", "zWrite", "culling", "offsetFactor", "offsetUnits", "alphaToMask", "stencilReadMask", "stencilWriteMask", "stencilRef")
STENCIL = ("stencilOp", "stencilOpFront", "stencilOpBack")
NOT_ASSETS = (".resS", ".resource", ".json", ".hash", ".info", ".config", ".xml", ".txt")


def asset_files(data):
    """Los archivos de la carpeta *_Data que pueden tener objetos de Unity, de mayor a menor."""
    out = []
    for path in data.rglob("*"):
        if path.is_file() and path.suffix not in NOT_ASSETS and not path.relative_to(data).parts[0].startswith(("Managed", "Plugins")):
            out.append((path.stat().st_size, str(path)))
    return [path for _, path in sorted(out, reverse=True)]


# ---- El bloque comprimido de programas
def program_blob(tree):
    """Los programas de Direct3D 11 de un Shader y lo que ocupa el bloque descomprimido."""
    import lz4.block
    if D3D11 not in tree["platforms"]:
        return [], 0
    k, data, segments = tree["platforms"].index(D3D11), bytes(tree["compressedBlob"]), []
    places = [tree[name][k] for name in ("offsets", "compressedLengths", "decompressedLengths")]
    for at, packed, size in zip(*(x if isinstance(x, list) else [x] for x in places)):
        segments.append(lz4.block.decompress(data[at:at + packed], uncompressed_size=size))
    entries = []
    for i in range(struct.unpack_from("<i", segments[0])[0]):
        at, size, segment = struct.unpack_from("<iii", segments[0], 4 + 12 * i)
        entries.append(segments[segment][at:at + size])
    return entries, sum(map(len, segments))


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
    """(dict del Shader, {sha: DXBC}) a partir del objeto de Unity."""
    form, codes = tree["m_ParsedForm"], {}
    entries, size = program_blob(tree)
    shader = {"name": form["m_Name"], "fallback": form["m_FallbackName"], "props": form["m_PropInfo"]["m_Props"], "bytes": size, "subs": []}
    for sub in form["m_SubShaders"]:
        passes = []
        for p in sub["m_Passes"]:
            names = {index: name for name, index in p["m_NameIndices"]}
            programs = []
            for stage in ("vertex", "pixel"):
                for one in p["progVertex" if stage == "vertex" else "progFragment"]["m_SubPrograms"]:
                    code = program_code(entries[one["m_BlobIndex"]]) if one["m_GpuProgramType"] in D3D11_PROGRAMS else None
                    if code is None:
                        continue
                    sha = hashlib.sha1(code).hexdigest()[:12]
                    codes[sha] = code
                    programs.append({"stage": stage, "sha": sha, "keywords": [names[k] for k in one["m_GlobalKeywordIndices"] + one["m_LocalKeywordIndices"]],
                                     "textures": named(one["m_TextureParams"], names), "buffers": named(one["m_ConstantBuffers"], names),
                                     "bindings": named(one["m_ConstantBufferBindings"], names)})
            passes.append({"type": p["m_Type"], "use": p["m_UseName"], "grab": p["m_TextureName"], "tags": p["m_Tags"]["tags"],
                           "state": state(p["m_State"]) if p["m_Type"] == 0 else None, "programs": programs})
        shader["subs"].append({"tags": sub["m_Tags"]["tags"], "lod": sub["m_LOD"], "passes": passes})
    return shader, codes


# ---- Todo el juego
SEEN = set()   # lo que ya leyó este proceso


def scan(path):
    """[(sha1 del objeto, sombreador y programas)] de un archivo; el segundo solo la primera vez que lo ve este proceso."""
    import UnityPy
    out = []
    try:
        for o in UnityPy.load(path).objects:
            if o.type.name == "Shader":
                digest = hashlib.sha1(o.get_raw_data()).hexdigest()
                out.append((digest, None if digest in SEEN else describe(o.read_typetree())))
                SEEN.add(digest)
    except Exception as e:   # UnityPy lanza de todo ante un archivo que no entiende
        return path, "%s: %s" % (type(e).__name__, e)
    return path, out


def extract(ctx):
    """({sha1: sombreador}, {sha: DXBC}), por orden de sha1, para que el resultado no dependa del orden de lectura."""
    try:
        import lz4.block  # noqa: F401
        import UnityPy  # noqa: F401
    except ImportError as e:
        raise PortError("falta un paquete de Python (%s): python -m pip install -r tools/port/requirements.txt" % e.name)
    files, shaders, codes = asset_files(ctx.game_data), {}, {}
    ctx.log("se buscan sombreadores en %d archivos" % len(files))
    with multiprocessing.get_context("spawn").Pool(max(1, min(ctx.jobs, 4))) as pool:
        for path, found in pool.imap_unordered(scan, files):
            need(not isinstance(found, str), "no se pudo leer", path, "(%s)" % found)
            for digest, described in found:
                if described:
                    shaders[digest] = described[0]
                    codes.update(described[1])
    need(codes, "la copia del juego no tiene sombreadores de Direct3D 11. ¿Es la versión de Windows?")
    return dict(sorted(shaders.items())), codes
