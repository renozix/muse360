"""Lectura de los archivos de datos de Unity: UnityFS (formato 7) y SerializedFile (formato 21).

Lo que no sea exactamente lo esperado es un error, no un caso que adivinar.
"""
import os
import re
import struct
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path

from ..errors import need

ALIGN = 0x4000                  # marca de un nodo de typetree: tras él se alinea a 4
SERIALIZED = 4                  # marca de un nodo de bundle: es un SerializedFile
ASSET_BUNDLE, RESOURCE_MANAGER, MONO_BEHAVIOUR, MONO_SCRIPT = 142, 147, 114, 115
DEFAULT_RESOURCES = "unity default resources"
LOOSE = re.compile(r"globalgamemanagers(\.assets)?|level\d+|sharedassets\d+\.assets|resources\.assets", re.I)


@dataclass(frozen=True)
class Source:
    """La carpeta *_Data y lo que tiene que decir cada archivo de quién lo hizo."""
    folder: str
    unity: str                  # versión de Unity de la compilación
    platform: int               # número de BuildTarget
    defaults: tuple             # versión y plataforma de los recursos por defecto, que Unity trae ya hechos

    @classmethod
    def of(cls, ctx):
        s = ctx.settings
        return cls(ctx.game_data.as_posix(), s["unity_data"], s["data_platform"], (s["default_resources"]["unity"], s["default_resources"]["platform"]))

    def path(self, name):
        # En macOS los recursos por defecto de Unity van junto a la carpeta de datos, no dentro.
        outside = name == "Resources/" + DEFAULT_RESOURCES and not os.path.exists(self.folder + "/" + name)
        return os.path.dirname(self.folder) + "/" + DEFAULT_RESOURCES if outside else self.folder + "/" + name

    def files(self):
        """Todos los archivos con objetos, con su ruta dentro de la carpeta."""
        root = Path(self.folder)
        loose = [p for p in root.iterdir() if p.is_file() and LOOSE.fullmatch(p.name)]
        loose += [root / "Resources" / n for n in ("unity_builtin_extra", DEFAULT_RESOURCES)]
        found = loose + sorted((root / "StreamingAssets" / "aa").rglob("*.bundle"))
        return [p.relative_to(root).as_posix() for p in found]


def text(b, at):
    end = b.index(b"\0", at)
    return bytes(b[at:end]).decode(), end + 1


def engine_version(path):
    """Versión de Unity que dice la cabecera de un SerializedFile."""
    with open(path, "rb") as f:
        head = f.read(64)
    need(len(head) == 64 and struct.unpack_from(">I", head, 8)[0] == 21 and b"\0" in head[20:], path, "no es un archivo de datos de Unity 2019.4")
    return text(head, 20)[0]


class Bundle:
    """Archivo UnityFS. nodes: lista de (nombre, posición, tamaño, marcas)."""

    def __init__(self, path, source):
        import lz4.block
        with open(path, "rb") as f:
            d = f.read()
        need(d[:8] == b"UnityFS\0", path, "no es UnityFS")
        version, = struct.unpack_from(">I", d, 8)
        need(version == 7, path, "es UnityFS de versión", version)
        _, o = text(d, 12)
        unity, o = text(d, o)
        need(unity == source.unity, path, "es de Unity", unity)
        size, packed, full, flags = struct.unpack_from(">QIII", d, o)
        need(size == len(d), path, "está cortado")
        need(flags == 0x43, path, "tiene marcas desconocidas:", hex(flags))
        o = o + 20 + 15 & ~15
        info = lz4.block.decompress(d[o:o + packed], uncompressed_size=full)
        need(len(info) == full, path, "tiene el directorio dañado")
        o += packed
        count, = struct.unpack_from(">I", info, 16)
        p, parts, view = 20, [], memoryview(d)
        for _ in range(count):
            full, packed, flags = struct.unpack_from(">IIH", info, p)
            p += 10
            need(flags in (0x40, 0x43, 0, 3), path, "tiene bloques desconocidos:", hex(flags))
            part = view[o:o + packed]
            if flags & 0x3F:
                part = lz4.block.decompress(part, uncompressed_size=full)
            need(len(part) == full, path, "tiene un bloque dañado")
            parts.append(part)
            o += packed
        need(o == len(d), path, "tiene bytes de más")
        self.data, self.nodes = b"".join(parts), []
        count, = struct.unpack_from(">I", info, p)
        p += 4
        for _ in range(count):
            at, size, flags = struct.unpack_from(">QQI", info, p)
            name, p = text(info, p + 20)
            need(at + size <= len(self.data) and flags in (0, SERIALIZED), path, "tiene un nodo desconocido")
            self.nodes.append((name, at, size, flags))
        need(p == len(info), path, "tiene un directorio que no se entiende")

    def node(self, name):
        for n, at, size, _ in self.nodes:
            if n == name:
                return memoryview(self.data)[at:at + size]
        need(False, "falta un recurso dentro de un bundle")

    def series(self):
        return [(n, self.node(n)) for n, _, _, flags in self.nodes if flags & SERIALIZED]


@lru_cache(None)
def common_strings():
    """Tabla pública de cadenas comunes de los typetree; viene con UnityPy."""
    from UnityPy.helpers.Tpk import get_common_strings
    return dict(get_common_strings())


def read_tree(b, o):
    """Un typetree: tupla de nodos (nivel, tipo, nombre, tamaño, índice, marcas de tipo, versión, marcas) y la posición siguiente."""
    count, size = struct.unpack_from("<II", b, o)
    o += 8
    strings, out = o + count * 32, []

    def name(v):
        if v >> 31:
            common = common_strings().get(v & 0x7FFFFFFF)
            need(common is not None, "cadena común desconocida:", v & 0x7FFFFFFF)
            return common
        return text(b, strings + v)[0]
    for version, level, flags, kind, label, width, index, meta, ref in struct.iter_unpack("<hBBIIiiiQ", b[o:strings]):
        need(ref == 0, "nodo con un tipo referido")
        out.append((level, name(kind), name(label), width, index, flags, version, meta))
    return tuple(out), strings + size


class Type:
    __slots__ = ("class_id", "script", "script_id", "hash", "tree")

    @property
    def key(self):
        return self.class_id, self.script_id, self.hash


class SerializedFile:
    """types: lista de Type. objects: (pathID, posición, tamaño, tipo). scripts: (archivo, pathID). externals: (guid, clase, ruta).
    references: cuántas clases tienen sus objetos guardados con SerializeReference."""

    def __init__(self, b, name, source):
        b = self.bytes = memoryview(b)
        self.name = name
        size_meta, size, version, data = struct.unpack_from(">IIII", b, 0)
        need(version == 21 and b[16] == 0 and size == len(b), name, "no es un SerializedFile 21 little-endian")
        c, o = bytes(b[:20 + size_meta + 16]), 20

        def number():
            nonlocal o
            o += 4
            return struct.unpack_from("<i", c, o - 4)[0]
        self.unity, o = text(c, o)
        made = self.unity, number()
        need(made == (source.defaults if name == DEFAULT_RESOURCES else (source.unity, source.platform)), name, "es de Unity %s, plataforma %d" % made)
        trees = c[o]
        o += 1
        self.types = []
        for _ in range(number()):
            t = Type()
            t.class_id, stripped, t.script = struct.unpack_from("<iBh", c, o)
            o += 7
            need(not stripped, name, "tiene un tipo recortado")
            t.script_id = t.tree = None
            if t.class_id == MONO_BEHAVIOUR:
                t.script_id = c[o:o + 16]
                o += 16
            t.hash = c[o:o + 16]
            o += 16
            if trees:
                t.tree, o = read_tree(c, o)
                depends = number()
                o += 4 * depends
            self.types.append(t)
        self.objects = []
        for _ in range(number()):
            o = o + 3 & ~3
            path_id, at, size, kind = struct.unpack_from("<qIII", c, o)
            o += 20
            need(data + at + size <= len(b) and kind < len(self.types), name, "tiene un objeto fuera de sitio")
            self.objects.append((path_id, data + at, size, kind))
        self.scripts = []
        for _ in range(number()):
            file = number()
            o = o + 3 & ~3
            self.scripts.append((file, struct.unpack_from("<q", c, o)[0]))
            o += 8
        self.externals = []
        for _ in range(number()):
            cached, o = text(c, o)
            need(cached == "", name, "tiene un externo de la caché del editor")
            guid = c[o:o + 16]
            o += 16
            kind = number()
            path, o = text(c, o)
            self.externals.append((guid, kind, path))
        # Las clases de los objetos guardados con SerializeReference. Sin typetree solo consta cuántas son: cuál es lo dice cada objeto.
        self.references = number()
        need(not (trees and self.references), name, "usa SerializeReference con typetree, que no está hecho")
        for i in range(self.references):
            need(struct.unpack_from("<iBh", c, o) == (-1, 0, i) and not any(c[o + 7:o + 39]), name, "tiene un tipo referido desconocido")
            o += 39                                         # clase, marca, índice y dos huellas vacías
        _, o = text(c, o)
        need(o == 20 + size_meta, name, "tiene metadatos que no se entienden")


def open_series(source, name):
    """(bundle o None, [(nombre, bytes)]) de un archivo de datos."""
    path = source.path(name)
    if name.endswith(".bundle"):
        bundle = Bundle(path, source)
        return bundle, bundle.series()
    with open(path, "rb") as f:
        return None, [(os.path.basename(name), f.read())]
