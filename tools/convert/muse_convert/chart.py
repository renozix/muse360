"""Convierte un chart de origen en el chart normalizado de Muse360.

Entrada: los campos planos del StageInfo, su bloque de Odin y la tabla de
notas. Salida: un dict con tiempos en microsegundos enteros, listo para
escribirse como chart.json o como pack. No depende de UnityPy.

La clasificación usa el campo `type` de la tabla de notas. Los tipos se
midieron sobre todos los charts de la copia instalada; un tipo fuera de la
tabla detiene la conversión.
"""
import json
import math
from decimal import ROUND_HALF_EVEN, Decimal, InvalidOperation

from . import odin
from .errors import UnexpectedFormat

FORMAT = "muse360-chart"
VERSION = 1
LANE_GROUND, LANE_AIR, LANE_ANY = 0, 1, 2

# Tipo de origen -> (tipo normalizado, banderas fijas).
NOTE_KINDS = {
    1: ("TAP", ()),
    2: ("AVOID", ()),
    3: ("HOLD", ()),
    4: ("TAP", ("HIDDEN",)),
    5: ("TAP", ()),
    6: ("PICKUP", ()),
    7: ("PICKUP", ()),
    8: ("MASH", ()),
}
# Tipos que no se juegan: acciones del jefe, cambios de escena y efectos.
EVENT_KINDS = {0: "BOSS", 9: "SCENE"}
EFFECT_TYPES = range(10, 55)
# Códigos cuyo golpe vale en cualquier carril (golpes y machaques del jefe).
ANY_LANE_CODES = frozenset(int(code, 36) for code in ("11", "12", "16", "17"))
MICRO = Decimal(1000000)
ITEM_FIELDS = ("configData", "isLongPressing", "isLongPressEnd", "isDouble", "dt")
STAGE_FIELDS = ("mapName", "music", "scene", "difficulty", "md5", "bpm")
CONFIG_FIELDS = ("id", "time", "note_uid", "length", "blood")


def to_us(value, what):
    """Segundos decimales a microsegundos enteros, redondeando al par."""
    if isinstance(value, bool) or not isinstance(value, (Decimal, int, float, str)):
        raise UnexpectedFormat("%s no es un número: %r" % (what, value))
    if not isinstance(value, Decimal):
        try:
            value = Decimal(str(value))
        except InvalidOperation:
            raise UnexpectedFormat("%s no es un número: %r" % (what, value))
    if not value.is_finite():
        raise UnexpectedFormat("%s no es finito: %r" % (what, value))
    try:
        return int((value * MICRO).to_integral_value(rounding=ROUND_HALF_EVEN))
    except ArithmeticError:
        raise UnexpectedFormat("%s está fuera de rango: %r" % (what, value))


def _number_us(value, what):
    """Segundos que llegan como número (Odin o typetree). Un texto es un cambio de formato."""
    if isinstance(value, str):
        raise UnexpectedFormat("%s debería ser un número y es un texto: %r" % (what, value))
    return to_us(value, what)


def _text_us(value, what):
    """Segundos que llegan como texto (tabla de notas)."""
    if not isinstance(value, str):
        raise UnexpectedFormat("%s debería ser un texto: %r" % (what, value))
    return to_us(value, what)


def _number_int(value, what):
    """Entero que llega como entero. No acepta decimales, textos ni booleanos."""
    if isinstance(value, int) and not isinstance(value, bool):
        return value
    raise UnexpectedFormat("%s no es un entero: %r" % (what, value))


def _text_int(value, what):
    """Entero que llega como texto (tabla de notas)."""
    if isinstance(value, str):
        try:
            return int(value)
        except ValueError:
            pass
    raise UnexpectedFormat("%s no es un entero: %r" % (what, value))


def _text(value, what):
    if not isinstance(value, str):
        raise UnexpectedFormat("%s no es un texto: %r" % (what, value))
    return value


def _flag(value, what):
    if not isinstance(value, bool):
        raise UnexpectedFormat("%s no es un booleano: %r" % (what, value))
    return value


def _bpm(value):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) \
            or value < 0:
        raise UnexpectedFormat("El bpm del StageInfo no es un número válido: %r" % (value,))
    return float(value)


def note_windows(row):
    """Ventanas de acierto en microsegundos. Izquierda es anticipado, derecha es tardío."""
    def field(name):
        return _text_us(row[name], "%s de la nota %s" % (name, row.get("uid")))

    left_perfect = field("left_perfect_range")
    right_perfect = field("right_perfect_range")
    return {
        "perfect_early": left_perfect,
        "perfect_late": right_perfect,
        "great_early": left_perfect + field("left_great_range"),
        "great_late": right_perfect + field("right_great_range"),
    }


def _fields(node, names, what):
    if not isinstance(node, dict):
        raise UnexpectedFormat("%s no es un objeto" % what)
    missing = [name for name in names if name not in node]
    if missing:
        raise UnexpectedFormat("A %s le faltan campos: %s" % (what, ", ".join(missing)))
    return node


def build_chart(stage, payload, notes, meta):
    """Normaliza un chart.

    stage: campos planos del StageInfo (mapName, music, scene, difficulty, md5, bpm).
    payload: bytes binarios de Odin.
    notes: tabla de notas indexada por uid.
    meta: title, artist, charter, level, source_id, difficulty_slot.
    """
    _fields(stage, STAGE_FIELDS, "el StageInfo")
    bpm = _bpm(stage["bpm"])
    root, nodes = odin.parse(payload)
    for name in ("musicDatas", "delay"):
        if name not in root:
            raise UnexpectedFormat("El chart no contiene %s; el formato cambió" % name)
    items = odin.as_list(odin.resolve(root["musicDatas"], nodes), "musicDatas")
    out_notes, out_events = [], []
    dropped = {"placeholder": 0, "hold_ticks": 0}
    for index, raw in enumerate(items):
        item = _fields(odin.resolve(raw, nodes), ITEM_FIELDS, "la entrada %d" % index)
        config = _fields(odin.resolve(item["configData"], nodes), CONFIG_FIELDS,
                         "configData de la entrada %d" % index)
        uid = config["note_uid"]
        if uid is None:
            if index != 0:
                raise UnexpectedFormat("La entrada %d no tiene note_uid y no es la primera" % index)
            dropped["placeholder"] += 1
            continue
        if not isinstance(uid, str):
            raise UnexpectedFormat("La entrada %d tiene un note_uid que no es texto" % index)
        row = notes.get(uid)
        if row is None:
            raise UnexpectedFormat("La entrada %d usa la nota %r, que no está en la tabla" % (index, uid))
        src_type = _text_int(row["type"], "type de la nota %s" % uid)
        try:
            code = int(row["ibms_id"], 36)
        except (TypeError, ValueError):
            raise UnexpectedFormat("ibms_id ilegible en la nota %s: %r" % (uid, row["ibms_id"]))
        where = "de la entrada %d" % index
        is_double = _flag(item["isDouble"], "isDouble " + where)
        has_heart = _flag(config["blood"], "blood " + where)
        if _flag(item["isLongPressing"], "isLongPressing " + where) \
                or _flag(item["isLongPressEnd"], "isLongPressEnd " + where):
            # Entradas intermedias que el juego genera para puntuar una nota larga.
            if src_type != 3:
                raise UnexpectedFormat("La entrada %d es un tramo de nota larga con tipo %d"
                                       % (index, src_type))
            dropped["hold_ticks"] += 1
            continue
        time_us = _number_us(config["time"], "time de la entrada %d" % index)
        duration_us = _number_us(config["length"], "length de la entrada %d" % index)
        if duration_us < 0:
            raise UnexpectedFormat("La entrada %d tiene duración negativa" % index)
        source = {"id": _number_int(config["id"], "id " + where), "uid": uid, "type": src_type}
        if src_type in NOTE_KINDS:
            kind, fixed = NOTE_KINDS[src_type]
            if kind == "HOLD" and duration_us == 0:
                raise UnexpectedFormat("La entrada %d es una nota larga sin duración" % index)
            pathway = _text_int(row["pathway"], "pathway de la nota %s" % uid)
            if pathway not in (LANE_GROUND, LANE_AIR):
                raise UnexpectedFormat("Carril desconocido %d en la nota %s" % (pathway, uid))
            flags = set(fixed)
            if is_double:
                flags.add("DOUBLE")
            if row["boss_action"] not in ("0", ""):
                flags.add("BOSS")
            if has_heart:
                flags.add("HEART")
            out_notes.append({
                "time_us": time_us,
                "duration_us": duration_us if kind in ("HOLD", "MASH") else 0,
                "lane": LANE_ANY if code in ANY_LANE_CODES else pathway,
                "type": kind,
                "flags": sorted(flags),
                "speed": _text_int(row["speed"], "speed de la nota %s" % uid),
                "windows_us": note_windows(row),
                "src_type": code,
                "value": _text_int(row["score"], "score de la nota %s" % uid),
                "lead_us": _number_us(item["dt"], "dt de la entrada %d" % index),
                "source": source,
            })
        elif src_type in EVENT_KINDS or src_type in EFFECT_TYPES:
            out_events.append({
                "time_us": time_us,
                "duration_us": duration_us,
                "kind": EVENT_KINDS.get(src_type, "EFFECT"),
                "arg": src_type,
                "src_type": code,
                "source": source,
            })
        else:
            raise UnexpectedFormat("Tipo de nota %d sin clasificar (nota %s); hay que revisar la "
                                   "tabla de tipos" % (src_type, uid))
    out_notes.sort(key=lambda n: (n["time_us"], n["lane"], n["source"]["id"]))
    out_events.sort(key=lambda e: (e["time_us"], e["source"]["id"]))
    by_type = {}
    for note in out_notes:
        by_type[note["type"]] = by_type.get(note["type"], 0) + 1
    delay = root["delay"]
    return {
        "format": FORMAT,
        "version": VERSION,
        "meta": {
            "title": meta.get("title", ""),
            "artist": meta.get("artist", ""),
            "charter": meta.get("charter", ""),
            "level": str(meta.get("level", "")),
            "source_id": meta.get("source_id", ""),
            "scene": _text(stage["scene"], "scene"),
            "source_md5": _text(stage["md5"], "md5"),
            "bpm": bpm,
            "difficulty_slot": int(meta.get("difficulty_slot", 0)),
            "lanes": 2,
            "audio_offset_us": 0,
        },
        "source": {
            "map_name": _text(stage["mapName"], "mapName"),
            "music": _text(stage["music"], "music"),
            "difficulty": _number_int(stage["difficulty"], "difficulty"),
            "delay_us": _number_us(delay, "delay"),
            "entries": len(items),
            "dropped": dropped,
        },
        "stats": {
            "notes": len(out_notes),
            "events": len(out_events),
            "by_type": dict(sorted(by_type.items())),
            "first_us": out_notes[0]["time_us"] if out_notes else 0,
            "last_us": max((n["time_us"] + n["duration_us"] for n in out_notes), default=0),
        },
        "notes": out_notes,
        "events": out_events,
    }


def dumps(chart):
    """Texto JSON estable: mismas claves y mismo orden en cada ejecución."""
    return json.dumps(chart, ensure_ascii=False, indent=1, sort_keys=True) + "\n"


def write_json(path, chart):
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(dumps(chart))


def read_json(path):
    with open(path, "rb") as handle:
        raw = handle.read()
    try:
        chart = json.loads(raw.decode("utf-8"))
    except ValueError as exc:
        raise UnexpectedFormat("%s no es JSON válido: %s" % (path, exc)) from exc
    if not isinstance(chart, dict) or chart.get("format") != FORMAT:
        raise UnexpectedFormat("%s no es un chart de Muse360" % path)
    if chart.get("version") != VERSION:
        raise UnexpectedFormat("Versión de chart no soportada: %r" % chart.get("version"))
    if not isinstance(chart.get("meta"), dict) or not isinstance(chart.get("notes"), list) \
            or not isinstance(chart.get("events"), list):
        raise UnexpectedFormat("%s no tiene meta, notes y events con la forma esperada" % path)
    return chart
