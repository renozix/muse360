import io
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "ci"))
import package  # noqa: E402
import release  # noqa: E402


class CommitTest(unittest.TestCase):
    def test_subjects(self):
        self.assertEqual(release.parse_commit("feat: algo"), ("feat", False, "algo"))
        self.assertEqual(release.parse_commit("fix(convert): algo"), ("fix", False, "algo"))
        self.assertEqual(release.parse_commit("feat!: algo"), ("feat", True, "algo"))
        for bad in ("algo", "Feat: algo", "feat:algo", "feat: ", "nuevo: algo", "feat: a\nb"):
            self.assertIsNone(release.parse_commit(bad), bad)

    def test_next_version(self):
        def after(current, *subjects):
            return release.next_version(current, subjects)
        self.assertIsNone(after("0.1.0"))
        self.assertIsNone(after("0.1.0", "docs: a", "ci: b", "sin formato"))
        self.assertEqual(after("0.1.9", "docs: a", "fix: b"), "0.1.10")
        self.assertEqual(after("0.1.0", "perf: a"), "0.1.1")
        self.assertEqual(after("0.1.3", "fix: a", "feat: b"), "0.2.0")
        self.assertEqual(after("0.1.3", "fix!: a"), "0.2.0")
        self.assertEqual(after("1.2.3", "feat: a"), "1.3.0")
        self.assertEqual(after("1.2.3", "docs!: a"), "2.0.0")

    def test_bad_versions(self):
        for bad in ("1.2", "v1.2.3", "01.2.3", "1.2.3-rc1", ""):
            with self.assertRaises(release.ReleaseError):
                release.parse_version(bad)


class ChangelogTest(unittest.TestCase):
    COMMITS = ["feat: añadir algo (#7)", "docs: nada", "fix: arreglar (#8)", "feat!: romper"]

    def test_section(self):
        section = release.changelog_section("0.2.0", "2027-01-02", self.COMMITS)
        self.assertTrue(section.startswith("## 0.2.0 (2027-01-02)\n\n### Cambios incompatibles\n\n- Romper\n"))
        self.assertIn("- Añadir algo ([#7](https://github.com/RenoZix/muse360/pull/7))", section)
        self.assertNotIn("nada", section)

    def test_titles_are_plain_text(self):
        section = release.changelog_section("0.2.0", "2027-01-02", ["fix: aceptar <pack> y __init__ de @alguien con `<uid>` [x] (#9)"])
        self.assertIn(r"- Aceptar \<pack\> y \_\_init\_\_ de @<!-- -->alguien con `<uid>` \[x\] ([#9](", section)

    def test_insert_and_read(self):
        old = "# Cambios\n\nTexto.\n\n## 0.1.0 (2026-12-29)\n\nPrimera.\n"
        new = release.insert_section(old, release.changelog_section("0.2.0", "2027-01-02", self.COMMITS))
        self.assertLess(new.index("## 0.2.0"), new.index("## 0.1.0"))
        self.assertEqual(release.read_section(new, "0.1.0"), "Primera.\n")
        self.assertNotIn("Primera", release.read_section(new, "0.2.0"))
        with self.assertRaises(release.ReleaseError):
            release.read_section(new, "0.3.0")


class ProjectTest(unittest.TestCase):
    """El ciclo entero en un repositorio de mentira."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()
        self.git("init", "-q", "-b", "main")
        module = self.root / "tools" / "convert" / "muse_convert"
        module.mkdir(parents=True)
        (module / "__init__.py").write_bytes(b'"""Conversor."""\n\n__version__ = "0.1.0"\n')
        (self.root / "VERSION").write_bytes(b"0.1.0\n")
        (self.root / "CHANGELOG.md").write_bytes("# Cambios\n\n## 0.1.0 (2026-12-29)\n\nPrimera versión.\n".encode("utf-8"))
        self.project = release.Project(self.root)
        self.commit("feat: empezar")

    def git(self, *args):
        base = ("-c", "user.name=Prueba", "-c", "user.email=prueba@example.com", "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false")
        return subprocess.run(("git",) + base + args, cwd=self.root, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout.decode("utf-8")

    def commit(self, subject):
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", subject)
        return self.git("rev-parse", "HEAD").strip()

    def test_cycle(self):
        self.commit("docs: después")
        self.assertEqual(self.project.plan(), {"publish": "0.1.0", "next": ""})
        # Si la publicación falla, el arreglo la desbloquea y además queda en la versión siguiente.
        self.commit("fix: arreglar la ñ (#3)")
        self.assertEqual(self.project.plan(), {"publish": "0.1.0", "next": "0.1.1"})
        self.git("tag", "v0.1.0")
        self.assertEqual(self.project.plan(), {"publish": "", "next": "0.1.1"})
        self.assertEqual(self.project.bump("2027-01-02"), "0.1.1")
        self.assertIn("Arreglar la ñ", (self.root / "CHANGELOG.md").read_text(encoding="utf-8"))
        self.commit("chore: publicar la versión 0.1.1 (#4)")
        self.assertEqual(self.project.plan(), {"publish": "0.1.1", "next": ""})

    def test_version_pull_request(self):
        self.git("tag", "v0.1.0")
        self.commit("fix: uno (#3)")
        self.assertEqual(self.project.check_pr("main"), "la versión no cambia")
        self.git("switch", "-q", "-c", "release/next")
        self.project.bump("2027-01-02")
        self.commit("chore: publicar la versión 0.1.1")
        self.assertIn("0.1.1", self.project.check_pr("main"))
        # Entra otro cambio y la rama se pone al día con un merge en vez de rehacerse.
        self.git("switch", "-q", "main")
        self.commit("fix: dos (#4)")
        self.git("switch", "-q", "release/next")
        self.git("merge", "-q", "--no-edit", "main")
        with self.assertRaisesRegex(release.ReleaseError, "CHANGELOG"):
            self.project.check_pr("main")
        self.git("switch", "-q", "main")
        self.commit("feat: tres (#5)")
        self.git("switch", "-q", "release/next")
        self.git("merge", "-q", "--no-edit", "main")
        with self.assertRaisesRegex(release.ReleaseError, "0.2.0"):
            self.project.check_pr("main")

    def test_nothing_to_bump(self):
        self.git("tag", "v0.1.0")
        with self.assertRaises(release.ReleaseError):
            self.project.bump("2027-01-02")

    def test_mismatch(self):
        (self.root / "VERSION").write_bytes(b"0.2.0\n")
        with self.assertRaises(release.ReleaseError):
            self.project.check()


class TextTest(unittest.TestCase):
    def run_text(self, title, body):
        with mock.patch.dict(os.environ, {"TITLE": title, "BODY": body}):
            with mock.patch.object(sys, "stdout", io.TextIOWrapper(io.BytesIO())), mock.patch.object(sys, "stderr", io.TextIOWrapper(io.BytesIO())):
                return release.main(["text"])

    def test_text(self):
        self.assertEqual(self.run_text("fix: algo", "## Qué cambia\r\n\r\nAlgo."), 0)
        self.assertEqual(self.run_text("algo", ""), 1)
        self.assertEqual(self.run_text("fix: algo [Skip CI]", ""), 1)
        self.assertEqual(self.run_text("fix: algo", "texto\r\nskip-checks: true"), 1)


class RepositoryTest(unittest.TestCase):
    def test_versions_match(self):
        release.Project().check()

    def test_x360_reads_the_version_file(self):
        text = (ROOT / "runtime" / "plat" / "x360" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("VERSION ${MUSE_VERSION}.0)", text)

    def test_zip_is_reproducible(self):
        with tempfile.TemporaryDirectory() as tmp:
            one, two = Path(tmp) / "1.zip", Path(tmp) / "2.zip"
            package.write_zip(one, [("b", b"2"), ("a", b"1")])
            package.write_zip(two, [("a", b"1"), ("b", b"2")])
            self.assertEqual(one.read_bytes(), two.read_bytes())
            self.assertEqual(zipfile.ZipFile(one).namelist(), ["a", "b"])

    def test_converter_files(self):
        names = [name for name, _ in package.converter_entries(ROOT, "1.2.3")]
        self.assertIn("muse360-1.2.3-conversor/tools/convert/muse360_convert.py", names)
        self.assertIn("muse360-1.2.3-conversor/tools/save/muse360_save.py", names)
        self.assertIn("muse360-1.2.3-conversor/LICENSE", names)
        self.assertIn("muse360-1.2.3-conversor/LEEME.txt", names)
        self.assertFalse([name for name in names if "local/" in name or "__pycache__" in name])


if __name__ == "__main__":
    unittest.main()
