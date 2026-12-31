import struct
import tempfile
import types
import unittest
from pathlib import Path

import _path  # noqa: F401
from muse_port.addressables import Entry
from muse_port.context import Context
from muse_port.data.mub import Writer
from muse_port.data.reader import Mub, Node, Object, Series, Type
from muse_port.errors import PortError
from muse_port.steps import content

game = content.rules(Context({"MUSE_VERSION": "2021"}))


class FakeCatalog:
    def __init__(self, owned, needs=()):
        """owned: {bundle: claves que contiene}. needs: {clave: otros bundles que necesita}."""
        named = {b: Entry(b, "", -1, b, "", None, True) for b in owned}
        self.entries, self.needs, self.keys = list(named.values()), {}, []
        for bundle, keys in owned.items():
            for key in keys:
                self.entries.append(Entry("Assets/" + key, "", 0, key, "", None, False))
                self.needs[key] = [named[bundle], *(named[b] for b in dict(needs).get(key, ()))]
                self.keys.append(key)

    def find(self, key, type=None):
        return [e for e in self.entries if e.key == key and not e.bundle]

    def bundles(self, entry):
        return self.needs[entry.key]

    def home(self, entry):
        return self.needs[entry.key][0]


class FakeData:
    def __init__(self, tables, owned, needs=()):
        self.table, self.catalog = tables.get, FakeCatalog(owned, needs)


def song(name):
    return {"noteJson": name + "_map", "music": name + "_music", "demo": name + "_demo", "cover": name + "_cover"}


def album(name, **more):
    return {"jsonName": name, **more}


def owned(*names):
    out = {}
    for n in names:
        out.update({"chart_%s_1" % n: [n + "_map1"], "chart_%s_2" % n: [n + "_map2"], "sound_" + n: [n + "_music"], "extra_" + n: [n + "_demo", n + "_cover"]})
    return out


class PaidTest(unittest.TestCase):
    def tables(self, **paid):
        return {"albums": [album("A", needPurchase=False, free=False), album("B", **paid), {"uid": "x"}], "A": [song("a")], "B": [song("b")]}

    def names(self, data):
        return {b.key for b in game.left_out(data)}

    def test_paid_charts_and_music_stay_out(self):
        self.assertEqual(self.names(FakeData(self.tables(needPurchase=True, free=False), owned("a", "b"))), {"chart_b_1", "chart_b_2", "sound_b"})

    def test_free_or_earned_stays(self):
        for marks in ({"needPurchase": False}, {"needPurchase": True, "free": True}):
            self.assertEqual(self.names(FakeData(self.tables(**marks), owned("a", "b"))), set())

    def test_unknown_counts_as_paid(self):
        for marks in ({}, {"needPurchase": None}, {"needPurchase": 0}, {"needPurchase": True, "free": "yes"}):
            self.assertIn("sound_b", self.names(FakeData(self.tables(**marks), owned("a", "b"))))
        # Una canción que no está en ningún álbum.
        self.assertTrue({"chart_c_1", "sound_c"} <= self.names(FakeData(self.tables(needPurchase=True), owned("a", "b", "c"))))

    def test_shared_with_free_stays(self):
        tables = self.tables(needPurchase=True)
        tables["A"][0]["demo"] = "b_demo"
        self.assertEqual({b.key for b in game.paid_bundles(FakeData(tables, owned("a", "b")))[0]}, {"chart_b_1", "chart_b_2", "sound_b"})

    def test_chart_next_to_something_else(self):
        files = {**owned("a", "b"), "static_charts": ["b_map5", "lesson_map1"]}
        paid, shared = game.paid_bundles(FakeData(self.tables(needPurchase=True), files))
        self.assertEqual({b.key: n for b, n in shared.items()}, {"static_charts": 1})
        self.assertNotIn("static_charts", {b.key for b in paid})
        files["more_charts"] = ["b_map4", "other"]          # solo se conoce un caso; otro más no se deja pasar en silencio
        self.assertRaises(PortError, game.left_out, FakeData(self.tables(needPurchase=True), files))

    def test_stops(self):
        mixed = {**owned("a", "b"), "sound_b": ["b_music", "lesson_music"]}
        self.assertRaises(PortError, game.left_out, FakeData(self.tables(needPurchase=True), mixed))
        needed = FakeData(self.tables(needPurchase=True), {**owned("a", "b"), "menu": ["menu"]}, {"menu": ["sound_b"]})
        self.assertRaises(PortError, game.left_out, needed)
        unread = self.tables(needPurchase=True)
        del unread["B"]
        self.assertRaises(PortError, game.left_out, FakeData(unread, owned("a", "b")))

    def test_album_tables(self):
        rows = {"albums": [album("A")], "albums_xx": [{}], "A": [song("a")], "A_xx": [{}]}
        game.check(FakeData(rows, {"tables": ["albums_xx"]}))
        for name in rows:
            self.assertRaises(PortError, game.check, FakeData({k: v for k, v in rows.items() if k != name}, {"tables": ["albums_xx"]}))


# Una jerarquía mínima. PPtr y listas son como las describe un esquema.
PPTR = 16
GAME_OBJECT = [Node(15, 0, 0, 7, 0xFFFF, "Base", "GameObject"), Node(14, 1, 0, 3, 0xFFFF, "m_Component", "vector"), Node(15, 2, 0, 2, 12, "data", "ComponentPair"),
               Node(PPTR, 3, 0, 1, 12, "component", "PPtr<Component>"), Node(5, 1, 0, 1, 4, "m_Layer", "unsigned int"), Node(12, 1, 1, 1, 0xFFFF, "m_Name", "string"),
               Node(11, 1, 0, 1, 1, "m_IsActive", "bool")]
TRANSFORM = [Node(15, 0, 0, 4, 0xFFFF, "Base", "Transform"), Node(PPTR, 1, 0, 1, 12, "m_GameObject", "PPtr<GameObject>"), Node(14, 1, 0, 2, 0xFFFF, "m_Children", "vector"),
             Node(PPTR, 2, 0, 1, 12, "data", "PPtr<Transform>")]
SCRIPT = [Node(15, 0, 0, 2, 12, "Base", "MonoBehaviour"), Node(PPTR, 1, 0, 1, 12, "m_GameObject", "PPtr<GameObject>")]
SCHEMAS = types.SimpleNamespace(types={1: (1, GAME_OBJECT), 2: (224, TRANSFORM), 3: (114, SCRIPT)})


def pptr(i):
    return struct.pack(">iq", 0, i)


def game_object(components, active):
    return struct.pack(">i", len(components)) + b"".join(map(pptr, components)) + struct.pack(">II", 5, 0) + bytes([active])


def scene(rows=1):
    """Un objeto (1) con OptionSelect y dos hijos: el 10, sin fila, y el 20, con ella si rows es 1."""
    objects = {1: (0, game_object([2, 3], 1)), 2: (1, pptr(1) + struct.pack(">i", 2) + pptr(11) + pptr(21)), 3: (2, pptr(1)),
               10: (0, game_object([11], 1)), 11: (1, pptr(10) + struct.pack(">i", 0)), 20: (0, game_object([21, 22], 1)), 21: (1, pptr(20) + struct.pack(">i", 0)),
               22: (3 if rows else 2, pptr(20))}
    kinds = [Type(1, 0, 1, b"", 0, 0, "", "", ""), Type(224, 0, 2, b"", 0, 0, "", "", ""), Type(114, 0, 3, b"", 0, 0, "x.dll", "", "OptionSelect"), Type(114, 0, 3, b"", 0, 0, "x.dll", "", "HorizontalLayoutGroup")]
    if not rows:
        kinds[2:] = [kinds[2]._replace(name="Other"), kinds[3]]
        objects[3] = 4, objects[3][1]
        kinds.append(Type(114, 0, 3, b"", 0, 0, "x.dll", "", "OptionSelect"))
    data, table = b"", []
    for i, (kind, body) in objects.items():
        data += bytes(-len(data) % 8)
        table.append(Object(i, len(data), len(body), kind, 0, -1))
        data += body
    return content.Objects(data, Series("scene", 1, table, kinds, [], 0, 1, len(data), -1), SCHEMAS)


class HiddenTest(unittest.TestCase):
    def test_finds_the_row(self):
        s = scene()
        self.assertEqual(list(game.hidden(s)), [20])
        self.assertEqual(s.data[s.active_byte(20)], 1)

    def test_stops_without_it(self):
        self.assertRaises(PortError, lambda: list(game.hidden(scene(rows=0))))


class PatchTest(unittest.TestCase):
    def write(self, folder, data):
        w = Writer()
        w.add_type(1, 0, 1, None, 0, 0, ("", "", ""))
        w.add_object(1, 0, len(data), 0, -1)
        w.end_series("Scene", 1, data, (0, 0, 0), -1)
        path = Path(folder) / "a.mub"
        path.write_bytes(w.bytes("level0", 0, bytes(16)))
        return path

    def test_changes_one_byte(self):
        with tempfile.TemporaryDirectory() as folder:
            data = bytearray(b"\1\2\3\4" * 30000)
            path = self.write(folder, bytes(data))
            m = Mub(path)
            b = bytearray(m.bytes)
            for at in (70000, 4):
                content.set_byte(b, m, 0, at, 1, 0)
                data[at] = 0
            path.write_bytes(b)
            new = Mub(path)                                 # abrirlo comprueba el tamaño y la suma
            self.assertEqual(new.data(new.series[0]), bytes(data))
            self.assertEqual(content.differences(m, new), 2)
            self.assertRaises(PortError, content.set_byte, b, m, 0, 1, 1, 0)

    def test_tables(self):
        with tempfile.TemporaryDirectory() as folder:
            path = self.write(folder, b"data")
            self.assertIn(b"\0scene\0", content.read_tables(path))
            path.write_bytes(b"x" * 200)
            self.assertRaises(PortError, content.read_tables, path)


if __name__ == "__main__":
    unittest.main()
