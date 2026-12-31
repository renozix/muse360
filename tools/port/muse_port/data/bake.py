"""Convierte una copia entera: qué hay en ella, el esquema de cada tipo y, con eso, cada archivo a .mub."""
import collections
import hashlib
import json
import os
import re
import struct
from multiprocessing import Pool

from ..errors import PortError, need
from . import media, mub, reader, schema, typetree
from .unity import ASSET_BUNDLE, MONO_BEHAVIOUR, MONO_SCRIPT, RESOURCE_MANAGER, SerializedFile, open_series

TEXTURE, CUBEMAP, AUDIO_CLIP, MESH, SPRITE = 28, 89, 83, 43, 213
TAKEN = {TEXTURE: ("image data",), CUBEMAP: ("image data",), 128: ("m_FontData",), 48: ("compressedBlob",)}     # 128 es Font y 48, Shader
VERTEX_FIELDS = "m_VertexCount", "m_Channels", "m_DataSize", "m_IndexBuffer", "m_IndexFormat"
VERTEX_WIDTH = 4, 2, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4           # bytes de cada VertexAttributeFormat
ENGINE_MODULE = re.compile(r"UnityEngine\.\w+Module\.dll")
MIXER_CLASSES = 241, 243, 245                               # AudioMixerController, su grupo y su instantánea: clases del editor que van en la compilación


# ---- Qué hay en la copia
def _string(b, o):
    size, = struct.unpack_from("<i", b, o)
    need(0 <= size < 4096, "MonoScript desconocido")
    return bytes(b[o + 4:o + 4 + size]).decode(), o + 4 + size + 3 & ~3


def read_script(b):
    """((ensamblado, espacio, clase), hash de sus campos) de un MonoScript."""
    _, o = _string(b, 0)
    fields = bytes(b[o + 4:o + 20])                         # antes va el orden de ejecución
    name, o = _string(b, o + 20)
    space, o = _string(b, o)
    assembly, o = _string(b, o)
    need(o == len(b), "MonoScript desconocido")
    return (assembly, space, name), fields


def survey_file(source, name):
    """([(serie, tipos, MonoScripts, scripts que usa, externos)], CRC de los setup de Vorbis) de un archivo."""
    bundle, series = open_series(source, name)
    out, setups = [], set()
    for label, b in series:
        s = SerializedFile(b, label, source)
        scripts = {path_id: read_script(b[at:at + size]) for path_id, at, size, kind in s.objects if s.types[kind].class_id == MONO_SCRIPT}
        used = [(t.script_id, t.hash, s.scripts[t.script] if t.script >= 0 else None) for t in s.types if t.class_id == MONO_BEHAVIOUR]
        out.append((label, {t.key: t.tree for t in s.types}, scripts, used, [mub.file_name(e[2]) for e in s.externals]))
    for label, at, size, _ in bundle.nodes if bundle else ():
        if label.endswith(".resource"):
            setups |= media.setups_named(bundle.node(label))
    return out, setups


def gather(found):
    """({tipo: typetree o None}, {ScriptID: nombre o None}, nombres de todos los MonoScript, CRC de los setup)."""
    series = [s for one, _ in found for s in one]
    trees, scripts, names = {}, {}, {}
    where = {label.lower(): own for label, _, own, _, _ in series}
    need(len(where) == len(series), "hay dos series con el mismo nombre")
    for _, types, own, _, _ in series:
        for k, tree in types.items():
            trees[k] = tree if tree is not None else trees.get(k)
        for name, fields in own.values():
            need(names.setdefault(name, fields) == fields, "un script con dos disposiciones:", *name)
    for label, _, own, used, externals in series:
        for script_id, fields, ref in used:
            name = None                                     # un componente cuyo script no está en la compilación
            if ref is not None:
                name, there = (own if ref[0] == 0 else where.get(externals[ref[0] - 1], {})).get(ref[1], (None, None))
                need(name is None or there == fields, "un script no tiene los campos que dice su MonoScript")
            need(scripts.get(script_id) in (None, name) or name is None, "un ScriptID de dos clases")
            scripts[script_id] = scripts.get(script_id) or name
    return trees, scripts, names, set().union(*(s for _, s in found))


def schemas(trees, scripts, layouts, unity):
    """({tipo: (Node, clave)}, tipos aceptados sin poder comprobar su hash)."""
    out, unproved = {}, []
    for k, tree in trees.items():
        class_id, script_id, fields = k
        if class_id != MONO_BEHAVIOUR:
            known = typetree.engine_tree(class_id, unity) if tree is None or class_id in MIXER_CLASSES else None
            tree = tree or known
            if class_id in MIXER_CLASSES:
                # Su hash cuenta campos del editor que no se guardan. La prueba es que el archivo y el paquete público digan lo mismo.
                need(typetree.tree_hash(tree) == typetree.tree_hash(known), "la descripción de la clase", class_id, "de Unity no es la conocida")
                unproved.append(("", "UnityEngine", tree[0][1]))
            else:
                need(typetree.tree_hash(tree) == fields, "la descripción de la clase", class_id, "de Unity no es la de esta compilación")
        elif tree is None:
            name = scripts.get(script_id)
            need(name in layouts, "falta la disposición de un script")
            why, lines = layouts[name]
            need(not why, "no se sabe cómo se guarda", ".".join(name[1:]) + ":", why)
            tree = typetree.script_tree(lines, unity)
            if typetree.script_hash(tree, unity, name) != fields:
                # En los módulos del motor el hash cuenta campos del editor que sus ensamblados ya no traen. Queda la otra
                # prueba, que vale para todos: cada objeto tiene que leerse justo hasta su último byte.
                need(ENGINE_MODULE.fullmatch(name[0]), "la disposición de", ".".join(name[1:]), "no es la de esta compilación")
                unproved.append(name)
        root = schema.from_tree(tree)
        out[k] = root, schema.key(schema.rows(root))
    return out, unproved


# ---- Un archivo
class Baker:
    def __init__(self, source, types, scripts, setups, out):
        self.source, self.scripts, self.setups, self.out = source, scripts, setups, out
        self.types = {k: (root, key, schema.Swapper(root)) for k, (root, key) in types.items()}

    def file(self, name):
        """Convierte un archivo. Devuelve su nombre de salida."""
        path = self.source.path(name)
        bundle, series = open_series(self.source, name)
        with open(path, "rb") as f:
            md5 = hashlib.md5(f.read()).digest()
        w, labels = mub.Writer(), [label for label, _ in series]
        # Una escena de bundle es la serie que tiene al lado su .sharedAssets.
        scenes = {x[:-len(".sharedAssets")] for x in labels if x.endswith(".sharedAssets")}
        need(scenes <= set(labels), name, "tiene un sharedAssets sin escena")
        flags = reader.FROM_BUNDLE if bundle else 0
        for label, b in series:
            if label.endswith(".sharedAssets") or label.startswith("sharedassets"):
                marks = reader.SHARED_ASSETS
            else:
                marks = reader.SCENE if label in scenes or not bundle and label.startswith("level") else 0
            if self._series(w, SerializedFile(b, label, self.source), marks, bundle, labels, scenes):
                flags |= reader.SCENE_BUNDLE
        out = mub.output_name(name)
        target = self.out + "/" + out
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target + ".tmp", "wb") as f:
            f.write(w.bytes(name, flags, md5))
        os.replace(target + ".tmp", target)
        return out

    def _series(self, w, s, marks, bundle, labels, scenes):
        first, data, main, types, streamed, referred = (len(w.objects), len(w.types), len(w.externals)), bytearray(), -1, [], False, set()
        for t in s.types:
            need(t.key in self.types, s.name, "tiene un tipo sin esquema")
            types.append((t.class_id, *self.types[t.key]))
            file, path_id = s.scripts[t.script] if t.script >= 0 else (0, 0)
            need(file <= len(s.externals), s.name, "tiene un script fuera de sus externos")
            script = self.scripts.get(t.script_id) if t.class_id == MONO_BEHAVIOUR else None
            w.add_type(t.class_id, int(t.class_id == MONO_BEHAVIOUR and script is None), types[-1][2], t.script_id, path_id, file, script or ("", "", ""))
        for e in s.externals:
            w.add_external(*e)
        ids = [o[0] for o in s.objects]
        need(ids == sorted(set(ids)), s.name, "tiene objetos desordenados o repetidos")
        for i, (path_id, at, size, kind) in enumerate(s.objects):
            class_id, root, _, swapper = types[kind]
            b, resource = s.bytes[at:at + size], -1
            if class_id in (MESH, SPRITE):
                new, _, found = swapper.run(b, mark=VERTEX_FIELDS)
                index = found["m_IndexFormat"][1] if class_id == MESH else 0
                need(index in (0, 1), "formato de índices desconocido")
                swap_vertices(new, found, 4 if index else 2)
            else:
                new, taken, _ = swapper.run(b, TAKEN.get(class_id, ()))
                if class_id in (TEXTURE, CUBEMAP):
                    resource = self._texture(w, path_id, schema.read(root, b)[0], taken.get("image data"), class_id == CUBEMAP, bundle)
                elif class_id == AUDIO_CLIP:
                    r = schema.read(root, b)[0]
                    need(r["m_SubsoundIndex"] == 0, "audio con varios sonidos")
                    where = r["m_Resource"]
                    form, flags, params, found = media.audio(self._stream(where["m_Source"], where["m_Offset"], where["m_Size"], bundle), self.setups)
                    resource = w.add_resource(b"AUDI", path_id, form, flags, params, found)
                elif taken:
                    (field, found), = taken.items()
                    resource = w.add_resource(b"RAWB", path_id, 0, 0, (w.strings(field),), found)
                elif class_id in (ASSET_BUNDLE, RESOURCE_MANAGER):
                    need(main < 0, s.name, "tiene dos catálogos")
                    main, value = i, schema.read(root, b)[0]
                    if class_id == ASSET_BUNDLE:
                        streamed = add_bundle_entries(w, value, labels, scenes)
                    else:
                        for e in value["m_Container"]:
                            w.add_entry(e["first"], e["second"][0], len(w.series), e["second"][1])
                elif s.references and class_id == MONO_BEHAVIOUR:
                    referred |= schema.referred(root, schema.read(root, b)[0])
            data += bytes(-len(data) % 8)
            w.add_object(path_id, len(data), len(new), kind, resource)
            data += new
        need(len(referred) == s.references, s.name, "tiene tipos referidos sin objeto")
        w.end_series(s.name, marks, data, first, main)
        return streamed

    def _texture(self, w, path_id, t, image, cube, bundle):
        stream = t["m_StreamData"]
        if stream["size"]:
            need(not image, "textura con la imagen en dos sitios")
            image = self._stream(stream["path"], stream["offset"], stream["size"], bundle)
        if not image:
            return -1
        form, flags, shape, out = media.texture(t, image, cube)
        return w.add_resource(b"TEXC" if cube else b"TEX2", path_id, form, flags, (*shape, t["m_TextureFormat"]), out)

    def _stream(self, path, at, size, bundle):
        """Bytes que un objeto tiene en un archivo de al lado."""
        if path.startswith("archive:/"):
            need(bundle, "un archivo suelto usa un recurso de un bundle")
            b = bytes(bundle.node(path.rsplit("/", 1)[1])[at:at + size])
        else:
            with open(self.source.path(path), "rb") as f:
                f.seek(at)
                b = f.read(size)
        need(len(b) == size, "recurso cortado")
        return b


def add_bundle_entries(w, value, labels, scenes):
    """Contenedor y precarga de un AssetBundle. Devuelve si es de escenas."""
    here, first, table = len(w.series), w.preloads, value["m_PreloadTable"]
    for file, path_id in table:
        w.add_preload(file, path_id)
    streamed = value["m_IsStreamedSceneAssetBundle"]
    paths = {x["first"]: x["second"] for x in value["m_SceneHashes"]}
    need(set(paths.values()) == scenes and bool(paths) == bool(streamed), "bundle de escenas que no se entiende")
    for e in value["m_Container"]:
        name, info, series = e["first"], e["second"], here
        if paths:
            need(info["asset"] == (0, 0) and info["preloadSize"] == 0 and name in paths, "bundle de escenas que no se entiende")
            series = labels.index(paths[name])
        need(info["preloadIndex"] + info["preloadSize"] <= len(table), "precarga fuera de su tabla")
        w.add_entry(name, info["asset"][0], series, info["asset"][1], first + info["preloadIndex"], info["preloadSize"])
    return bool(streamed)


def swap_vertices(b, found, index_width):
    """Cambia en su sitio los vértices y los índices, que para el esquema son bloques de bytes."""
    at, size = found["m_DataSize"]
    count = found["m_VertexCount"][1]
    if size:
        where, channels = found["m_Channels"]
        channels = [b[where + 4 * i:where + 4 * i + 4] for i in range(channels)]       # flujo, posición, formato, dimensión
        start = end = 0
        for stream in range(max(c[0] for c in channels if c[3] & 15) + 1):
            fields = [(offset, VERTEX_WIDTH[form], dimension & 15) for own, offset, form, dimension in channels if own == stream and dimension & 15]
            if not fields:
                continue
            stride = max(offset + width * n for offset, width, n in fields) + 3 & ~3
            end = start + stride * count
            need(end <= size, "vértices fuera de sus datos")
            old = bytes(b[at + start:at + end])
            new = bytearray(old)
            for offset, width, n in fields:
                for i in range(offset, offset + width * n, width):
                    for x in range(width):
                        new[i + x::stride] = old[i + width - 1 - x::stride]
            b[at + start:at + end] = new
            start = end + 15 & ~15
        need(size in (end, start), "datos de vértices de otro tamaño")
    at, size = found["m_IndexBuffer"]
    need(size % index_width == 0, "índices cortados")
    old = bytes(b[at:at + size])
    for x in range(index_width):
        b[at + x:at + size:index_width] = old[index_width - 1 - x::index_width]


# ---- Comprobación
def check_file(folder, out, name, types):
    """Vuelve a leer un .mub con reader: huellas, tamaños y todos los campos de todos los objetos."""
    m = reader.Mub(folder + "/" + out)
    need(m.name == name, "el nombre de origen no es el suyo")
    for i, s in enumerate(m.series):
        data = m.data(s)
        for o in s.objects:
            t = s.types[o.type]
            class_id, nodes = types[t.key]
            _, end = reader.value(nodes, 0, data[o.offset:o.offset + o.size], 0)
            need(class_id == t.class_id and end == o.size, "un objeto no se vuelve a leer entero")
            need(o.resource < 0 or (m.resources[o.resource].path_id, m.resources[o.resource].series) == (o.path_id, i), "un recurso no es de su objeto")
    for i in range(len(m.resources)):
        m.resource(i)


# ---- Reparto entre procesos
_shared = ()


def _start(*shared):
    global _shared
    _shared = shared


def _call(job):
    function, args = job
    try:
        return args, function(*_shared, *args), None
    except Exception as e:                                  # el nombre del archivo solo se sabe aquí
        return args, None, "%s: %s" % (args[0], e if isinstance(e, PortError) else "%s: %s" % (type(e).__name__, e))


def _bake(baker, types, name):
    out = baker.file(name)
    check_file(baker.out, out, name, types.types)
    return out


def share(jobs, function, shared, work, chunk=1):
    """[(argumentos, resultado)] de function(*shared, *argumentos) sobre cada elemento de work, en su orden."""
    out, bad = [], []
    with Pool(min(jobs, len(work), 60), _start, shared) as pool:     # Windows no admite más de 61
        for args, result, error in pool.imap(_call, [(function, w) for w in work], chunk):
            if error:
                bad.append(error)
            else:
                out.append((args, result))
    need(not bad, "no se pudieron convertir %d archivos:\n%s" % (len(bad), "\n".join(bad[:10])))
    return out


def run(source, out, jobs, make_layouts, log=print):
    """Convierte la copia en out. make_layouts(clases) devuelve lo que escribe managed/schema."""
    files = source.files()
    need(len({mub.output_name(f) for f in files}) == len(files), "dos archivos darían el mismo nombre de salida")
    trees, scripts, names, wanted = gather([r for _, r in share(jobs, survey_file, (source,), [(f,) for f in files], 16)])
    log("%d archivos, %d tipos, %d scripts" % (len(files), len(trees), len(names)))
    types, unproved = schemas(trees, scripts, make_layouts(sorted(names)), source.unity)
    for name in unproved:
        log("%s se comprueba solo por tamaño" % ".".join(name[1:]))
    setups = {}
    for _, r in share(jobs, media.make_setup, (), media.SETUP_TRIES, 4):
        if r and r[0] in wanted:
            setups.setdefault(*r)
    log("%d de %d cabeceras de Vorbis rehechas" % (len(setups), len(wanted)))
    out.mkdir(parents=True, exist_ok=True)
    (out / "indice.json").unlink(missing_ok=True)
    schema.write_types({key: (k[0], schema.rows(root)) for k, (root, key) in types.items()}, out / "tipos.mue")
    baker = Baker(source, types, scripts, setups, out.as_posix())
    files.sort(key=lambda f: -os.path.getsize(source.path(f)))
    done = share(jobs, _bake, (baker, reader.Schemas(out / "tipos.mue")), [(f,) for f in files])
    index = sorted(({"origen": f, "salida": name} for (f,), name in done), key=lambda x: x["origen"])
    # Lo que quede de una conversión anterior sobra.
    keep = {x["salida"] for x in index}
    for p in (out / "d").rglob("*"):
        if p.is_file() and p.relative_to(out).as_posix() not in keep:
            p.unlink()
    (out / "indice.json").write_text(json.dumps(index, ensure_ascii=False, indent=0), encoding="utf-8", newline="\n")
