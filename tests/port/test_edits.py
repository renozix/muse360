"""Cambios por posición sobre C++ inventado."""
import json
import tempfile
import unittest
from pathlib import Path

import _path  # noqa: F401
from muse_port import edits
from muse_port.errors import PortError

HASH = "0123456789ABCDEF0123456789ABCDEF01234567"
OTHER = "F" * 40


def function(name, body, mark=HASH):
    return "IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR void %s_m%s (void* __this, const RuntimeMethod* method)\n{\n%s\n}" % (name, mark, body)


BEFORE = '#include "a.h"\n#include "b.h"\n\n' + function("Box_Open", "\tint32_t L_0 = Lid_Turn_m%s(4);\n\tuse(L_0);" % HASH) + "\n" + function("Box_Open", "\tuse(1);", OTHER) + "\n"
AFTER = BEFORE.replace("\tuse(L_0);", "\tif (L_0 > 2) again(Lid_Turn_m%s);\n\tuse(L_0 + 1);" % HASH)


class Edits(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for name, text in (("before", BEFORE), ("after", AFTER), ("work", BEFORE)):
            (self.root / name).mkdir()
            (self.root / name / "Game.cpp").write_text(text, encoding="utf-8", newline="\n")

    def groups(self, **more):
        return [("prueba", {"why": "prueba", "changes": edits.make(self.root / "before", self.root / "after"), **more})]

    def test_round_trip(self):
        edits.apply(self.root / "work", self.groups(), self.root / "keep")
        self.assertEqual(edits.read(self.root / "work" / "Game.cpp"), AFTER)

    def test_apply_twice(self):
        for _ in range(2):
            edits.apply(self.root / "work", self.groups(include=["mine.h"]), self.root / "keep")
        text = edits.read(self.root / "work" / "Game.cpp")
        self.assertEqual(text, AFTER.replace('#include "b.h"\n', '#include "b.h"\n#include "mine.h"\n'))

    def test_nothing_foreign_is_stored(self):
        text = json.dumps(self.groups())
        for foreign in (HASH, "Lid_Turn", "use(", "int32_t"):
            self.assertNotIn(foreign, text)

    def test_other_version_is_refused_and_left_alone(self):
        changed = BEFORE.replace("use(L_0)", "use(L_1)")
        (self.root / "work" / "Game.cpp").write_text(changed, encoding="utf-8", newline="\n")
        with self.assertRaises(PortError):
            edits.apply(self.root / "work", self.groups(), self.root / "keep")
        self.assertEqual(edits.read(self.root / "work" / "Game.cpp"), changed)

    def test_whole_file(self):
        for name, text in (("before", "one\ntwo\n"), ("after", "one\nour own\ntwo\n"), ("work", "one\ntwo\n")):
            (self.root / name / "plain.c").write_text(text, encoding="utf-8", newline="\n")
        edits.apply(self.root / "work", self.groups(), self.root / "keep")
        self.assertEqual(edits.read(self.root / "work" / "plain.c"), "one\nour own\ntwo\n")


if __name__ == "__main__":
    unittest.main()
