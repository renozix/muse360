import re
import sys
import unittest
import xml.etree.ElementTree as ElementTree
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "ci"))
import progress  # noqa: E402

STATUS = """Actualizado el 2027-01-02.

| Parte | Hecho | Qué falta |
|---|---|---|
| Sonido & voz | 0 % | todo |
| Dibujo | 37 % | algo |
| Mandos | 100 % | nada |

En conjunto, alrededor del 45 %.
"""


class ProgressTest(unittest.TestCase):
    def test_reads_the_table(self):
        self.assertEqual(progress.read_status(STATUS), (45, "2027-01-02", [("Sonido & voz", 0), ("Dibujo", 37), ("Mandos", 100)]))

    def test_bad_tables(self):
        for bad in ("", STATUS.replace("En conjunto", "Total"), STATUS.replace("37 %", "137 %"), STATUS.replace("Actualizado", "Visto")):
            with self.assertRaises(progress.ProgressError):
                progress.read_status(bad)

    def test_one_block_per_percent(self):
        for name, theme in progress.THEMES.items():
            root = ElementTree.fromstring(progress.render(STATUS)["port-progress-%s.svg" % name])
            count = {theme["done"]: 0, theme["left"]: 0}
            for path in root.iter("{http://www.w3.org/2000/svg}path"):
                count[path.get("fill")] += path.get("d").count("M")
            self.assertEqual(count, {theme["done"]: 137, theme["left"]: 163})

    def test_images_are_up_to_date(self):
        for name, content in progress.render(progress.STATUS.read_text(encoding="utf-8")).items():
            self.assertEqual((progress.IMAGES / name).read_text(encoding="utf-8"), content, "corre python tools/ci/progress.py")

    def test_readme_uses_them(self):
        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        used = set(re.findall(r"docs/images/([\w-]+\.svg)", readme))
        self.assertEqual(used, set(progress.render(progress.STATUS.read_text(encoding="utf-8"))))


if __name__ == "__main__":
    unittest.main()
