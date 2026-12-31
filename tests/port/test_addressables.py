import base64
import json
import struct
import unittest

import _path  # noqa: F401
from muse_port import addressables as a
from muse_port.errors import PortError

PROVIDERS = ["Test.BundledAssetProvider", "Test.AssetBundleProvider"]
TYPES = ["UnityEngine.TextAsset", "Test.BundleResource"]


def ascii_key(s):
    return b"\0" + struct.pack("<i", len(s)) + s.encode()


def json_extra(data):
    body = json.dumps(data).encode("utf-16-le")
    return b"\x07" + b"\x04Test" + b"\x07Options" + struct.pack("<i", len(body)) + body


def catalog(keys, entries, extra=b"", **more):
    """keys: [(bytes de la clave, [entradas])]; entries: [(id, proveedor, grupo, extra, clave, clase)]."""
    data, buckets = struct.pack("<i", len(keys)), struct.pack("<i", len(keys))
    for key, places in keys:
        buckets += struct.pack("<ii%di" % len(places), len(data), len(places), *places)
        data += key
    ids = [e[0] for e in entries]
    table = struct.pack("<i", len(entries)) + b"".join(struct.pack("<7i", i, e[1], e[2], 0, e[3], e[4], e[5]) for i, e in enumerate(entries))
    text = lambda b: base64.b64encode(b).decode()
    return json.dumps({"m_InternalIds": ids, "m_ProviderIds": PROVIDERS, "m_resourceTypes": [{"m_ClassName": t} for t in TYPES], a.KEYS: text(data),
                       a.BUCKETS: text(buckets), a.ENTRIES: text(table), a.EXTRA: text(extra), **more}).encode()


def sample(**more):
    keys = [(ascii_key("words"), [0]), (ascii_key("one.bundle"), [1]), (b"\x04" + struct.pack("<i", -7), [1]), (b"\x01" + struct.pack("<i", 4) + "ñu".encode("utf-16-le"), [0]),
            (b"\x02\x34\x12", [0]), (b"\x05\x03abc", [1])]
    return catalog(keys, [("Assets/words.txt", 0, 2, -1, 0, 0), (a.ROOT + "\\Win\\One.bundle", 1, -1, 0, 1, 1)], json_extra({"size": 5}), **more)


class CatalogTest(unittest.TestCase):
    def test_reads(self):
        c = a.Catalog(sample())
        self.assertEqual(c.keys, ["words", "one.bundle", -7, "ñu", 0x1234, "abc"])
        words, = c.find("words", "UnityEngine.TextAsset")
        self.assertEqual(c.find("words", "Test.Other"), [])
        self.assertEqual(c.find("missing"), [])
        bundle, = c.bundles(words)
        self.assertEqual((bundle.key, bundle.extra), ("one.bundle", ("Options", {"size": 5})))
        self.assertIs(c.home(words), bundle)
        self.assertEqual(c.bundles(bundle), [])
        self.assertRaises(PortError, c.home, bundle)
        self.assertEqual(a.bundle_file(bundle), "StreamingAssets/aa/Win/One.bundle")
        self.assertRaises(PortError, a.bundle_file, words)

    def test_converts(self):
        raw = sample()
        out, old, count = a.convert(raw)
        # Las dos cuentas, dos textos, el entero, el texto ancho, el número corto y el JSON.
        self.assertEqual(count, 8)
        self.assertEqual(len(out), len(raw))
        self.assertEqual(a.Catalog(out, a.BIG).entries, old.entries)
        before, after = (json.loads(x) for x in (raw, out))
        self.assertEqual({k for k in before if before[k] != after[k]}, {a.KEYS, a.BUCKETS, a.EXTRA})
        self.assertEqual(base64.b64decode(after[a.KEYS])[:4], b"\0\0\0\x06")

    def test_stops_at_the_unknown(self):
        self.assertRaises(PortError, a.convert, sample(m_InternalIdPrefixes=["x"]))
        unknown = catalog([(b"\x09", [0])], [("x", 0, -1, -1, 0, 0)])
        self.assertRaises(PortError, a.convert, unknown)
        repeated = catalog([(ascii_key("x"), [0]), (ascii_key("x"), [0])], [("x", 0, -1, -1, 0, 0)])
        self.assertRaises(PortError, a.convert, repeated)
        spare = json.loads(sample())
        spare[a.EXTRA] = base64.b64encode(base64.b64decode(spare[a.EXTRA]) + b"\0").decode()
        self.assertRaises(PortError, a.convert, json.dumps(spare).encode())

    def test_settings(self):
        good = {"m_AddressablesVersion": "1.2.3", "m_IsLocalCatalogInBundle": False, "m_CatalogLocations": [{"m_InternalId": a.ROOT + "/catalog.json", "m_Dependencies": []}]}
        raw = json.dumps(good).encode()
        self.assertEqual(a.convert_settings(raw, "1.2.3"), raw)
        for bad in ({"m_AddressablesVersion": "1.2.4"}, {"m_IsLocalCatalogInBundle": True}, {"m_CatalogLocations": []}):
            self.assertRaises(PortError, a.convert_settings, json.dumps({**good, **bad}).encode(), "1.2.3")

    def test_settings_with_options(self):
        extra, where = json_extra({"x": 1}), {"m_InternalId": a.ROOT + "/catalog.json", "m_Dependencies": []}
        make = lambda b: json.dumps({"m_AddressablesVersion": "1.2.3", "m_IsLocalCatalogInBundle": False, "m_CatalogLocations": [{**where, "SerializedData": list(b)}]},
                                    separators=(",", ":")).encode()
        new = bytes(json.loads(a.convert_settings(make(extra), "1.2.3"))["m_CatalogLocations"][0]["SerializedData"])
        self.assertEqual(a.value(new, 0, a.BIG), ("Options", {"x": 1}))
        self.assertEqual([i for i in range(len(new)) if new[i] != extra[i]], [14, 17])
        self.assertRaises(PortError, a.convert_settings, make(extra + b"\0"), "1.2.3")


if __name__ == "__main__":
    unittest.main()
