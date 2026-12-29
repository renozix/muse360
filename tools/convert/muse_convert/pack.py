"""Lectura y escritura del pack MPK1 (ver docs/PACK_FORMAT.md).

Todo es big-endian. Las secciones empiezan en múltiplos de 2048 bytes y cada
una lleva su CRC32. El escritor es determinista: no guarda fechas ni rutas.

El lector rechaza lo mismo que el cargador del runtime (runtime/core/muse_pack.cpp).
Lo que el runtime tolera y se salta no impide leer el pack; `verify` lo cuenta
como problema.
"""
import math
import os
import struct
import zlib

from .errors import UnexpectedFormat

MAGIC = b"MPK1"
VERSION = (1, 0)
ALIGN = 2048

HEADER = struct.Struct(">4sHHIIQII")       # 32 bytes
ENTRY = struct.Struct(">4sIQQII")          # 32 bytes
META_FIXED = struct.Struct(">IiIIIHHHHIIHH")  # 40 bytes
NOTE_HEAD = struct.Struct(">II")
NOTE_REC = struct.Struct(">iIBBBBHHHHHH")   # 24 bytes
EVENT_REC = struct.Struct(">iIHhHH")        # 16 bytes
COVER_HEAD = struct.Struct(">HHHHII")       # 16 bytes

META_STRINGS = ("title", "artist", "charter", "level", "source_id", "scene", "source_md5")

NOTE_TYPES = {"TAP": 1, "HOLD": 2, "MASH": 3, "AVOID": 4, "PICKUP": 5}
NOTE_TYPE_NAMES = {v: k for k, v in NOTE_TYPES.items()}
NOTE_FLAGS = {"DOUBLE": 1, "BOSS": 2, "HIDDEN": 4, "HEART": 8}
KNOWN_FLAGS = 0x0F
META_DEFAULTS = {"audio_offset_us": 0, "difficulty_slot": 0, "lanes": 2}
LANE_GROUND, LANE_AIR, LANE_ANY = 0, 1, 2
EVENT_KINDS = {"OTHER": 0, "BOSS": 1, "SCENE": 2, "EFFECT": 3, "BPM": 4}
EVENT_KIND_NAMES = {v: k for k, v in EVENT_KINDS.items()}
COVER_FORMATS = {"DXT1": 1, "DXT5": 3}
COVER_FLAG_SWAP16 = 1   # bloques con las palabras de 16 bits ya invertidas para la consola
WINDOW_UNIT_US = 100    # las ventanas se guardan en unidades de 100 microsegundos
WINDOW_KEYS = ("perfect_early", "perfect_late", "great_early", "great_late")

SECTION_ORDER = (b"META", b"NOTE", b"EVNT", b"COVR", b"PCM0")
SAMPLE_RATE, CHANNELS, BITS = 48000, 2, 16
MAX_SLOT = 5
MAX_SPEED = 3
COVER_MAX = 512
COVER_BLOCK_BYTES = {"DXT1": 8, "DXT5": 16}
TIMED_TYPES = ("HOLD", "MASH")   # únicos tipos con duración

# Límites del formato (docs/PACK_FORMAT.md, "Límites").
FILE_MAX = 2**31 - 1                    # el archivo entero: 2 GiB menos un byte
MAX_SECTIONS = 64                       # entradas de la tabla
SMALL_SECTION_MAX = 16 * 1024 * 1024    # META, NOTE, EVNT y COVR
SMALL_SECTIONS = (b"META", b"NOTE", b"EVNT", b"COVR")
NOTE_END_MAX_US = 2139000000            # una nota acaba (time_us + duration_us) como muy tarde aquí
LEAD_MAX_US = 600000000                 # desfase del audio y antelación de la primera nota
MAX_NOTES = (SMALL_SECTION_MAX - NOTE_HEAD.size) // NOTE_REC.size      # 699 050
MAX_EVENTS = (SMALL_SECTION_MAX - NOTE_HEAD.size) // EVENT_REC.size    # 1 048 575


def _pad(size, align):
    return (-size) % align


def _put_string(text):
    try:
        raw = text.encode("utf-8")
    except UnicodeEncodeError as exc:
        raise UnexpectedFormat("Una cadena de META no se puede escribir en UTF-8: %s" % exc) from exc
    if len(raw) > 0xFFFF:
        raise UnexpectedFormat("Cadena demasiado larga para el pack (%d bytes)" % len(raw))
    body = struct.pack(">H", len(raw)) + raw
    return body + b"\0" * _pad(len(body), 4)


def _checked(value, low, high, what):
    """Entero dentro de un rango. No convierte: un decimal, un texto o un booleano son errores."""
    if isinstance(value, bool) or not isinstance(value, int):
        raise UnexpectedFormat("%s debe ser un entero: %r" % (what, value))
    if not (low <= value <= high):
        raise UnexpectedFormat("%s fuera de rango: %r (permitido %d..%d)" % (what, value, low, high))
    return value


def _meta_text(meta, key):
    value = meta.get(key, "")
    if not isinstance(value, str):
        raise UnexpectedFormat("meta.%s debe ser un texto: %r" % (key, value))
    return value


def _window(value_us, what):
    """Ventana en unidades de 100 microsegundos. No se redondea: debe ser exacta."""
    if isinstance(value_us, bool) or not isinstance(value_us, int) or value_us % WINDOW_UNIT_US:
        raise UnexpectedFormat("%s debe ser un entero múltiplo de %d microsegundos: %r"
                               % (what, WINDOW_UNIT_US, value_us))
    return _checked(value_us // WINDOW_UNIT_US, 0, 0xFFFF, what)


def bpm_milli(bpm):
    """BPM en milésimas, redondeado al par. Es el valor que guarda el pack."""
    if isinstance(bpm, bool) or not isinstance(bpm, (int, float)) or not math.isfinite(bpm):
        raise UnexpectedFormat("bpm no es un número válido: %r" % (bpm,))
    return _checked(int(round(bpm * 1000)), 0, 0xFFFFFFFF, "bpm")


def _audio_offset(chart):
    """Desfase del audio del chart. El silencio inicial del juego compensa hasta LEAD_MAX_US."""
    meta = chart["meta"]
    if not isinstance(meta, dict):
        raise UnexpectedFormat("meta debe ser un objeto")
    return _checked(meta.get("audio_offset_us", META_DEFAULTS["audio_offset_us"]),
                    -LEAD_MAX_US, LEAD_MAX_US, "audio_offset_us")


def _note_times(time_us, duration_us, audio_offset_us, where):
    """Una nota tiene que caber en el tiempo que el juego puede medir (ver "Límites")."""
    if time_us + duration_us > NOTE_END_MAX_US:
        raise UnexpectedFormat("%s: acaba en %d µs y el límite es %d"
                               % (where, time_us + duration_us, NOTE_END_MAX_US))
    if time_us + audio_offset_us < -LEAD_MAX_US:
        raise UnexpectedFormat("%s: empieza %d µs antes del audio y el límite es %d"
                               % (where, -(time_us + audio_offset_us), LEAD_MAX_US))


def _meta_values(chart):
    """Campos de META que salen del chart, ya validados: (enteros, cadenas codificadas)."""
    audio_offset = _audio_offset(chart)
    meta = chart["meta"]
    numbers = (
        bpm_milli(meta["bpm"]),
        audio_offset,
        _checked(meta.get("difficulty_slot", META_DEFAULTS["difficulty_slot"]),
                 0, MAX_SLOT, "difficulty_slot"),
        _checked(meta.get("lanes", META_DEFAULTS["lanes"]), 2, 2, "lanes"),
    )
    return numbers, b"".join(_put_string(_meta_text(meta, key)) for key in META_STRINGS)


def build_meta(chart, audio):
    (bpm, audio_offset, slot, lanes), strings = _meta_values(chart)
    if (audio["sample_rate"], audio["channels"], audio["bits"]) != (SAMPLE_RATE, CHANNELS, BITS):
        raise UnexpectedFormat("El audio del pack debe ser de %d Hz, %d canales y %d bits"
                               % (SAMPLE_RATE, CHANNELS, BITS))
    frames = _checked(audio["frames"], 0, 0xFFFFFFFF, "frames")
    fixed = META_FIXED.pack(
        bpm, audio_offset,
        _checked(frames * 1000000 // SAMPLE_RATE, 0, 0xFFFFFFFF, "duración"),
        SAMPLE_RATE, frames, CHANNELS, BITS, slot, lanes,
        len(chart["notes"]), len(chart["events"]), len(META_STRINGS), 0,
    )
    return fixed + strings


def check_chart(chart):
    """Comprueba todo lo que el pack exige al chart, sin audio ni portada.

    Sirve para fallar antes de escribir ningún archivo.
    """
    _meta_values(chart)
    build_notes(chart)
    build_events(chart)


def build_notes(chart):
    if len(chart["notes"]) > MAX_NOTES:
        raise UnexpectedFormat("El chart tiene %d notas y la sección NOTE (16 MiB) admite %d"
                               % (len(chart["notes"]), MAX_NOTES))
    audio_offset = _audio_offset(chart)
    out = [NOTE_HEAD.pack(len(chart["notes"]), NOTE_REC.size)]
    last = None
    for index, note in enumerate(chart["notes"]):
        where = "nota %d" % index
        time_us = _checked(note["time_us"], -2**31, 2**31 - 1, where + ": time_us")
        if last is not None and time_us < last:
            raise UnexpectedFormat("Las notas no están ordenadas por tiempo (índice %d)" % index)
        last = time_us
        kind = note["type"]
        if not isinstance(kind, str) or kind not in NOTE_TYPES:
            raise UnexpectedFormat("Tipo de nota desconocido: %r" % (kind,))
        flags = 0
        for name in note.get("flags", ()):
            if not isinstance(name, str) or name not in NOTE_FLAGS:
                raise UnexpectedFormat("Bandera de nota desconocida: %r" % (name,))
            flags |= NOTE_FLAGS[name]
        duration = _checked(note.get("duration_us", 0), 0, 0xFFFFFFFF, where + ": duration_us")
        if duration and kind not in TIMED_TYPES:
            raise UnexpectedFormat("%s: una nota %s no lleva duración" % (where, kind))
        if kind == "HOLD" and not duration:
            raise UnexpectedFormat("%s: una nota HOLD necesita duración" % where)
        _note_times(time_us, duration, audio_offset, where)
        win = note["windows_us"]
        windows = [_window(win[key], "%s: ventana %s" % (where, key)) for key in WINDOW_KEYS]
        if windows[2] < windows[0] or windows[3] < windows[1]:
            raise UnexpectedFormat("%s: la ventana de bien es menor que la de perfecto" % where)
        out.append(NOTE_REC.pack(
            time_us,
            duration,
            _checked(note["lane"], LANE_GROUND, LANE_ANY, where + ": lane"),
            NOTE_TYPES[kind],
            flags,
            _checked(note.get("speed", 0), 0, MAX_SPEED, where + ": speed"),
            windows[0], windows[1], windows[2], windows[3],
            _checked(note.get("src_type", 0), 0, 0xFFFF, where + ": src_type"),
            _checked(note.get("value", 0), 0, 0xFFFF, where + ": value"),
        ))
    return b"".join(out)


def build_events(chart):
    if len(chart["events"]) > MAX_EVENTS:
        raise UnexpectedFormat("El chart tiene %d eventos y la sección EVNT (16 MiB) admite %d"
                               % (len(chart["events"]), MAX_EVENTS))
    out = [NOTE_HEAD.pack(len(chart["events"]), EVENT_REC.size)]
    last = None
    for index, event in enumerate(chart["events"]):
        time_us = _checked(event["time_us"], -2**31, 2**31 - 1, "evento %d: time_us" % index)
        if last is not None and time_us < last:
            raise UnexpectedFormat("Los eventos no están ordenados por tiempo (índice %d)" % index)
        last = time_us
        if not isinstance(event["kind"], str) or event["kind"] not in EVENT_KINDS:
            raise UnexpectedFormat("Tipo de evento desconocido: %r" % (event["kind"],))
        where = "evento %d" % index
        out.append(EVENT_REC.pack(
            time_us,
            _checked(event.get("duration_us", 0), 0, 0xFFFFFFFF, where + ": duration_us"),
            EVENT_KINDS[event["kind"]],
            _checked(event.get("arg", 0), -32768, 32767, where + ": arg"),
            _checked(event.get("src_type", 0), 0, 0xFFFF, where + ": src_type"),
            0,
        ))
    return b"".join(out)


def build_cover(cover):
    if cover is None:
        return COVER_HEAD.pack(0, 0, 0, 0, 0, 0)
    if cover["format"] not in COVER_FORMATS:
        raise UnexpectedFormat("Formato de portada desconocido: %r" % (cover["format"],))
    width = _checked(cover["width"], 4, COVER_MAX, "portada: ancho")
    height = _checked(cover["height"], 4, COVER_MAX, "portada: alto")
    if width % 4 or height % 4:
        raise UnexpectedFormat("La portada debe medir múltiplos de 4: %dx%d" % (width, height))
    mips = _checked(cover.get("mips", 1), 1, 1, "portada: mipmaps")
    flags = _checked(cover.get("flags", 0), 0, COVER_FLAG_SWAP16, "portada: banderas")
    expected = (width // 4) * (height // 4) * COVER_BLOCK_BYTES[cover["format"]]
    if len(cover["data"]) != expected:
        raise UnexpectedFormat("La portada de %dx%d %s debe medir %d bytes y mide %d"
                               % (width, height, cover["format"], expected, len(cover["data"])))
    return COVER_HEAD.pack(width, height, COVER_FORMATS[cover["format"]], mips, expected,
                           flags) + bytes(cover["data"])


def write_pack(path, chart, audio, cover=None):
    """Escribe el pack. `audio` = {sample_rate, channels, bits, frames, data(bytes BE)}."""
    expected = audio["frames"] * audio["channels"] * (audio["bits"] // 8)
    if len(audio["data"]) != expected:
        raise UnexpectedFormat("El audio mide %d bytes y se esperaban %d" % (len(audio["data"]), expected))
    sections = [
        (b"META", build_meta(chart, audio)),
        (b"NOTE", build_notes(chart)),
        (b"EVNT", build_events(chart)),
        (b"COVR", build_cover(cover)),
        (b"PCM0", audio["data"]),
    ]
    for tag, data in sections:
        _section_size(tag, len(data))
    # El tamaño del archivo se conoce, y se comprueba, antes de crearlo.
    offsets, total = layout([len(data) for _tag, data in sections])
    table_size = HEADER.size + ENTRY.size * len(sections)
    table = b"".join(ENTRY.pack(tag, 0, offset, len(data), zlib.crc32(data) & 0xFFFFFFFF, 0)
                     for offset, (tag, data) in zip(offsets, sections))
    header = HEADER.pack(MAGIC, VERSION[0], VERSION[1], len(sections), HEADER.size, total, 0,
                         zlib.crc32(table) & 0xFFFFFFFF)
    with open(path, "wb") as handle:
        handle.write(header)
        handle.write(table)
        handle.write(b"\0" * _pad(table_size, ALIGN))
        for _tag, data in sections:
            handle.write(data)
            handle.write(b"\0" * _pad(len(data), ALIGN))
    return total


def layout(sizes):
    """Dónde cae cada sección de un pack y cuánto mide el archivo: (offsets, total).

    `sizes` son los tamaños de las secciones en el orden en que se escriben. El archivo
    entero no pasa de FILE_MAX: si se pasa, no hay pack que escribir.
    """
    table_size = HEADER.size + ENTRY.size * len(sizes)
    offset = table_size + _pad(table_size, ALIGN)
    offsets = []
    for size in sizes:
        offsets.append(offset)
        offset += size + _pad(size, ALIGN)
    if offset > FILE_MAX:
        raise UnexpectedFormat("El pack mediría %d bytes y un archivo de pack no llega a 2 GiB "
                               "(el límite es %d bytes)" % (offset, FILE_MAX))
    return offsets, offset


def _file_size(handle):
    """Tamaño de un archivo abierto, sin leerlo."""
    return os.fstat(handle.fileno()).st_size


def _section_size(tag, size):
    """Tope de tamaño de las secciones que un lector carga enteras.

    PCM0 y las secciones desconocidas no tienen otro tope que el del archivo.
    """
    if tag in SMALL_SECTIONS and size > SMALL_SECTION_MAX:
        raise UnexpectedFormat("Sección %r demasiado grande: %d bytes y el límite es 16 MiB" % (tag, size))


def _get_string(buf, pos):
    (length,) = struct.unpack_from(">H", buf, pos)
    start = pos + 2
    if start + length > len(buf):
        raise UnexpectedFormat("Cadena de META truncada")
    text = buf[start:start + length].decode("utf-8")
    size = 2 + length
    return text, pos + size + _pad(size, 4)


def read_sections(path, damaged=None):
    """Valida cabecera, tabla y CRC. Devuelve ((mayor, menor), {etiqueta: bytes}).

    Una sección de etiqueta desconocida con el CRC mal no impide leer el pack, igual
    que en el runtime, que no la lee. No se devuelve; si se pasa la lista `damaged`,
    su etiqueta se añade a ella.
    """
    with open(path, "rb") as handle:
        # Un archivo de 2 GiB o más no es un pack: se rechaza sin cargarlo en memoria.
        size = _file_size(handle)
        if size > FILE_MAX:
            raise UnexpectedFormat("El archivo mide %d bytes y un archivo de pack no llega a 2 GiB "
                                   "(el límite es %d bytes)" % (size, FILE_MAX))
        blob = handle.read()
    if len(blob) < HEADER.size:
        raise UnexpectedFormat("Archivo demasiado corto para ser un pack")
    magic, major, minor, count, table_off, file_size, _flags, table_crc = HEADER.unpack_from(blob, 0)
    if magic != MAGIC:
        raise UnexpectedFormat("Magia incorrecta: %r" % magic)
    if major != VERSION[0]:
        raise UnexpectedFormat("Versión de pack no soportada: %d.%d" % (major, minor))
    if file_size != len(blob):
        raise UnexpectedFormat("Tamaño declarado %d distinto del real %d" % (file_size, len(blob)))
    if count > MAX_SECTIONS:
        raise UnexpectedFormat("La tabla declara %d secciones y el límite es %d" % (count, MAX_SECTIONS))
    if table_off < HEADER.size or table_off % 8 or table_off + ENTRY.size * count > len(blob):
        raise UnexpectedFormat("La tabla de secciones no cabe en el archivo o no está alineada a 8")
    table = blob[table_off:table_off + ENTRY.size * count]
    if zlib.crc32(table) & 0xFFFFFFFF != table_crc:
        raise UnexpectedFormat("CRC de la tabla de secciones incorrecto")
    sections, seen = {}, set()
    for index in range(count):
        tag, _fl, offset, size, crc, _res = ENTRY.unpack_from(table, index * ENTRY.size)
        if tag in seen:
            raise UnexpectedFormat("Sección %r repetida" % tag)
        seen.add(tag)
        if offset % ALIGN:
            raise UnexpectedFormat("Sección %r sin alinear a %d" % (tag, ALIGN))
        if offset > len(blob) or size > len(blob) - offset:
            raise UnexpectedFormat("Sección %r fuera del archivo" % tag)
        _section_size(tag, size)
        data = blob[offset:offset + size]
        if zlib.crc32(data) & 0xFFFFFFFF != crc:
            if tag in SECTION_ORDER:
                raise UnexpectedFormat("Sección %r dañada (CRC)" % tag)
            if damaged is not None:
                damaged.append(tag)
            continue
        sections[tag] = data
    for tag in SECTION_ORDER:
        if tag not in sections:
            raise UnexpectedFormat("Falta la sección %r" % tag)
    return (major, minor), sections


def read_pack(path, with_audio=True):
    """Lee y valida un pack. Lanza UnexpectedFormat si algo no cuadra."""
    (major, minor), sections = read_sections(path)
    try:
        return _parse_sections(major, minor, sections, with_audio)
    except (struct.error, UnicodeDecodeError) as exc:
        raise UnexpectedFormat("Una sección del pack está truncada o mal formada: %s" % exc) from exc


def _parse_sections(major, minor, sections, with_audio):
    meta_raw = sections[b"META"]
    (bpm_milli, audio_offset, duration_us, rate, frames, channels, bits, slot, lanes,
     note_count, event_count, string_count, _r) = META_FIXED.unpack_from(meta_raw, 0)
    pos, strings = META_FIXED.size, []
    for _ in range(string_count):
        text, pos = _get_string(meta_raw, pos)
        strings.append(text)
    if (rate, channels, bits) != (SAMPLE_RATE, CHANNELS, BITS) or lanes != 2:
        raise UnexpectedFormat("META declara %d Hz, %d canales, %d bits y %d carriles; el pack es de "
                               "%d Hz, %d canales, %d bits y 2 carriles"
                               % (rate, channels, bits, lanes, SAMPLE_RATE, CHANNELS, BITS))
    if duration_us != frames * 1000000 // SAMPLE_RATE:
        raise UnexpectedFormat("META declara %d µs de duración y %d frames dan %d"
                               % (duration_us, frames, frames * 1000000 // SAMPLE_RATE))
    if not (-LEAD_MAX_US <= audio_offset <= LEAD_MAX_US):
        raise UnexpectedFormat("META: audio_offset_us fuera de rango: %d (permitido %d..%d)"
                               % (audio_offset, -LEAD_MAX_US, LEAD_MAX_US))
    meta = dict(zip(META_STRINGS, strings))
    meta.update(bpm=bpm_milli / 1000.0, audio_offset_us=audio_offset, duration_us=duration_us,
                difficulty_slot=slot, lanes=lanes)

    count_n, rec = NOTE_HEAD.unpack_from(sections[b"NOTE"], 0)
    if rec < NOTE_REC.size or count_n != note_count:
        raise UnexpectedFormat("Cabecera de notas inconsistente")
    if len(sections[b"NOTE"]) != NOTE_HEAD.size + count_n * rec:
        raise UnexpectedFormat("La sección de notas no mide lo que declara")
    notes = []
    last = None
    for index in range(count_n):
        (time_us, dur, lane, ntype, flags, speed, pe, pl, ge, gl, src_type, value) = NOTE_REC.unpack_from(
            sections[b"NOTE"], NOTE_HEAD.size + index * rec)
        if last is not None and time_us < last:
            raise UnexpectedFormat("Las notas del pack no están ordenadas por tiempo (nota %d)" % index)
        last = time_us
        _note_times(time_us, dur, audio_offset, "nota %d" % index)
        notes.append({
            "time_us": time_us, "duration_us": dur, "lane": lane,
            "type": NOTE_TYPE_NAMES.get(ntype, "?%d" % ntype),
            "flags": sorted(name for name, bit in NOTE_FLAGS.items() if flags & bit)
                     + (["?0x%02X" % (flags & ~KNOWN_FLAGS)] if flags & ~KNOWN_FLAGS else []),
            "windows_us": dict(zip(WINDOW_KEYS, (v * WINDOW_UNIT_US for v in (pe, pl, ge, gl)))),
            "speed": speed, "src_type": src_type, "value": value,
        })
    count_e, rec_e = NOTE_HEAD.unpack_from(sections[b"EVNT"], 0)
    if rec_e < EVENT_REC.size or count_e != event_count:
        raise UnexpectedFormat("Cabecera de eventos inconsistente")
    if len(sections[b"EVNT"]) != NOTE_HEAD.size + count_e * rec_e:
        raise UnexpectedFormat("La sección de eventos no mide lo que declara")
    events = []
    last = None
    for index in range(count_e):
        time_us, dur, kind, arg, src_type, _r2 = EVENT_REC.unpack_from(
            sections[b"EVNT"], NOTE_HEAD.size + index * rec_e)
        if last is not None and time_us < last:
            raise UnexpectedFormat("Los eventos del pack no están ordenados por tiempo (evento %d)" % index)
        last = time_us
        events.append({"time_us": time_us, "duration_us": dur,
                       "kind": EVENT_KIND_NAMES.get(kind, "?%d" % kind), "arg": arg,
                       "src_type": src_type})

    width, height, fmt, mips, data_size, cflags = COVER_HEAD.unpack_from(sections[b"COVR"], 0)
    cover = None
    if data_size:
        names = {v: k for k, v in COVER_FORMATS.items()}
        if fmt not in names:
            raise UnexpectedFormat("Portada con un formato desconocido: %d" % fmt)
        if not (4 <= width <= COVER_MAX and 4 <= height <= COVER_MAX) or width % 4 or height % 4:
            raise UnexpectedFormat("Portada de %dx%d: cada lado debe ser múltiplo de 4 entre 4 y %d"
                                   % (width, height, COVER_MAX))
        if mips != 1:
            raise UnexpectedFormat("Portada con %d niveles de mipmap; debe traer 1" % mips)
        expected = (width // 4) * (height // 4) * COVER_BLOCK_BYTES[names[fmt]]
        if data_size != expected:
            raise UnexpectedFormat("La portada de %dx%d %s debe medir %d bytes y declara %d"
                                   % (width, height, names[fmt], expected, data_size))
        cover = {"width": width, "height": height, "format": names[fmt],
                 "mips": mips, "flags": cflags,
                 "data": sections[b"COVR"][COVER_HEAD.size:COVER_HEAD.size + data_size]}
        if len(cover["data"]) != data_size:
            raise UnexpectedFormat("Portada truncada")

    pcm = sections[b"PCM0"]
    if len(pcm) != frames * channels * (bits // 8):
        raise UnexpectedFormat("El audio no coincide con los frames declarados")
    audio = {"sample_rate": rate, "channels": channels, "bits": bits, "frames": frames}
    if with_audio:
        audio["data"] = pcm
    return {"version": (major, minor), "meta": meta, "notes": notes, "events": events,
            "cover": cover, "audio": audio}
