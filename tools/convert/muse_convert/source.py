"""Acceso a los datos de la copia instalada: canciones, charts, audio y portadas.

Aquí vive lo que depende de cómo organiza el juego sus archivos. Todo se
resuelve a través del catálogo; no se construyen nombres de bundle a mano.
"""
import json
import os
from collections import OrderedDict
from pathlib import Path

from . import bundles, catalog, locate
from .errors import ConvertError, UnexpectedFormat

CONFIG_DIR = "Assets/Static Resources/Data/Configs/others/"
STAGE_DIR = "Assets/Static Resources/Data/Configs/StageInfos/"
MUSIC_DIR = "Assets/Static Resources/Data/Audio/Stage/Music/"
COVER_DIR = "Assets/Static Resources/Data/Stage/Cover/"
MAX_SLOT = 5
NOTE_FIELDS = ("uid", "ibms_id", "type", "pathway", "speed", "score", "boss_action",
               "left_perfect_range", "left_great_range", "right_perfect_range", "right_great_range")
SONG_FIELDS = ("uid", "name", "author", "music", "cover", "noteJson", "scene")


def strip_json_extras(text):
    """Quita, fuera de las cadenas, los comentarios de línea (//) y las comas finales."""
    out = []
    in_string = False
    escaped = False
    index = 0
    size = len(text)
    while index < size:
        char = text[index]
        if in_string:
            out.append(char)
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
        elif char == '"':
            in_string = True
            out.append(char)
        elif char == "/" and text[index + 1:index + 2] == "/":
            while index < size and text[index] != "\n":
                index += 1
            continue
        else:
            out.append(char)
        index += 1
    text = "".join(out)
    out = []
    in_string = False
    escaped = False
    size = len(text)
    for index, char in enumerate(text):
        if in_string:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
        elif char == '"':
            in_string = True
        elif char == ",":
            ahead = index + 1
            while ahead < size and text[ahead] in " \t\r\n":
                ahead += 1
            if ahead >= size or text[ahead] in "}]":
                continue
        out.append(char)
    return "".join(out)


def parse_config(text, what):
    """JSON de configuración del juego. Algunos archivos traen comentarios y comas finales."""
    try:
        return json.loads(text)
    except ValueError:
        pass
    try:
        return json.loads(strip_json_extras(text))
    except ValueError as exc:
        raise UnexpectedFormat("%s no es JSON válido: %s" % (what, exc)) from exc


def note_table(rows):
    """Indexa la tabla de notas por uid. Devuelve (tabla, uids repetidos con otra velocidad).

    Algunas filas repiten uid y solo cambian en campos visuales. Se conserva la
    primera. Si una repetición cambia la velocidad, el uid se devuelve en la
    lista; si cambia cualquier otro campo que el conversor usa, es un error,
    porque no hay forma de saber qué fila aplica.
    """
    if not isinstance(rows, list):
        raise UnexpectedFormat("La tabla de notas no es una lista")
    table = {}
    conflicts = set()
    for index, row in enumerate(rows):
        if not isinstance(row, dict):
            raise UnexpectedFormat("La fila %d de la tabla de notas no es un objeto" % index)
        missing = [name for name in NOTE_FIELDS if name not in row]
        if missing:
            raise UnexpectedFormat("A la fila %d de la tabla de notas le faltan campos: %s"
                                   % (index, ", ".join(missing)))
        entry = {name: row[name] for name in NOTE_FIELDS}
        if not all(isinstance(value, str) for value in entry.values()):
            raise UnexpectedFormat("La fila %d de la tabla de notas tiene campos que no son texto"
                                   % index)
        previous = table.get(entry["uid"])
        if previous is None:
            table[entry["uid"]] = entry
        elif previous != entry:
            differing = sorted(name for name in NOTE_FIELDS if previous[name] != entry[name])
            if differing != ["speed"]:
                raise UnexpectedFormat("La nota %s aparece en varias filas que difieren en %s"
                                       % (entry["uid"], ", ".join(differing)))
            conflicts.add(entry["uid"])
    return table, sorted(conflicts)


class Song:
    """Una canción del índice de álbumes."""

    def __init__(self, album, row):
        if not isinstance(row, dict):
            raise UnexpectedFormat("Una canción del álbum %s no es un objeto" % album)
        missing = [name for name in SONG_FIELDS if not isinstance(row.get(name), str)]
        if missing:
            raise UnexpectedFormat("A una canción del álbum %s le faltan campos: %s"
                                   % (album, ", ".join(missing)))
        self.album = album
        self.uid = row["uid"]
        self.title = row["name"]
        self.artist = row["author"]
        self.music = row["music"]
        self.cover = row["cover"]
        self.note_json = row["noteJson"]
        self.scene = row["scene"]
        self.bpm_text = str(row.get("bpm", ""))
        self.levels = {slot: str(row.get("difficulty%d" % slot) or "")
                       for slot in range(1, MAX_SLOT + 1)}
        self.designers = {slot: str(row.get("levelDesigner%d" % slot)
                                    or row.get("levelDesigner") or "")
                          for slot in range(1, MAX_SLOT + 1)}

    def chart_path(self, slot):
        return "%s%s%d.asset" % (STAGE_DIR, self.note_json, slot)


class Source:
    """La copia instalada, abierta en solo lectura."""

    def __init__(self, install, cat, cache_size=4):
        self.install = install
        self.catalog = cat
        self._cache = OrderedDict()
        self._cache_size = cache_size
        self._songs = None
        self._stems = None

    @classmethod
    def open(cls, override=None):
        install = locate.find_game(override)
        return cls(install, catalog.Catalog.load(install.catalog))

    def bundle_file(self, asset_path):
        """Archivo del bundle que contiene el asset. Debe estar dentro de la carpeta aa."""
        internal_id = self.catalog.bundle_for(asset_path)
        path = self.install.resolve_runtime_path(internal_id)
        if path is None:
            raise UnexpectedFormat("El bundle de %s no es un archivo local: %s"
                                   % (asset_path, internal_id))
        # Comparación de texto, sin seguir enlaces: lo que se descarta es un id con ".."
        # o con otra unidad, no una carpeta de datos montada mediante un enlace.
        base = Path(os.path.normcase(os.path.normpath(str(self.install.aa_dir))))
        plain = Path(os.path.normcase(os.path.normpath(str(path))))
        if base not in plain.parents:
            raise UnexpectedFormat("El bundle de %s queda fuera de la carpeta de datos: %s"
                                   % (asset_path, internal_id))
        return path

    def bundle(self, asset_path):
        path = self.bundle_file(asset_path)
        key = str(path)
        if key in self._cache:
            self._cache.move_to_end(key)
            return self._cache[key]
        opened = bundles.Bundle(path)
        self._cache[key] = opened
        while len(self._cache) > self._cache_size:
            self._cache.popitem(last=False)
        return opened

    def config(self, name):
        path = CONFIG_DIR + name
        return parse_config(self.bundle(path).text(path), name)

    def note_table(self):
        return note_table(self.config("notedata.json"))

    def songs(self):
        if self._songs is None:
            albums = self.config("albums.json")
            if not isinstance(albums, list):
                raise UnexpectedFormat("albums.json no es una lista")
            found = []
            for album in albums:
                if not isinstance(album, dict):
                    raise UnexpectedFormat("Un elemento de albums.json no es un objeto")
                name = album.get("jsonName")
                if not name:
                    continue
                if not isinstance(name, str):
                    raise UnexpectedFormat("jsonName de un álbum no es un texto")
                rows = self.config(name + ".json")
                if not isinstance(rows, list):
                    raise UnexpectedFormat("%s.json no es una lista" % name)
                found.extend(Song(name, row) for row in rows)
            self._songs = found
        return self._songs

    def find_song(self, query):
        """Busca por uid, por nombre de chart o de pista, o por título exacto."""
        wanted = query.strip().lower()
        songs = self.songs()
        for keys in (lambda s: (s.uid,), lambda s: (s.note_json, s.music), lambda s: (s.title,)):
            matches = [song for song in songs if wanted in (key.lower() for key in keys(song))]
            if len(matches) == 1:
                return matches[0]
            if matches:
                raise ConvertError("Hay %d canciones que coinciden con %r; usa el uid: %s"
                                   % (len(matches), query, ", ".join(s.uid for s in matches[:10])))
        raise ConvertError("No hay ninguna canción %r. Usa el subcomando songs para listarlas." % query)

    def slots(self, song):
        """Ranuras de dificultad que tienen chart en el catálogo."""
        return [slot for slot in range(1, MAX_SLOT + 1) if self.catalog.find(song.chart_path(slot))]

    def chart_paths(self):
        """Todas las rutas de chart del catálogo, ordenadas."""
        return sorted(set(path for path in self.catalog.asset_paths() if path.startswith(STAGE_DIR)))

    def asset_by_stem(self, directory, stem):
        """Ruta de asset bajo `directory` cuyo nombre sin extensión es `stem`."""
        if self._stems is None:
            self._stems = {}
            for path in set(self.catalog.asset_paths()):
                folder, _sep, name = path.rpartition("/")
                self._stems.setdefault(name.rsplit(".", 1)[0].lower(), []).append(path)
        matches = sorted(path for path in self._stems.get(stem.lower(), ())
                         if path.startswith(directory))
        if not matches:
            raise UnexpectedFormat("El catálogo no tiene %s bajo %s" % (stem, directory))
        if len(matches) > 1:
            raise UnexpectedFormat("Hay varios assets llamados %s bajo %s" % (stem, directory))
        return matches[0]

    def stage(self, chart_path):
        """Devuelve (campos del StageInfo, bytes de Odin) de un chart."""
        tree = self.bundle(chart_path).typetree(chart_path)
        return tree, bundles.odin_payload(tree, chart_path)

    def music_wav(self, song):
        path = self.asset_by_stem(MUSIC_DIR, song.music)
        return self.bundle(path).audio_wav(path)

    def cover_image(self, song):
        path = self.asset_by_stem(COVER_DIR, song.cover)
        return self.bundle(path).image(path)
