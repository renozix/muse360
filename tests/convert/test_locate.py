import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import _path  # noqa: F401
from muse_convert import locate
from muse_convert.errors import InstallNotFound

VDF = '''
"libraryfolders"
{
	"0"
	{
		"path"		"%(root)s"
		"apps" { "228980" "1" }
	}
	"1"
	{
		"path"		"%(second)s"
		"apps"
		{
			"774171"		"123"
		}
	}
}
'''
ACF = '"AppState"\n{\n\t"appid"\t"774171"\n\t"installdir"\t"Juego Falso"\n}\n'


class LocateTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        # Resuelta: la carpeta temporal puede venir con un nombre corto de Windows (RUNNER~1).
        self.base = Path(self.tmp.name).resolve()
        self.steam = self.base / "Steam"
        self.second = self.base / "Lib2"
        (self.steam / "steamapps").mkdir(parents=True)
        game = self.second / "steamapps" / "common" / "Juego Falso"
        aa = game / "Juego_Data" / "StreamingAssets" / "aa"
        aa.mkdir(parents=True)
        (aa / "catalog.json").write_text("{}", encoding="utf-8")
        esc = lambda p: str(p).replace("\\", "\\\\")
        (self.steam / "steamapps" / "libraryfolders.vdf").write_text(
            VDF % {"root": esc(self.steam), "second": esc(self.second)}, encoding="utf-8")
        (self.second / "steamapps" / "appmanifest_774171.acf").write_text(ACF, encoding="utf-8")
        self.game = game
        # Las pruebas no dependen de la variable de quien las ejecuta.
        self.env = mock.patch.dict(os.environ)
        self.env.start()
        os.environ.pop(locate.ENV_VAR, None)

    def tearDown(self):
        self.env.stop()
        self.tmp.cleanup()

    def test_parse_vdf(self):
        data = locate.parse_vdf('"a" { "b" "c\\\\d" // nota\n "e" { "f" "g" } }')
        self.assertEqual(data, {"a": {"b": "c\\d", "e": {"f": "g"}}})

    def test_finds_through_library(self):
        install = locate.find_game(steam_roots=[self.steam])
        self.assertEqual(install.root, self.game)
        self.assertTrue(install.catalog.is_file())

    def test_override_and_errors(self):
        install = locate.find_game(override=str(self.game), steam_roots=[])
        self.assertEqual(install.data_dir.name, "Juego_Data")
        with self.assertRaises(InstallNotFound):
            locate.find_game(override=str(self.base / "nada"), steam_roots=[])
        with self.assertRaises(InstallNotFound) as ctx:
            locate.find_game(steam_roots=[])
        self.assertIn("--game", str(ctx.exception))
        self.assertNotIn("--install", str(ctx.exception))

    def test_explicit_paths_never_fall_back(self):
        missing = str(self.base / "nada")
        self.assertEqual(locate.find_game(steam_roots=[self.steam]).root, self.game)
        with self.assertRaises(InstallNotFound):
            locate.find_game(override=missing, steam_roots=[self.steam])
        os.environ[locate.ENV_VAR] = missing
        with self.assertRaises(InstallNotFound) as ctx:
            locate.find_game(steam_roots=[self.steam])
        self.assertIn(locate.ENV_VAR, str(ctx.exception))
        os.environ[locate.ENV_VAR] = str(self.game)
        self.assertEqual(locate.find_game(steam_roots=[]).root, self.game)

    def test_data_folder_as_override(self):
        install = locate.find_game(override=str(self.game / "Juego_Data"), steam_roots=[])
        self.assertEqual(install.root, self.game)

    def test_protected_roots_cover_the_steam_library(self):
        install = locate.find_game(steam_roots=[self.steam])
        self.assertEqual(install.protected_roots(),
                         [self.game, self.second / "steamapps"])
        loose = locate.find_game(override=str(self.game), steam_roots=[])
        self.assertEqual(loose.protected_roots()[0], self.game)

    def test_steam_copy_required(self):
        manifest = self.second / "steamapps" / "appmanifest_774171.acf"
        def check(flags, appid="774171"):
            manifest.write_text(ACF.replace('"774171"\n', '"%s"\n\t"StateFlags"\t"%s"\n' % (appid, flags), 1), encoding="utf-8")
            return locate.require_steam_copy([self.steam])
        # 4: instalado; 6: instalado con una actualización pendiente.
        self.assertEqual(check("4").root, self.game)
        self.assertEqual(check("6").root, self.game)
        for flags, appid in (("2", "774171"), ("1026", "774171"), ("x", "774171"), ("4", "1")):
            with self.assertRaises(InstallNotFound):
                check(flags, appid)
        manifest.write_text(ACF, encoding="utf-8")
        with self.assertRaises(InstallNotFound):
            locate.require_steam_copy([self.steam])
        # Una carpeta indicada a mano no sustituye al manifiesto.
        os.environ[locate.ENV_VAR] = str(self.game)
        with self.assertRaises(InstallNotFound):
            locate.require_steam_copy([])
        # Manifiesto correcto, juego borrado.
        check("4")
        (self.game / "Juego_Data" / "StreamingAssets" / "aa" / "catalog.json").unlink()
        with self.assertRaises(InstallNotFound):
            locate.require_steam_copy([self.steam])

    def test_runtime_path(self):
        install = locate.find_game(steam_roots=[self.steam])
        internal = "{UnityEngine.AddressableAssets.Addressables.RuntimePath}\\Plat\\x_1.bundle"
        self.assertEqual(install.resolve_runtime_path(internal), install.aa_dir / "Plat" / "x_1.bundle")
        self.assertIsNone(install.resolve_runtime_path("Assets/a.asset"))


if __name__ == "__main__":
    unittest.main()
