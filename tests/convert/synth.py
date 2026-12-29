"""Generadores de datos sintéticos para las pruebas: Odin binario y catálogo.

Escriben los formatos desde su especificación, sin reutilizar el código del
lector, para que un error compartido no pase inadvertido.
"""
import base64
import struct
from decimal import Decimal

LIST_TYPE = "System.Collections.Generic.List`1[[Demo.Entry, Demo]], mscorlib"
ENTRY_TYPE = "Demo.Entry, Demo"
CONFIG_TYPE = "Demo.Config, Demo"
BUNDLE_PROVIDER = "UnityEngine.ResourceManagement.ResourceProviders.AssetBundleProvider"
ASSET_PROVIDER = "UnityEngine.ResourceManagement.ResourceProviders.BundledAssetProvider"
RUNTIME = "{UnityEngine.AddressableAssets.Addressables.RuntimePath}"


class OdinWriter:
    def __init__(self):
        self.buf = bytearray()
        self.types = {}
        self.next_node = 0

    def raw(self, fmt, *values):
        self.buf += struct.pack(fmt, *values)

    def string(self, text, wide=True):
        if wide:
            data = text.encode("utf-16-le")
            self.raw("<Bi", 1, len(data) // 2)
        else:
            data = text.encode("latin-1")
            self.raw("<Bi", 0, len(data))
        self.buf += data

    def tag(self, named_code, name):
        if name is None:
            self.raw("<B", named_code + 1)
        else:
            self.raw("<B", named_code)
            self.string(name)

    def type_entry(self, type_name):
        if type_name is None:
            self.raw("<B", 0x2E)
        elif type_name in self.types:
            self.raw("<Bi", 0x30, self.types[type_name])
        else:
            self.types[type_name] = len(self.types)
            self.raw("<Bi", 0x2F, self.types[type_name])
            self.string(type_name)

    def start_ref(self, name, type_name):
        self.tag(0x01, name)
        self.type_entry(type_name)
        node_id = self.next_node
        self.next_node += 1
        self.raw("<i", node_id)
        return node_id

    def start_struct(self, name, type_name):
        self.tag(0x03, name)
        self.type_entry(type_name)

    def end_node(self):
        self.raw("<B", 0x05)

    def start_array(self, length):
        self.raw("<Bq", 0x06, length)

    def end_array(self):
        self.raw("<B", 0x07)

    def fixed(self, named_code, fmt, name, value):
        self.tag(named_code, name)
        self.raw(fmt, value)

    def int(self, name, value):
        self.fixed(0x17, "<i", name, value)

    def short(self, name, value):
        self.fixed(0x13, "<h", name, value)

    def bool(self, name, value):
        self.fixed(0x2B, "<B", name, 1 if value else 0)

    def null(self, name):
        self.tag(0x2D, name)

    def text(self, name, value, wide=True):
        if value is None:
            self.null(name)
        else:
            self.tag(0x27, name)
            self.string(value, wide)

    def decimal(self, name, value):
        self.tag(0x23, name)
        self.buf += decimal_bytes(value)

    def internal_ref(self, name, node_id):
        self.tag(0x09, name)
        self.raw("<i", node_id)


def decimal_bytes(value):
    """System.Decimal en memoria: banderas, hi, lo, mid."""
    sign, digits, exponent = Decimal(str(value)).as_tuple()
    mantissa = int("".join(str(d) for d in digits) or "0")
    if exponent > 0:
        mantissa *= 10 ** exponent
        exponent = 0
    flags = ((-exponent) << 16) | (0x80000000 if sign else 0)
    return struct.pack("<IIII", flags, (mantissa >> 64) & 0xFFFFFFFF, mantissa & 0xFFFFFFFF,
                       (mantissa >> 32) & 0xFFFFFFFF)


def entry(uid, time, length=0, sub=False, end=False, double=False, double_idx=-1, blood=False,
          pathway=0, dt="0.5", write=None):
    return {"uid": uid, "time": time, "length": length, "sub": sub, "end": end, "double": double,
            "double_idx": double_idx, "blood": blood, "pathway": pathway, "dt": dt,
            "write": write or {}}


def stage_payload(entries, delay="-1.5"):
    """Bloque de Odin con la forma de un chart: lista de entradas, delay y un campo nulo."""
    out = OdinWriter()
    out.start_ref("musicDatas", LIST_TYPE)
    out.start_array(len(entries))
    for index, item in enumerate(entries):
        custom = item.get("write", {})

        def put(name, default):
            # "write" permite escribir un campo con otro tipo para probar los rechazos.
            if name in custom:
                custom[name](out, name)
            else:
                default()

        out.start_ref(None, ENTRY_TYPE)
        out.short("objId", index)
        out.decimal("tick", Decimal(str(item["time"])) - Decimal(delay))
        out.start_ref("configData", CONFIG_TYPE)
        put("id", lambda: out.int("id", index))
        put("time", lambda: out.decimal("time", item["time"]))
        put("note_uid", lambda: out.text("note_uid", item["uid"]))
        put("length", lambda: out.decimal("length", item["length"]))
        put("blood", lambda: out.bool("blood", item["blood"]))
        out.int("pathway", item["pathway"])
        out.end_node()
        out.bool("isLongPressing", item["sub"])
        out.int("doubleIdx", item["double_idx"])
        out.null("sameTickNoteIdx")
        put("isDouble", lambda: out.bool("isDouble", item["double"]))
        out.bool("isLongPressEnd", item["end"])
        out.decimal("longPressPTick", 0)
        out.int("endIndex", 0)
        put("dt", lambda: out.decimal("dt", item["dt"]))
        out.int("longPressNum", 0)
        out.decimal("showTick", 0)
        out.end_node()
    out.end_array()
    out.end_node()
    out.decimal("delay", delay)
    out.null("dialogEvents")
    return bytes(out.buf)


def note_row(uid, note_type, code, pathway=0, speed=1, score=200, boss="0",
             windows=("0.05", "0.08", "0.05", "0.08")):
    return {"id": uid, "uid": uid, "ibms_id": code, "type": str(note_type), "pathway": str(pathway),
            "speed": str(speed), "score": str(score), "boss_action": boss,
            "left_perfect_range": windows[0], "left_great_range": windows[1],
            "right_perfect_range": windows[2], "right_great_range": windows[3],
            "prefab_name": "shape_%s" % uid, "des": ""}


def _key(value):
    if isinstance(value, int):
        return struct.pack("<Bi", 4, value)
    try:
        data = value.encode("ascii")
        return struct.pack("<Bi", 0, len(data)) + data
    except UnicodeEncodeError:
        data = value.encode("utf-16-le")
        return struct.pack("<Bi", 1, len(data)) + data


def build_catalog(bundle_files, assets):
    """Catálogo mínimo. bundle_files: {clave: nombre de archivo}.

    assets: {ruta: [claves]} o una lista de (ruta, [claves]) si una ruta se repite.
    """
    internal_ids, providers = [], [BUNDLE_PROVIDER, ASSET_PROVIDER]
    entries, buckets = [], []   # buckets: (clave, [índices de entrada])
    bundle_entry = {}
    for key in sorted(bundle_files):
        internal_ids.append("%s\\StandaloneWindows64\\%s" % (RUNTIME, bundle_files[key]))
        bundle_entry[key] = len(entries)
        buckets.append((key, [len(entries)]))
        entries.append([len(internal_ids) - 1, 0, -1, 0, -1, len(buckets) - 1, 0])
    pairs = sorted(assets.items()) if isinstance(assets, dict) else list(assets)
    for number, (path, deps) in enumerate(pairs):
        dep_bucket = -1
        if deps:
            buckets.append((1000 + number, [bundle_entry[key] for key in deps]))
            dep_bucket = len(buckets) - 1
        internal_ids.append(path)
        buckets.append((path.rsplit("/", 1)[-1], [len(entries)]))
        entries.append([len(internal_ids) - 1, 1, dep_bucket, 0, -1, len(buckets) - 1, 1])
    key_data = bytearray(struct.pack("<i", len(buckets)))
    bucket_data = bytearray(struct.pack("<i", len(buckets)))
    for key, members in buckets:
        bucket_data += struct.pack("<ii", len(key_data), len(members))
        bucket_data += struct.pack("<%di" % len(members), *members)
        key_data += _key(key)
    entry_data = bytearray(struct.pack("<i", len(entries)))
    for row in entries:
        entry_data += struct.pack("<7i", *row)

    def b64(data):
        return base64.b64encode(bytes(data)).decode("ascii")

    return {"m_LocatorId": "AddressablesMainContentCatalog", "m_ProviderIds": providers,
            "m_InternalIds": internal_ids, "m_KeyDataString": b64(key_data),
            "m_BucketDataString": b64(bucket_data), "m_EntryDataString": b64(entry_data),
            "m_ExtraDataString": "", "m_InternalIdPrefixes": []}
