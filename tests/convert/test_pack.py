import copy
import hashlib
import struct
import tempfile
import unittest
from pathlib import Path

import _path  # noqa: F401
from muse_convert import demo, media, pack
from muse_convert.errors import UnexpectedFormat


def tiny_chart():
    win = {"perfect_early": 45000, "perfect_late": 45000, "great_early": 90000, "great_late": 90000}
    return {
        "meta": {"title": "Prueba ñ 日本", "artist": "A", "charter": "C", "level": "7",
                 "source_id": "t-1", "scene": "", "source_md5": "", "bpm": 123.456,
                 "difficulty_slot": 2, "lanes": 2, "audio_offset_us": -1500},
        "notes": [
            {"time_us": -200, "duration_us": 0, "lane": 0, "type": "TAP", "flags": [],
             "windows_us": dict(win), "src_type": 1, "value": 200},
            {"time_us": 500000, "duration_us": 250000, "lane": 1, "type": "HOLD",
             "flags": ["DOUBLE", "BOSS"], "windows_us": dict(win), "src_type": 3, "value": 0},
        ],
        "events": [{"time_us": 0, "duration_us": 0, "kind": "BOSS", "arg": -3, "src_type": 9}],
    }


def tiny_audio(frames=1000):
    return media.pcm_from_samples(list(range(frames)), [-(i % 100) for i in range(frames)])


class PackTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_roundtrip(self):
        chart, audio = tiny_chart(), tiny_audio()
        cover = {"width": 8, "height": 8, "format": "DXT5", "mips": 1, "flags": 1,
                 "data": bytes(range(64))}
        path = self.dir / "a.mpk"
        size = pack.write_pack(path, chart, audio, cover)
        self.assertEqual(size, path.stat().st_size)
        self.assertEqual(size % pack.ALIGN, 0)
        got = pack.read_pack(path)
        self.assertEqual(got["meta"]["title"], chart["meta"]["title"])
        self.assertAlmostEqual(got["meta"]["bpm"], 123.456, places=3)
        self.assertEqual(got["meta"]["audio_offset_us"], -1500)
        self.assertEqual(got["meta"]["difficulty_slot"], 2)
        self.assertEqual(len(got["notes"]), 2)
        for want, have in zip(chart["notes"], got["notes"]):
            for key in ("time_us", "duration_us", "lane", "type", "windows_us", "src_type", "value"):
                self.assertEqual(want[key], have[key], key)
            self.assertEqual(sorted(want["flags"]), have["flags"])
        self.assertEqual(got["events"][0]["arg"], -3)
        self.assertEqual(got["events"][0]["kind"], "BOSS")
        self.assertEqual(got["cover"]["data"], cover["data"])
        self.assertEqual(got["audio"]["data"], audio["data"])
        self.assertEqual(got["audio"]["frames"], 1000)

    def test_big_endian_layout(self):
        path = self.dir / "b.mpk"
        pack.write_pack(path, tiny_chart(), tiny_audio())
        blob = path.read_bytes()
        self.assertEqual(blob[:4], b"MPK1")
        self.assertEqual(struct.unpack_from(">HH", blob, 4), (1, 0))
        self.assertEqual(struct.unpack_from(">I", blob, 8)[0], 5)
        tags = [blob[32 + 32 * i:36 + 32 * i] for i in range(5)]
        self.assertEqual(tags, [b"META", b"NOTE", b"EVNT", b"COVR", b"PCM0"])
        offset, size = struct.unpack_from(">QQ", blob, 32 + 32 * 4 + 8)
        self.assertEqual(offset % 2048, 0)
        # Primera muestra izquierda = 0, segunda muestra izquierda = 1, en big-endian.
        self.assertEqual(blob[offset:offset + 6], b"\x00\x00\x00\x00\x00\x01")
        self.assertEqual(size, 1000 * 4)

    def test_deterministic(self):
        digests = []
        for name in ("c1.mpk", "c2.mpk"):
            path = self.dir / name
            pack.write_pack(path, tiny_chart(), tiny_audio())
            digests.append(hashlib.sha256(path.read_bytes()).hexdigest())
        self.assertEqual(digests[0], digests[1])

    def test_rejects_unsorted_and_unknown(self):
        chart = tiny_chart()
        chart["notes"].reverse()
        with self.assertRaises(UnexpectedFormat):
            pack.write_pack(self.dir / "d.mpk", chart, tiny_audio())
        chart = tiny_chart()
        chart["notes"][0]["type"] = "NOPE"
        with self.assertRaises(UnexpectedFormat):
            pack.write_pack(self.dir / "e.mpk", chart, tiny_audio())
        audio = tiny_audio()
        audio["frames"] += 1
        with self.assertRaises(UnexpectedFormat):
            pack.write_pack(self.dir / "f.mpk", tiny_chart(), audio)

    def test_detects_corruption(self):
        path = self.dir / "g.mpk"
        pack.write_pack(path, tiny_chart(), tiny_audio())
        blob = bytearray(path.read_bytes())
        blob[-2048 + 10] ^= 0xFF if blob[-2048 + 10] != 0xFF else 0x01
        offset = struct.unpack_from(">Q", blob, 32 + 32 * 4 + 8)[0]
        blob[offset + 7] ^= 0x55
        path.write_bytes(bytes(blob))
        with self.assertRaises(UnexpectedFormat):
            pack.read_pack(path)
        path.write_bytes(b"XXXX" + bytes(blob[4:]))
        with self.assertRaises(UnexpectedFormat):
            pack.read_pack(path)

    def test_rejects_repeated_section(self):
        """Dos entradas con la misma etiqueta, con la tabla y su CRC bien formados."""
        import zlib
        path = self.dir / "r.mpk"
        pack.write_pack(path, tiny_chart(), tiny_audio())
        blob = bytearray(path.read_bytes())
        count = struct.unpack_from(">I", blob, 8)[0]
        blob[32 + 32:32 + 32 + 4] = blob[32:32 + 4]      # la segunda entrada copia la etiqueta de la primera
        struct.pack_into(">I", blob, 28, zlib.crc32(bytes(blob[32:32 + 32 * count])) & 0xFFFFFFFF)
        path.write_bytes(bytes(blob))
        with self.assertRaisesRegex(UnexpectedFormat, "repetida"):
            pack.read_sections(path)

    def test_demo_pack(self):
        chart, audio, _cover = demo.build_demo(with_cover=False)
        path = self.dir / "demo.mpk"
        pack.write_pack(path, chart, audio)
        got = pack.read_pack(path, with_audio=False)
        self.assertEqual(len(got["notes"]), len(chart["notes"]))
        times = [n["time_us"] for n in got["notes"]]
        self.assertEqual(times, sorted(times))
        self.assertLess(times[-1] + got["notes"][-1]["duration_us"], got["meta"]["duration_us"])
        self.assertEqual(got["audio"]["sample_rate"], 48000)
        chart2 = copy.deepcopy(demo.build_chart())
        self.assertEqual(chart2, chart)

    def test_demo_chart_uses_every_note_type(self):
        """La demo sirve para probar el runtime: tiene que traer todo lo que el formato permite."""
        chart = demo.build_chart()
        notes = chart["notes"]
        self.assertEqual({n["type"] for n in notes}, set(pack.NOTE_TYPES))
        self.assertEqual({n["lane"] for n in notes}, {0, 1, 2})
        self.assertEqual({f for n in notes for f in n["flags"]}, {"DOUBLE", "BOSS", "HIDDEN", "HEART"})
        self.assertEqual({n["speed"] for n in notes}, {1, 2, 3})
        self.assertTrue(any(n["type"] == "MASH" and n["duration_us"] for n in notes))
        self.assertTrue(any(n["type"] == "MASH" and not n["duration_us"] for n in notes))
        self.assertEqual({n["lane"] for n in notes if n["type"] == "AVOID"}, {0, 1})
        self.assertGreaterEqual(notes[0]["time_us"], 4000000)
        pack.check_chart(chart)


if __name__ == "__main__":
    unittest.main()
