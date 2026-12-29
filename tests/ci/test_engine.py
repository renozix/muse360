"""El motor del port es general y no depende de nada de fuera de engine/, y nada de lo generado se versiona."""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "engine"
TRACKED = [name for name in subprocess.run(["git", "ls-files", "-z", "engine", "games"], cwd=ROOT, check=True, stdout=subprocess.PIPE).stdout.decode("utf-8").split("\0") if name]
# Al portar otro juego, su nombre y los de sus espacios de nombres se añaden aquí.
GAME_NAMES = re.compile(r"muse\s*dash|perotools|peropero|assets\.scripts|assembly-csharp", re.I)
OWN_GENERATED = {"engine/player/tests/math_cases.gen.h"}
# Lo que pone quien compila: libil2cpp, xsdk, zlib y los archivos generados (engine/README.md).
OUTSIDE = re.compile(r"^(il2cpp-|codegen/|gc/|xsdk/|zlib\.h$)|^muse_\w+\.gen\.h$")


def sources(folder):
    return [name for name in TRACKED if name.startswith(folder + "/") and name.endswith((".cpp", ".h"))]


class EngineTest(unittest.TestCase):
    def test_there_are_sources(self):
        self.assertGreater(len(sources("engine")), 100)

    def test_no_submodules(self):
        self.assertFalse((ROOT / ".gitmodules").exists())

    def test_engine_names_no_game(self):
        for name in TRACKED:
            if name.startswith("engine/"):
                self.assertIsNone(GAME_NAMES.search(name + "\n" + (ROOT / name).read_text("utf-8")), name)

    def test_no_generated_files(self):
        self.assertEqual({name for name in TRACKED if ".gen." in name or name.endswith(".bin")}, OWN_GENERATED)

    def test_quoted_includes_exist_or_are_known(self):
        # El motor solo se busca a sí mismo: así su carpeta se puede copiar a otro proyecto.
        for folder in ("engine", "games"):
            for name in sources(folder):
                for include in re.findall(r'^\s*#\s*include "([^"]+)"', (ROOT / name).read_text("utf-8"), re.M):
                    if not OUTSIDE.search(include):
                        roots = [(ROOT / name).parent, ENGINE, ENGINE / "include", ENGINE / "bridge"]
                        found = [root / include for root in roots if (root / include).is_file()]
                        self.assertTrue(found, "%s: %s" % (name, include))
                        if folder == "engine":
                            self.assertIn(ENGINE, found[0].resolve().parents, "%s: %s" % (name, include))

    def test_gaps_are_written(self):
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run([sys.executable, str(ENGINE / "tools/gaps.py"), folder], check=True, stdout=subprocess.DEVNULL)
            text = (Path(folder) / "muse_gaps.gen.cpp").read_text("utf-8")
        self.assertGreater(text.count('GAP("'), 300)


if __name__ == "__main__":
    unittest.main()
