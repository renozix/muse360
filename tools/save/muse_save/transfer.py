"""Decide qué progreso pasa de la partida de PC al port.

El juego carga lo importado sobre sus valores iniciales, clave a clave: lo que aquí se omite
(cuenta, sesión, nombres y compras) se queda en su valor inicial, sin comprar y sin cuenta.
Por eso solo pasa lo que está en estas listas.
"""
import json
import re
import struct
from dataclasses import dataclass

from muse_convert.errors import UnexpectedFormat

INTEGERS = ("SelectedDifficulty", "SelectedElfinIndex", "SelectedRoleIndex", "Exp", "SelectedItemIndex",
            "SelectedTaskIndex", "SelectedAlbumDifficultyInt")
BOOLEANS = ("IsLeftRight", "IsNew", "HasRate", "IsReverse", "CollectionTip", "IsAutoFever", "Is615Updated",
            "IsAdvancedJudge", "IsMenuTip", "ShowPnlItemAward", "IsShowMusynx", "LoadingNull", "TipExpression",
            "IsBanShown", "IsShowNanoCore", "IsAprilFool", "IsShowMay", "IsShowNanahira", "IsEroEroVersion",
            "IsOnLogoVoice", "IsNekoSkillAvailable", "IsJKRoleA")
TEXTS = ("Language", "SelectedMusicUidFromInfoList")
SONG_LISTS = ("UnlockMasters", "Collections", "History", "Hides")
INDEX_LISTS = ("UseLoadingIndex", "UseWelcomeIndex")
# Con qué lista de canciones se abre el juego: la primera, que siempre está.
START = {"SelectedAlbumUid": "music_package_0", "SelectedAlbumTagUid": "tag-1", "SelectedAlbumTagIndex": 1}
FIRST_SONG = "0-0"

ROW_LISTS = ("highest", "fail_count")
SONG_RECORDS = ("full_combo_music", "easy_pass", "hard_pass", "master_pass")
PLAIN_LISTS = ("achievements", "fail_characters")
NAMES = {"canciones": "canciones desbloqueadas", "records": "récords", "articulos": "artículos"}


@dataclass(frozen=True)
class Transfer:
    entries: dict       # tabla -> JSON, lo que se escribe
    counts: dict        # clase -> (pasan, no pasan)

    def summary(self):
        return ["%s: pasan %d, no pasan %d" % (NAMES[key][0].upper() + NAMES[key][1:], *self.counts[key])
                for key in NAMES]


def _shape(value):
    """Escribe un float de 32 bits con las cifras justas, como hace el juego."""
    if isinstance(value, float):
        try:
            packed = struct.pack("<f", value)
        except OverflowError:
            return value
        if struct.unpack("<f", packed)[0] != value:
            return value
        return next(float(text) for text in ("%.*g" % (digits, value) for digits in range(1, 10))
                    if struct.pack("<f", float(text)) == packed)
    if isinstance(value, list):
        return [_shape(item) for item in value]
    if isinstance(value, dict):
        return {key: _shape(item) for key, item in value.items()}
    return value


def _typed(document, key, kind, inner=None):
    """Valor de una clave con el tipo que el port espera. type() y no isinstance: un bool no es un número."""
    value = document[key]
    if type(value) is not kind or inner and any(type(item) is not inner for item in value):
        raise UnexpectedFormat("La clave %s de la partida ha cambiado de tipo" % key)
    return value


def _rows(document, key, fields):
    rows = _typed(document, key, list, dict)
    if any(type(row.get(name)) is not kind for row in rows for name, kind in fields.items()):
        raise UnexpectedFormat("La lista %s de la partida ha cambiado de forma" % key)
    return rows


def _account(source, port, counts):
    for key in ("Exp", "Items", "UnlockStages"):
        if key not in source:
            raise UnexpectedFormat("A la partida le falta la clave " + key)
    out = dict(START)
    for keys, kind in ((INTEGERS, int), (BOOLEANS, bool), (TEXTS, str)):
        out.update((key, _typed(source, key, kind)) for key in keys if key in source)

    rows = _rows(source, "Items", {"type": str, "index": int, "count": int})
    items = [row for row in rows if row["index"] in port.items.get(row["type"], ())]
    counts["articulos"] = (len(items), len(rows) - len(items))
    out["Items"] = [{"index": row["index"], "type": row["type"], "count": row["count"], "new": False,
                     "lockNew": False, "_dataObjectUid": "Item"} for row in items]
    owned = {(row["type"], row["index"]) for row in items if row["count"] >= port.items[row["type"]][row["index"]]}

    rows = _rows(source, "UnlockStages", {"uid": str})
    stages = [row["uid"] for row in rows if row["uid"] in port.songs]
    counts["canciones"] = (len(stages), len(rows) - len(stages))
    out["UnlockStages"] = [{"uid": uid, "new": False} for uid in stages]

    for key in SONG_LISTS:
        if key in source:
            out[key] = [uid for uid in _typed(source, key, list, str) if _known(uid, port)]
    for key, kind in zip(INDEX_LISTS, ("loading", "welcome")):
        if key in source:
            out[key] = [index for index in _typed(source, key, list, int) if (kind, index) in owned] or [0]

    # Nada puede quedar elegido si el port no lo tiene o no está desbloqueado.
    if ("character", out.get("SelectedRoleIndex")) not in owned:
        out["SelectedRoleIndex"] = 0
    if ("elfin", out.get("SelectedElfinIndex")) not in owned:
        out["SelectedElfinIndex"] = -1
    if out.get("SelectedMusicUidFromInfoList") not in port.songs:
        out["SelectedMusicUidFromInfoList"] = FIRST_SONG
    out["SelectedDifficulty"] = min(max(out.get("SelectedDifficulty", 1), 1), 3)
    return out


def _known(uid, port):
    """uid puede llevar detrás la dificultad: 0-0_1 en los récords, 0-0-easy-1 en los logros de canción."""
    return re.split(r"_|-(?=easy|normal|hard|master)", uid)[0] in port.songs


def _achievement(source, port, counts):
    out = {}
    counts["records"] = (0, 0)
    for key in source:
        if key in ROW_LISTS:
            rows = _rows(source, key, {"uid": str})
            out[key] = [row for row in rows if _known(row["uid"], port)]
            if key == "highest":
                counts["records"] = (len(out[key]), len(rows) - len(out[key]))
        elif key in SONG_RECORDS:
            out[key] = [uid for uid in _typed(source, key, list, str) if _known(uid, port)]
        elif key in PLAIN_LISTS:
            out[key] = _typed(source, key, list, str)
        else:
            _counter(source, key, out)
    return out


def _stage_achievement(source, port):
    out = {}
    for key in source:
        if key == "stage_achievements":
            out[key] = [uid for uid in _typed(source, key, list, str) if _known(uid, port)]
        elif _known(key, port):
            _counter(source, key, out)
    return out


def _counter(source, key, out):
    """Los contadores cambian de una partida a otra. Una tabla que no se conoce es de una versión posterior y no pasa."""
    try:
        value = source[key]
    except UnexpectedFormat:
        return
    if type(value) is int:
        out[key] = value


def transfer(tables, port):
    """tables: lo que da pc_save. port: lo que da port_data."""
    counts = {}
    out = {"Account": _account(tables["Account"], port, counts),
           "Achievement": _achievement(tables["Achievement"], port, counts),
           "StageAchievement": _stage_achievement(tables["StageAchievement"], port)}
    try:
        # La "s" es la marca de texto de las preferencias del port.
        entries = {name: "s" + json.dumps(_shape(value), ensure_ascii=False, allow_nan=False, separators=(",", ":"))
                   for name, value in out.items()}
    except ValueError:
        raise UnexpectedFormat("La partida tiene un número que no es válido") from None
    return Transfer(entries, counts)
