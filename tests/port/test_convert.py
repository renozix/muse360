"""Pasos link y convert, y los cambios al C++ convertido, con archivos inventados."""
import json
import re
import tempfile
import unittest
from pathlib import Path

import _path  # noqa: F401
from muse_port import context, edits, names
from muse_port.errors import PortError
from muse_port.steps import convert, link

A, B, C = "A" * 40, "B" * 40, "C" * 40
PORTS = [context.ROOT / "games" / folder / "port" for folder in context.VERSIONS.values()]


def function(name, *body):
    return "IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR void %s (void* __this, const RuntimeMethod* method)\n{\n%s\n}\n" % (name, "\n".join(body))


GAME = ('\ufeff#include "a.h"\r\n\r\nstruct Box;\r\n' + function("Box_Open_Tis%s_m%s" % ("Lid_t" + C, A), "\tint32_t L_0 = Lid_Turn_m%s();" % B, "\tuse(L_0);")
        + function("Box_Shut_m" + B, "\tList_Get_m%s();" % A) + function("Box_Fill_m" + C, "\tList_Get_m%s();" % B))


class Choose(unittest.TestCase):
    def test_libraries_of_the_player_are_replaced(self):
        library = lambda folder, *names: {n.lower(): Path(folder) / n for n in names}
        everything, own = link.choose(library("game", "mscorlib.dll", "netstandard.dll", "UnityEngine.dll", "Zed.dll", "Game.dll"),
                                      library("aot", "mscorlib.dll", "System.dll"), library("facades", "netstandard.dll"), library("engine", "UnityEngine.dll", "UnityEngine.Unused.dll"))
        self.assertEqual([p.as_posix() for p in own], ["game/Game.dll", "game/Zed.dll"])
        self.assertEqual({p.as_posix() for p in everything.values()},
                         {"game/Game.dll", "game/Zed.dll", "aot/mscorlib.dll", "aot/System.dll", "facades/netstandard.dll", "engine/UnityEngine.dll"})


class Generated(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for name in ("before", "after", "work"):
            (self.root / name).mkdir()
            (self.root / name / "Game.cpp").write_bytes(GAME.encode())
            (self.root / name / "Other.cpp").write_bytes(function("Other_Run_m" + A, "\trun();").encode())

    def edit(self, *changes, file="Game.cpp"):
        path = self.root / "after" / file
        text = edits.read(path)
        for old, new in changes:
            self.assertEqual(text.count(old), 1)
            text = text.replace(old, new)
        edits.write(path, text)
        return edits.make(self.root / "before", self.root / "after")

    def apply(self, changes, **more):
        edits.apply(self.root / "work", [("prueba", {"changes": changes, **more})], self.root / "keep")
        return edits.read(self.root / "work" / "Game.cpp")

    def test_names_are_kept_without_marks(self):
        changes = self.edit(("\tuse(L_0);", "\tif (L_0) Lid_Turn_m%s();\n\tuse(L_0);" % B))
        self.assertEqual(changes[0]["name"], "Box_Open_TisLid_t")
        self.assertIsNone(re.search(r"[0-9A-F]{40}", json.dumps(changes)))
        self.assertEqual(changes[0]["edits"], [{"line": 3, "column": 0, "cut": 0, "put": ["\tif (L_0) @{2:15}();", ""]}])
        self.assertEqual(self.apply(changes), edits.read(self.root / "after" / "Game.cpp"))

    def test_name_from_another_function(self):
        changes = self.edit(("\tuse(L_0);", "\tuse(L_0); List_Get_m%s(); Box_Fill_m%s_usage;" % (B, C)))
        self.assertIn("@{Box_Fill:2:1}(); @{Box_Fill_m}_usage;", json.dumps(changes))
        self.assertEqual(self.apply(changes), edits.read(self.root / "after" / "Game.cpp"))

    def test_text_at_the_end(self):
        edits.write(self.root / "after" / "Game.cpp", edits.read(self.root / "after" / "Game.cpp") + "\nvoid ours() { Box_Shut_m%s(); }\n" % B)
        changes = edits.make(self.root / "before", self.root / "after")
        self.assertEqual(changes, [{"file": "Game.cpp", "append": ["", "void ours() { @{Box_Shut_m}(); }", ""]}])
        text = self.apply(changes, include=["mine.h"])
        self.assertEqual(text, edits.read(self.root / "after" / "Game.cpp").replace('#include "a.h"\n', '#include "a.h"\n#include "mine.h"\n'))

    def test_change_between_functions_is_refused(self):
        with self.assertRaises(PortError):
            self.edit(("struct Box;", "struct Box; struct Mine;"))

    def test_only_what_differs_is_written(self):
        changes = self.edit(("\tuse(L_0);", "\tuse(1);"))
        other = self.root / "work" / "Other.cpp"
        raw = other.read_bytes()
        self.apply(changes)
        path = self.root / "work" / "Game.cpp"
        time = path.stat().st_mtime_ns
        self.apply(changes)
        self.assertEqual((path.stat().st_mtime_ns, other.read_bytes()), (time, raw))

    def test_dropping_a_change_restores_the_file(self):
        self.apply(self.edit(("\tuse(L_0);", "\tuse(1);")))
        edits.write(self.root / "after" / "Game.cpp", edits.read(self.root / "before" / "Game.cpp"))
        text = self.apply(self.edit(("run()", "walk()"), file="Other.cpp"))
        self.assertEqual(text, edits.read(self.root / "before" / "Game.cpp"))
        self.assertEqual([p.name for p in (self.root / "keep").iterdir()], ["Other.cpp"])


class Names(unittest.TestCase):
    """muse_names.gen.h: los nombres completos se buscan en el C++ de cada uno."""
    HOOK = "IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR Lid* MUSE_NAME(Box_Open) (Box*, int32_t, const RuntimeMethod*);\n"
    LINE = "IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR Lid * Box_Open_m%s (Box * __this, %s ___how0, const RuntimeMethod* method)%s\n"

    def write(self, *lines):
        with tempfile.TemporaryDirectory() as folder:
            hooks, cpp, out = (Path(folder) / n for n in ("hooks", "cpp", "out"))
            hooks.mkdir(), cpp.mkdir()
            (hooks / "a.h").write_text(self.HOOK, encoding="utf-8")
            for i, line in enumerate(lines):
                (cpp / ("%d.cpp" % i)).write_text(line, encoding="utf-8-sig")
            names.write(hooks, cpp, out)
            time = (out / names.FILE).stat().st_mtime_ns
            names.write(hooks, cpp, out)
            self.assertEqual((out / names.FILE).stat().st_mtime_ns, time)
            return (out / names.FILE).read_text(encoding="utf-8")

    def test_overload_is_chosen_by_its_types(self):
        text = self.write(self.LINE % (A, "int32_t", ";") + self.LINE % (B, "float", ";"), self.LINE % (A, "int32_t", "\n{\n}"))
        self.assertIn("#define MUSE_NAME_Box_Open Box_Open_m%s\n" % A, text)

    def test_none_or_two_stop(self):
        for lines in ([""], [self.LINE % (B, "float", ";")], [self.LINE % (A, "int32_t", ";"), self.LINE % (B, "int32_t", ";")]):
            self.assertRaises(PortError, self.write, *lines)


class Versioned(unittest.TestCase):
    """Los cambios que lleva el repositorio."""
    def test_files_are_complete_and_quote_no_generated_name(self):
        for port in PORTS:
            seen = set()
            for title, group in edits.load(port / "edits"):
                self.assertTrue(group["why"] and group["changes"], title)
                for name in group.get("include", []):
                    self.assertTrue((port / "hooks" / name).is_file() or (port.parent / name).is_file(), name)
                for change in group["changes"]:
                    key = change.get("name", change.get("file")), change.get("sha256")
                    self.assertNotIn(key, seen)
                    seen.add(key)
                    self.assertIsNone(edits.MARK.search(json.dumps(change)), title)

    def test_steps_depend_on_them(self):
        class Fake:
            game_port, tools, unity = PORTS[0], context.TOOLS, Path("unity")
        self.assertIn(PORTS[0] / "edits", convert.sources(Fake))


if __name__ == "__main__":
    unittest.main()
