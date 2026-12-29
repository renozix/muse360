"""Conversión de una canción de la copia instalada a chart.json y pack."""
import hashlib
import re
import zlib
from pathlib import Path

from . import chart as chart_mod
from . import media, pack
from .errors import ConvertError, UnexpectedFormat

MAX_NAME = 42   # límite de nombre de archivo en FATX, extensión incluida
PACK_EXT = ".mpk"
CHART_EXT = ".chart.json"


def pack_stem(note_json, slot):
    """Nombre de archivo en minúsculas, válido en FATX y único por canción y dificultad."""
    original = "%s%d" % (note_json, slot)
    stem = re.sub(r"[^a-z0-9_-]+", "_", original.lower()).strip("_") or "song"
    limit = MAX_NAME - len(PACK_EXT)
    if stem != original.lower() or len(stem) > limit:
        # El nombre se alteró o se va a cortar: un sufijo evita que dos canciones choquen.
        digest = "%08x" % (zlib.crc32(original.encode("utf-8")) & 0xFFFFFFFF)
        stem = stem[:limit - len(digest) - 1].rstrip("_") + "_" + digest
    return stem


def _plain(path):
    """Ruta resuelta y sin el prefijo de rutas largas de Windows, para poder compararla."""
    text = str(Path(path).resolve())
    if text.startswith("\\\\?\\UNC\\"):
        text = "\\\\" + text[8:]
    elif text.startswith("\\\\?\\") or text.startswith("\\\\.\\"):
        text = text[4:]
    return Path(text).resolve()


def guard_output(target, install):
    """Impide escribir en la carpeta del juego o en su biblioteca de Steam."""
    target = _plain(target)
    for root in install.protected_roots():
        root = _plain(root)
        if target == root or root in target.parents:
            raise ConvertError("La salida no puede estar dentro de la instalación del juego "
                               "ni de la biblioteca de Steam: %s" % target)


def file_sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def song_chart(source, song, slot, table):
    """Chart normalizado de una canción y ranura de dificultad."""
    available = source.slots(song)
    if slot not in available:
        raise ConvertError("La canción %s no tiene la dificultad %d. Disponibles: %s"
                           % (song.uid, slot, ", ".join(str(s) for s in available) or "ninguna"))
    stage, payload = source.stage(song.chart_path(slot))
    return chart_mod.build_chart(stage, payload, table, {
        "title": song.title,
        "artist": song.artist,
        "charter": song.designers.get(slot, ""),
        "level": song.levels.get(slot, ""),
        "source_id": song.uid,
        "difficulty_slot": slot,
    })


def convert_song(source, song, slot, out_dir, with_cover=True, chart_only=False):
    """Escribe <nombre>.chart.json y, salvo chart_only, <nombre>.mpk en out_dir."""
    out_dir = Path(out_dir)
    guard_output(out_dir, source.install)
    table, _speed_conflicts = source.note_table()
    chart = song_chart(source, song, slot, table)
    # Todo se comprueba y se convierte antes de escribir: si algo falla, no queda
    # un chart sin su pack ni un chart que no se pueda empaquetar.
    pack.check_chart(chart)
    audio = cover = None
    if not chart_only:
        audio = media.audio_to_pcm(source.music_wav(song))
        cover = media.image_to_cover(source.cover_image(song)) if with_cover else None
        pack.build_meta(chart, audio)
        pack.build_cover(cover)
    out_dir.mkdir(parents=True, exist_ok=True)
    stem = pack_stem(song.note_json, slot)
    chart_path = out_dir / (stem + CHART_EXT)
    chart_mod.write_json(chart_path, chart)
    result = {"chart": chart_path, "chart_sha256": file_sha256(chart_path), "stats": chart["stats"],
              "meta": chart["meta"]}
    if chart_only:
        return result
    pack_path = out_dir / (stem + PACK_EXT)
    size = pack.write_pack(pack_path, chart, audio, cover)
    result.update(pack=pack_path, pack_size=size, pack_sha256=file_sha256(pack_path),
                  audio_frames=audio["frames"],
                  cover=(cover["width"], cover["height"]) if cover else None)
    return result


def verify_pack(pack_path, chart=None):
    """Valida un pack y, si se da el chart, comprueba que el pack lo contiene exacto.

    Lo que el runtime no carga es un error del lector (UnexpectedFormat). Los problemas
    que se devuelven son lo que el runtime tolera: valores que se salta o que no mira.
    """
    damaged = []
    _version, sections = pack.read_sections(pack_path, damaged)
    data = pack.read_pack(pack_path, with_audio=False)
    problems = ["sección desconocida %r dañada (CRC)" % tag for tag in damaged]
    for index, note in enumerate(data["notes"]):
        if note["type"].startswith("?"):
            problems.append("nota %d con tipo desconocido" % index)
        if note["lane"] > pack.LANE_ANY:
            problems.append("nota %d con carril desconocido" % index)
        if any(flag.startswith("?") for flag in note["flags"]):
            problems.append("nota %d con banderas desconocidas" % index)
    for index, event in enumerate(data["events"]):
        if event["kind"].startswith("?"):
            problems.append("evento %d con clase desconocida" % index)
    if data["cover"] and data["cover"]["flags"] & ~pack.COVER_FLAG_SWAP16:
        problems.append("portada con banderas desconocidas")
    if chart is not None:
        try:
            if pack.build_notes(chart) != sections[b"NOTE"]:
                problems.append("las notas del pack no coinciden con el chart")
            if pack.build_events(chart) != sections[b"EVNT"]:
                problems.append("los eventos del pack no coinciden con el chart")
            meta = chart["meta"]
            for key in pack.META_STRINGS:
                if meta.get(key, "") != data["meta"].get(key, ""):
                    problems.append("meta.%s distinto" % key)
            # Los campos que el chart puede omitir se comparan con el valor que escribe el pack.
            for key, default in sorted(pack.META_DEFAULTS.items()):
                if meta.get(key, default) != data["meta"][key]:
                    problems.append("meta.%s distinto" % key)
            # Se compara el entero que guarda el pack, no los decimales.
            if pack.bpm_milli(meta["bpm"]) != pack.bpm_milli(data["meta"]["bpm"]):
                problems.append("meta.bpm distinto")
        except (KeyError, TypeError, ValueError, AttributeError, ArithmeticError) as exc:
            raise UnexpectedFormat("El chart está incompleto o tiene campos con otra forma: %s: %s"
                                   % (type(exc).__name__, exc)) from exc
    return data, problems
