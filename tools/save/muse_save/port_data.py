"""Lee de la carpeta del port qué canciones y artículos conoce y cuáles son gratuitos.

La lista sale siempre de los datos de cada usuario: este repositorio no la trae. El formato
.mub está descrito en engine/include/mub.h; aquí solo se leen los textos sueltos de la configuración.
"""
import json
import re
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

from muse_convert.errors import ConvertError, UnexpectedFormat

HEADER = 96
BLOCK = 65536
TEXT_ASSET = 49
ITEM_TYPES = ("character", "elfin", "welcome", "loading")


@dataclass(frozen=True)
class PortData:
    songs: frozenset    # uid de las canciones gratuitas
    items: dict         # tipo -> {índice gratuito: piezas que lo completan}


def lz4_block(data, size):
    """Descomprime un bloque LZ4 estándar que tiene que dar exactamente size bytes."""
    out = bytearray()
    pos = 0

    def length(value):
        nonlocal pos
        if value == 15:
            while True:
                extra = data[pos]
                pos += 1
                value += extra
                if extra != 255:
                    break
        return value

    try:
        while True:
            token = data[pos]
            pos += 1
            count = length(token >> 4)
            if pos + count > len(data):
                raise IndexError
            out += data[pos:pos + count]
            pos += count
            if pos == len(data):
                break
            distance = data[pos] | data[pos + 1] << 8
            pos += 2
            count = length(token & 15) + 4
            start = len(out) - distance
            if distance == 0 or start < 0 or len(out) + count > size:
                raise IndexError
            for i in range(start, start + count):
                out.append(out[i])
    except IndexError:
        raise UnexpectedFormat("Los datos del port tienen un bloque comprimido dañado") from None
    if len(out) != size:
        raise UnexpectedFormat("Los datos del port tienen un bloque comprimido de otro tamaño")
    return bytes(out)


class _Mub:
    """Un archivo .mub abierto: tablas en memoria y bloques bajo demanda."""

    def __init__(self, handle, name):
        self.handle, self.name = handle, name
        head = handle.read(HEADER)
        if len(head) < HEADER or head[:4] != b"MUB1" or struct.unpack_from(">I", head, 4)[0] != 1:
            raise UnexpectedFormat("%s no es un archivo de datos del port conocido" % name)
        size = struct.unpack_from(">I", head, 12)[0]
        self.meta = head + handle.read(max(size - HEADER, 0))
        if len(self.meta) != size:
            raise UnexpectedFormat("%s está incompleto" % name)

    def u32(self, at):
        return struct.unpack_from(">I", self.meta, at)[0]

    def names(self):
        """(nombre, posición de la entrada) de cada recurso del contenedor."""
        strings, first = self.u32(80), self.u32(64)
        for entry in range(first, first + 32 * self.u32(68), 32):
            at = strings + self.u32(entry)
            yield self.meta[at:self.meta.index(b"\0", at)].decode("utf-8"), entry

    def check(self):
        clean = self.meta[:16] + bytes(4) + self.meta[20:]
        if zlib.crc32(clean) != self.u32(16):
            raise UnexpectedFormat("%s está dañado: su suma no coincide" % self.name)

    def text(self, entry):
        """Contenido del TextAsset al que apunta una entrada del contenedor."""
        series = self.u32(40) + 64 * self.u32(entry + 12)
        path_id = self.meta[entry + 16:entry + 24]
        table = self.u32(series + 12)
        here = self.u32(entry + 8) == 0     # otro valor apunta a un objeto de otro archivo
        for at in range(table, table + 24 * self.u32(series + 16), 24):
            if here and self.meta[at:at + 8] == path_id:
                break
        else:
            raise UnexpectedFormat("%s no contiene el objeto que anuncia" % self.name)
        kind = struct.unpack_from(">H", self.meta, at + 16)[0]
        if self.u32(self.u32(series + 20) + 56 * kind) != TEXT_ASSET:
            raise UnexpectedFormat("%s tiene un tipo inesperado donde iba un texto" % self.name)
        start, size, loose = self.u32(at + 8), self.u32(at + 12), self.u32(series + 44)
        if size == 0 or start + size > loose:
            raise UnexpectedFormat("%s tiene un objeto fuera de sitio" % self.name)
        first = start // BLOCK
        data = b"".join(self.block(series, i, min(BLOCK, loose - i * BLOCK))
                        for i in range(first, (start + size - 1) // BLOCK + 1))
        data = data[start - first * BLOCK:][:size]
        # TextAsset: nombre y texto, cada uno con su longitud y relleno a 4.
        text_at = (4 + struct.unpack_from(">I", data)[0] + 3) & ~3
        length = struct.unpack_from(">I", data, text_at)[0]
        text = data[text_at + 4:text_at + 4 + length]
        if len(text) != length:
            raise UnexpectedFormat("%s tiene un texto cortado" % self.name)
        return text.decode("utf-8-sig")

    def block(self, series, index, size):
        at = self.u32(48) + 8 * (self.u32(series + 36) + index)
        packed = self.u32(at + 4)
        self.handle.seek(self.u32(at))
        data = self.handle.read(packed & 0x7FFFFFFF)
        data = lz4_block(data, size) if packed >> 31 else data
        if len(data) != size:
            raise UnexpectedFormat("%s está incompleto" % self.name)
        return data


def _config_texts(folder):
    """Textos de configuración por nombre de archivo ("albums.json")."""
    found = {}
    files = sorted(folder.glob("*/*.mub"))
    if not files:
        raise ConvertError("La carpeta del port no tiene datos: falta datos/d con sus archivos .mub.")
    for path in files:
        with open(path, "rb") as handle:
            try:
                mub = _Mub(handle, path.name)
                for name, entry in mub.names():
                    if "/Configs/others/" not in name or not name.endswith(".json"):
                        continue
                    mub.check()
                    found[name.rsplit("/", 1)[1]] = mub.text(entry)
            except (struct.error, ValueError):
                raise UnexpectedFormat("%s está dañado" % path.name) from None
    return found


def _table(texts, name, fields):
    """Lista de filas de una tabla; exige que cada fila tenga los campos y tipos pedidos."""
    if name not in texts:
        raise UnexpectedFormat("A los datos del port les falta la tabla %s" % name)
    try:
        # El juego admite comas sobrantes antes de un cierre; el módulo json, no.
        rows = json.loads(re.sub(r",(\s*[\]}])", r"\1", texts[name]))
    except ValueError:
        raise UnexpectedFormat("La tabla %s del port no se entiende" % name) from None
    if not isinstance(rows, list) or not all(
            isinstance(row, dict) and all(type(row.get(key)) is kind for key, kind in fields.items())
            for row in rows):
        raise UnexpectedFormat("La tabla %s del port no tiene la forma esperada" % name)
    return rows


def read_port(folder):
    """Lee la carpeta del port, la que contiene default.xex y datos."""
    folder = Path(folder)
    data = folder / "datos" / "d"
    if not data.is_dir():
        raise ConvertError("Esa no es la carpeta del port: tiene que ser la que contiene default.xex y datos.")
    texts = _config_texts(data)
    songs = set()
    for album in _table(texts, "albums.json", {"jsonName": str, "needPurchase": bool, "free": bool}):
        if album["jsonName"] and (album["free"] or not album["needPurchase"]):
            songs.update(row["uid"] for row in _table(texts, album["jsonName"] + ".json", {"uid": str}))
    items = {kind: {index: row["chipAmount"]
                    for index, row in enumerate(_table(texts, kind + ".json", {"free": bool, "chipAmount": int}))
                    if row["free"]}
             for kind in ITEM_TYPES}
    if not songs:
        raise UnexpectedFormat("Los datos del port no tienen ninguna canción gratuita")
    return PortData(frozenset(songs), items)
