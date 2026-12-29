import os
import tempfile
import unittest

import _path  # noqa: F401
import synth
from muse_convert import chart, media, pack
from muse_convert.errors import UnexpectedFormat
from muse_convert.source import note_table

ROWS = [
    synth.note_row("t_ground", 1, "01", pathway=0, speed=2, score=200),
    synth.note_row("t_air", 1, "0E", pathway=1, speed=1, score=200),
    synth.note_row("t_boss", 1, "13", pathway=1, score=300, boss="atk_1"),
    synth.note_row("avoid", 2, "0H", pathway=0, score=0, windows=("0.08", "0", "0.1", "0.06")),
    synth.note_row("hold", 3, "0F", pathway=1, speed=3, score=400),
    synth.note_row("ghost", 4, "21", pathway=0),
    synth.note_row("boss_hit", 5, "11", pathway=0, boss="hit_1"),
    synth.note_row("heart", 6, "22", pathway=1, score=0),
    synth.note_row("pickup", 7, "23", pathway=0, score=100),
    synth.note_row("mash", 8, "0G", pathway=0, score=500),
    synth.note_row("boss_mash", 8, "16", pathway=0, boss="mash_1"),
    synth.note_row("boss_event", 0, "1A", score=0, boss="enter", windows=("0", "0", "0", "0")),
    synth.note_row("scene", 9, "1O", score=0, windows=("0", "0", "0", "0")),
    synth.note_row("effect", 12, "1J", score=0, windows=("0", "0", "0", "0")),
    synth.note_row("unknown", 77, "ZZ"),
]
TABLE, _CONFLICTS = note_table(ROWS)
STAGE = {"mapName": "demo_map2", "music": "demo_music", "scene": "escena_a", "difficulty": 2,
         "md5": "abc123", "bpm": 174.5}
META = {"title": "Sintetica", "artist": "Nadie", "charter": "Prueba", "level": "7",
        "source_id": "x-1", "difficulty_slot": 2}


def entries():
    e = synth.entry
    return [
        e(None, 0),                                             # marcador inicial
        e("boss_event", "0.5"),
        e("hold", "4.0", length="0.3"),                          # el origen ordena por aparición
        e("hold", "4.0", sub=True),
        e("hold", "4.1", sub=True),
        e("hold", "4.3", sub=True, end=True),
        e("t_ground", "1.0000005"),
        e("t_air", "2.0", double=True, double_idx=8, blood=True),
        e("t_ground", "2.0", double=True, double_idx=7),
        e("t_boss", "2.5"),
        e("avoid", "3.0"),
        e("ghost", "3.25"),
        e("boss_hit", "3.5"),
        e("heart", "3.75"),
        e("pickup", "3.8"),
        e("mash", "5.0", length="1.2"),
        e("boss_mash", "7.0", length="0.5"),
        e("scene", "6.0"),
        e("effect", "6.5"),
        e("t_ground", "-0.25"),
    ]


def build(items=None, table=TABLE):
    return chart.build_chart(STAGE, synth.stage_payload(items or entries()), table, META)


class ChartTest(unittest.TestCase):
    def test_classification(self):
        result = build()
        notes = result["notes"]
        self.assertEqual([n["time_us"] for n in notes], sorted(n["time_us"] for n in notes))
        self.assertEqual(result["stats"]["by_type"],
                         {"AVOID": 1, "HOLD": 1, "MASH": 2, "PICKUP": 2, "TAP": 7})
        self.assertEqual(result["source"]["dropped"], {"placeholder": 1, "hold_ticks": 3})
        self.assertEqual(result["source"]["entries"], 20)
        self.assertEqual(result["source"]["delay_us"], -1500000)
        by_uid = {}
        for note in notes:
            by_uid.setdefault(note["source"]["uid"], []).append(note)
        self.assertEqual(notes[0]["time_us"], -250000)
        self.assertEqual(by_uid["t_ground"][1]["time_us"], 1000000)     # 1.0000005 redondea al par
        hold = by_uid["hold"][0]
        self.assertEqual((hold["type"], hold["duration_us"], hold["lane"], hold["speed"]),
                         ("HOLD", 300000, 1, 3))
        self.assertEqual(by_uid["t_air"][0]["flags"], ["DOUBLE", "HEART"])
        self.assertEqual(by_uid["t_boss"][0]["flags"], ["BOSS"])
        self.assertEqual(by_uid["ghost"][0]["flags"], ["HIDDEN"])
        self.assertEqual((by_uid["boss_hit"][0]["type"], by_uid["boss_hit"][0]["lane"]), ("TAP", 2))
        self.assertEqual((by_uid["boss_mash"][0]["type"], by_uid["boss_mash"][0]["lane"],
                          by_uid["boss_mash"][0]["duration_us"]), ("MASH", 2, 500000))
        self.assertEqual((by_uid["mash"][0]["lane"], by_uid["mash"][0]["duration_us"]), (0, 1200000))
        self.assertEqual(by_uid["avoid"][0]["type"], "AVOID")
        self.assertEqual(by_uid["avoid"][0]["windows_us"],
                         {"perfect_early": 80000, "perfect_late": 100000,
                          "great_early": 80000, "great_late": 160000})
        self.assertEqual(by_uid["t_ground"][0]["windows_us"],
                         {"perfect_early": 50000, "perfect_late": 50000,
                          "great_early": 130000, "great_late": 130000})
        self.assertEqual({n["type"] for n in by_uid["heart"] + by_uid["pickup"]}, {"PICKUP"})
        self.assertEqual(by_uid["t_air"][0]["src_type"], int("0E", 36))
        self.assertEqual(by_uid["t_ground"][0]["value"], 200)
        self.assertEqual(by_uid["t_ground"][0]["lead_us"], 500000)
        self.assertEqual([(e["kind"], e["arg"], e["time_us"]) for e in result["events"]],
                         [("BOSS", 0, 500000), ("SCENE", 9, 6000000), ("EFFECT", 12, 6500000)])
        self.assertEqual(result["meta"]["bpm"], 174.5)
        self.assertEqual(result["meta"]["scene"], "escena_a")
        self.assertEqual(result["stats"]["last_us"], 7500000)

    def test_rounding_is_half_even(self):
        self.assertEqual(chart.to_us("1.0000005", "t"), 1000000)
        self.assertEqual(chart.to_us("1.0000015", "t"), 1000002)
        self.assertEqual(chart.to_us("-0.0000005", "t"), 0)
        self.assertEqual(chart.to_us(0.1, "t"), 100000)
        with self.assertRaises(UnexpectedFormat):
            chart.to_us("abc", "t")

    def test_rejects_unexpected_data(self):
        e = synth.entry
        cases = {
            "tipo sin clasificar": [e(None, 0), e("unknown", "1")],
            "uid ausente de la tabla": [e(None, 0), e("nope", "1")],
            "nota larga sin duración": [e(None, 0), e("hold", "1")],
            "sin uid fuera del inicio": [e("t_ground", "1"), e(None, "2")],
            "tramo que no es nota larga": [e(None, 0), e("t_ground", "1", sub=True)],
            "duración negativa": [e(None, 0), e("mash", "1", length="-1")],
        }
        for name, items in cases.items():
            with self.assertRaises(UnexpectedFormat, msg=name):
                build(items)
        with self.assertRaises(UnexpectedFormat):
            chart.build_chart(STAGE, synth.OdinWriter().buf, TABLE, META)
        bad = dict(TABLE)
        bad["t_ground"] = dict(TABLE["t_ground"], pathway="3")
        with self.assertRaises(UnexpectedFormat):
            build(table=bad)

    def test_json_is_stable_and_round_trips(self):
        first, second = build(), build()
        self.assertEqual(chart.dumps(first), chart.dumps(second))
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "c.chart.json")
            chart.write_json(path, first)
            with open(path, "rb") as handle:
                raw = handle.read()
            self.assertNotIn(b"\r", raw)
            self.assertEqual(chart.read_json(path), first)
            with open(path, "w", encoding="utf-8") as handle:
                handle.write('{"format": "otro"}')
            with self.assertRaises(UnexpectedFormat):
                chart.read_json(path)

    def test_chart_survives_the_pack(self):
        result = build()
        audio = media.pcm_from_samples([0] * 480, [0] * 480)
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "c.mpk")
            pack.write_pack(path, result, audio)
            data = pack.read_pack(path)
        self.assertEqual(len(data["notes"]), len(result["notes"]))
        for got, want in zip(data["notes"], result["notes"]):
            for key in ("time_us", "duration_us", "lane", "type", "flags", "speed", "windows_us",
                        "src_type", "value"):
                self.assertEqual(got[key], want[key], key)
        for got, want in zip(data["events"], result["events"]):
            for key in ("time_us", "duration_us", "kind", "arg", "src_type"):
                self.assertEqual(got[key], want[key], key)
        self.assertEqual(data["meta"]["title"], "Sintetica")
        self.assertEqual(data["meta"]["source_md5"], "abc123")


if __name__ == "__main__":
    unittest.main()
