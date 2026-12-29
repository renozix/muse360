import base64
import json
import tempfile
import unittest
from pathlib import Path

import _path  # noqa: F401
import synth
from muse_convert import catalog, locate
from muse_convert.errors import UnexpectedFormat

MUSIC = "Assets/Data/Audio/alpha_music.ogg"
CHART = "Assets/Data/Charts/alpha_map2.asset"
SHARED = "Assets/Data/Shared/both.png"
LOOSE = "Assets/Data/loose.txt"


def sample(hash_a="1111aaaa", hash_b="2222bbbb"):
    return synth.build_catalog(
        {"music_alpha": "music_alpha_assets_all_%s.bundle" % hash_a,
         "song_alpha": "song_alpha_assets_all_%s.bundle" % hash_b,
         "日本": "extra_assets_all.bundle"},
        {MUSIC: ["music_alpha"], CHART: ["music_alpha", "song_alpha"], SHARED: ["song_alpha"],
         LOOSE: []})


class CatalogTest(unittest.TestCase):
    def test_resolves_asset_to_bundle(self):
        cat = catalog.Catalog(sample())
        self.assertEqual(len(cat.locations), 7)
        self.assertTrue(cat.bundle_for(MUSIC).endswith("\\music_alpha_assets_all_1111aaaa.bundle"))
        # Con varias dependencias, la primera es el bundle que contiene el asset.
        self.assertTrue(cat.bundle_for(CHART).endswith("\\music_alpha_assets_all_1111aaaa.bundle"))
        self.assertTrue(cat.bundle_for(MUSIC.upper()).endswith("1111aaaa.bundle"))
        self.assertEqual(sorted(cat.asset_paths()), sorted([MUSIC, CHART, SHARED, LOOSE]))
        self.assertIn("日本", cat.keys)
        self.assertIn(1000, cat.keys)

    def test_survives_a_hash_change(self):
        before = catalog.Catalog(sample())
        after = catalog.Catalog(sample("9999ffff", "8888eeee"))
        self.assertNotEqual(before.bundle_for(MUSIC), after.bundle_for(MUSIC))
        self.assertTrue(after.bundle_for(MUSIC).endswith("\\music_alpha_assets_all_9999ffff.bundle"))
        self.assertTrue(after.bundle_for(SHARED).endswith("\\song_alpha_assets_all_8888eeee.bundle"))

    def test_runtime_path_and_file_loading(self):
        with tempfile.TemporaryDirectory() as tmp:
            aa = Path(tmp) / "Game_Data" / "StreamingAssets" / "aa"
            (aa / "StandaloneWindows64").mkdir(parents=True)
            (aa / "catalog.json").write_text(json.dumps(sample()), encoding="utf-8")
            install = locate.find_game(tmp)
            cat = catalog.Catalog.load(install.catalog)
            path = install.resolve_runtime_path(cat.bundle_for(MUSIC))
            self.assertEqual(path, aa / "StandaloneWindows64" / "music_alpha_assets_all_1111aaaa.bundle")
            (aa / "catalog.json").write_text("{not json", encoding="utf-8")
            with self.assertRaises(UnexpectedFormat):
                catalog.Catalog.load(install.catalog)
            (aa / "catalog.json").write_text("[]", encoding="utf-8")
            with self.assertRaises(UnexpectedFormat):
                catalog.Catalog.load(install.catalog)

    def test_clear_errors(self):
        cat = catalog.Catalog(sample())
        with self.assertRaises(UnexpectedFormat):
            cat.bundle_for("Assets/Data/missing.ogg")
        with self.assertRaises(UnexpectedFormat):
            cat.bundle_for(LOOSE)
        doc = sample()
        del doc["m_EntryDataString"]
        with self.assertRaises(UnexpectedFormat):
            catalog.Catalog(doc)
        doc = sample()
        doc["m_InternalIdPrefixes"] = ["Assets/"]
        with self.assertRaises(UnexpectedFormat):
            catalog.Catalog(doc)
        doc = sample()
        doc["m_EntryDataString"] = base64.b64encode(
            base64.b64decode(doc["m_EntryDataString"])[:-10]).decode("ascii")
        with self.assertRaises(UnexpectedFormat):
            catalog.Catalog(doc)
        doc = sample()
        doc["m_KeyDataString"] = "@@@"
        with self.assertRaises(UnexpectedFormat):
            catalog.Catalog(doc)

    def test_same_asset_in_two_bundles_is_rejected(self):
        files = {"a": "a.bundle", "b": "b.bundle"}
        cat = catalog.Catalog(synth.build_catalog(files, [(MUSIC, ["a"]), (MUSIC, ["b"])]))
        with self.assertRaises(UnexpectedFormat):
            cat.bundle_for(MUSIC)
        # Dos ubicaciones del mismo asset en el mismo bundle (textura y sprite) sí valen.
        cat = catalog.Catalog(synth.build_catalog(files, [(MUSIC, ["a"]), (MUSIC, ["a", "b"])]))
        self.assertTrue(cat.bundle_for(MUSIC).endswith("\\a.bundle"))


if __name__ == "__main__":
    unittest.main()
