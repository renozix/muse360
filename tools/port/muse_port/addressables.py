"""El catálogo de Addressables 1.18 y 1.21: leerlo y pasarlo al orden de bytes de la consola.

catalog.json guarda sus tablas en binario y C# lee parte con BitConverter, que en la consola es big-endian. convert invierte esos
campos, y solo esos: las dos cuentas, las longitudes de texto y los números sueltos. El resto lo monta byte a byte el propio C# y se
queda como está. Lo que no se conoce es un error: sin entenderlo entero no se sabe qué hay que invertir.
"""
import base64
import json
import struct
from dataclasses import dataclass, field

from .errors import need

ROOT = "{UnityEngine.AddressableAssets.Addressables.RuntimePath}"
KEYS, BUCKETS, ENTRIES, EXTRA = "m_KeyDataString", "m_BucketDataString", "m_EntryDataString", "m_ExtraDataString"
LITTLE, BIG = "<", ">"
ASCII, UNICODE, UINT16, UINT32, INT32, HASH, TYPE, JSON = range(8)


@dataclass(frozen=True)
class Entry:
    id: str                             # ruta del recurso o del bundle
    provider: str
    needs: int                          # grupo con las entradas de las que depende, o -1
    key: object
    type: str                           # clase de C#
    extra: object = field(hash=False)
    bundle: bool


def fields(data, at):
    """(posición, bytes) de lo que C# lee con BitConverter en el objeto que empieza en at, y dónde acaba el objeto."""
    kind = data[at]
    at += 1
    if kind in (ASCII, UNICODE):
        return [(at, 4)], at + 4 + struct.unpack_from("<i", data, at)[0]
    if kind == UINT16:
        return [(at, 2)], at + 2
    if kind in (UINT32, INT32):
        return [(at, 4)], at + 4
    if kind in (HASH, TYPE):
        return [], at + 1 + data[at]
    need(kind == JSON, "catálogo: tipo de objeto desconocido:", kind)
    for _ in range(2):                                      # ensamblado y clase
        at += 1 + data[at]
    return [(at, 4)], at + 4 + struct.unpack_from("<i", data, at)[0]


def value(data, at, order):
    """El objeto que empieza en at. order: LITTLE en el catálogo original, BIG en el convertido."""
    kind = data[at]
    at += 1
    if kind in (ASCII, UNICODE):
        n, = struct.unpack_from(order + "i", data, at)
        return data[at + 4:at + 4 + n].decode("utf-16-le" if kind == UNICODE else "ascii")
    if kind in (UINT16, UINT32, INT32):
        return struct.unpack_from(order + {UINT16: "H", UINT32: "I", INT32: "i"}[kind], data, at)[0]
    if kind == HASH:
        return data[at + 1:at + 1 + data[at]].decode()
    need(kind == JSON, "catálogo: tipo de objeto desconocido:", kind)
    at += 1 + data[at]
    name = data[at + 1:at + 1 + data[at]].decode()
    at += 1 + data[at]
    n, = struct.unpack_from(order + "i", data, at)
    return name, json.loads(data[at + 4:at + 4 + n].decode("utf-16-le"))


class Catalog:
    def __init__(self, raw, order=LITTLE):
        c = json.loads(raw)
        keys, buckets, entries, extra = (base64.b64decode(c[t]) for t in (KEYS, BUCKETS, ENTRIES, EXTRA))
        need(not c.get("m_InternalIdPrefixes"), "catálogo: hay prefijos de ruta")
        count, = struct.unpack_from(order + "i", buckets)
        need(struct.unpack_from(order + "i", keys)[0] == count, "catálogo: claves y grupos no cuadran")
        self.keys, self.buckets, self.key_starts, at = [], [], [], 4
        for _ in range(count):
            start, n = struct.unpack_from("<ii", buckets, at)
            self.key_starts.append(start)
            self.keys.append(value(keys, start, order))
            self.buckets.append(struct.unpack_from("<%di" % n, buckets, at + 8))
            at += 8 + 4 * n
        need(at == len(buckets), "catálogo: sobran bytes de grupos")
        count, = struct.unpack_from("<i", entries)
        need(len(entries) == 4 + 28 * count, "catálogo: la tabla de entradas no mide lo esperado")
        self.entries, self.extra_starts = [], set()
        for i in range(count):
            ident, provider, needs, _, more, key, kind = struct.unpack_from("<7i", entries, 4 + 28 * i)
            if more >= 0:
                self.extra_starts.add(more)
            provider = c["m_ProviderIds"][provider]
            self.entries.append(Entry(c["m_InternalIds"][ident], provider, needs, self.keys[key], c["m_resourceTypes"][kind]["m_ClassName"],
                                      value(extra, more, order) if more >= 0 else None, provider.endswith(".AssetBundleProvider")))
        self._by_key = dict(zip(self.keys, self.buckets))
        need(len(self._by_key) == len(self.keys), "catálogo: claves repetidas")

    def find(self, key, type=None):
        """Las entradas de una clave; con type, solo las de esa clase."""
        found = [self.entries[i] for i in self._by_key.get(key, ())]
        return found if type is None else [e for e in found if e.type == type]

    def bundles(self, entry):
        """Los bundles que necesita un recurso, el suyo primero."""
        return [e for e in (self.entries[i] for i in self.buckets[entry.needs]) if e.bundle] if entry.needs >= 0 else []

    def home(self, entry):
        """El bundle en el que está un recurso."""
        found = self.bundles(entry)
        need(found, "catálogo: un recurso no está en ningún bundle")
        return found[0]


def bundle_file(entry):
    """Ruta de un bundle dentro de la carpeta de datos del juego."""
    need(entry.id.startswith(ROOT), "catálogo: un bundle está fuera de los datos del juego")
    return "StreamingAssets/aa" + entry.id[len(ROOT):].replace("\\", "/")


def convert(raw):
    """(los bytes del catálogo de la consola, el catálogo original leído, cuántos campos cambian)."""
    old, texts = Catalog(raw), json.loads(raw)
    places = {KEYS: [(0, 4)], BUCKETS: [(0, 4)], EXTRA: []}
    data = {t: bytearray(base64.b64decode(texts[t])) for t in places}
    for table, starts, end in ((KEYS, sorted(set(old.key_starts)), 4), (EXTRA, sorted(old.extra_starts), 0)):
        for at in starts:
            need(at == end, "catálogo: hay un hueco en", table)
            found, end = fields(data[table], at)
            places[table] += found
        need(end == len(data[table]), "catálogo: sobran bytes en", table)
    out = raw
    for table, block in data.items():
        for at, n in places[table]:
            block[at:at + n] = block[at:at + n][::-1]
        before, after = texts[table].encode(), base64.b64encode(block)
        need(len(before) == len(after) and out.count(before) == 1, "catálogo: no encuentro la tabla", table)
        out = out.replace(before, after)
    new = Catalog(out, BIG)
    need((new.keys, new.buckets, new.entries) == (old.keys, old.buckets, old.entries), "el catálogo convertido no dice lo mismo que el original")
    return out, old, sum(map(len, places.values()))


def convert_settings(raw, version):
    """Los bytes del settings.json de la consola. Tiene que ser de esa versión y pedir solo el catálogo suelto que va al lado.

    Las opciones de cada catálogo son un objeto como los de sus tablas, escrito byte a byte, y se invierten igual."""
    s = json.loads(raw)
    need(s["m_AddressablesVersion"] == version, "el juego usa Addressables %s y se esperaba %s" % (s["m_AddressablesVersion"], version))
    where = s["m_CatalogLocations"]
    need([w["m_InternalId"] for w in where] == [ROOT + "/catalog.json"] and not where[0]["m_Dependencies"] and not s["m_IsLocalCatalogInBundle"],
         "el catálogo no es un archivo local suelto")
    old = bytes(where[0].get("SerializedData", ()))
    if not old:
        return raw
    new = bytearray(old)
    found, end = fields(new, 0)
    need(end == len(new), "settings.json: sobran bytes en las opciones del catálogo")
    for at, n in found:
        new[at:at + n] = new[at:at + n][::-1]
    need(value(new, 0, BIG) == value(old, 0, LITTLE), "settings.json: las opciones convertidas no dicen lo mismo")
    before, after = (b'"SerializedData":[%s]' % b",".join(b"%d" % x for x in b) for b in (old, new))
    need(raw.count(before) == 1, "settings.json: no encuentro las opciones del catálogo")
    return raw.replace(before, after)
