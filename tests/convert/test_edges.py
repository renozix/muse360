"""Casos límite: rutas relativas, formas inesperadas y comprobaciones que nada más cubre.

Cada prueba fija una regla que se podría quitar del código sin que fallara el resto
de la batería. Solo datos sintéticos.
"""
import base64
import io
import json
import os
import shutil
import struct
import tempfile
import unittest
import wave
import zlib
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import _path  # noqa: F401
import synth
from test_chart import META, ROWS, STAGE, TABLE, build, entries
from test_convert import FakeSource, fake_install
from test_pack import tiny_audio
from test_rules import golden_chart, replace_section, run_cli, section, table_of
from muse_convert import bundles, catalog, chart, cli, convert, locate, media, odin, pack, source
from muse_convert import scan as scan_mod
from muse_convert.errors import ConvertError, InstallNotFound, UnexpectedFormat
from muse_convert.source import note_table


class GuardEdgeTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()
        self.game = self.base / "game"
        self.game.mkdir()
        (self.base / "other").mkdir()
        self.cwd = os.getcwd()

    def tearDown(self):
        os.chdir(self.cwd)
        self.tmp.cleanup()

    def test_dotdot_into_the_game(self):
        with self.assertRaises(ConvertError):
            convert.guard_output(self.base / "other" / ".." / "game" / "out", fake_install(self.game))

    def test_relative_target(self):
        os.chdir(self.game)
        with self.assertRaises(ConvertError):
            convert.guard_output("out", fake_install(self.game))

    def test_relative_install_root(self):
        os.chdir(self.base)
        with self.assertRaises(ConvertError):
            convert.guard_output(self.game / "out", fake_install("game"))

    def test_steamapps_in_any_case(self):
        game = self.base / "Lib" / "SteamApps" / "common" / "Juego"
        install = fake_install(game)
        self.assertEqual(install.protected_roots(), [game, self.base / "Lib" / "SteamApps"])
        with self.assertRaises(ConvertError):
            convert.guard_output(self.base / "Lib" / "SteamApps" / "x", install)


class CliEdgeTest(unittest.TestCase):
    def fake(self, game):
        os.makedirs(game, exist_ok=True)
        return SimpleNamespace(open=lambda _game: FakeSource(game))

    def test_warns_about_game_data_in_the_repository(self):
        with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as elsewhere:
            root = Path(tmp).resolve()
            fake = self.fake(os.path.join(elsewhere, "game"))
            with mock.patch.object(cli, "_repo_root", return_value=root), \
                    mock.patch.object(cli, "Source", fake):
                code, text = run_cli(["songs", "--json", str(root / "salida" / "s.json")])
                self.assertEqual(code, 0)
                self.assertIn("aviso:", text)
                self.assertNotIn("aviso:", run_cli(["songs", "--json", str(root / "local" / "s.json")])[1])
                self.assertNotIn("aviso:", run_cli(["songs", "--json",
                                                    os.path.join(elsewhere, "s.json")])[1])
                code, text = run_cli(["chart", "9-1", "--out", str(root / "packs")])
                self.assertEqual(code, 0)
                self.assertIn("aviso:", text)
                self.assertNotIn("aviso:", run_cli(["chart", "9-1", "--out",
                                                    str(root / "local" / "packs")])[1])

    def test_repo_root_needs_a_git_folder(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            fake_file = root / "tools" / "convert" / "muse_convert" / "cli.py"
            with mock.patch.object(cli, "__file__", str(fake_file)):
                self.assertIsNone(cli._repo_root())
                (root / ".git").mkdir()
                self.assertEqual(cli._repo_root(), root)

    def test_scan_exit_code_reflects_failed_charts(self):
        report = {"bundles": 1, "charts": 2, "failed": 1, "notes": 0, "events": 0, "by_type": {},
                  "dropped": {}, "errors": ["x"], "max_notes": 0, "max_last_us": 0,
                  "earliest_note_us": None, "note_rows": 0, "note_speed_conflicts": 0}
        with tempfile.TemporaryDirectory() as tmp:
            fake = self.fake(os.path.join(tmp, "game"))
            with mock.patch.object(cli, "Source", fake):
                with mock.patch.object(cli.scan_mod, "scan", return_value=dict(report)):
                    self.assertEqual(run_cli(["scan"])[0], 1)
                with mock.patch.object(cli.scan_mod, "scan", return_value=dict(report, failed=0)):
                    self.assertEqual(run_cli(["scan"])[0], 0)

    def test_demo_with_a_bad_explicit_game_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "demo")
            code, text = run_cli(["--game", os.path.join(tmp, "nada"), "demo", "--out", out])
            self.assertEqual(code, 2)
            self.assertFalse(os.path.exists(out))


class BundleEdgeTest(unittest.TestCase):
    def open_with(self, objects=None, container=None):
        if objects is None:
            objects = [SimpleNamespace(assets_file=SimpleNamespace(unity_version="2019.4.32f1"),
                                       type=SimpleNamespace(name="Otro"))]
        env = SimpleNamespace(objects=objects, container=container or {})
        stub = SimpleNamespace(load=lambda path: env)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.bundle"
            path.write_bytes(b"sintetico")
            with mock.patch.object(bundles, "_unitypy", lambda: stub):
                return bundles.Bundle(path)

    @staticmethod
    def reader(type_name, **fields):
        return SimpleNamespace(type=SimpleNamespace(name=type_name), read=lambda: SimpleNamespace(**fields))

    @staticmethod
    def broken(type_name):
        def read():
            raise RuntimeError("biblioteca rota")
        return SimpleNamespace(type=SimpleNamespace(name=type_name), read=read)

    def test_version_read_failure_is_a_format_error(self):
        with self.assertRaises(UnexpectedFormat):
            self.open_with(objects=[SimpleNamespace(type=SimpleNamespace(name="Otro"))])

    def test_text_read_failure(self):
        with self.assertRaises(UnexpectedFormat):
            self.open_with(container={"a.json": self.broken("TextAsset")}).text("a.json")

    def test_audio_read_failure(self):
        with self.assertRaises(UnexpectedFormat):
            self.open_with(container={"a.ogg": self.broken("AudioClip")}).audio_wav("a.ogg")

    def test_image_read_failure(self):
        with self.assertRaises(UnexpectedFormat):
            self.open_with(container={"a.png": self.broken("Texture2D")}).image("a.png")

    def test_index_failure(self):
        def deref():
            raise RuntimeError("puntero roto")
        with self.assertRaises(UnexpectedFormat):
            self.open_with(container={"a.asset": SimpleNamespace(deref=deref)}).typetree("a.asset")

    def test_two_objects_for_one_path(self):
        one = self.reader("TextAsset", m_Script="uno")
        two = self.reader("TextAsset", m_Script="dos")
        bundle = self.open_with(container={"Assets/A.json": one, "assets/a.json": two})
        with self.assertRaises(UnexpectedFormat):
            bundle.text("Assets/a.json")

    def test_type_must_match(self):
        sprite = self.reader("Sprite", image="sprite")
        bundle = self.open_with(container={"Assets/c.png": sprite})
        with self.assertRaises(UnexpectedFormat):
            bundle.image("Assets/c.png")

    def test_text_must_be_utf8(self):
        bundle = self.open_with(container={"a.json": self.reader("TextAsset", m_Script=b"\xff\xfe\x00"),
                                           "b.json": self.reader("TextAsset", m_Script=b"\xef\xbb\xbf[]")})
        self.assertEqual(bundle.text("b.json"), "[]")
        with self.assertRaises(UnexpectedFormat):
            bundle.text("a.json")

    def test_audio_needs_exactly_one_track(self):
        for samples in (None, {}, {"a": b"1", "b": b"2"}):
            bundle = self.open_with(container={"a.ogg": self.reader("AudioClip", samples=samples)})
            with self.assertRaises(UnexpectedFormat, msg=repr(samples)):
                bundle.audio_wav("a.ogg")
        bundle = self.open_with(container={"a.ogg": self.reader("AudioClip", samples={"a": b"RIFF"})})
        self.assertEqual(bundle.audio_wav("a.ogg"), b"RIFF")


class ChartEdgeTest(unittest.TestCase):
    def test_table_numbers_must_be_integers(self):
        for field in ("speed", "score", "pathway", "type"):
            row = synth.note_row("bad", 1, "01")
            row[field] = "1.5"
            table = note_table(list(ROWS) + [row])[0]
            with self.assertRaises(UnexpectedFormat, msg=field):
                build([synth.entry(None, 0), synth.entry("bad", "1")], table)

    def test_a_boolean_is_not_an_integer(self):
        items = [synth.entry(None, 0),
                 synth.entry("t_ground", "1", write={"id": lambda out, name: out.bool(name, True)})]
        with self.assertRaises(UnexpectedFormat):
            build(items)

    def test_bpm_boolean_is_rejected(self):
        payload = synth.stage_payload(entries())
        with self.assertRaises(UnexpectedFormat):
            chart.build_chart(dict(STAGE, bpm=True), payload, TABLE, META)

    def test_bpm_zero_is_accepted(self):
        payload = synth.stage_payload(entries())
        self.assertEqual(chart.build_chart(dict(STAGE, bpm=0), payload, TABLE, META)["meta"]["bpm"], 0.0)

    def test_stage_names_must_be_text(self):
        payload = synth.stage_payload(entries())
        for change in ({"mapName": None}, {"music": 7}):
            with self.assertRaises(UnexpectedFormat, msg=repr(change)):
                chart.build_chart(dict(STAGE, **change), payload, TABLE, META)

    def test_non_finite_seconds(self):
        for value in (float("nan"), float("inf"), "NaN"):
            with self.assertRaises(UnexpectedFormat, msg=repr(value)):
                chart.to_us(value, "x")

    def test_read_json_rejects_other_shapes(self):
        head = {"format": chart.FORMAT, "version": chart.VERSION}
        cases = {"lista": [], "número": 5,
                 "meta que no es objeto": dict(head, meta=[], notes=[], events=[]),
                 "sin eventos": dict(head, meta={}, notes=[]),
                 "otro formato completo": dict(head, format="otro", meta={}, notes=[], events=[])}
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "c.chart.json")
            for name, doc in cases.items():
                with open(path, "w", encoding="utf-8") as handle:
                    json.dump(doc, handle)
                with self.assertRaises(UnexpectedFormat, msg=name):
                    chart.read_json(path)


class PackEdgeTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "g.mpk"
        cover = {"width": 8, "height": 4, "format": "DXT5", "mips": 1, "flags": 1,
                 "data": bytes(range(32))}
        pack.write_pack(self.path, golden_chart(), tiny_audio(), cover)
        self.blob = self.path.read_bytes()

    def tearDown(self):
        self.tmp.cleanup()

    def rejected(self, blob, msg=None):
        self.path.write_bytes(bytes(blob))
        with self.assertRaises(UnexpectedFormat, msg=msg):
            pack.read_pack(self.path)

    def test_bpm_rounds_to_nearest(self):
        self.assertEqual(pack.bpm_milli(99.9996), 100000)
        self.assertEqual(pack.bpm_milli(60.6875), 60688)
        self.assertEqual(pack.bpm_milli(129.6), 129600)

    def test_bpm_range(self):
        for bpm in (-1.0, 5.0e6):
            bad = golden_chart()
            bad["meta"]["bpm"] = bpm
            with self.assertRaises(UnexpectedFormat, msg=bpm):
                pack.write_pack(self.path, bad, tiny_audio())

    def test_table_must_fit_even_when_its_crc_matches(self):
        blob = bytearray(self.blob)
        off = len(blob) - 8
        struct.pack_into(">I", blob, 12, off)
        struct.pack_into(">I", blob, 28, zlib.crc32(bytes(blob[off:])))
        self.rejected(blob)

    def test_file_shorter_than_the_header(self):
        self.rejected(b"MPK1")

    def test_missing_section(self):
        blob = bytearray(self.blob)
        struct.pack_into(">I", blob, 8, 4)
        struct.pack_into(">I", blob, 28, zlib.crc32(bytes(blob[32:32 + 32 * 4])))
        self.rejected(blob)

    def test_last_string_longer_than_meta(self):
        meta = section(self.blob, b"META")
        self.assertEqual(meta[-4:], b"\0\0\0\0")
        self.rejected(replace_section(self.blob, b"META", meta[:-4] + b"\x00\x08ab"))

    def test_note_and_event_sections_have_no_spare_bytes(self):
        for tag in (b"NOTE", b"EVNT"):
            self.rejected(replace_section(self.blob, tag, section(self.blob, tag) + bytes(4)), tag)

    def test_event_count_must_match_meta(self):
        events = section(self.blob, b"EVNT")
        self.rejected(replace_section(self.blob, b"EVNT", struct.pack(">II", 4, 16) + events[8:72]))

    def test_cover_data_must_be_complete(self):
        short = struct.pack(">HHHHII", 8, 4, 3, 1, 64, 1) + bytes(32)
        self.rejected(replace_section(self.blob, b"COVR", short))

    def test_frames_must_match_the_pcm(self):
        meta = section(self.blob, b"META")
        self.rejected(replace_section(self.blob, b"META", meta[:16] + struct.pack(">I", 999) + meta[20:]))

    def test_unaligned_section(self):
        blob = bytearray(self.blob)
        i, off, size = table_of(blob)[b"NOTE"]
        notes = bytes(blob[off:off + size])
        blob[off:off + size + 8] = bytes(8) + notes
        struct.pack_into(">Q", blob, 32 + 32 * i + 8, off + 8)
        struct.pack_into(">I", blob, 28, zlib.crc32(bytes(blob[32:32 + 32 * 5])))
        self.rejected(blob)

    def test_verify_wraps_every_shape_error(self):
        as_list = golden_chart()
        as_list["meta"] = []
        text_time = golden_chart()
        text_time["notes"][0]["time_us"] = "abc"
        for name, bad in (("nota que no es objeto", {"meta": {}, "notes": [5], "events": []}),
                          ("meta lista", as_list), ("tiempo de texto", text_time)):
            with self.assertRaises(UnexpectedFormat, msg=name):
                convert.verify_pack(self.path, bad)


class CatalogEdgeTest(unittest.TestCase):
    def doc(self):
        return synth.build_catalog({"b": "b.bundle"}, {"Assets/a.ogg": ["b"]})

    def test_key_offset_outside_the_key_data(self):
        doc = self.doc()
        raw = bytearray(base64.b64decode(doc["m_BucketDataString"]))
        for offset in (10 ** 6, -6, -9, 0, 3):
            struct.pack_into("<i", raw, 4, offset)
            doc["m_BucketDataString"] = base64.b64encode(bytes(raw)).decode("ascii")
            with self.assertRaises(UnexpectedFormat, msg=offset):
                catalog.Catalog(doc)

    def test_fields_that_are_not_base64(self):
        for bad in ("a", 5):
            doc = self.doc()
            doc["m_KeyDataString"] = bad
            with self.assertRaises(UnexpectedFormat, msg=repr(bad)):
                catalog.Catalog(doc)

    def test_catalog_json_must_be_an_object(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "catalog.json")
            with open(path, "w", encoding="utf-8") as handle:
                handle.write("null")
            with self.assertRaises(UnexpectedFormat):
                catalog.Catalog.load(path)


class SourceEdgeTest(unittest.TestCase):
    def test_speed_plus_another_field_is_an_error(self):
        base = synth.note_row("a", 1, "01")
        for other in ({"type": "2"}, {"score": "5"}):
            with self.assertRaises(UnexpectedFormat, msg=repr(other)):
                note_table([base, dict(base, speed="3", **other)])

    def test_bundle_one_level_above_the_data_folder(self):
        asset = source.MUSIC_DIR + "demo_music.ogg"
        doc = synth.build_catalog({"b": "b.bundle"}, {asset: ["b"]})
        doc["m_InternalIds"][0] = synth.RUNTIME + "\\..\\x.bundle"
        with tempfile.TemporaryDirectory() as tmp:
            src = source.Source(fake_install(tmp), catalog.Catalog(doc))
            with self.assertRaises(UnexpectedFormat):
                src.bundle_file(asset)

    def test_null_tables(self):
        with self.assertRaises(UnexpectedFormat):
            note_table(None)
        with self.assertRaises(UnexpectedFormat):
            note_table([None])
        for answers in ({"albums.json": None}, {"albums.json": [{"jsonName": "A"}], "A.json": None}):
            class Stub(source.Source):
                def config(self, name, answers=answers):
                    return answers[name]
            with self.assertRaises(UnexpectedFormat, msg=repr(answers)):
                Stub(fake_install("nowhere"), None).songs()


class ScanEdgeTest(unittest.TestCase):
    class Stub:
        paths = {"a1.asset": "uno.bundle", "x.asset": "zzz.bundle"}

        def note_table(self):
            return note_table(ROWS)

        def chart_paths(self):
            return sorted(self.paths)

        def bundle_file(self, path):
            return self.paths[path]

    class StubBundle:
        def __init__(self, path):
            if path != "uno.bundle":
                raise UnexpectedFormat("bundle ilegible")

        def typetree(self, path):
            items = {"a1.asset": entries(),
                     "a2.asset": [synth.entry(None, 0), synth.entry("t_ground", "1.5")],
                     "vacio.asset": [synth.entry(None, 0), synth.entry("scene", "6.0")]}[path]
            return dict(STAGE, serializationData={"SerializedFormat": 0,
                                                 "SerializedBytes": list(synth.stage_payload(items)),
                                                 "ReferencedUnityObjects": []})

    def test_earliest_survives_a_later_unreadable_bundle(self):
        with mock.patch.object(scan_mod.bundles, "Bundle", self.StubBundle):
            report = scan_mod.scan(self.Stub(), workers=1)
        self.assertEqual((report["bundles"], report["failed"], report["earliest_note_us"]),
                         (2, 1, -250000))

    def test_chart_without_notes_does_not_set_earliest(self):
        class NoNotes(self.Stub):
            paths = {"a2.asset": "uno.bundle", "vacio.asset": "uno.bundle"}

        with mock.patch.object(scan_mod.bundles, "Bundle", self.StubBundle):
            report = scan_mod.scan(NoNotes(), workers=1)
        self.assertEqual((report["failed"], report["earliest_note_us"]), (0, 1500000))

    def test_sixty_one_workers_are_allowed(self):
        class Empty(self.Stub):
            paths = {}

        self.assertEqual(scan_mod.MAX_WORKERS, 61)


class OdinEdgeTest(unittest.TestCase):
    def test_two_arrays_in_one_node(self):
        out = synth.OdinWriter()
        out.start_ref("l", synth.LIST_TYPE)
        for _ in range(2):
            out.start_array(0)
            out.end_array()
        out.end_node()
        with self.assertRaises(UnexpectedFormat):
            odin.parse(bytes(out.buf))


@unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg no está instalado")
class MediaEdgeTest(unittest.TestCase):
    def test_audio_without_samples(self):
        buf = io.BytesIO()
        with wave.open(buf, "wb") as out:
            out.setnchannels(2)
            out.setsampwidth(2)
            out.setframerate(48000)
            out.writeframes(b"")
        with self.assertRaises(UnexpectedFormat):
            media.audio_to_pcm(buf.getvalue())


class StrictWriterTest(unittest.TestCase):
    """El pack no convierte valores: un decimal, un texto o un booleano son errores."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "s.mpk"

    def tearDown(self):
        self.tmp.cleanup()

    def rejected(self, change, msg=None):
        bad = golden_chart()
        change(bad)
        with self.assertRaises(UnexpectedFormat, msg=msg):
            pack.write_pack(self.path, bad, tiny_audio())
        self.assertFalse(self.path.exists(), msg)

    def test_numbers_are_not_converted(self):
        for field, value in (("time_us", 1.9), ("duration_us", 7.9), ("speed", 2.5), ("value", "100"),
                             ("lane", True), ("src_type", 3.99), ("time_us", "5")):
            self.rejected(lambda c: c["notes"][1].__setitem__(field, value), "%s=%r" % (field, value))
        for field, value in (("time_us", 2.9), ("arg", -1.9), ("duration_us", "7"), ("src_type", None)):
            self.rejected(lambda c: c["events"][0].__setitem__(field, value), "%s=%r" % (field, value))
        for field, value in (("audio_offset_us", 1.5), ("difficulty_slot", "3"), ("lanes", 2.0)):
            self.rejected(lambda c: c["meta"].__setitem__(field, value), "%s=%r" % (field, value))

    def test_meta_strings_must_be_text(self):
        for field, value in (("title", None), ("artist", 5), ("level", 7.0), ("title", "\ud800")):
            self.rejected(lambda c: c["meta"].__setitem__(field, value), "%s=%r" % (field, value))

    def test_ranges_follow_the_document(self):
        for field, value in (("difficulty_slot", 6), ("lanes", 1), ("lanes", 3)):
            self.rejected(lambda c: c["meta"].__setitem__(field, value), "%s=%r" % (field, value))
        self.rejected(lambda c: c["notes"][0].__setitem__("speed", 4), "speed")

    def test_duration_goes_with_the_type(self):
        notes = golden_chart()["notes"]
        kinds = [note["type"] for note in notes]
        for name in ("TAP", "AVOID", "PICKUP"):
            self.rejected(lambda c: c["notes"][kinds.index(name)].__setitem__("duration_us", 5), name)
        self.rejected(lambda c: c["notes"][kinds.index("HOLD")].__setitem__("duration_us", 0), "HOLD")
        zero_mash = golden_chart()
        zero_mash["notes"][kinds.index("MASH")]["duration_us"] = 0
        pack.write_pack(self.path, zero_mash, tiny_audio())

    def test_great_window_contains_perfect(self):
        for key in ("great_early", "great_late"):
            self.rejected(lambda c: c["notes"][0]["windows_us"].__setitem__(key, 0), key)

    def test_audio_must_be_the_pack_format(self):
        for change in ({"sample_rate": 44100}, {"channels": 1}, {"bits": 8}):
            with self.assertRaises(UnexpectedFormat, msg=repr(change)):
                pack.write_pack(self.path, golden_chart(), dict(tiny_audio(), **change))

    def test_cover_must_match_its_size(self):
        good = {"width": 8, "height": 4, "format": "DXT5", "mips": 1, "flags": 1, "data": bytes(32)}
        pack.write_pack(self.path, golden_chart(), tiny_audio(), good)
        for change in ({"width": 6}, {"height": 6}, {"width": 1024, "data": bytes(4096)}, {"mips": 3},
                       {"data": bytes(31)}, {"data": b""}, {"format": "DXT1"}, {"flags": 2}):
            with self.assertRaises(UnexpectedFormat, msg=repr(change)):
                pack.write_pack(self.path, golden_chart(), tiny_audio(), dict(good, **change))

    def test_reader_wants_an_aligned_table(self):
        pack.write_pack(self.path, golden_chart(), tiny_audio())
        blob = bytearray(self.path.read_bytes())
        table = bytes(blob[32:32 + 32 * 5])
        blob[36:36 + len(table)] = table      # la tabla, 4 bytes más allá; el CRC sigue valiendo
        struct.pack_into(">I", blob, 12, 36)
        self.path.write_bytes(bytes(blob))
        with self.assertRaises(UnexpectedFormat):
            pack.read_pack(self.path)


class VerifyEdgeTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "v.mpk"

    def tearDown(self):
        self.tmp.cleanup()

    def test_minimal_chart_round_trips(self):
        minimal = {"meta": {"bpm": 120, "title": "Mínimo"}, "notes": [], "events": []}
        pack.write_pack(self.path, minimal, tiny_audio())
        self.assertEqual(convert.verify_pack(self.path, minimal)[1], [])
        other = {"meta": {"bpm": 120, "title": "Mínimo", "difficulty_slot": 1}, "notes": [], "events": []}
        self.assertEqual(convert.verify_pack(self.path, other)[1], ["meta.difficulty_slot distinto"])

    def test_non_integer_chart_is_not_called_correct(self):
        good = golden_chart()
        pack.write_pack(self.path, good, tiny_audio())
        drifted = golden_chart()
        drifted["notes"][0]["time_us"] += 0.9
        with self.assertRaises(UnexpectedFormat):
            convert.verify_pack(self.path, drifted)
        huge = golden_chart()
        huge["notes"][0]["time_us"] = float("inf")
        with self.assertRaises(UnexpectedFormat):
            convert.verify_pack(self.path, huge)

    def test_unknown_values_are_problems(self):
        pack.write_pack(self.path, golden_chart(), tiny_audio())
        blob = self.path.read_bytes()
        notes = bytearray(section(blob, b"NOTE"))
        notes[8 + 10] |= 0x40                    # bandera sin definir en la primera nota
        events = bytearray(section(blob, b"EVNT"))
        struct.pack_into(">H", events, 8 + 8, 9)  # clase de evento sin definir
        blob = replace_section(replace_section(blob, b"NOTE", bytes(notes)), b"EVNT", bytes(events))
        self.path.write_bytes(blob)
        problems = convert.verify_pack(self.path)[1]
        self.assertEqual(problems, ["nota 0 con banderas desconocidas", "evento 0 con clase desconocida"])


class ChartStrictnessTest(unittest.TestCase):
    def test_delay_is_required(self):
        out = synth.OdinWriter()
        out.start_ref("musicDatas", synth.LIST_TYPE)
        out.start_array(0)
        out.end_array()
        out.end_node()
        with self.assertRaises(UnexpectedFormat):
            chart.build_chart(dict(STAGE), bytes(out.buf), TABLE, META)

    def test_numbers_keep_their_kind(self):
        as_text = lambda out, name: out.text(name, "7")
        with self.assertRaises(UnexpectedFormat):
            build([synth.entry(None, 0), synth.entry("t_ground", "1", write={"id": as_text})])
        for field in ("time", "length", "dt"):
            with self.assertRaises(UnexpectedFormat, msg=field):
                build([synth.entry(None, 0), synth.entry("t_ground", "1", write={field: as_text})])
        with self.assertRaises(UnexpectedFormat):
            chart.build_chart(dict(STAGE, difficulty="2"), synth.stage_payload(entries()), TABLE, META)

    def test_flags_are_checked_on_events_too(self):
        as_int = lambda out, name: out.int(name, 1)
        for field in ("isDouble", "blood"):
            with self.assertRaises(UnexpectedFormat, msg=field):
                build([synth.entry(None, 0), synth.entry("scene", "1", write={field: as_int})])

    def test_table_windows_are_text_and_bounded(self):
        row = synth.note_row("bad", 1, "01")
        with self.assertRaises(UnexpectedFormat):
            note_table(list(ROWS) + [dict(row, left_perfect_range=0.05)])
        with self.assertRaises(UnexpectedFormat):
            chart.note_windows(dict(row, left_perfect_range=0.05))
        table = note_table(list(ROWS) + [dict(row, left_perfect_range="1e999999")])[0]
        with self.assertRaises(UnexpectedFormat) as caught:
            build([synth.entry(None, 0), synth.entry("bad", "1")], table)
        self.assertIn("bad", str(caught.exception))


class NoOrphanTest(unittest.TestCase):
    """Si el pack no se puede escribir, tampoco queda el chart."""

    def run_with(self, change, chart_only):
        class Source(FakeSource):
            def note_table(self):
                rows = [dict(row) for row in ROWS]
                for row in rows:
                    if row["uid"] == "t_ground":
                        row.update(change)
                return source.note_table(rows)

        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "out"
            src = Source(os.path.join(tmp, "game"))
            with self.assertRaises(UnexpectedFormat, msg=repr(change)):
                convert.convert_song(src, src.find_song("9-1"), 2, out, chart_only=chart_only)
            self.assertFalse(out.exists() and any(out.iterdir()), repr(change))

    def test_pack_range_failures_write_nothing(self):
        for change in ({"left_perfect_range": "0.03333"}, {"score": "70000"}, {"speed": "9"}):
            self.run_with(change, chart_only=False)
            self.run_with(change, chart_only=True)


class PathGuardEdgeTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()
        self.game = self.base / "Lib" / "steamapps" / "common" / "Juego"
        self.game.mkdir(parents=True)
        self.cwd = os.getcwd()

    def tearDown(self):
        os.chdir(self.cwd)
        self.tmp.cleanup()

    def test_relative_install_still_protects_the_library(self):
        os.chdir(self.game)
        install = fake_install(".")
        self.assertEqual(install.protected_roots(), [self.game, self.base / "Lib" / "steamapps"])
        for target in ("../../x", "../Otro/demo", "sub"):
            with self.assertRaises(ConvertError, msg=target):
                convert.guard_output(target, install)
        convert.guard_output(self.base / "fuera", install)

    @unittest.skipUnless(os.name == "nt", "prefijo de rutas largas de Windows")
    def test_long_path_prefix_does_not_skip_the_guard(self):
        install = fake_install(self.game)
        for target in (self.game / "pfx", self.base / "Lib" / "steamapps" / "common" / "Otro"):
            with self.assertRaises(ConvertError, msg=str(target)):
                convert.guard_output("\\\\?\\" + str(target), install)

    def test_library_file_with_a_block_as_path(self):
        steam = self.base / "Steam"
        (steam / "steamapps").mkdir(parents=True)
        (steam / "steamapps" / "libraryfolders.vdf").write_text(
            '"libraryfolders" { "0" { "path" { "x" "y" } } }', encoding="utf-8")
        self.assertEqual(locate.library_folders(steam), [steam])


class DemoGuardTest(unittest.TestCase):
    """La demo no necesita el juego, pero no se escribe dentro de una copia instalada."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()
        self.game = self.base / "Steam" / "steamapps" / "common" / "Juego"
        self.install = fake_install(self.game)

    def tearDown(self):
        self.tmp.cleanup()

    def run_demo(self, find, out, env=None):
        sink = io.StringIO()
        real = cli.sys.stdout, cli.sys.stderr
        cli.sys.stdout = cli.sys.stderr = sink
        try:
            with mock.patch.object(cli.locate, "find_game", find), \
                    mock.patch.dict(os.environ, env or {}, clear=False):
                return cli.main(["demo", "--out", str(out), "--no-cover"]), sink.getvalue()
        finally:
            cli.sys.stdout, cli.sys.stderr = real

    def test_bad_variable_does_not_switch_the_guard_off(self):
        def find(override=None, steam_roots=None, use_env=True):
            if use_env:
                raise InstallNotFound("variable inválida")
            return self.install

        code, text = self.run_demo(find, self.game / "demo", {locate.ENV_VAR: str(self.base / "nada")})
        self.assertEqual(code, 2)
        self.assertIn("aviso:", text)
        self.assertFalse((self.game / "demo").exists())
        code, _text = self.run_demo(find, self.base / "fuera", {locate.ENV_VAR: str(self.base / "nada")})
        self.assertEqual(code, 0)
        self.assertTrue((self.base / "fuera" / "demo.mpk").is_file())

    def test_lookup_failure_does_not_stop_the_demo(self):
        def find(override=None, steam_roots=None, use_env=True):
            raise TypeError("biblioteca ilegible")

        code, text = self.run_demo(find, self.base / "demo")
        self.assertEqual(code, 0)
        self.assertIn("aviso:", text)
        self.assertTrue((self.base / "demo" / "demo.mpk").is_file())


class ScanEdgeCasesTest(unittest.TestCase):
    def test_chart_without_a_local_bundle_is_one_failure(self):
        class Stub(ScanEdgeTest.Stub):
            paths = {"a1.asset": "uno.bundle", "lejos.asset": None}

            def bundle_file(self, path):
                if self.paths[path] is None:
                    raise UnexpectedFormat("El bundle no es un archivo local")
                return self.paths[path]

        with mock.patch.object(scan_mod.bundles, "Bundle", ScanEdgeTest.StubBundle):
            report = scan_mod.scan(Stub(), workers=1)
        self.assertEqual((report["bundles"], report["charts"], report["failed"]), (1, 2, 1))
        self.assertEqual(len(report["errors"]), 1)
        self.assertIn("lejos.asset", report["errors"][0])

    def test_memory_errors_are_not_blamed_on_the_data(self):
        class Exhausted(ScanEdgeTest.StubBundle):
            def typetree(self, path):
                raise MemoryError()

        with mock.patch.object(scan_mod.bundles, "Bundle", Exhausted):
            with self.assertRaises(MemoryError):
                scan_mod.scan(ScanEdgeTest.Stub(), workers=1)

        def load(path):
            raise MemoryError()
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.bundle"
            path.write_bytes(b"sintetico")
            with mock.patch.object(bundles, "_unitypy", lambda: SimpleNamespace(load=load)):
                with self.assertRaises(MemoryError):
                    bundles.Bundle(path)


class BundleMessagesTest(unittest.TestCase):
    def test_every_error_names_the_bundle(self):
        opener = BundleEdgeTest()
        reader = BundleEdgeTest.reader
        cases = (
            lambda: opener.open_with(objects=[SimpleNamespace(
                assets_file=SimpleNamespace(unity_version="2021.3.1f1"),
                type=SimpleNamespace(name="Otro"))]),
            lambda: opener.open_with(container={"a.json": reader("TextAsset", m_Script=b"\xff")}).text("a.json"),
            lambda: opener.open_with(container={"a.ogg": reader("AudioClip", samples={})}).audio_wav("a.ogg"),
            lambda: opener.open_with(container={"a.ogg": reader(
                "AudioClip", samples={"a": b"1", "b": b"2"})}).audio_wav("a.ogg"),
        )
        for index, case in enumerate(cases):
            with self.assertRaises(UnexpectedFormat, msg=index) as caught:
                case()
            self.assertIn("x.bundle", str(caught.exception), index)

    def test_typetree_that_is_not_an_object(self):
        reader = SimpleNamespace(type=SimpleNamespace(name="MonoBehaviour"), read_typetree=lambda: [])
        bundle = BundleEdgeTest().open_with(container={"a.asset": reader})
        with self.assertRaises(UnexpectedFormat) as caught:
            bundle.typetree("a.asset")
        self.assertIn("x.bundle", str(caught.exception))


class SourceLinkTest(unittest.TestCase):
    def test_data_folder_behind_a_link_is_accepted(self):
        asset = source.MUSIC_DIR + "demo_music.ogg"
        doc = synth.build_catalog({"b": "b.bundle"}, {asset: ["b"]})
        with tempfile.TemporaryDirectory() as tmp:
            install = fake_install(os.path.join(tmp, "game"))
            src = source.Source(install, catalog.Catalog(doc))
            # La comparación no sigue enlaces: resolver la carpeta a otro sitio no la invalida.
            with mock.patch.object(Path, "resolve", lambda self, strict=False: Path("Z:/otro") / self.name):
                found = src.bundle_file(asset)
            self.assertEqual(found.name, "b.bundle")
            self.assertIn(install.aa_dir, found.parents)


class WarningEdgeTest(unittest.TestCase):
    def test_shallow_install_of_the_converter(self):
        for fake in ("C:/tc/muse_convert/cli.py", "C:/muse_convert/cli.py"):
            with mock.patch.object(cli, "__file__", fake):
                self.assertIsNone(cli._repo_root(), fake)
                cli._warn_if_versionable(Path("C:/tc/salida.json"))

    def test_files_that_git_ignores_do_not_warn(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            sink = io.StringIO()
            real = cli.sys.stderr
            cli.sys.stderr = sink
            try:
                with mock.patch.object(cli, "_repo_root", return_value=root):
                    with mock.patch.object(cli, "_git_ignores", return_value=True):
                        cli._warn_if_versionable(root / "tools" / "a.chart.json")
                    self.assertEqual(sink.getvalue(), "")
                    with mock.patch.object(cli, "_git_ignores", return_value=False):
                        cli._warn_if_versionable(root / "tools" / "a.json")
                    self.assertIn("aviso:", sink.getvalue())
            finally:
                cli.sys.stderr = real


if __name__ == "__main__":
    unittest.main()
