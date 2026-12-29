"""Partidas y datos del port inventados. Escriben los formatos desde su descripción, sin usar el código que se prueba."""
import json
import struct
import zlib

import _path  # noqa: F401
from synth import OdinWriter

VARIABLES = "Demo.Variables, Demo"
SECRET = "dato-de-la-cuenta"


class Row(dict):
    """Una ficha del juego: campos con nombre."""


class Unknown:
    """Un valor de una clase que la herramienta no conoce."""


def _wrapped(out, name, value):
    out.start_ref(name, "Demo.Constance, Demo")
    out.start_ref("m_Value", "Demo.Value, Demo")
    if isinstance(value, bool):
        out.bool("m_Result", value)
    elif isinstance(value, int):
        out.int("m_Result", value)
    elif isinstance(value, float):
        out.fixed(0x1F, "<f", "m_Result", value)
    elif isinstance(value, str):
        out.text("m_Result", value)
    elif value is None:
        out.null("m_Result")
    elif isinstance(value, Unknown):
        out.int("m_Raro", 1)
        out.int("m_Otro", 2)
    elif isinstance(value, dict):
        # Un número metido en una caja, como guarda el juego las claves más nuevas.
        out.start_ref("m_Result", "System.Int32, mscorlib")
        out.int(None, value["caja"])
        out.end_node()
    else:
        out.start_ref("m_Result", "Demo.List, Demo")
        out.start_array(len(value))
        for item in value:
            if isinstance(item, Row):
                out.start_ref(None, "Demo.Data, Demo")
                out.null("m_Uid")
                _table(out, "m_Fields", item)
                out.end_node()
            elif isinstance(item, int):
                out.int(None, item)
            else:
                out.text(None, item)
        out.end_array()
        out.end_node()
    out.end_node()
    out.end_node()


def _table(out, name, values):
    out.start_ref(name, VARIABLES)
    out.start_array(len(values))
    for key, value in values.items():
        out.start_struct(None, None)
        out.text("$k", key)
        _wrapped(out, "$v", value)
        out.end_node()
    out.end_array()
    out.end_node()


def pc_save(tables):
    out = OdinWriter()
    out.start_ref(None, "Demo.Index, Demo")
    out.start_array(len(tables))
    for name, values in tables.items():
        inner = OdinWriter()
        _table(inner, None, values)
        out.start_struct(None, None)
        out.text("$k", name)
        out.start_ref("$v", "System.Byte[], mscorlib")
        out.raw("<Bii", 0x08, len(inner.buf), 1)
        out.buf += inner.buf
        out.end_node()
        out.end_node()
    out.end_array()
    out.end_node()
    return bytes(out.buf)


def item(kind, index, count):
    return Row(index=index, type=kind, count=count, new=True, lockNew=True, exchange=False)


def record(uid, accuracy=0.95):
    return Row(uid=uid, evaluate=3, score=1000, combo=20, accuracy=accuracy, accuracyStr="95%", clear=1.0)


def tables():
    """Una partida inventada: 0-x y 3-0 son gratuitas en port_folder; 4-0 es de pago y 0-9 no existe allí."""
    return {
        "Account": {
            "Exp": 1234, "SelectedDifficulty": 4, "SelectedRoleIndex": 1, "SelectedElfinIndex": 0,
            "IsReverse": True, "Language": "English", "SelectedMusicUidFromInfoList": "4-0",
            "Items": [item("character", 0, 8), item("character", 1, 3), item("character", 2, 8), item("elfin", 0, 8),
                      item("loading", 0, 5), item("loading", 1, 4), item("loading", 77, 5), item("sticker", 0, 1)],
            "UnlockStages": [Row(uid=uid, new=True) for uid in ("0-0", "0-1", "3-0", "4-0", "0-9")],
            "UnlockMasters": ["0-0", "4-0"], "Collections": ["3-0"], "History": ["0-9", "0-1"], "Hides": [],
            "UseLoadingIndex": [1, 77], "UseWelcomeIndex": [0],
            "UserID": SECRET, "PlayerName": SECRET, "userUid": SECRET, "Password": None, "NSInputName": SECRET,
            "BoughtDLC": True, "HasPurchaseUnlockAll": True, "IsUnlockAllMaster": True, "IsSync": True,
            "ClaveNueva": Unknown(), "Caja": {"caja": 5}},
        "Achievement": {
            "highest": [record("0-0_1"), record("0-1_2", 0.1), record("3-0_3"), record("4-0_1"), record("0-9_1")],
            "fail_count": [Row(uid="0-0", count=2), Row(uid="4-0", count=1)],
            "full_combo_music": ["0-0_1", "4-0_1"], "easy_pass": ["0-0"], "achievements": ["1-1"],
            "fail_characters": ["8"], "note_hit_count": 99, "listaNueva": [Row(uid="0-0")], "raro": Unknown()},
        "StageAchievement": {"stage_achievements": ["0-0-easy-0", "4-0-easy-0"], "0-1-hard-0": 7, "4-0-easy-1": 9},
        "Task": {"Tasks": []},
    }


def literal_lz4(data):
    """Bloque LZ4 estándar sin repeticiones."""
    size = len(data)
    if size < 15:
        return bytes([size << 4]) + data
    size -= 15
    return b"\xf0" + b"\xff" * (size // 255) + bytes([size % 255]) + data


def mub(name, text, kind=49, compress=True):
    """Un .mub con un solo TextAsset, según engine/include/mub.h."""
    def padded(data):
        return data + bytes(-len(data) % 4)

    raw = text.encode("utf-8")
    title = name.rsplit("/", 1)[-1].encode("utf-8")
    # Un objeto delante, para que el texto no empiece en 0 y pueda cruzar un bloque.
    body = bytes(65528) + padded(struct.pack(">I", len(title)) + title) + padded(struct.pack(">I", len(raw)) + raw)
    chunks = [body[i:i + 65536] for i in range(0, len(body), 65536)]
    packed = [literal_lz4(chunk) if compress else chunk for chunk in chunks]
    strings = b"\0" + name.encode("utf-8") + b"\0"
    series, objects, types = 96, 160, 208
    blocks = types + 56
    container = blocks + 8 * len(chunks)
    names = container + 32
    meta = names + len(strings)
    at, table = meta, b""
    for chunk in packed:
        table += struct.pack(">II", at, len(chunk) | (0x80000000 if compress else 0))
        at += len(chunk)
    head = struct.pack(">4s5I16x12I2I", b"MUB1", 1, at, meta, 0, 1, series, 1, blocks, len(chunks), 0, 0, container, 1,
                       0, 0, names, len(strings), 0, 0)
    head += struct.pack(">12Ii12x", 0, 0, 0, objects, 2, types, 1, 0, 0, 0, len(chunks), len(body), -1)
    head += struct.pack(">qIIHHi", -7, 0, 8, 0, 0, -1) + struct.pack(">qIIHHi", 5, 65528, len(body) - 65528, 0, 0, -1)
    head += struct.pack(">i52x", kind) + table + struct.pack(">IIiIqII", 1, 0, 0, 0, 5, 0, 0) + strings
    assert len(head) == meta
    head = head[:16] + struct.pack(">I", zlib.crc32(head)) + head[20:]
    return head + b"".join(packed)


def port_tables():
    def rows(*free, pieces):
        return [{"free": value, "chipAmount": pieces} for value in free]
    return {
        "albums.json": [{"jsonName": "UNO", "needPurchase": False, "free": False},
                        {"jsonName": "", "needPurchase": True, "free": False},
                        {"jsonName": "DOS", "needPurchase": True, "free": True},
                        {"jsonName": "TRES", "needPurchase": True, "free": False}],
        "UNO.json": [{"uid": "0-0"}, {"uid": "0-1"}], "DOS.json": [{"uid": "3-0"}], "TRES.json": [{"uid": "4-0"}],
        "character.json": rows(True, True, False, pieces=8), "elfin.json": rows(True, pieces=8),
        "welcome.json": rows(True, pieces=5), "loading.json": rows(True, True, pieces=5)}


def port_folder(root, changes=None, **options):
    """Crea en root una carpeta del port inventada. changes sustituye tablas; None quita una."""
    data = root / "datos" / "d" / "0"
    data.mkdir(parents=True)
    for index, (name, table) in enumerate({**port_tables(), **(changes or {})}.items()):
        if table is None:
            continue
        text = table if isinstance(table, str) else json.dumps(table)
        (data / ("%016x.mub" % index)).write_bytes(mub("Assets/Configs/others/" + name, text, **options))
    # Un recurso con otro nombre no estorba.
    (data / "ffffffffffffffff.mub").write_bytes(mub("Assets/Configs/english/UNO_English.json", "{"))
    return root
