"""El motor del port es un submódulo en engine/, y games/ solo lleva código propio que encaja con él.

Las reglas del propio motor las comprueba la integración continua de muse360-engine.
"""
import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "engine"
URL = "https://github.com/RenoZix/muse360-engine.git"
MISSING = "falta el motor: engine/ es un submódulo y está vacía. Tráelo con: git submodule update --init"


def git(*args):
    return subprocess.run(("git",) + args, cwd=ROOT, check=True, stdout=subprocess.PIPE).stdout.decode("utf-8")


class SubmoduleTest(unittest.TestCase):
    def test_engine_is_the_only_submodule(self):
        links = [line.split("\t")[1] for line in git("ls-files", "--stage").splitlines() if line.startswith("160000 ")]
        self.assertEqual(links, ["engine"], "engine/ tiene que ser un submódulo, el único")
        self.assertEqual(git("config", "--file", ".gitmodules", "--get-regexp", ".").splitlines(), ["submodule.engine.path engine", "submodule.engine.url " + URL])

    def test_engine_is_here(self):
        if not (ENGINE / "include/muse_game.h").is_file():
            self.fail(MISSING)


class GamesTest(unittest.TestCase):
    def test_no_generated_files(self):
        for name in git("ls-files", "games").splitlines():
            self.assertFalse(".gen." in name or name.endswith(".bin"), name)

    def test_quoted_includes_exist_or_are_generated(self):
        if not (ENGINE / "include/muse_game.h").is_file():
            self.skipTest("falta el submódulo engine/")
        sources = [p for p in sorted((ROOT / "games").rglob("*")) if p.suffix in (".cpp", ".h")]
        self.assertTrue(sources)
        outside = re.compile(r"^(il2cpp-|codegen/|gc/|xsdk/|zlib\.h$)|\.gen\.h$")
        for path in sources:
            for name in re.findall(r'^\s*#include "([^"]+)"', path.read_text("utf-8"), re.M):
                if not outside.search(name):
                    roots = [path.parent, ENGINE, ENGINE / "include", ENGINE / "bridge"]
                    self.assertTrue(any((root / name).is_file() for root in roots), "%s: %s" % (path, name))


if __name__ == "__main__":
    unittest.main()
