"""El motor del port es general: no nombra juegos ni lleva archivos generados a partir de ellos."""
import re
import tempfile
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "engine"
SOURCES = [p for folder in (ENGINE, ROOT / "games") for p in sorted(folder.rglob("*")) if p.suffix in (".cpp", ".h")]
GAME_NAMES = re.compile(r"muse\s*dash|musedash|perotools|peropero|assets\.scripts|assembly-csharp", re.I)
OWN_GENERATED = {"math_cases.gen.h"}


class EngineTest(unittest.TestCase):
    def test_there_are_sources(self):
        self.assertGreater(len(SOURCES), 100)

    def test_engine_names_no_game(self):
        for path in ENGINE.rglob("*"):
            if path.is_file() and "__pycache__" not in path.parts:
                self.assertIsNone(GAME_NAMES.search(path.read_text("utf-8")), path)

    def test_no_generated_files(self):
        found = subprocess.run(["git", "ls-files", "engine", "games"], cwd=ROOT, check=True, stdout=subprocess.PIPE, text=True).stdout.split("\n")
        for name in found:
            if ".gen." in name or name.endswith(".bin"):
                self.assertIn(Path(name).name, OWN_GENERATED)

    def test_quoted_includes_exist_or_are_generated(self):
        roots = [ENGINE, ENGINE / "include", ENGINE / "bridge", ROOT / "games/musedash"]
        outside = re.compile(r"^(il2cpp-|codegen/|gc/|xsdk/|zlib\.h$)|\.gen\.h$")
        for path in SOURCES:
            for name in re.findall(r'^\s*#include "([^"]+)"', path.read_text("utf-8"), re.M):
                if outside.search(name):
                    continue
                self.assertTrue(any((root / name).is_file() for root in [path.parent] + roots), "%s: %s" % (path, name))

    def test_gaps_are_written(self):
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run([sys.executable, str(ENGINE / "tools/gaps.py"), folder], check=True, stdout=subprocess.DEVNULL)
            text = (Path(folder) / "muse_gaps.gen.cpp").read_text("utf-8")
        self.assertGreater(text.count('GAP("'), 300)


if __name__ == "__main__":
    unittest.main()
