import io
import os
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import _path  # noqa: F401
import synth
from test_chart import ROWS, STAGE, entries
from test_media import sine_wav
from muse_convert import bundles, cli, convert, locate, pack, source
from muse_convert.errors import ConvertError, InstallNotFound, UnexpectedFormat

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None

SONG_ROW = {"uid": "9-1", "name": "Canción de prueba", "author": "Nadie", "bpm": "174.5",
            "music": "demo_music", "cover": "demo_cover", "noteJson": "demo_map", "scene": "escena_a",
            "levelDesigner": "Prueba", "levelDesigner2": "Otra", "difficulty1": "3",
            "difficulty2": "7", "difficulty3": "?"}


def fake_install(root):
    """Instalación sintética: solo rutas, no hace falta que existan."""
    root = Path(root)
    aa = root / "Juego_Data" / "StreamingAssets" / "aa"
    return locate.GameInstall(root, root / "Juego_Data", aa, aa / "catalog.json")


class FakeSource(source.Source):
    """Fuente sintética: mismos métodos que la real, sin bundles."""

    def __init__(self, install_root):
        super().__init__(fake_install(install_root), None)
        self._songs = [source.Song("ALBUM1", SONG_ROW),
                       source.Song("ALBUM1", dict(SONG_ROW, uid="9-2", name="Otra", noteJson="other_map",
                                                  music="other_music")),
                       source.Song("ALBUM2", dict(SONG_ROW, uid="9-3", name="Otra", noteJson="third_map",
                                                  music="third_music"))]

    def note_table(self):
        return source.note_table(ROWS)

    def slots(self, song):
        return [1, 2]

    def stage(self, chart_path):
        return dict(STAGE), synth.stage_payload(entries())

    def music_wav(self, song):
        return sine_wav(seconds=0.25)

    def cover_image(self, song):
        return Image.new("RGBA", (64, 48), (10, 120, 200, 255))


class SourceTest(unittest.TestCase):
    def test_json_extras(self):
        text = '[ // comentario\n {"a": "x, ]", "url": "http://h/p", "b": [1, 2,],},\n // fin\n]\n// cola'
        self.assertEqual(source.parse_config(text, "t"),
                         [{"a": "x, ]", "url": "http://h/p", "b": [1, 2]}])
        # Comentario después de una cadena con comilla escapada y "//" dentro.
        self.assertEqual(source.parse_config('{"q": "a\\"//b", // nota\n "r": [1,],}', "t"),
                         {"q": 'a"//b', "r": [1]})
        with self.assertRaises(UnexpectedFormat):
            source.parse_config("[1, 2", "t")

    def test_note_table(self):
        rows = [synth.note_row("a", 1, "01"), synth.note_row("a", 1, "01", speed=3),
                synth.note_row("b", 2, "0H"), dict(synth.note_row("b", 2, "0H"), des="otro texto")]
        table, conflicts = source.note_table(rows)
        self.assertEqual(table["a"]["speed"], "1")       # se conserva la primera fila
        self.assertEqual(conflicts, ["a"])                # b solo cambia en un campo que no se usa
        with self.assertRaises(UnexpectedFormat):
            source.note_table([{"uid": "x"}])
        with self.assertRaises(UnexpectedFormat):
            source.note_table({"uid": "x"})

    def test_song_lookup(self):
        src = FakeSource("nowhere")
        self.assertEqual(src.find_song("9-2").note_json, "other_map")
        self.assertEqual(src.find_song("DEMO_MAP").uid, "9-1")
        self.assertEqual(src.find_song("third_music").uid, "9-3")
        self.assertEqual(src.find_song("canción de prueba").uid, "9-1")
        with self.assertRaises(ConvertError):
            src.find_song("Otra")                          # dos canciones con ese título
        with self.assertRaises(ConvertError):
            src.find_song("no existe")
        song = src.find_song("9-1")
        self.assertEqual((song.designers[1], song.designers[2]), ("Prueba", "Otra"))
        self.assertEqual(song.levels[3], "?")
        self.assertTrue(song.chart_path(2).endswith("/demo_map2.asset"))
        with self.assertRaises(UnexpectedFormat):
            source.Song("A", {"uid": "1"})

    def test_pack_names_fit_fatx(self):
        self.assertEqual(convert.pack_stem("demo_map", 2), "demo_map2")
        long_a = convert.pack_stem("a" * 60, 1)
        long_b = convert.pack_stem("a" * 60, 2)
        odd_a = convert.pack_stem("日本_map", 1)
        odd_b = convert.pack_stem("中国_map", 1)
        for stem in (long_a, long_b, odd_a, odd_b, convert.pack_stem("Mixed Case!", 3)):
            self.assertLessEqual(len(stem + ".mpk"), 42)       # límite de FATX, literal
            self.assertRegex(stem, r"^[a-z0-9_-]+$")
        self.assertNotEqual(long_a, long_b)
        self.assertNotEqual(odd_a, odd_b)

    def test_odin_payload_checks(self):
        tree = {"serializationData": {"SerializedFormat": 0, "SerializedBytes": [1, 2, 3],
                                      "ReferencedUnityObjects": []}}
        self.assertEqual(bundles.odin_payload(tree, "x"), b"\x01\x02\x03")
        for change in ({"SerializedFormat": 1}, {"SerializedBytes": []},
                       {"ReferencedUnityObjects": [{"m_PathID": 5}]}):
            bad = {"serializationData": dict(tree["serializationData"], **change)}
            with self.assertRaises(UnexpectedFormat):
                bundles.odin_payload(bad, "x")
        with self.assertRaises(UnexpectedFormat):
            bundles.odin_payload({}, "x")


@unittest.skipUnless(Image and shutil.which("ffmpeg"), "hacen falta Pillow y ffmpeg")
class PipelineTest(unittest.TestCase):
    def test_same_input_gives_same_pack(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = FakeSource(os.path.join(tmp, "game"))
            song = src.find_song("9-1")
            first = convert.convert_song(src, song, 2, os.path.join(tmp, "a"))
            second = convert.convert_song(src, song, 2, os.path.join(tmp, "b"))
            self.assertEqual(first["pack_sha256"], second["pack_sha256"])
            self.assertEqual(first["chart_sha256"], second["chart_sha256"])
            self.assertEqual(first["pack"].name, "demo_map2.mpk")
            self.assertEqual(first["cover"], (64, 48))
            self.assertEqual(first["pack_size"] % pack.ALIGN, 0)
            data, problems = convert.verify_pack(first["pack"], convert.chart_mod.read_json(first["chart"]))
            self.assertEqual(problems, [])
            self.assertEqual(data["meta"]["title"], "Canción de prueba")
            self.assertEqual(data["meta"]["charter"], "Otra")
            self.assertEqual(data["meta"]["level"], "7")
            self.assertEqual(data["meta"]["source_id"], "9-1")
            self.assertEqual(len(data["notes"]), 13)
            # Un chart distinto no pasa la comparación.
            other = convert.chart_mod.read_json(first["chart"])
            other["notes"][0]["time_us"] -= 1
            self.assertTrue(convert.verify_pack(first["pack"], other)[1])
            only = convert.convert_song(src, song, 1, os.path.join(tmp, "c"), chart_only=True)
            self.assertNotIn("pack", only)
            self.assertEqual(sorted(os.listdir(os.path.join(tmp, "c"))), ["demo_map1.chart.json"])

    def test_cli_demo_and_verify(self):
        with tempfile.TemporaryDirectory() as tmp:
            sink = io.StringIO()
            real_stdout, real_stderr = cli.sys.stdout, cli.sys.stderr
            cli.sys.stdout = cli.sys.stderr = sink
            # La demo no debe buscar el juego real de quien ejecuta las pruebas.
            hidden = mock.patch.object(cli.locate, "find_game", side_effect=InstallNotFound("x"))
            hidden.start()
            try:
                self.assertEqual(cli.main(["demo", "--out", tmp]), 0)
                pack_path = os.path.join(tmp, "demo.mpk")
                chart_path = os.path.join(tmp, "demo.chart.json")
                self.assertEqual(cli.main(["verify", pack_path, "--chart", chart_path]), 0)
                with open(pack_path, "r+b") as handle:
                    handle.seek(pack.ALIGN + 4)
                    handle.write(b"\xff")
                self.assertEqual(cli.main(["verify", pack_path]), 2)
                self.assertEqual(cli.main(["verify", os.path.join(tmp, "nada.mpk")]), 2)
            finally:
                hidden.stop()
                cli.sys.stdout, cli.sys.stderr = real_stdout, real_stderr
            self.assertIn("resultado: correcto", sink.getvalue())
            self.assertIn("error:", sink.getvalue())


if __name__ == "__main__":
    unittest.main()
