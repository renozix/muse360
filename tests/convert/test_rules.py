"""Reglas del formato y de seguridad, comprobadas contra valores literales.

Los formatos se leen aquí con cadenas de `struct` escritas en la prueba, no con
las de `pack.py`, para que un cambio simultáneo en escritor y lector no pase.
Todos los datos son sintéticos.
"""
import base64
import io
import json
import os
import shutil
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import _path  # noqa: F401
import synth
from test_chart import META, ROWS, STAGE, TABLE, build, entries
from test_convert import FakeSource, fake_install
from test_media import sine_wav
from test_pack import tiny_audio
from muse_convert import bundles, catalog, chart, cli, convert, locate, media, pack, source
from muse_convert import scan as scan_mod
from muse_convert.errors import (ConvertError, InstallNotFound, MissingTool,
                                  UnexpectedFormat)
from muse_convert.source import note_table

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None

WIN = {"perfect_early": 45000, "perfect_late": 50000, "great_early": 90000, "great_late": 130000}
# (nombre, número en el pack, bandera, máscara de la bandera) según docs/PACK_FORMAT.md
TYPES = [("TAP", 1, "DOUBLE", 1), ("HOLD", 2, "BOSS", 2), ("MASH", 3, "HIDDEN", 4),
         ("AVOID", 4, "HEART", 8), ("PICKUP", 5, None, 0)]
KINDS = ["OTHER", "BOSS", "SCENE", "EFFECT", "BPM"]


def golden_chart():
    notes = []
    for index, (name, _num, flag, _bit) in enumerate(TYPES):
        notes.append({"time_us": -200 + 1000 * index,
                      "duration_us": 250000 if name in ("HOLD", "MASH") else 0,
                      "lane": index % 3, "type": name, "flags": [flag] if flag else [],
                      "windows_us": dict(WIN), "speed": 3, "src_type": 0x0102, "value": 0x0304})
    events = [{"time_us": 10 * i, "duration_us": 7, "kind": kind, "arg": -3, "src_type": 0x0506}
              for i, kind in enumerate(KINDS)]
    return {"meta": {"title": "Tí", "artist": "AB", "charter": "C", "level": "7", "source_id": "t-1",
                     "scene": "sc", "source_md5": "", "bpm": 123.456, "difficulty_slot": 3,
                     "lanes": 2, "audio_offset_us": -1500},
            "notes": notes, "events": events}


def table_of(blob):
    out = {}
    for i in range(struct.unpack_from(">I", blob, 8)[0]):
        tag, _f, off, size, _crc, _r = struct.unpack_from(">4sIQQII", blob, 32 + 32 * i)
        out[tag] = (i, off, size)
    return out


def section(blob, tag):
    _i, off, size = table_of(blob)[tag]
    return blob[off:off + size]


def replace_section(blob, tag, data):
    """Sustituye una sección pequeña en su sitio y recalcula los CRC."""
    blob = bytearray(blob)
    i, off, _size = table_of(blob)[tag]
    assert len(data) <= 2048
    blob[off:off + 2048] = data + bytes(2048 - len(data))
    struct.pack_into(">QQI", blob, 32 + 32 * i + 8, off, len(data), zlib.crc32(data))
    count = struct.unpack_from(">I", blob, 8)[0]
    struct.pack_into(">I", blob, 28, zlib.crc32(bytes(blob[32:32 + 32 * count])))
    return bytes(blob)


def spec_string(text):
    """Cadena de META según el documento: u16 de longitud, UTF-8 y relleno a 4."""
    raw = text.encode("utf-8")
    body = struct.pack(">H", len(raw)) + raw
    return body + bytes((4 - len(body) % 4) % 4)


def run_cli(argv, install=None):
    """Ejecuta la CLI sin tocar la instalación real de quien lanza las pruebas."""
    sink = io.StringIO()
    real = cli.sys.stdout, cli.sys.stderr
    cli.sys.stdout = cli.sys.stderr = sink
    found = mock.Mock(return_value=install) if install else mock.Mock(side_effect=InstallNotFound("x"))
    try:
        with mock.patch.object(cli.locate, "find_game", found):
            return cli.main(argv), sink.getvalue()
    finally:
        cli.sys.stdout, cli.sys.stderr = real


class PackLayoutTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "g.mpk"
        self.chart = golden_chart()
        cover = {"width": 8, "height": 4, "format": "DXT5", "mips": 1, "flags": 1,
                 "data": bytes(range(32))}
        pack.write_pack(self.path, self.chart, tiny_audio(), cover)
        self.blob = self.path.read_bytes()

    def tearDown(self):
        self.tmp.cleanup()

    def test_meta_bytes(self):
        meta = section(self.blob, b"META")
        self.assertEqual(struct.unpack_from(">IiIIIHHHHIIHH", meta, 0),
                         (123456, -1500, 20833, 48000, 1000, 2, 16, 3, 2, 5, 5, 7, 0))
        # "AB" ocupa justo 4 bytes con su longitud: no lleva relleno.
        want = b"".join(spec_string(s) for s in ("Tí", "AB", "C", "7", "t-1", "sc", ""))
        self.assertEqual(meta[40:], want)

    def test_note_bytes(self):
        notes = section(self.blob, b"NOTE")
        self.assertEqual(notes[:8], struct.pack(">II", 5, 24))
        for index, (name, num, _flag, bit) in enumerate(TYPES):
            want = struct.pack(">iIBBBBHHHHHH", -200 + 1000 * index,
                               250000 if name in ("HOLD", "MASH") else 0, index % 3, num, bit, 3,
                               450, 500, 900, 1300, 0x0102, 0x0304)
            self.assertEqual(notes[8 + 24 * index:32 + 24 * index], want, name)

    def test_event_bytes(self):
        events = section(self.blob, b"EVNT")
        self.assertEqual(events[:8], struct.pack(">II", 5, 16))
        for index in range(5):
            self.assertEqual(events[8 + 16 * index:24 + 16 * index],
                             struct.pack(">iIHhHH", 10 * index, 7, index, -3, 0x0506, 0))

    def test_cover_bytes(self):
        cover = section(self.blob, b"COVR")
        self.assertEqual(cover[:16], struct.pack(">HHHHII", 8, 4, 3, 1, 32, 1))
        self.assertEqual(cover[16:], bytes(range(32)))
        got = pack.read_pack(self.path)["cover"]
        self.assertEqual((got["width"], got["height"]), (8, 4))

    def test_sections_start_on_2048(self):
        table = table_of(self.blob)
        self.assertEqual([tag for tag, _v in sorted(table.items(), key=lambda kv: kv[1][0])],
                         [b"META", b"NOTE", b"EVNT", b"COVR", b"PCM0"])
        self.assertEqual(sorted(off for _i, off, _s in table.values())[:2], [2048, 4096])
        self.assertEqual(len(self.blob) % 2048, 0)
        self.assertEqual(struct.unpack_from(">Q", self.blob, 16)[0], len(self.blob))

    def test_windows_must_be_exact(self):
        for value in (45060, 45000.0, -100):
            bad = golden_chart()
            bad["notes"][0]["windows_us"]["perfect_early"] = value
            with self.assertRaises(UnexpectedFormat, msg=repr(value)):
                pack.write_pack(self.path, bad, tiny_audio())

    def test_reader_rejects_damaged_container(self):
        blob = bytearray(self.blob)
        blob[32 + 5] ^= 1                       # banderas de la primera entrada de la tabla
        self.path.write_bytes(bytes(blob))
        with self.assertRaises(UnexpectedFormat, msg="tabla"):
            pack.read_pack(self.path)
        self.path.write_bytes(self.blob + b"\0")
        with self.assertRaises(UnexpectedFormat, msg="tamaño"):
            pack.read_pack(self.path)
        blob = bytearray(self.blob)
        struct.pack_into(">H", blob, 4, 2)
        self.path.write_bytes(bytes(blob))
        with self.assertRaises(UnexpectedFormat, msg="versión mayor"):
            pack.read_pack(self.path)
        blob = bytearray(self.blob)
        struct.pack_into(">I", blob, 12, len(blob) - 8)       # tabla al final del archivo
        self.path.write_bytes(bytes(blob))
        with self.assertRaises(UnexpectedFormat, msg="tabla fuera del archivo"):
            pack.read_pack(self.path)

    def test_reader_rejects_short_sections(self):
        meta = section(self.blob, b"META")
        cases = {
            "META corta": (b"META", meta[:20]),
            "META cortada en las cadenas": (b"META", meta[:44]),
            "cadena que no es UTF-8": (b"META", meta[:40] + b"\x00\x02\xff\xfe" + meta[44:]),
            "NOTE vacía": (b"NOTE", b""),
            "EVNT vacía": (b"EVNT", b""),
            "COVR vacía": (b"COVR", b""),
        }
        for name, (tag, data) in cases.items():
            self.path.write_bytes(replace_section(self.blob, tag, data))
            with self.assertRaises(UnexpectedFormat, msg=name):
                pack.read_pack(self.path)
        code, text = run_cli(["verify", str(self.path)])
        self.assertEqual(code, 2)
        self.assertIn("error:", text)

    def test_reader_honours_record_size(self):
        notes = section(self.blob, b"NOTE")
        records = [notes[8 + 24 * i:32 + 24 * i] for i in range(5)]
        wide = struct.pack(">II", 5, 28) + b"".join(r + b"\xEE\xEE\xEE\xEE" for r in records)
        self.path.write_bytes(replace_section(self.blob, b"NOTE", wide))
        got = pack.read_pack(self.path)["notes"]
        self.assertEqual([n["time_us"] for n in got], [n["time_us"] for n in self.chart["notes"]])
        self.assertEqual([n["type"] for n in got], [t[0] for t in TYPES])
        short = struct.pack(">II", 5, 20) + b"".join(r[:20] for r in records)
        self.path.write_bytes(replace_section(self.blob, b"NOTE", short))
        with self.assertRaises(UnexpectedFormat):
            pack.read_pack(self.path)

    def test_writer_rejects_out_of_range(self):
        for key, value in (("lane", 3), ("speed", 256), ("value", 70000)):
            bad = golden_chart()
            bad["notes"][0][key] = value
            with self.assertRaises(UnexpectedFormat, msg=key):
                pack.write_pack(self.path, bad, tiny_audio())
        bad = golden_chart()
        bad["events"].reverse()
        with self.assertRaises(UnexpectedFormat):
            pack.write_pack(self.path, bad, tiny_audio())
        for bpm in (float("nan"), float("inf"), "120", True):
            bad = golden_chart()
            bad["meta"]["bpm"] = bpm
            with self.assertRaises(UnexpectedFormat, msg=repr(bpm)):
                pack.write_pack(self.path, bad, tiny_audio())

    def test_verify_reports_each_mismatch(self):
        self.assertEqual(convert.verify_pack(self.path, golden_chart())[1], [])
        for label, change in (("eventos", lambda c: c["events"][0].update(arg=5)),
                              ("meta", lambda c: c["meta"].update(title="Otro")),
                              ("bpm", lambda c: c["meta"].update(bpm=99.0)),
                              ("ranura", lambda c: c["meta"].update(difficulty_slot=1))):
            other = golden_chart()
            change(other)
            self.assertTrue(convert.verify_pack(self.path, other)[1], label)

    def test_reader_rejects_unordered_records(self):
        # El runtime no carga un pack desordenado, así que el lector tampoco lo da por leído.
        notes = section(self.blob, b"NOTE")
        swapped = notes[:8] + notes[32:56] + notes[8:32] + notes[56:]
        self.path.write_bytes(replace_section(self.blob, b"NOTE", swapped))
        with self.assertRaisesRegex(UnexpectedFormat, "nota 1"):
            convert.verify_pack(self.path)
        events = section(self.blob, b"EVNT")
        swapped = events[:8] + events[24:40] + events[8:24] + events[40:]
        self.path.write_bytes(replace_section(self.blob, b"EVNT", swapped))
        with self.assertRaisesRegex(UnexpectedFormat, "evento 1"):
            convert.verify_pack(self.path)

    def test_verify_accepts_bpm_on_a_rounding_edge(self):
        # 100,0625 × 1000 acaba en ,5: el pack guarda 100062 y debe darse por bueno.
        for bpm in (100.0625, 99.3125, 60.6875, 120.0):
            data = golden_chart()
            data["meta"]["bpm"] = bpm
            pack.write_pack(self.path, data, tiny_audio())
            self.assertEqual(convert.verify_pack(self.path, data)[1], [], bpm)
        self.assertEqual(pack.bpm_milli(100.0625), 100062)

    def test_verify_rejects_incomplete_chart(self):
        with self.assertRaises(UnexpectedFormat):
            convert.verify_pack(self.path, {"meta": {}, "notes": [{}], "events": []})


def assemble(sections):
    """Pack escrito a mano según docs/PACK_FORMAT.md, sin el escritor: lista de (etiqueta, datos)."""
    table_size = 32 + 32 * len(sections)
    offset = table_size + (-table_size) % 2048
    entries, body = [], []
    for tag, data in sections:
        entries.append(struct.pack(">4sIQQII", tag, 0, offset, len(data), zlib.crc32(data), 0))
        body.append(data + bytes((-len(data)) % 2048))
        offset += len(body[-1])
    table = b"".join(entries)
    head = struct.pack(">4sHHIIQII", b"MPK1", 1, 0, len(sections), 32, offset, 0, zlib.crc32(table))
    return head + table + bytes((-table_size) % 2048) + b"".join(body)


def sections_of(blob):
    """Secciones de un pack en el orden de su tabla: lista de [etiqueta, datos]."""
    table = table_of(blob)
    return [[tag, section(blob, tag)] for tag in sorted(table, key=lambda t: table[t][0])]


def patched(data, fmt, at, *values):
    out = bytearray(data)
    struct.pack_into(fmt, out, at, *values)
    return bytes(out)


END_MAX = 2139000000      # último final de nota que admite el formato
LEAD_MAX = 600000000      # desfase y antelación máximos


class ValidityRulesTest(unittest.TestCase):
    """Qué es un pack válido: el escritor no lo produce y el lector no lo acepta si no lo es.

    Los límites están escritos como literales de docs/PACK_FORMAT.md. El cargador del
    runtime prueba los mismos casos en tests/runtime/test_pack.cpp.
    """

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "v.mpk"
        cover = {"width": 8, "height": 4, "format": "DXT5", "mips": 1, "flags": 1,
                 "data": bytes(range(32))}
        pack.write_pack(self.path, golden_chart(), tiny_audio(), cover)
        self.blob = self.path.read_bytes()
        self.path.unlink()

    def tearDown(self):
        self.tmp.cleanup()

    def read(self, blob):
        self.path.write_bytes(bytes(blob))
        return pack.read_pack(self.path)

    def rejected(self, blob, msg=None, regex=""):
        self.path.write_bytes(bytes(blob))
        with self.assertRaisesRegex(UnexpectedFormat, regex, msg=msg):
            pack.read_pack(self.path)
        # verify tampoco lo da por bueno: termina con error, no con "correcto".
        code, text = run_cli(["verify", str(self.path)])
        self.assertEqual(code, 2, msg)
        self.assertNotIn("correcto", text, msg)

    def with_section(self, tag, data):
        return replace_section(self.blob, tag, data)

    def not_written(self, change, msg=None):
        bad = golden_chart()
        change(bad)
        with self.assertRaises(UnexpectedFormat, msg=msg):
            pack.check_chart(bad)
        with self.assertRaises(UnexpectedFormat, msg=msg):
            pack.write_pack(self.path, bad, tiny_audio())
        self.assertFalse(self.path.exists(), msg)

    def written(self, change, msg=None):
        good = golden_chart()
        change(good)
        pack.check_chart(good)
        pack.write_pack(self.path, good, tiny_audio())
        self.assertEqual(convert.verify_pack(self.path, good)[1], [], msg)
        self.path.unlink()

    # ---- tiempos de las notas -------------------------------------------------

    def test_writer_rejects_notes_the_game_cannot_time(self):
        # golden_chart: TAP, HOLD, MASH, AVOID y PICKUP desde -200 µs; audio_offset_us -1500.
        self.not_written(lambda c: c["notes"][4].update(time_us=2**31 - 1), "último microsegundo")
        self.not_written(lambda c: c["notes"][4].update(time_us=END_MAX + 1), "un microsegundo tarde")
        self.written(lambda c: c["notes"][4].update(time_us=END_MAX), "límite exacto")
        self.not_written(lambda c: c["notes"][1].update(duration_us=0xFFFFFFFF), "HOLD sin fin")
        self.not_written(lambda c: c["notes"][2].update(duration_us=END_MAX - 1799), "MASH que se pasa")
        self.written(lambda c: c["notes"][2].update(duration_us=END_MAX - 1800), "MASH hasta el límite")
        self.not_written(lambda c: c["notes"][0].update(time_us=-2**31), "mínimo de i32")
        self.not_written(lambda c: c["notes"][0].update(time_us=-LEAD_MAX + 1499), "antes del silencio")
        self.written(lambda c: c["notes"][0].update(time_us=-LEAD_MAX + 1500), "límite con el desfase")

    def test_reader_rejects_notes_the_game_cannot_time(self):
        notes = section(self.blob, b"NOTE")
        last, hold, first = 8 + 24 * 4, 8 + 24 * 1, 8
        self.read(self.with_section(b"NOTE", patched(notes, ">i", last, END_MAX)))
        self.read(self.with_section(b"NOTE", patched(notes, ">i", first, -LEAD_MAX + 1500)))
        for label, data in (
                ("último microsegundo", patched(notes, ">i", last, 2**31 - 1)),
                ("un microsegundo tarde", patched(notes, ">i", last, END_MAX + 1)),
                ("HOLD sin fin", patched(notes, ">I", hold + 4, 0xFFFFFFFF)),
                ("mínimo de i32", patched(notes, ">i", first, -2**31)),
                ("antes del silencio", patched(notes, ">i", first, -LEAD_MAX + 1499))):
            self.rejected(self.with_section(b"NOTE", data), label, "nota")

    # ---- META -----------------------------------------------------------------

    def test_writer_bounds_the_audio_offset(self):
        self.not_written(lambda c: c["meta"].update(audio_offset_us=-2**31), "mínimo de i32")
        self.not_written(lambda c: c["meta"].update(audio_offset_us=LEAD_MAX + 1), "600 s y pico")
        self.not_written(lambda c: c["meta"].update(audio_offset_us=-LEAD_MAX - 1), "-600 s y pico")
        self.written(lambda c: c["meta"].update(audio_offset_us=LEAD_MAX), "600 s")
        # Con el desfase mínimo ninguna nota puede ir antes del tiempo 0.
        self.not_written(lambda c: c["meta"].update(audio_offset_us=-LEAD_MAX), "notas en -200 µs")
        self.written(lambda c: (c["meta"].update(audio_offset_us=-LEAD_MAX),
                                [n.update(time_us=n["time_us"] + 200) for n in c["notes"]]), "-600 s")

    def test_reader_rejects_meta_that_contradicts_the_audio(self):
        meta = section(self.blob, b"META")
        self.assertEqual(struct.unpack_from(">iI", meta, 4), (-1500, 20833))   # 1000 frames
        for label, data in (
                ("duración de más", patched(meta, ">I", 8, 20834)),
                ("duración de menos", patched(meta, ">I", 8, 20832)),
                ("duración máxima", patched(meta, ">I", 8, 0xFFFFFFFF)),
                ("desfase mínimo de i32", patched(meta, ">i", 4, -2**31)),
                ("desfase de más de 600 s", patched(meta, ">i", 4, LEAD_MAX + 1)),
                ("desfase de menos de -600 s", patched(meta, ">i", 4, -LEAD_MAX - 1))):
            self.rejected(self.with_section(b"META", data), label, "META")
        self.read(self.with_section(b"META", patched(meta, ">i", 4, LEAD_MAX)))

    def test_reader_rejects_audio_the_runtime_does_not_play(self):
        parts = sections_of(self.blob)
        meta, pcm = parts[0][1], parts[4][1]
        self.assertEqual((parts[0][0], parts[4][0], len(pcm)), (b"META", b"PCM0", 4000))
        # Cada caso es coherente en todo lo demás: duración y tamaño del audio cuadran.
        cases = {
            "44 100 Hz": (patched(meta, ">II", 8, 22675, 44100), pcm),
            "un canal": (patched(meta, ">H", 20, 1), pcm[:2000]),
            "8 bits": (patched(meta, ">H", 22, 8), pcm[:2000]),
            "tres carriles": (patched(meta, ">H", 26, 3), pcm),
            "un carril": (patched(meta, ">H", 26, 1), pcm),
        }
        for label, (new_meta, new_pcm) in cases.items():
            parts[0][1], parts[4][1] = new_meta, new_pcm
            self.rejected(assemble(parts), label, "META")

    # ---- portada y carriles -----------------------------------------------------

    def test_reader_rejects_covers_the_runtime_does_not_load(self):
        cover = section(self.blob, b"COVR")
        self.assertEqual(struct.unpack_from(">HHHHII", cover, 0), (8, 4, 3, 1, 32, 1))
        cases = {
            "1032 de ancho": patched(cover, ">H", 0, 1032),
            "ancho que no es múltiplo de 4": patched(cover, ">H", 0, 6),
            "alto 0": patched(cover, ">H", 2, 0),
            "formato 2": patched(cover, ">H", 4, 2),
            "formato 0 con datos": patched(cover, ">H", 4, 0),
            "dos mipmaps": patched(cover, ">H", 6, 2),
            "sin mipmaps": patched(cover, ">H", 6, 0),
            "tamaño de DXT1 en una DXT5": patched(cover, ">I", 8, 16),
            "516 de lado": struct.pack(">HHHHII", 516, 4, 3, 1, 2064, 0) + bytes(2032),
        }
        for label, data in cases.items():
            self.rejected(self.with_section(b"COVR", data), label, "[Pp]ortada")
        # 512 es el lado mayor que vale; sin datos no hay portada y lo demás no se mira.
        self.read(self.with_section(b"COVR", struct.pack(">HHHHII", 512, 4, 1, 1, 1024, 0) + bytes(1024)))
        self.assertIsNone(self.read(self.with_section(b"COVR", struct.pack(">HHHHII", 9, 9, 9, 9, 0, 9)))["cover"])

    def test_unknown_lane_and_cover_flags_are_problems(self):
        notes = patched(section(self.blob, b"NOTE"), ">B", 8 + 8, 3)        # carril 3 en la nota 0
        cover = patched(section(self.blob, b"COVR"), ">I", 12, 3)           # bit 1 de las banderas
        blob = replace_section(replace_section(self.blob, b"NOTE", notes), b"COVR", cover)
        self.assertEqual(self.read(blob)["notes"][0]["lane"], 3)
        self.assertEqual(convert.verify_pack(self.path)[1],
                         ["nota 0 con carril desconocido", "portada con banderas desconocidas"])
        code, text = run_cli(["verify", str(self.path)])
        self.assertEqual(code, 1)
        self.assertIn("con problemas", text)

    # ---- secciones desconocidas y límites ---------------------------------------

    def test_unknown_sections(self):
        parts = sections_of(self.blob) + [[b"ZZZZ", bytes(range(100))]]
        blob = assemble(parts)
        self.assertEqual(len(self.read(blob)["notes"]), 5)
        self.assertEqual(convert.verify_pack(self.path)[1], [])
        # Una etiqueta no se repite, tampoco las desconocidas.
        self.rejected(assemble(parts + [[b"ZZZZ", b""]]), "repetida", "repetida")
        # Dañada: no impide leer el pack (el runtime no la lee), pero verify la señala.
        damaged = bytearray(blob)
        damaged[table_of(blob)[b"ZZZZ"][1]] ^= 0xFF
        self.assertEqual(len(self.read(damaged)["notes"]), 5)
        self.assertEqual(convert.verify_pack(self.path)[1], ["sección desconocida b'ZZZZ' dañada (CRC)"])
        self.assertEqual(run_cli(["verify", str(self.path)])[0], 1)
        # Sin alinear o fuera del archivo sí se rechaza, se use o no.
        i, off, _size = table_of(blob)[b"ZZZZ"]
        for label, entry in (("sin alinear", (off + 8, 50)), ("fuera del archivo", (off, 4096))):
            moved = bytearray(blob)
            struct.pack_into(">QQ", moved, 32 + 32 * i + 8, *entry)
            struct.pack_into(">I", moved, 28, zlib.crc32(bytes(moved[32:32 + 32 * 6])))
            self.rejected(moved, label, "ZZZZ")

    def test_table_holds_at_most_64_sections(self):
        parts = sections_of(self.blob) + [[b"U%03d" % i, b""] for i in range(5, 64)]
        self.assertEqual(len(parts), 64)
        self.assertEqual(len(self.read(assemble(parts))["notes"]), 5)
        self.rejected(assemble(parts + [[b"U064", b""]]), "65 secciones", "64")

    def test_small_sections_hold_at_most_16_mib(self):
        self.assertEqual((pack.MAX_NOTES, pack.MAX_EVENTS), (699050, 1048575))
        for index, tag in ((1, b"NOTE"), (2, b"EVNT"), (3, b"COVR"), (0, b"META")):
            parts = sections_of(self.blob)
            parts[index][1] = bytes(16 * 1024 * 1024)
            self.path.write_bytes(assemble(parts))
            pack.read_sections(self.path)                       # el contenedor vale; el contenido es otra cosa
            parts[index][1] = bytes(16 * 1024 * 1024 + 1)
            self.path.write_bytes(assemble(parts))
            with self.assertRaisesRegex(UnexpectedFormat, "16 MiB", msg=tag):
                pack.read_sections(self.path)
        self.path.unlink()
        # El escritor lo ve antes de construir nada: una nota más de las que caben.
        note = golden_chart()["notes"][0]
        self.not_written(lambda c: c.update(notes=[note] * 699051), "notas")
        event = golden_chart()["events"][0]
        self.not_written(lambda c: c.update(events=[event] * 1048576), "eventos")

    def test_file_holds_less_than_2_gib(self):
        self.assertEqual(pack.FILE_MAX, 2147483647)                 # 2 GiB menos un byte, literal
        # El lector mide el archivo antes de leerlo. Aquí no se escribe uno de 2 GiB: se
        # sustituye la medida y el resto del lector trabaja con el archivo pequeño.
        self.path.write_bytes(self.blob)
        with open(self.path, "rb") as handle:
            self.assertEqual(pack._file_size(handle), len(self.blob))
        with mock.patch.object(pack, "_file_size", return_value=2147483647):
            self.assertEqual(len(self.read(self.blob)["notes"]), 5)
        for size in (2147483648, 2**32, 2**32 + len(self.blob), 2**64 - 1):
            with mock.patch.object(pack, "_file_size", return_value=size):
                self.rejected(self.blob, size, "2 GiB")
                with self.assertRaisesRegex(UnexpectedFormat, "2 GiB"):
                    pack.read_sections(self.path)
        # Un archivo mayor se rechaza por su tamaño, sin cargarlo en memoria.
        opened = mock.mock_open(read_data=self.blob)
        with mock.patch.object(pack, "open", opened, create=True), \
                mock.patch.object(pack, "_file_size", return_value=2147483648):
            with self.assertRaisesRegex(UnexpectedFormat, "2 GiB"):
                pack.read_sections(self.path)
        opened.assert_called_once()
        opened.return_value.read.assert_not_called()
        # Una sección desconocida cabe en el archivo, como todas: no hay otro tope para ella.
        parts = sections_of(self.blob) + [[b"BIGG", bytes(17 * 1024 * 1024)]]
        self.assertEqual(len(self.read(assemble(parts))["notes"]), 5)

    def test_writer_refuses_a_file_of_2_gib(self):
        # El tamaño del archivo sale de los tamaños de las secciones, antes de escribir nada:
        # un bloque de 2048 para cabecera y tabla y cada sección rellenada a 2048.
        offsets, total = pack.layout([40, 8, 8, 16, 2147471360])
        self.assertEqual((offsets, total), ([2048, 4096, 6144, 8192, 10240], 2147481600))
        with self.assertRaisesRegex(UnexpectedFormat, "2 GiB"):
            pack.layout([40, 8, 8, 16, 2147471361])                 # un byte más: 2 GiB justos
        with self.assertRaisesRegex(UnexpectedFormat, "2 GiB"):
            pack.layout([40, 8, 8, 16, 2**32])
        # El escritor pasa por esa cuenta y no llega a crear el archivo.
        size = pack.write_pack(self.path, golden_chart(), tiny_audio())
        self.path.unlink()
        with mock.patch.object(pack, "FILE_MAX", size - 1):
            with self.assertRaisesRegex(UnexpectedFormat, "2 GiB"):
                pack.write_pack(self.path, golden_chart(), tiny_audio())
        self.assertFalse(self.path.exists())
        with mock.patch.object(pack, "FILE_MAX", size):
            self.assertEqual(pack.write_pack(self.path, golden_chart(), tiny_audio()), size)

    def test_audio_lasts_what_meta_duration_can_say(self):
        # La duración es un u32 en microsegundos: 206 158 430 frames (71 min 34 s) son lo
        # más que cabe. Las notas acaban antes, en END_MAX (35 min 39 s).
        audio = dict(tiny_audio(), frames=206158430)                # build_meta no mira los datos
        meta = pack.build_meta(golden_chart(), audio)
        self.assertEqual(struct.unpack_from(">I", meta, 8), (4294967291,))
        with self.assertRaisesRegex(UnexpectedFormat, "duración"):
            pack.build_meta(golden_chart(), dict(audio, frames=206158431))
        # Audio de 36 minutos: pasa del último tiempo de canción (35 min 47 s) y vale.
        meta = pack.build_meta(golden_chart(), dict(audio, frames=103680000))
        self.assertEqual(struct.unpack_from(">I", meta, 8), (2160000000,))
        # El lector: un frame más no tiene duración que lo diga, ni entera ni recortada a u32.
        small = section(self.blob, b"META")
        for duration in (4294967295, 16):
            data = patched(patched(small, ">I", 16, 206158431), ">I", 8, duration)
            self.rejected(self.with_section(b"META", data), duration, "META")


class ChartRulesTest(unittest.TestCase):
    def table(self, *rows):
        return note_table(list(ROWS) + list(rows))[0]

    def test_any_lane_codes_are_exactly_four(self):
        codes = ["10", "11", "12", "13", "14", "15", "16", "17", "18", "0G", "1G"]
        rows = [synth.note_row("c" + code, 5 if code in ("11", "12") else 8 if code in ("16", "17") else 1,
                               code, pathway=1) for code in codes]
        items = [synth.entry(None, 0)] + [synth.entry("c" + code, str(i + 1), length="0.5")
                                           for i, code in enumerate(codes)]
        notes = build(items, self.table(*rows))["notes"]
        lanes = {n["source"]["uid"][1:]: n["lane"] for n in notes}
        self.assertEqual({code for code, lane in lanes.items() if lane == 2}, {"11", "12", "16", "17"})
        self.assertEqual({lane for code, lane in lanes.items()
                          if code not in ("11", "12", "16", "17")}, {1})

    def test_effect_type_bounds(self):
        rows = [synth.note_row("fx%d" % t, t, "1J") for t in (10, 54, 55)]
        table = self.table(*rows)
        result = build([synth.entry(None, 0), synth.entry("fx10", "1"), synth.entry("fx54", "2")], table)
        self.assertEqual([(e["kind"], e["arg"]) for e in result["events"]],
                         [("EFFECT", 10), ("EFFECT", 54)])
        with self.assertRaises(UnexpectedFormat):
            build([synth.entry(None, 0), synth.entry("fx55", "1")], table)

    def test_duration_only_on_hold_and_mash(self):
        result = build([synth.entry(None, 0), synth.entry("t_ground", "1", length="0.2"),
                        synth.entry("avoid", "2", length="0.2"), synth.entry("pickup", "3", length="0.2")])
        self.assertEqual([n["duration_us"] for n in result["notes"]], [0, 0, 0])

    def test_order_is_time_lane_id(self):
        result = build()
        keys = [(n["time_us"], n["lane"], n["source"]["id"]) for n in result["notes"]]
        self.assertEqual(keys, sorted(keys))
        at_two = [n["source"]["uid"] for n in result["notes"] if n["time_us"] == 2000000]
        self.assertEqual(at_two, ["t_ground", "t_air"])
        self.assertEqual(result["stats"]["first_us"], -250000)

    def test_events_are_sorted(self):
        result = build([synth.entry(None, 0), synth.entry("effect", "6.5"), synth.entry("scene", "6.0"),
                        synth.entry("boss_event", "6.0")])
        self.assertEqual([(e["time_us"], e["source"]["id"]) for e in result["events"]],
                         [(6000000, 2), (6000000, 3), (6500000, 1)])
        self.assertEqual(result["events"][0]["src_type"], int("1O", 36))
        self.assertEqual([(e["kind"], e["arg"]) for e in result["events"]],
                         [("SCENE", 9), ("BOSS", 0), ("EFFECT", 12)])

    def test_empty_boss_action_is_not_boss(self):
        table = self.table(synth.note_row("plain", 1, "01", boss=""))
        result = build([synth.entry(None, 0), synth.entry("plain", "1")], table)
        self.assertEqual(result["notes"][0]["flags"], [])

    def test_long_press_end_alone_is_a_tick(self):
        result = build([synth.entry(None, 0), synth.entry("hold", "1", length="0.3"),
                        synth.entry("hold", "1.3", length="0.3", end=True)])
        self.assertEqual(len(result["notes"]), 1)
        self.assertEqual(result["source"]["dropped"]["hold_ticks"], 1)

    def test_wrong_value_types_are_rejected(self):
        def as_node(out, name):
            out.start_struct(name, None)
            out.end_node()

        cases = {
            "note_uid como nodo": {"note_uid": as_node},
            "id como real infinito": {"id": lambda out, name: out.fixed(0x21, "<d", name, float("inf"))},
            "id como real": {"id": lambda out, name: out.fixed(0x21, "<d", name, 3.0)},
            "blood como entero": {"blood": lambda out, name: out.int(name, 1)},
            "isDouble como texto": {"isDouble": lambda out, name: out.text(name, "si")},
        }
        for name, write in cases.items():
            items = [synth.entry(None, 0), synth.entry("t_ground", "1", write=write)]
            with self.assertRaises(UnexpectedFormat, msg=name):
                build(items)

    def test_stage_fields_are_required_and_typed(self):
        payload = synth.stage_payload(entries())
        for field in ("mapName", "music", "scene", "difficulty", "md5", "bpm"):
            stage = dict(STAGE)
            del stage[field]
            with self.assertRaises(UnexpectedFormat, msg=field):
                chart.build_chart(stage, payload, TABLE, META)
        for change in ({"bpm": "abc"}, {"bpm": float("nan")}, {"bpm": [174]}, {"bpm": -1.0},
                       {"difficulty": "2.5"}, {"difficulty": 2.0}, {"scene": None}, {"md5": 5}):
            with self.assertRaises(UnexpectedFormat, msg=repr(change)):
                chart.build_chart(dict(STAGE, **change), payload, TABLE, META)
        with self.assertRaises(UnexpectedFormat):
            chart.build_chart({}, payload, TABLE, {})

    def test_read_json_checks_the_shape(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "c.chart.json")
            head = {"format": chart.FORMAT, "version": chart.VERSION}
            cases = {"otra versión": dict(head, version=2, meta={}, notes=[], events=[]),
                     "sin notas": dict(head, meta={}, events=[]),
                     "notas que no son lista": dict(head, meta={}, notes={}, events=[]),
                     "otro formato": {"format": "otro", "version": 1}}
            for name, doc in cases.items():
                with open(path, "w", encoding="utf-8") as handle:
                    json.dump(doc, handle)
                with self.assertRaises(UnexpectedFormat, msg=name):
                    chart.read_json(path)
            for raw in (b"{ esto no es json", b"\xff\xfe\x00"):
                with open(path, "wb") as handle:
                    handle.write(raw)
                with self.assertRaises(UnexpectedFormat):
                    chart.read_json(path)
            with open(path, "w", encoding="utf-8") as handle:
                json.dump(dict(head, meta={}, notes=[], events=[]), handle)
            self.assertEqual(chart.read_json(path)["notes"], [])

    def test_json_keys_are_sorted(self):
        text = chart.dumps({"b": 1, "a": {"d": 1, "c": 2}})
        self.assertLess(text.index('"a"'), text.index('"b"'))
        self.assertLess(text.index('"c"'), text.index('"d"'))
        self.assertTrue(text.endswith("\n"))


class RecordingSource(FakeSource):
    def __init__(self, root):
        super().__init__(root)
        self.asked = []

    def stage(self, chart_path):
        self.asked.append(chart_path)
        return super().stage(chart_path)


class ConvertRulesTest(unittest.TestCase):
    """No necesitan ffmpeg ni Pillow: solo escriben el chart."""

    def test_output_cannot_be_inside_the_install(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = os.path.join(tmp, "game")
            os.mkdir(game)
            src = FakeSource(game)
            song = src.find_song("9-1")
            for out in (game, os.path.join(game, "out"), os.path.join(game.upper(), "Sub", "..", "x")):
                with self.assertRaises(ConvertError, msg=out):
                    convert.convert_song(src, song, 2, out, chart_only=True)
            self.assertEqual(os.listdir(game), [])

    def test_output_cannot_be_inside_the_steam_library(self):
        with tempfile.TemporaryDirectory() as tmp:
            library = Path(tmp) / "Lib" / "steamapps"
            game = library / "common" / "Juego"
            game.mkdir(parents=True)
            src = FakeSource(game)
            song = src.find_song("9-1")
            for out in (library, library / "common" / "Otro", library / "x" / "y"):
                with self.assertRaises(ConvertError, msg=str(out)):
                    convert.convert_song(src, song, 2, out, chart_only=True)
            self.assertEqual(os.listdir(library), ["common"])
            self.assertEqual(os.listdir(library / "common"), ["Juego"])
            # Fuera de steamapps sí se puede, aunque sea la misma unidad.
            convert.convert_song(src, song, 2, Path(tmp) / "Lib" / "salida", chart_only=True)

    def test_requested_slot_reaches_the_chart(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = RecordingSource(os.path.join(tmp, "game"))
            result = convert.convert_song(src, src.find_song("9-1"), 2, os.path.join(tmp, "o"),
                                          chart_only=True)
            self.assertEqual(src.asked, [source.STAGE_DIR + "demo_map2.asset"])
            self.assertEqual(result["meta"]["difficulty_slot"], 2)
            self.assertEqual(result["meta"]["artist"], "Nadie")
            with self.assertRaises(ConvertError):
                convert.convert_song(src, src.find_song("9-1"), 5, os.path.join(tmp, "o"),
                                     chart_only=True)

    def test_failed_conversion_leaves_no_chart_behind(self):
        class NoMusic(FakeSource):
            def music_wav(self, song):
                raise UnexpectedFormat("sin audio")

        with tempfile.TemporaryDirectory() as tmp:
            src = NoMusic(os.path.join(tmp, "game"))
            out = os.path.join(tmp, "o")
            with self.assertRaises(UnexpectedFormat):
                convert.convert_song(src, src.find_song("9-1"), 2, out)
            self.assertFalse(os.path.exists(out))

    def test_fatx_limit_is_42(self):
        for name in ("a" * 60, "b" * 41, "c" * 38, "d" * 37):
            self.assertLessEqual(len(convert.pack_stem(name, 1) + ".mpk"), 42, name)


class SourceRulesTest(unittest.TestCase):
    def make(self, assets, root="nowhere", patch=None):
        doc = synth.build_catalog({"b": "b.bundle"}, {path: ["b"] for path in assets})
        if patch:
            patch(doc)
        return source.Source(fake_install(root), catalog.Catalog(doc))

    def test_asset_by_stem_respects_directory(self):
        src = self.make([source.MUSIC_DIR + "demo_music.ogg", source.COVER_DIR + "demo_music.png",
                         source.COVER_DIR + "twin.png", source.COVER_DIR + "twin.jpg"])
        self.assertEqual(src.asset_by_stem(source.MUSIC_DIR, "DEMO_MUSIC"),
                         source.MUSIC_DIR + "demo_music.ogg")
        self.assertEqual(src.asset_by_stem(source.COVER_DIR, "demo_music"),
                         source.COVER_DIR + "demo_music.png")
        with self.assertRaises(UnexpectedFormat):
            src.asset_by_stem(source.COVER_DIR, "twin")
        with self.assertRaises(UnexpectedFormat):
            src.asset_by_stem(source.MUSIC_DIR, "twin")

    def test_slots_come_from_the_catalog(self):
        src = self.make([source.STAGE_DIR + "demo_map1.asset", source.STAGE_DIR + "demo_map5.asset",
                         source.MUSIC_DIR + "demo_map3.asset"])
        song = FakeSource("nowhere").find_song("9-1")
        self.assertEqual(src.slots(song), [1, 5])
        self.assertEqual(src.chart_paths(), [source.STAGE_DIR + "demo_map1.asset",
                                             source.STAGE_DIR + "demo_map5.asset"])

    def test_bundle_file_stays_inside_the_data_folder(self):
        asset = source.MUSIC_DIR + "demo_music.ogg"
        with tempfile.TemporaryDirectory() as tmp:
            good = self.make([asset], tmp)
            self.assertEqual(good.bundle_file(asset),
                             good.install.aa_dir / "StandaloneWindows64" / "b.bundle")
            for bad_id in ("http://cdn.example/x.bundle", synth.RUNTIME + "\\..\\..\\..\\x.bundle"):
                def patch(doc, bad_id=bad_id):
                    doc["m_InternalIds"][0] = bad_id
                with self.assertRaises(UnexpectedFormat, msg=bad_id):
                    self.make([asset], tmp, patch).bundle_file(asset)

    def test_songs_reads_each_album(self):
        asked = []

        class Stub(source.Source):
            def config(self, name):
                asked.append(name)
                if name == "albums.json":
                    return [{"jsonName": ""}, {"jsonName": "ALBUM1"}]
                return [dict(uid="1-0", name="n", author="a", music="m", cover="c", noteJson="j",
                             scene="s")]

        songs = Stub(fake_install("nowhere"), None).songs()
        self.assertEqual(asked, ["albums.json", "ALBUM1.json"])
        self.assertEqual([(s.album, s.uid) for s in songs], [("ALBUM1", "1-0")])

    def test_song_rows_must_be_text(self):
        good = dict(uid="1-0", name="n", author="a", music="m", cover="c", noteJson="j", scene="s")
        self.assertEqual(source.Song("A", dict(good, bpm=150)).bpm_text, "150")
        for bad in (dict(good, noteJson=7), dict(good, name=None), "fila", None):
            with self.assertRaises(UnexpectedFormat, msg=repr(bad)):
                source.Song("A", bad)

    def test_lookup_prefers_uid(self):
        src = FakeSource("nowhere")
        src._songs.append(source.Song("ALBUM3", dict(uid="9-9", name="9-1", author="x", music="m9",
                                                     cover="c", noteJson="n9", scene="s")))
        self.assertEqual(src.find_song("9-1").note_json, "demo_map")

    def test_repeated_uid_may_only_differ_in_speed(self):
        base = synth.note_row("a", 1, "01")
        table, conflicts = note_table([base, dict(base, speed="3"), dict(base, des="otro")])
        self.assertEqual((table["a"]["speed"], conflicts), ("1", ["a"]))
        for field, value in (("type", "2"), ("pathway", "1"), ("score", "5"), ("ibms_id", "0E"),
                             ("boss_action", "x"), ("left_perfect_range", "0.01")):
            with self.assertRaises(UnexpectedFormat, msg=field):
                note_table([base, dict(base, **{field: value})])
        with self.assertRaises(UnexpectedFormat):
            note_table([dict(base, speed=1)])        # los campos de la tabla son texto
        with self.assertRaises(UnexpectedFormat):
            note_table(["fila"])


class CatalogRulesTest(unittest.TestCase):
    def doc(self):
        return synth.build_catalog({"b": "b.bundle"}, {"Assets/a.ogg": ["b"]})

    @staticmethod
    def patched(doc, field, offset, value):
        raw = bytearray(base64.b64decode(doc[field]))
        struct.pack_into("<i", raw, offset, value)
        doc[field] = base64.b64encode(bytes(raw)).decode("ascii")
        return doc

    def test_bucket_pointing_outside_is_rejected(self):
        for value in (99, -1):
            with self.assertRaises(UnexpectedFormat, msg=value):
                catalog.Catalog(self.patched(self.doc(), "m_BucketDataString", 4 + 8, value))

    def test_key_and_bucket_counts_must_agree(self):
        doc = self.doc()
        count = struct.unpack_from("<i", base64.b64decode(doc["m_KeyDataString"]), 0)[0]
        with self.assertRaises(UnexpectedFormat):
            catalog.Catalog(self.patched(doc, "m_KeyDataString", 0, count + 1))

    def test_entry_indices_must_be_in_range(self):
        self.assertEqual(len(catalog.Catalog(self.doc()).locations), 2)
        # Campos de la entrada 1: internalId, proveedor, clave de dependencia, ..., clave primaria.
        for label, field, value in (("internalId negativo", 0, -1), ("internalId alto", 0, 2),
                                    ("proveedor negativo", 1, -2), ("proveedor alto", 1, 2),
                                    ("dependencia negativa", 2, -2), ("dependencia alta", 2, 50),
                                    ("clave primaria negativa", 5, -1)):
            doc = self.patched(self.doc(), "m_EntryDataString", 4 + 28 + 4 * field, value)
            with self.assertRaises(UnexpectedFormat, msg=label):
                catalog.Catalog(doc)

    def test_id_lists_must_be_text(self):
        for field in ("m_InternalIds", "m_ProviderIds"):
            for bad in (None, {}, [1, 2, 3], "texto"):
                doc = self.doc()
                doc[field] = bad
                with self.assertRaises(UnexpectedFormat, msg="%s=%r" % (field, bad)):
                    catalog.Catalog(doc)


@unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg no está instalado")
class AudioRulesTest(unittest.TestCase):
    def test_output_is_big_endian(self):
        audio = media.audio_to_pcm(sine_wav(rate=48000, seconds=0.25))
        left = struct.unpack(">%dh" % (audio["frames"] * 2), audio["data"])[0::2]
        # Un seno de 440 Hz cambia unos 700 por muestra; con los bytes al revés salta decenas de miles.
        self.assertLess(max(abs(a - b) for a, b in zip(left, left[1:])), 1500)
        self.assertGreater(max(left), 10000)

    def test_mono_input_becomes_stereo(self):
        audio = media.audio_to_pcm(sine_wav(rate=48000, seconds=0.25, channels=1))
        self.assertAlmostEqual(audio["frames"], 12000, delta=64)
        samples = struct.unpack(">%dh" % (audio["frames"] * 2), audio["data"])
        self.assertEqual(samples[0::2], samples[1::2])


@unittest.skipUnless(Image, "Pillow no está instalado")
class CoverRulesTest(unittest.TestCase):
    def test_top_left_block_comes_first(self):
        image = Image.new("RGBA", (16, 16), (0, 0, 255, 255))
        image.paste((255, 0, 0, 255), (0, 0, 16, 8))
        data = media.image_to_cover(image)["data"]
        first = struct.unpack_from("<H", media.swap16(data[:16]), 8)[0]
        last = struct.unpack_from("<H", media.swap16(data[-16:]), 8)[0]
        self.assertGreater(first >> 11, 25)
        self.assertLess(first & 0x1F, 5)
        self.assertGreater(last & 0x1F, 25)
        self.assertLess(last >> 11, 5)

    def test_missing_pillow_is_a_clear_error(self):
        with mock.patch.dict(sys.modules, {"PIL": None}):
            with self.assertRaises(MissingTool) as ctx:
                media.pillow()
        self.assertIn("requirements.txt", str(ctx.exception))


class BundleRulesTest(unittest.TestCase):
    """Usa un sustituto de UnityPy: aquí solo se prueba lo que hace bundles.py."""

    def open_with(self, version="2019.4.32f1", container=None, load=None):
        env = SimpleNamespace(
            objects=[SimpleNamespace(assets_file=SimpleNamespace(unity_version=version),
                                     type=SimpleNamespace(name="Otro"))],
            container=container or {})
        stub = SimpleNamespace(load=load or (lambda path: env))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.bundle"
            path.write_bytes(b"sintetico")
            with mock.patch.object(bundles, "_unitypy", lambda: stub):
                return bundles.Bundle(path)

    def test_unity_version_guard(self):
        self.assertEqual(self.open_with("2019.4.32f1").unity_version, "2019.4.32f1")
        for version in ("2021.3.5f1", "2019.3.0f1", "rara", None, 2019):
            with self.assertRaises(UnexpectedFormat, msg=repr(version)):
                self.open_with(version)

    def test_library_failures_become_format_errors(self):
        def broken(path):
            raise LookupError("no se reconoce")

        with self.assertRaises(UnexpectedFormat) as ctx:
            self.open_with(load=broken)
        self.assertIn("x.bundle", str(ctx.exception))

        def no_tree():
            raise ValueError("sin typetree")

        path = "Assets/a.asset"
        reader = SimpleNamespace(type=SimpleNamespace(name="MonoBehaviour"), read_typetree=no_tree)
        bundle = self.open_with(container={path: reader})
        with self.assertRaises(UnexpectedFormat):
            bundle.typetree(path)
        reader.read_typetree = lambda: ["no", "es", "un", "objeto"]
        with self.assertRaises(UnexpectedFormat):
            bundle.typetree(path)
        reader.read_typetree = lambda: {"bpm": 1.0}
        self.assertEqual(bundle.typetree(path), {"bpm": 1.0})
        with self.assertRaises(UnexpectedFormat):
            bundle.typetree("Assets/otro.asset")

    def test_missing_library_is_a_clear_error(self):
        with mock.patch.dict(sys.modules, {"UnityPy": None}):
            with self.assertRaises(MissingTool) as ctx:
                bundles._unitypy()
        self.assertIn("requirements.txt", str(ctx.exception))

    def test_payload_shape(self):
        good = {"SerializedFormat": 0, "SerializedBytes": [1], "ReferencedUnityObjects": []}
        for tree in ({"serializationData": None}, {"serializationData": dict(good, SerializedFormat=2)},
                     {"serializationData": dict(good, SerializedBytes=5)},
                     {"serializationData": dict(good, SerializedBytes=["a"])},
                     {"serializationData": dict(good, SerializedBytes=[300])}):
            with self.assertRaises(UnexpectedFormat, msg=repr(tree)):
                bundles.odin_payload(tree, "x")


class ScanRulesTest(unittest.TestCase):
    class Stub:
        """Fuente con tres charts en un bundle; el tercero hace fallar al lector."""

        def note_table(self):
            return note_table(ROWS)

        def chart_paths(self):
            return ["a1.asset", "a2.asset", "roto.asset"]

        def bundle_file(self, path):
            return "uno.bundle"

    class StubBundle:
        def __init__(self, path):
            if path != "uno.bundle":
                raise UnexpectedFormat("bundle ilegible")

        def typetree(self, path):
            if path.startswith("roto"):
                raise RuntimeError("fallo inesperado")
            late = [synth.entry(None, 0), synth.entry("t_ground", "1.5")]
            payload = synth.stage_payload(entries() if path == "a1.asset" else late)
            return dict(STAGE, serializationData={"SerializedFormat": 0,
                                                 "SerializedBytes": list(payload),
                                                 "ReferencedUnityObjects": []})

    def test_one_bad_chart_does_not_stop_the_scan(self):
        with mock.patch.object(scan_mod.bundles, "Bundle", self.StubBundle):
            report = scan_mod.scan(self.Stub(), workers=1)
        self.assertEqual((report["bundles"], report["charts"], report["failed"]), (1, 3, 1))
        self.assertEqual(report["notes"], 14)
        self.assertEqual(report["earliest_note_us"], -250000)
        self.assertEqual(len(report["errors"]), 1)
        self.assertIn("fallo interno RuntimeError", report["errors"][0])

    def test_earliest_note_can_be_positive(self):
        class OnlyLate(self.Stub):
            def chart_paths(self):
                return ["a2.asset"]

        with mock.patch.object(scan_mod.bundles, "Bundle", self.StubBundle):
            report = scan_mod.scan(OnlyLate(), workers=1)
        self.assertEqual((report["failed"], report["earliest_note_us"]), (0, 1500000))

    def test_unreadable_bundle_counts_its_charts(self):
        scan_mod._init(TABLE)
        with mock.patch.object(scan_mod.bundles, "Bundle", self.StubBundle):
            part = scan_mod.scan_bundle(("otro.bundle", ["x.asset", "y.asset"]))
        self.assertEqual((part["charts"], part["failed"], part["earliest_note_us"]), (2, 2, None))

    def test_worker_count_is_validated(self):
        for workers in (0, -1, 62, 100):
            with self.assertRaises(ConvertError, msg=workers):
                scan_mod.scan(self.Stub(), workers=workers)


class CliRulesTest(unittest.TestCase):
    def fake(self, tmp):
        game = os.path.join(tmp, "game")
        os.makedirs(game, exist_ok=True)
        return SimpleNamespace(open=lambda _game: FakeSource(game)), game

    def test_chart_subcommand_uses_the_requested_slot(self):
        with tempfile.TemporaryDirectory() as tmp:
            fake, _game = self.fake(tmp)
            with mock.patch.object(cli, "Source", fake):
                self.assertEqual(run_cli(["chart", "9-1", "--difficulty", "1", "--out",
                                          os.path.join(tmp, "a")])[0], 0)
                self.assertEqual(run_cli(["chart", "9-1", "--out", os.path.join(tmp, "b")])[0], 0)
            self.assertEqual(os.listdir(os.path.join(tmp, "a")), ["demo_map1.chart.json"])
            self.assertEqual(os.listdir(os.path.join(tmp, "b")), ["demo_map2.chart.json"])

    def test_reports_are_not_written_inside_the_install(self):
        with tempfile.TemporaryDirectory() as tmp:
            fake, game = self.fake(tmp)
            with mock.patch.object(cli, "Source", fake):
                inside = os.path.join(game, "Juego_Data", "salida.json")
                self.assertEqual(run_cli(["songs", "--json", inside])[0], 2)
                self.assertEqual(run_cli(["scan", "--json", inside])[0], 2)
                self.assertEqual(run_cli(["chart", "9-1", "--out", game])[0], 2)
                self.assertEqual(os.listdir(game), [])
                outside = os.path.join(tmp, "fuera", "songs.json")
                code, text = run_cli(["songs", "--json", outside, "--filter", "demo_map"])
                self.assertEqual(code, 0)
                self.assertIn("1 canciones", text)
                with open(outside, encoding="utf-8") as handle:
                    self.assertEqual([row["uid"] for row in json.load(handle)], ["9-1"])

    @unittest.skipUnless(Image, "Pillow no está instalado")
    def test_demo_respects_the_install_and_the_cover_flag(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = os.path.join(tmp, "game")
            os.mkdir(game)
            code, text = run_cli(["demo", "--out", os.path.join(game, "demo")],
                                 install=fake_install(game))
            self.assertEqual(code, 2)
            self.assertIn("instalaci", text)
            self.assertEqual(os.listdir(game), [])
            out = os.path.join(tmp, "demo")
            self.assertEqual(run_cli(["demo", "--out", out], install=fake_install(game))[0], 0)
            pack_path = os.path.join(out, "demo.mpk")
            self.assertIsNotNone(pack.read_pack(pack_path)["cover"])
            self.assertEqual(run_cli(["demo", "--out", out, "--no-cover"])[0], 0)
            self.assertIsNone(pack.read_pack(pack_path)["cover"])

    @unittest.skipUnless(Image, "Pillow no está instalado")
    def test_verify_exit_codes(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(run_cli(["demo", "--out", tmp])[0], 0)
            pack_path = os.path.join(tmp, "demo.mpk")
            chart_path = os.path.join(tmp, "demo.chart.json")
            self.assertEqual(run_cli(["verify", pack_path, "--chart", chart_path])[0], 0)
            data = chart.read_json(chart_path)
            data["notes"][0]["time_us"] += 1
            chart.write_json(chart_path, data)
            code, text = run_cli(["verify", pack_path, "--chart", chart_path])
            self.assertEqual(code, 1)
            self.assertIn("PROBLEMA:", text)
            # Un chart ilegible o incompleto es un error (2), no "el pack tiene problemas" (1).
            for raw in ("{ roto", json.dumps({"format": chart.FORMAT, "version": chart.VERSION}),
                        json.dumps({"format": chart.FORMAT, "version": chart.VERSION,
                                    "meta": {}, "notes": [{}], "events": []})):
                with open(chart_path, "w", encoding="utf-8") as handle:
                    handle.write(raw)
                code, text = run_cli(["verify", pack_path, "--chart", chart_path])
                self.assertEqual(code, 2, raw)
                self.assertIn("error:", text)

    def test_internal_failures_have_their_own_exit_code(self):
        with mock.patch.object(cli, "_source", side_effect=RuntimeError("defecto")):
            code, text = run_cli(["locate"])
        self.assertEqual(code, 3)
        self.assertIn("fallo interno", text)
        self.assertNotIn("Traceback", text)

    def test_scan_rejects_bad_worker_counts(self):
        with tempfile.TemporaryDirectory() as tmp:
            fake, _game = self.fake(tmp)
            with mock.patch.object(cli, "Source", fake):
                for workers in ("0", "100"):
                    self.assertEqual(run_cli(["scan", "--workers", workers])[0], 2, workers)


if __name__ == "__main__":
    unittest.main()
