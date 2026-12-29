"""Localiza y lee la partida de PC. Nunca escribe en ella ni en su carpeta."""
import os
from datetime import datetime
from pathlib import Path

from muse_convert import odin
from muse_convert.errors import ConvertError, UnexpectedFormat

SUFFIX = "MuseDashSaves.sav"
MAX_BYTES = 64 << 20
DOCUMENTS = ("Account", "Achievement", "StageAchievement")


def find_saves(local_app_data=None):
    """Partidas de este equipo, de la más reciente a la más antigua."""
    base = local_app_data or os.environ.get("LOCALAPPDATA")
    if not base:
        return []
    found = [path for path in Path(base, "Steam", "MuseDash").glob("*" + SUFFIX) if path.is_file()]
    return sorted(found, key=lambda path: path.stat().st_mtime, reverse=True)


def describe(path):
    """Texto para enseñar una partida. El nombre del archivo lleva el identificador de la cuenta: no se muestra."""
    return "modificada el " + datetime.fromtimestamp(Path(path).stat().st_mtime).strftime("%Y-%m-%d %H:%M")


class Document:
    """Una de las tablas de la partida. Cada valor se interpreta al pedirlo."""

    def __init__(self, name, data):
        self.name = name
        root, self.nodes = odin.parse(data)
        items = root.get("$items", [])
        if len(root) != 1 or len(items) != 1:
            raise UnexpectedFormat("La tabla %s de la partida no tiene la forma esperada" % name)
        self.values = _pairs(items[0], "la tabla " + name)

    def __contains__(self, key):
        return key in self.values

    def __iter__(self):
        return iter(self.values)

    def __getitem__(self, key):
        return self.plain(self.values[key])

    def plain(self, value):
        """Quita las envolturas del juego y deja números, textos, listas y diccionarios."""
        value = odin.resolve(value, self.nodes)
        if not isinstance(value, dict):
            return value
        for wrapper in ("m_Value", "m_Result"):
            if wrapper in value:
                return self.plain(value[wrapper])
        if "m_Fields" in value:
            fields = _pairs(odin.resolve(value["m_Fields"], self.nodes), "una ficha de " + self.name)
            return {key: self.plain(item) for key, item in fields.items()}
        if "$array" in value:
            return [self.plain(item) for item in value["$array"]]
        if len(value.get("$items", ())) == 1:
            return self.plain(value["$items"][0])
        raise UnexpectedFormat("La tabla %s de la partida tiene un valor de un tipo desconocido" % self.name)


def _pairs(node, what):
    """Diccionario de C# tal como lo guarda Odin: una lista de pares $k y $v."""
    pairs = odin.as_list(node, what)
    if not all(isinstance(pair, dict) and isinstance(pair.get("$k"), str) and "$v" in pair for pair in pairs):
        raise UnexpectedFormat("La partida tiene pares sin nombre en " + what)
    result = {pair["$k"]: pair["$v"] for pair in pairs}
    if len(result) != len(pairs):
        raise UnexpectedFormat("La partida repite un nombre en " + what)
    return result


def parse_save(data):
    """Interpreta los bytes de una partida de PC y devuelve sus tablas por nombre."""
    root, _nodes = odin.parse(data)
    items = root.get("$items", [])
    if len(root) != 1 or len(items) != 1:
        raise UnexpectedFormat("El archivo no es una partida de Muse Dash para PC")
    tables = _pairs(items[0], "su índice")
    result = {}
    for name in DOCUMENTS:
        if name not in tables:
            raise UnexpectedFormat("A la partida le falta la tabla " + name)
        try:
            blob = tables[name]["$items"][0]["$primitive"]
        except (KeyError, IndexError, TypeError):
            raise UnexpectedFormat("La tabla %s de la partida no es un bloque de datos" % name) from None
        result[name] = Document(name, blob)
    return result


def read_save(path):
    """Lee la partida entera a memoria, en solo lectura, y la interpreta."""
    try:
        with open(path, "rb") as handle:
            data = handle.read(MAX_BYTES + 1)
    except OSError as error:
        # El mensaje del sistema incluye la ruta, y con ella el identificador de la cuenta.
        raise ConvertError("No se puede leer la partida de PC: %s" % (error.strerror or "error de lectura")) from None
    if not data or len(data) > MAX_BYTES:
        raise UnexpectedFormat("El archivo elegido no es una partida: está vacío o es demasiado grande")
    return parse_save(data)
