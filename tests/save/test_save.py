import contextlib
import io
import json
import struct
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import _path  # noqa: F401
import fakes
from muse_convert.errors import ConvertError, UnexpectedFormat
from muse_save import cli, import_file, pc_save, port_data, transfer


class Folder(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)


class PortDataTest(Folder):
    def test_reads_free_songs_and_items(self):
        for compress in (True, False):
            port = port_data.read_port(fakes.port_folder(self.root / str(compress), compress=compress))
            self.assertEqual(port.songs, {"0-0", "0-1", "3-0"})
            self.assertEqual(port.items, {"character": {0: 8, 1: 8}, "elfin": {0: 8}, "welcome": {0: 5},
                                          "loading": {0: 5, 1: 5}})

    def test_text_across_blocks_and_trailing_commas(self):
        songs = '[%s {"uid": "0-0",},]' % (" " * 140000)
        port = port_data.read_port(fakes.port_folder(self.root, {"UNO.json": songs}))
        self.assertEqual(port.songs, {"0-0", "3-0"})

    def test_lz4_matches(self):
        # 4 bytes sueltos, repetición solapada de 8 a distancia 2 y 1 byte suelto al final.
        self.assertEqual(port_data.lz4_block(b"\x44abcd\x02\x00\x10z", 13), b"abcdcdcdcdcdz")
        for data, size in ((b"\x44abcd\x02\x00\x10z", 12), (b"\x44abcd\x09\x00\x10z", 13), (b"\x44abcd\x00\x00\x10z", 13),
                           (b"\x44abcd\x02", 13), (b"\x50abc", 5), (b"", 0), (b"\x30abc", 4)):
            with self.assertRaises(UnexpectedFormat):
                port_data.lz4_block(data, size)

    def test_rejects_other_folders(self):
        with self.assertRaisesRegex(ConvertError, "default.xex"):
            port_data.read_port(self.root)
        (self.root / "datos" / "d").mkdir(parents=True)
        with self.assertRaisesRegex(ConvertError, "no tiene datos"):
            port_data.read_port(self.root)

    def test_rejects_unexpected_tables(self):
        cases = ({"albums.json": None}, {"elfin.json": None}, {"UNO.json": None}, {"albums.json": "{"},
                 {"albums.json": [{"jsonName": "UNO", "needPurchase": 0, "free": False}]},
                 {"loading.json": [{"free": True}]}, {"UNO.json": {"uid": "0-0"}}, {"UNO.json": [], "DOS.json": []})
        for index, changes in enumerate(cases):
            with self.subTest(changes=changes), self.assertRaises(UnexpectedFormat):
                port_data.read_port(fakes.port_folder(self.root / str(index), changes))

    def test_rejects_damaged_files(self):
        fakes.port_folder(self.root)
        path = self.root / "datos" / "d" / "0" / ("%016x.mub" % 0)
        good = path.read_bytes()
        flipped = good[:170] + bytes([good[170] ^ 1]) + good[171:]
        for data in (b"", b"MUB2" + good[4:], good[:120], good[:-9], flipped, fakes.mub("Assets/Configs/others/a.json", "[]", 28)):
            path.write_bytes(data)
            with self.subTest(size=len(data)), self.assertRaises(UnexpectedFormat):
                port_data.read_port(self.root)


class PcSaveTest(Folder):
    def test_reads_every_wrapper(self):
        account = pc_save.parse_save(fakes.pc_save(fakes.tables()))["Account"]
        self.assertEqual(account["Exp"], 1234)
        self.assertEqual(account["Caja"], 5)
        self.assertIsNone(account["Password"])
        self.assertEqual(account["Items"][0]["type"], "character")
        self.assertEqual(account["Hides"], [])
        self.assertIn("ClaveNueva", account)
        with self.assertRaises(UnexpectedFormat):
            account["ClaveNueva"]

    def test_rejects_other_files(self):
        good = fakes.pc_save(fakes.tables())
        tables = fakes.tables()
        del tables["Achievement"]
        for data in (b"\x00" * 64, b"PK\x03\x04 zip", good[:-20], good + b"\x00", fakes.pc_save(tables), b"\x31"):
            with self.subTest(size=len(data)), self.assertRaises(UnexpectedFormat):
                pc_save.parse_save(data)
        path = self.root / "vacia.sav"
        path.write_bytes(b"")
        with self.assertRaises(UnexpectedFormat):
            pc_save.read_save(path)

    def test_finds_saves_without_showing_the_account(self):
        folder = self.root / "Steam" / "MuseDash"
        folder.mkdir(parents=True)
        names = ["111222333MuseDashSaves.sav", "444555666MuseDashSaves.sav"]
        for name in names + ["steam_autocloud.vdf"]:
            (folder / name).write_bytes(b"x")
        found = pc_save.find_saves(self.root)
        self.assertEqual(sorted(path.name for path in found), names)
        self.assertEqual(pc_save.find_saves(self.root / "nada"), [])
        for path in found:
            self.assertNotRegex(pc_save.describe(path), "111222333|444555666")
        with self.assertRaises(ConvertError) as caught:
            pc_save.read_save(folder / "111222333.sav")
        self.assertNotIn("111222333", str(caught.exception))


class TransferTest(Folder):
    def convert(self, change=None):
        tables = fakes.tables()
        if change:
            change(tables)
        if not (self.root / "datos").exists():
            fakes.port_folder(self.root)
        return transfer.transfer(pc_save.parse_save(fakes.pc_save(tables)), port_data.read_port(self.root))

    def document(self, name, change=None):
        text = self.convert(change).entries[name]
        self.assertEqual(text[0], "s")
        return json.loads(text[1:])

    def test_counts(self):
        result = self.convert()
        self.assertEqual(result.counts, {"canciones": (3, 2), "records": (3, 2), "articulos": (5, 3)})
        self.assertEqual(result.summary(), ["Canciones desbloqueadas: pasan 3, no pasan 2",
                                            "Récords: pasan 3, no pasan 2", "Artículos: pasan 5, no pasan 3"])

    def test_account(self):
        account = self.document("Account")
        self.assertEqual(account["Exp"], 1234)
        self.assertEqual([row["uid"] for row in account["UnlockStages"]], ["0-0", "0-1", "3-0"])
        self.assertEqual(account["UnlockMasters"], ["0-0"])
        self.assertEqual(account["Collections"], ["3-0"])
        self.assertEqual(account["History"], ["0-1"])
        self.assertEqual(account["SelectedMusicUidFromInfoList"], "0-0")
        self.assertEqual(account["SelectedDifficulty"], 3)
        self.assertEqual(account["SelectedElfinIndex"], 0)
        self.assertEqual(account["SelectedRoleIndex"], 0)       # el 1 está incompleto
        self.assertEqual(account["UseLoadingIndex"], [0])       # el 1 está incompleto y el 77 no existe
        self.assertEqual(account["Items"][0], {"index": 0, "type": "character", "count": 8, "new": False,
                                               "lockNew": False, "_dataObjectUid": "Item"})

    def test_nothing_about_the_account_or_purchases(self):
        result = self.convert()
        everything = "".join(result.entries.values())
        self.assertNotIn(fakes.SECRET, everything)
        self.assertEqual(set(result.entries), {"Account", "Achievement", "StageAchievement"})
        for key in ("UserID", "userUid", "PlayerName", "NSInputName", "Password", "BoughtDLC", "HasPurchaseUnlockAll",
                    "IsUnlockAllMaster", "IsSync", "ClaveNueva", "Caja"):
            self.assertNotIn('"%s"' % key, everything)

    def test_records(self):
        records = self.document("Achievement")
        self.assertEqual([row["uid"] for row in records["highest"]], ["0-0_1", "0-1_2", "3-0_3"])
        self.assertIn('"accuracy":0.95,', self.convert().entries["Achievement"])     # y no 0.949999988079071
        self.assertEqual(records["fail_count"], [{"uid": "0-0", "count": 2}])
        self.assertEqual(records["full_combo_music"], ["0-0_1"])
        self.assertEqual(records["note_hit_count"], 99)
        self.assertNotIn("listaNueva", records)
        self.assertNotIn("raro", records)
        self.assertEqual(self.document("StageAchievement"), {"stage_achievements": ["0-0-easy-0"], "0-1-hard-0": 7})

    def test_stops_when_the_shape_changes(self):
        def account(key, value):
            return lambda tables: tables["Account"].update({key: value})
        changes = [account("Exp", "1"), account("Exp", True), account("IsReverse", 1), account("Items", ["a"]),
                   account("Items", [fakes.Row(index=0)]), account("Collections", [1]), account("UseLoadingIndex", 1),
                   account("Exp", fakes.Unknown()), lambda tables: tables["Account"].pop("Items"),
                   lambda tables: tables["Achievement"].update(highest=[fakes.Row(count=1)]),
                   lambda tables: tables["Achievement"].update(highest=[fakes.record("0-0_1", float("nan"))])]
        for index, change in enumerate(changes):
            with self.subTest(index=index), self.assertRaises(UnexpectedFormat):
                self.convert(change)


class ImportFileTest(Folder):
    ENTRIES = {"Account": 's{"a":"ñ"}', "Otra": "s{}"}

    def test_layout(self):
        # Calculado a mano con la descripción de prefs_import: todo big-endian.
        body = b"MPF1" + struct.pack(">III", 1, 1, 2) + b"Ks1"
        total = 0xCBF29CE484222325
        for byte in body:
            total = (total ^ byte) * 0x100000001B3 % 2 ** 64
        self.assertEqual(import_file.pack({"K": "s1"}, 5), b"MPI1" + struct.pack(">Q", 5) + body + struct.pack(">Q", total))

    def test_profile(self):
        self.assertEqual(import_file.profile_hash("  "), 0)
        self.assertEqual(import_file.profile_hash("a"), 0xAF63DC4C8601EC8C)     # vector público de FNV-1a
        self.assertEqual(import_file.profile_hash("Perfil Uno"), import_file.profile_hash("perfil uno"))
        for name in ("año", "x" * 16, "a\tb"):
            with self.assertRaises(ConvertError):
                import_file.profile_hash(name)

    def test_write_reads_back_and_never_overwrites_silently(self):
        path = import_file.write(self.root, self.ENTRIES, 7)
        self.assertEqual(path.name, "importar.sav")
        self.assertEqual(import_file.unpack(path.read_bytes()), (self.ENTRIES, 7))
        before = path.read_bytes()
        with self.assertRaises(FileExistsError):
            import_file.write(self.root, {"Otra": "s1"})
        self.assertEqual(path.read_bytes(), before)
        import_file.write(self.root, {"Otra": "s1"}, overwrite=True)
        self.assertEqual(import_file.unpack(path.read_bytes()), ({"Otra": "s1"}, 0))
        self.assertEqual([item.name for item in self.root.iterdir()], ["importar.sav"])

    def test_a_bad_write_keeps_the_previous_file(self):
        path = import_file.write(self.root, self.ENTRIES)
        before = path.read_bytes()
        with mock.patch.object(import_file, "unpack", return_value=({}, 0)), self.assertRaises(ConvertError):
            import_file.write(self.root, {"Otra": "s1"}, overwrite=True)
        self.assertEqual(path.read_bytes(), before)
        self.assertEqual([item.name for item in self.root.iterdir()], ["importar.sav"])

    def test_refuses_bad_targets(self):
        (self.root / "123MuseDashSaves.sav").write_bytes(b"x")
        for target in (self.root, self.root / "importar.sav", self.root / "nada" / "importar.sav", self.root / "otro.sav"):
            with self.subTest(target=target.name), self.assertRaises(ConvertError):
                import_file.write(target, self.ENTRIES)
        self.assertEqual(len(list(self.root.iterdir())), 1)

    def test_rejects_damage(self):
        good = import_file.pack(self.ENTRIES)
        for data in (b"", good[:20], good[:-1], good + b"\0", good[:40] + b"?" + good[41:], b"XXXX" + good[4:]):
            with self.assertRaises(UnexpectedFormat):
                import_file.unpack(data)
        with self.assertRaises(ConvertError):
            import_file.pack({"K": "s" * (1 << 20)})


class Computer(Folder):
    """Un equipo inventado: una partida en su sitio y una carpeta del port."""

    def setUp(self):
        super().setUp()
        self.port = fakes.port_folder(self.root / "port")
        self.steam = self.root / "Steam" / "MuseDash"
        self.steam.mkdir(parents=True)
        self.save = self.steam / "111222333MuseDashSaves.sav"
        self.save.write_bytes(fakes.pc_save(fakes.tables()))
        patcher = mock.patch.dict("os.environ", {"LOCALAPPDATA": str(self.root)})
        patcher.start()
        self.addCleanup(patcher.stop)


class CliTest(Computer):
    def call(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = cli.main(["--port", str(self.port), *args])
        self.assertNotIn("111222333", out.getvalue())
        self.assertNotIn(fakes.SECRET, out.getvalue())
        return code, out.getvalue()

    def test_whole_path(self):
        before = self.save.read_bytes()
        code, text = self.call("--dry-run")
        self.assertEqual(code, 0)
        self.assertIn("pasan 3, no pasan 2", text)
        target = self.port / "importar.sav"
        self.assertFalse(target.exists())

        self.assertEqual(self.call("--profile", "Alguien")[0], 0)
        first = target.read_bytes()
        self.assertEqual(import_file.unpack(first)[1], import_file.profile_hash("alguien"))
        code, text = self.call()
        self.assertEqual(code, 2)
        self.assertIn("--force", text)
        self.assertEqual(target.read_bytes(), first)
        self.assertEqual(self.call("--force", "--profile", "Alguien")[0], 0)
        self.assertEqual(target.read_bytes(), first)        # misma partida, mismos bytes
        self.assertEqual(self.save.read_bytes(), before)
        self.assertEqual(len(list(self.steam.iterdir())), 1)

    def test_choosing_a_save(self):
        (self.steam / "999MuseDashSaves.sav").write_bytes(b"rota")
        code, text = self.call("--dry-run")
        self.assertEqual(code, 2)
        self.assertIn("2: modificada el", text)
        self.assertEqual(self.call("--dry-run", "--save", str(self.save))[0], 0)
        self.assertEqual({self.call("--dry-run", "--save", "1")[0], self.call("--dry-run", "--save", "2")[0]}, {0, 2})
        self.assertEqual(self.call("--save", "3")[0], 2)
        self.assertEqual(self.call("--save", str(self.root / "111222333.sav"))[0], 2)

    def test_never_writes_next_to_the_save(self):
        self.assertEqual(self.call("--out", str(self.steam))[0], 2)
        self.assertEqual(len(list(self.steam.iterdir())), 1)


class WindowTest(Computer):
    """La ventana se crea sin mostrarla."""

    def setUp(self):
        super().setUp()
        try:
            import tkinter
            self.tk = tkinter.Tk()
        except (ImportError, RuntimeError) as error:
            self.skipTest("sin tkinter: %s" % error)
        except tkinter.TclError as error:
            self.skipTest("sin pantalla: %s" % error)
        self.tk.withdraw()
        self.addCleanup(self.tk.destroy)
        from muse_save import window
        self.window = window
        self.view = window.Window(self.tk)

    def review(self):
        self.view.review()
        while str(self.view.review_button["state"]) == "disabled":
            self.tk.update()

    def test_review_and_save(self):
        self.assertNotIn("111222333", " ".join(self.view.choice["values"]))
        self.view.review()
        self.assertIn("carpeta del port", self.view.status.get())
        self.view.port.set(str(self.root))
        self.review()
        self.assertIn("default.xex", self.view.status.get())
        self.assertEqual(str(self.view.save_button["state"]), "disabled")

        self.view.port.set(str(self.port))
        self.review()
        self.assertIn("pasan 3, no pasan 2", self.view.status.get())
        self.view.profile.set("Alguien")
        self.view.save()
        target = self.port / "importar.sav"
        self.assertEqual(import_file.unpack(target.read_bytes())[1], import_file.profile_hash("alguien"))

        self.view.profile.set("")
        for answer, profile in ((False, import_file.profile_hash("alguien")), (True, 0)):
            with mock.patch.object(self.window.messagebox, "askyesno", return_value=answer) as ask:
                self.view.save()
            ask.assert_called_once()
            self.assertEqual(import_file.unpack(target.read_bytes())[1], profile)

        self.view.port.set(str(self.root))      # al cambiar la carpeta hay que revisar otra vez
        self.assertEqual(str(self.view.save_button["state"]), "disabled")


if __name__ == "__main__":
    unittest.main()
