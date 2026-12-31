"""Las reglas de contenido de la versión 6.10. Las de 2021 y lo que comparten, en test_content.py."""
import struct
import types
import unittest

import _path  # noqa: F401
from muse_port.context import Context
from muse_port.data.reader import Node, Object, Series, Type
from muse_port.errors import PortError
from muse_port.steps import content
from test_content import GAME_OBJECT, PPTR, SCRIPT, TRANSFORM, FakeData, album, game_object, pptr, song

game = content.rules(Context({"MUSE_VERSION": "6.10"}))

OPTIONS = [Node(15, 0, 0, 3, 24, "Base", "MonoBehaviour"), SCRIPT[1], Node(PPTR, 1, 0, 1, 12, "m_GmButtons", "PPtr<$GameObject>")]
SCHEMAS = types.SimpleNamespace(types={1: (1, GAME_OBJECT), 2: (224, TRANSFORM), 3: (114, SCRIPT), 4: (114, OPTIONS)})


def owned(*names):
    """Como en el juego: la música y las cartas de una canción van en un bundle, y la portada y la muestra en otro."""
    out = {}
    for n in names:
        out.update({"music_" + n: [n + "_map1", n + "_map2", n + "_music"], "extra_" + n: [n + "_demo", n + "_cover"]})
    return out


class PaidTest(unittest.TestCase):
    def tables(self, **paid):
        return {"albums": [album("A", needPurchase=False, free=False, uid=game.BASE_ALBUM), album("B", **paid), {"uid": "x"}], "A": [song("a")], "B": [song("b")]}

    def names(self, data):
        return {b.key for b in game.left_out(data)}

    def test_paid_charts_and_music_stay_out(self):
        self.assertEqual(self.names(FakeData(self.tables(needPurchase=True, free=False), owned("a", "b"))), {"music_b"})
        apart = {**owned("a"), "chart_b": ["b_map1"], "sound_b": ["b_music"], "extra_b": ["b_demo", "b_cover"]}
        self.assertEqual(self.names(FakeData(self.tables(needPurchase=True), apart)), {"chart_b", "sound_b"})

    def test_free_or_earned_stays(self):
        for needed in (True, False):
            self.assertEqual(self.names(FakeData(self.tables(needPurchase=needed, free=True), owned("a", "b"))), set())

    def test_unknown_counts_as_paid(self):
        for marks in ({}, {"needPurchase": None}, {"needPurchase": 0}, {"needPurchase": True, "free": "yes"}):
            self.assertIn("music_b", self.names(FakeData(self.tables(**marks), owned("a", "b"))))
        # Una canción que no está en ningún álbum.
        self.assertIn("music_c", self.names(FakeData(self.tables(needPurchase=True), owned("a", "b", "c"))))
        # Solo el álbum base puede no comprarse y no ser gratis.
        self.assertRaises(PortError, game.left_out, FakeData(self.tables(needPurchase=False, free=False), owned("a", "b")))

    def test_shared_with_free_stays(self):
        tables = self.tables(needPurchase=True)
        tables["A"][0]["demo"] = "b_demo"
        self.assertEqual({b.key for b in game.paid_bundles(FakeData(tables, owned("a", "b")))}, {"music_b"})
        tables["A"][0]["music"] = "b_music"                 # la música compartida no se puede dejar fuera ni dentro
        self.assertRaises(PortError, game.left_out, FakeData(tables, owned("a", "b")))

    def test_other_version_of_the_music(self):
        files = {**owned("a", "b"), "music_b": ["b_map1", "b_music", "b_music2", "b_sp_music"]}
        self.assertEqual(self.names(FakeData(self.tables(needPurchase=True), files)), {"music_b"})

    def test_stops(self):
        for mixed in (["b_music", "lesson_music"], ["b_map1", "lesson_map1"], ["b_music", "b_cover"]):
            self.assertRaises(PortError, game.left_out, FakeData(self.tables(needPurchase=True), {**owned("a", "b"), "extra_b": ["b_demo"], "music_b": mixed}))
        needed = FakeData(self.tables(needPurchase=True), {**owned("a", "b"), "menu": ["menu"]}, {"menu": ["music_b"]})
        self.assertRaises(PortError, game.left_out, needed)
        unread = self.tables(needPurchase=True)
        del unread["B"]
        self.assertRaises(PortError, game.left_out, FakeData(unread, owned("a", "b")))

    def test_album_tables(self):
        rows = {"albums": [album("A")], "albums_xx": [{}], "A": [song("a")], "A_xx": [{}]}
        game.check(FakeData(rows, {"tables": ["albums_xx"]}))
        for name in rows:
            self.assertRaises(PortError, game.check, FakeData({k: v for k, v in rows.items() if k != name}, {"tables": ["albums_xx"]}))
        game.check(FakeData({**rows, "A_xx": [{}, {}]}, {"tables": ["albums_xx"]}))
        self.assertRaises(PortError, game.check, FakeData({**rows, "A": [song("a"), song("b")]}, {"tables": ["albums_xx"]}))


def scene(buttons=20):
    """Un objeto (1) con OptionSelect y dos hijos: el 10, con un contador de fotogramas, y el 20. buttons: el que dice que es el de prueba."""
    objects = {1: (0, game_object([2, 3], 1)), 2: (1, pptr(1) + struct.pack(">i", 2) + pptr(11) + pptr(21)), 3: (2, pptr(1) + pptr(buttons)),
               10: (0, game_object([11, 12], 1)), 11: (1, pptr(10) + struct.pack(">i", 0)), 12: (3, pptr(10)),
               20: (0, game_object([21, 22], 1)), 21: (1, pptr(20) + struct.pack(">i", 0)), 22: (4, pptr(20))}
    kinds = [Type(1, 0, 1, b"", 0, 0, "", "", ""), Type(224, 0, 2, b"", 0, 0, "", "", ""), Type(114, 0, 4, b"", 0, 0, "x.dll", "", "OptionSelect"),
             Type(114, 0, 3, b"", 0, 0, "x.dll", "", "FPSCounter"), Type(114, 0, 3, b"", 0, 0, "x.dll", "", "GMButton")]
    data, table = b"", []
    for i, (kind, body) in objects.items():
        data += bytes(-len(data) % 8)
        table.append(Object(i, len(data), len(body), kind, 0, -1))
        data += body
    return content.Objects(data, Series("scene", 1, table, kinds, [], 0, 1, len(data), -1), SCHEMAS)


class HiddenTest(unittest.TestCase):
    def test_finds_them(self):
        s = scene()
        self.assertEqual(sorted(game.hidden(s)), [10, 20])
        self.assertEqual(s.data[s.active_byte(20)], 1)

    def test_stops_with_other_buttons(self):
        for buttons in (0, 1):
            self.assertRaises(PortError, game.hidden, scene(buttons))


if __name__ == "__main__":
    unittest.main()
