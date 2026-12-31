"""Junta en una carpeta los datos que van a la consola y prepara lo que Addressables lee suelto.

Qué se queda fuera, qué se apaga y por qué escena se empieza lo dice games/<juego>/port/content.py, que lo saca de los propios datos:

    left_out(data)      bundles que no van a la consola
    hidden(objects)     GameObject de una serie que tienen que quedar inactivos
    HIDDEN_CLASSES      solo se buscan en las series que tienen alguna de esas clases, y de cada una tiene que haber
    check(data)         comprueba los datos ya reunidos; devuelve una línea para el registro
    start(data)         clave de la escena con la que empieza el programa

Los archivos son enlaces duros a los horneados y no ocupan más; los que cambian son copias. Nada se modifica en su sitio.
"""
import importlib.util
import json
import os
import re
import shutil
import struct
import zlib
from pathlib import Path

from .. import addressables
from ..data.mub import output_name, pack
from ..data.reader import BLOCK, FROM_BUNDLE, Mub, Schemas, unpack_block, value
from ..errors import need
from .copy import check_steam

TITLE = "elige los datos que van a la consola"
NEEDS = ["bake"]
SCHEMAS, START = "tipos.mue", "inicio.txt"                  # nombres que lee el programa
GAME_OBJECT, TRANSFORMS = 1, (4, 224)                       # clases de Unity: GameObject, Transform y RectTransform
TEXT_ASSET = 49


def catalog_files(ctx):
    """{ruta dentro de aa: archivo} de lo que Addressables lee suelto."""
    aa = ctx.game_data / "StreamingAssets" / "aa"
    names = ["settings.json", "catalog.json", *sorted("AddressablesLink/" + p.name for p in (aa / "AddressablesLink").glob("*"))]
    for name in [*names, "AddressablesLink/link.xml"]:
        need((aa / name).is_file(), "a la copia del juego le falta", name, "\nVuelve a descargarla como explica docs/PORT_BUILD.md")
    return {name: aa / name for name in names}


def sources(ctx):
    here = Path(__file__).resolve().parents[1]
    return [here / "addressables.py", here / "steps" / "copy.py", here / "data" / "reader.py", here / "data" / "mub.py", ctx.game_port / "content.py",
            ctx.settings["addressables"], *catalog_files(ctx).values()]


def outputs(ctx):
    return [ctx.content / SCHEMAS, ctx.content / START, *(ctx.streaming / "aa" / n for n in ("settings.json", "catalog.json", "AddressablesLink/link.xml"))]


def rules(ctx):
    """El módulo con las reglas del juego."""
    spec = importlib.util.spec_from_file_location("muse_game_content", ctx.game_port / "content.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# ---- Lectura
class Objects:
    """Los objetos de una serie, con sus campos y su jerarquía. Todo se nombra por pathID."""

    def __init__(self, data, series, schemas):
        self.data, self.series, self.schemas = data, series, schemas
        self.by_id = {o.path_id: o for o in series.objects}

    def type(self, path_id):
        need(path_id in self.by_id, "referencia a un objeto que no está en", self.series.name)
        return self.series.types[self.by_id[path_id].type]

    def read(self, path_id):
        o, t = self.by_id[path_id], self.type(path_id)
        return value(self.schemas.types[t.key][1], 0, self.data[o.offset:o.offset + o.size], 0)[0]

    def of_class(self, name):
        return [o.path_id for o in self.series.objects if self.series.types[o.type].name == name]

    def owner(self, component):
        return self.read(component)["m_GameObject"][1]

    def components(self, game_object):
        return [c["component"][1] for c in self.read(game_object)["m_Component"]]

    def children(self, game_object):
        transform = [c for c in self.components(game_object) if self.type(c).class_id in TRANSFORMS]
        need(len(transform) == 1, "un GameObject sin un único Transform")
        return [self.owner(c[1]) for c in self.read(transform[0])["m_Children"]]

    def active_byte(self, game_object):
        """Dónde está m_IsActive en los datos de la serie: es el último campo de un GameObject."""
        t, o = self.type(game_object), self.by_id[game_object]
        need(t.class_id == GAME_OBJECT and self.schemas.types[t.key][1][-1].name == "m_IsActive", "m_IsActive no está donde se esperaba")
        return o.offset + o.size - 1


class Baked:
    """Una carpeta de datos horneados, leída a través del catálogo."""

    def __init__(self, folder, catalog):
        self.folder, self.catalog, self.schemas, self._open = Path(folder), catalog, Schemas(Path(folder) / SCHEMAS), {}

    def path(self, bundle):
        return output_name(addressables.bundle_file(bundle))

    def mub(self, path):
        return Mub(self.folder / path)

    def text(self, key):
        """Un TextAsset pedido como lo pide el juego: clave, bundle, contenedor y objeto. None si falta algo."""
        found = self.catalog.find(key, "UnityEngine.TextAsset")
        if not found:
            return None
        path = self.path(self.catalog.home(found[0]))
        if path not in self._open:
            if not (self.folder / path).is_file():
                return None
            self._open[path] = self.mub(path)
        m = self._open[path]
        for entry in m.container:
            if entry.name.lower() != found[0].id.lower() or entry.file != 0:
                continue
            s = m.series[entry.series]
            for o in s.objects:
                if o.path_id == entry.path_id and s.types[o.type].class_id == TEXT_ASSET:
                    b = m.data(s)[o.offset:o.offset + o.size]
                    n, = struct.unpack_from(">I", b)
                    at = 4 + (n + 3 & ~3)
                    n, = struct.unpack_from(">I", b, at)
                    return b[at + 4:at + 4 + n].decode("utf-8-sig")
        return None

    def table(self, key):
        """Un TextAsset con JSON, que puede llevar comentarios y comas de más. None si falta o no se entiende."""
        t = self.text(key)
        try:
            return json.loads(re.sub(r",(\s*[\]}])", r"\1", re.sub(r"^\s*//.*$", "", t, flags=re.M))) if t else None
        except ValueError:
            return None

    def objects(self, class_names):
        """(ruta, Mub, índice de la serie, Objects) de cada serie que tiene componentes de alguna de esas clases."""
        marks = [b"\0%s\0" % name.encode() for name in class_names]
        for path in files(self.folder):
            tables = read_tables(self.folder / path)
            if any(mark in tables for mark in marks):
                m = self.mub(path)
                for i, s in enumerate(m.series):
                    if any(s.types[o.type].name in class_names for o in s.objects):
                        yield path, m, i, Objects(m.data(s), s, self.schemas)


def files(folder):
    return sorted(p.relative_to(folder).as_posix() for p in Path(folder).glob("d/*/*.mub"))


def read_tables(path):
    """Las tablas de un .mub, sin sus datos."""
    with open(path, "rb") as f:
        head = f.read(96)
        need(len(head) == 96 and head[:4] == b"MUB1", path, "no es un .mub")
        return head + f.read(struct.unpack_from(">I", head, 12)[0] - 96)


# ---- Escritura
def set_byte(b, m, series, at, old, new):
    """Cambia un byte de los datos de una serie en b, los bytes de m: su bloque, cambiado, se añade al final."""
    entry = struct.unpack_from(">I", b, 48)[0] + 8 * (m.series[series].first_block + at // BLOCK)
    where, size = struct.unpack_from(">II", b, entry)
    full = min(BLOCK, m.series[series].size - at // BLOCK * BLOCK)
    block = bytearray(unpack_block(bytes(b[where:where + (size & 0x7FFFFFFF)]), full, size >> 31))
    need(block[at % BLOCK] == old, "un dato que hay que cambiar no vale lo esperado")
    block[at % BLOCK] = new
    packed, mark = pack(bytes(block))
    b += bytes(-len(b) % 2048)
    struct.pack_into(">II", b, entry, len(b), len(packed) | mark)
    b += packed
    struct.pack_into(">I", b, 8, len(b))
    struct.pack_into(">I", b, 16, 0)
    struct.pack_into(">I", b, 16, zlib.crc32(b[:struct.unpack_from(">I", b, 12)[0]]))


def switched_off(data, game):
    """{ruta: bytes nuevos} con los objetos que el juego pide apagar, y cuántos son."""
    changed, count, missing = {}, 0, set(game.HIDDEN_CLASSES)
    for path, m, i, objects in data.objects(game.HIDDEN_CLASSES):
        missing -= {name for name in missing if objects.of_class(name)}
        for path_id in game.hidden(objects):
            if objects.read(path_id)["m_IsActive"]:
                set_byte(changed.setdefault(path, bytearray(m.bytes)), m, i, objects.active_byte(path_id), 1, 0)
                count += 1
    need(count and not missing, "no encuentro los objetos que hay que apagar: los datos no son los esperados")
    return changed, count


def differences(a, b):
    """Bytes de datos que cambian entre dos archivos horneados."""
    need(len(a.series) == len(b.series), "un archivo cambiado tiene otras series")
    count = 0
    for p, q in zip(a.series, b.series):
        x, y = a.data(p), b.data(q)
        need(len(x) == len(y), "un archivo cambiado tiene otro tamaño")
        count += x != y and sum(u != v for u, v in zip(x, y))
    return count


def link(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.link(source, target)
    except OSError:                                         # otro disco, o uno sin enlaces duros
        shutil.copyfile(source, target)


def gather(ctx, catalog, game):
    """Rehace ctx.content con todo lo horneado menos lo que el juego deja fuera."""
    need((ctx.baked / SCHEMAS).is_file(), "faltan los datos horneados en", ctx.baked, "\nRepite el paso bake")
    data = Baked(ctx.baked, catalog)
    known = {data.path(e) for e in catalog.entries if e.bundle}
    every, out = files(ctx.baked), {data.path(b) for b in game.left_out(data)}
    need(len(known) == sum(e.bundle for e in catalog.entries), "bundles repetidos en el catálogo")
    need(known <= set(every), "faltan %d bundles sin hornear. Repite el paso bake" % len(known - set(every)))
    need(out and out <= known, "no se sabe qué contenido es de pago")
    strange = [p for p in set(every) - known if struct.unpack_from(">I", read_tables(ctx.baked / p), 20)[0] & FROM_BUNDLE]
    need(not strange, "hay %d bundles horneados que no están en el catálogo. Borra %s y repite el paso bake" % (len(strange), ctx.baked))
    changed, count = switched_off(data, game)
    need(not out & set(changed), "un objeto que hay que apagar está en lo que no va a la consola")
    shutil.rmtree(ctx.content, ignore_errors=True)
    need(not ctx.content.exists(), "no puedo borrar", ctx.content, "\nCierra lo que lo tenga abierto")
    link(ctx.baked / SCHEMAS, ctx.content / SCHEMAS)
    for path in every:
        if path in changed:
            (ctx.content / path).parent.mkdir(parents=True, exist_ok=True)
            (ctx.content / path).write_bytes(changed[path])
        elif path not in out:
            link(ctx.baked / path, ctx.content / path)
    need(sum(differences(data.mub(p), Mub(ctx.content / p)) for p in changed) == count, "al apagar objetos ha cambiado algo más")
    return known, out, count


def check(ctx, catalog, game, known, out, count):
    """Lo mismo, mirado desde la carpeta que va a la consola. Devuelve la clave de la escena de inicio."""
    data = Baked(ctx.content, catalog)
    here = {p for p in known if (ctx.content / p).is_file()}
    need(not here & out, "hay contenido de pago en los datos:", len(here & out))
    need(here == known - out, "faltan bundles:", len(known - out - here))
    states = [o.read(i)["m_IsActive"] for _, _, _, o in data.objects(game.HIDDEN_CLASSES) for i in game.hidden(o)]
    need(len(states) >= count and not any(states), "sigue activo algo que hay que apagar")
    ctx.log("bundles: %d en el catálogo, %d de pago fuera; objetos apagados: %d" % (len(known), len(out), count))
    ctx.log(game.check(data))
    return game.start(data)


def write_changed(path, data):
    """Solo escribe si cambia, para no dar por viejo lo que sale de estos archivos."""
    if not path.is_file() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def run(ctx):
    check_steam(ctx)
    game, loose = rules(ctx), {name: path.read_bytes() for name, path in catalog_files(ctx).items()}
    loose["settings.json"] = addressables.convert_settings(loose["settings.json"], ctx.settings["addressables"])
    loose["catalog.json"], catalog, swapped = addressables.convert(loose["catalog.json"])
    ctx.log("catálogo: %d claves, %d entradas, %d campos invertidos" % (len(catalog.keys), len(catalog.entries), swapped))
    start = check(ctx, catalog, game, *gather(ctx, catalog, game))
    (ctx.content / START).write_bytes(start.encode() + b"\n")
    for name, data in loose.items():
        write_changed(ctx.streaming / "aa" / name, data)
