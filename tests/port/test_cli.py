"""Pruebas del orden de los pasos, de las marcas de lo que está al día y del doctor."""
import contextlib
import io
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

import _path  # noqa: F401
from muse_port import cli, context, requirements, stamps
from muse_port.errors import PortError


class Build(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        self.ctx, self.ran, self.asked, self.modules = types.SimpleNamespace(root=root / "repo", work=root, stamps=root / "stamps", version="2021"), [], [], {}
        for name, needs in (("uno", []), ("dos", ["uno"]), ("tres", [])):
            source, out = root / (name + ".in"), root / (name + ".out")
            source.write_text("a", encoding="utf-8")
            self.modules[name] = types.SimpleNamespace(__file__=__file__, TITLE=name, NEEDS=needs, sources=lambda ctx, s=source: [s, "texto"], outputs=lambda ctx, o=out: [o],
                                                       run=lambda ctx, n=name, o=out: (self.ran.append(n), o.write_text("b", encoding="utf-8")))
        for target, value in (("step", self.modules.__getitem__), ("ORDER", list(self.modules)), ("ready", lambda ctx: self.asked.append(1))):
            patch = mock.patch.object(cli, target, value)
            patch.start()
            self.addCleanup(patch.stop)

    def build(self, *args):
        self.ran.clear()
        with contextlib.redirect_stdout(io.StringIO()):
            cli.build(self.ctx, *args)
        return list(self.ran)

    def test_only_what_is_stale(self):
        self.assertEqual(self.build(), ["uno", "dos", "tres"])
        self.assertEqual(self.build(), [])
        self.assertEqual(len(self.asked), 1)               # se mira Linux una vez, y solo si hay algo que hacer
        (self.ctx.work / "uno.in").write_text("más", encoding="utf-8")
        self.assertEqual(self.build(), ["uno", "dos"])
        (self.ctx.work / "tres.out").unlink()
        self.assertEqual(self.build(), ["tres"])

    def test_choices(self):
        self.build()
        self.assertEqual(self.build("dos"), ["dos"])
        self.assertEqual(self.build(None, "dos"), ["dos", "tres"])
        self.assertEqual(self.build(), [])

    def test_source_changed_while_running(self):
        run = self.modules["uno"].run
        self.modules["uno"].run = lambda ctx: (run(ctx), (ctx.work / "uno.in").write_text("editado", encoding="utf-8"))
        self.build()
        self.assertFalse(stamps.fresh(self.ctx, "uno", self.modules["uno"]))

    def test_source_that_is_not_there(self):
        self.build()
        (self.ctx.work / "uno.in").unlink()
        self.assertFalse(stamps.fresh(self.ctx, "uno", self.modules["uno"]))

    def test_status_follows_the_needs(self):
        self.build()
        (self.ctx.work / "uno.in").write_text("más", encoding="utf-8")
        out = io.StringIO()
        with mock.patch.object(cli, "Context", lambda: self.ctx), contextlib.redirect_stdout(out):
            cli.main(["status"])
        self.assertEqual([line.split(None, 1)[1] for line in out.getvalue().splitlines()], ["pendiente", "pendiente", "al día"])

    def test_a_folder_holds_one_version(self):
        self.ctx.version = "2021"
        cli.own_folder(self.ctx, write=True)
        cli.own_folder(self.ctx)
        self.ctx.version = "6.10"
        self.assertRaises(PortError, cli.own_folder, self.ctx)
        (self.ctx.work / "version.txt").unlink()
        cli.own_folder(self.ctx)                           # vacía: vale para cualquiera
        self.build()
        self.assertRaises(PortError, cli.own_folder, self.ctx)      # con sellos y sin marca es de cuando solo había una

    def test_missing_output(self):
        self.modules["dos"].run = lambda ctx: None
        with self.assertRaises(PortError):
            self.build()
        self.assertTrue(stamps.fresh(self.ctx, "uno", self.modules["uno"]))
        self.assertFalse(stamps.fresh(self.ctx, "dos", self.modules["dos"]))


class Paths(unittest.TestCase):
    def test_env_file(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / ".env"
            path.write_text('# nota\nMUSE_WSL = Debian\nMUSE_GAME="D:/con espacios"\nsin igual\n', encoding="utf-8")
            self.assertEqual(context.read_env(path), {"MUSE_WSL": "Debian", "MUSE_GAME": "D:/con espacios"})
            self.assertEqual(context.read_env(Path(folder) / "no"), {})

    def test_versions_do_not_share_anything(self):
        with mock.patch.object(context, "read_env", lambda path: {}):
            old, new = context.Context({}), context.Context({"MUSE_VERSION": "6.10"})
            self.assertRaises(PortError, context.Context, {"MUSE_VERSION": "6.9"})
        self.assertEqual((old.version, old.suffix, new.suffix), ("2021", "", "_610"))
        for name in ("game_code", "work"):
            self.assertNotEqual(getattr(old, name), getattr(new, name))
        for key in ("title_id", "steam", "copy"):
            self.assertNotEqual(old.settings[key], new.settings[key])
        with mock.patch.object(context.sys, "platform", "win32"):
            old.call = new.call = lambda *a, **k: "/home/x"
            self.assertEqual((old.linux["MUSE_LINUX_WORK"], new.linux["MUSE_LINUX_WORK"]), ("/home/x/muse_port", "/home/x/muse_port_610"))


class Call(unittest.TestCase):
    def test_missing_program(self):
        for log in (None, "x"):
            with tempfile.TemporaryDirectory() as folder, self.assertRaises(PortError):
                context.Context({"MUSE_WORK": folder}).call(["no-existe-este-programa"], log=log)

    def test_warnings_of_wsl(self):
        with mock.patch.object(context.sys, "platform", "win32"), mock.patch.object(context, "read_env", lambda path: {}):
            for answer, home in (("/home/x", "/home/x"), ("wsl: Failed to translate 'Z:'\n/home/x", "/home/x")):
                ctx = context.Context({"MUSE_WORK": "x"})
                ctx.call = lambda *a, **k: answer
                self.assertEqual(ctx.linux["MUSE_LINUX_WORK"], home + "/muse_port")
            for given, want in (("~/otra", "/home/x/otra"), ("/datos/otra/", "/datos/otra"), ("otra", None), ("C:/otra", None)):
                ctx = context.Context({"MUSE_WORK": "x", "MUSE_LINUX_WORK": given})
                ctx.call = lambda *a, **k: "/home/x"
                if want:
                    self.assertEqual(ctx.linux["MUSE_LINUX_WORK"], want)
                else:
                    self.assertRaises(PortError, lambda: ctx.linux)
            ctx = context.Context({"MUSE_WORK": "x"})
            ctx.call = lambda *a, **k: ""
            with self.assertRaises(PortError):
                ctx.linux

    def test_ready(self):
        for ok in (True, False):
            with mock.patch.object(requirements, "linux", lambda ctx: [("Linux (WSL)", ok, "detalle")]):
                if ok:
                    cli.ready(None)
                else:
                    self.assertRaises(PortError, cli.ready, None)


class Doctor(unittest.TestCase):
    def ctx(self, answer, **more):
        def script(*args, **options):
            if isinstance(answer, Exception):
                raise answer
            return answer
        return types.SimpleNamespace(tools=Path("t"), env={}, linux={"MUSE_LINUX_WORK": "/x"}, run=Path("no"), script=script, **more)

    def test_linux(self):
        good = requirements.linux(self.ctx("listo\n900000000\n"))
        self.assertEqual([ok for _, ok, _ in good], [True, True])
        self.assertEqual([ok for _, ok, _ in requirements.linux(self.ctx("aviso de WSL\nlisto\n1000\n"))], [True, False])
        for answer in ("env: can't execute 'bash'\n", "", PortError("no responde"), FileNotFoundError("wsl.exe")):
            (title, ok, detail), = requirements.linux(self.ctx(answer))
            self.assertFalse(ok)
            self.assertIn("MUSE_WSL", detail)

    def test_a_broken_step_does_not_hide_the_rest(self):
        def test(module):
            def boom(ctx):
                raise PortError("roto")
            if module.endswith("uno"):
                return types.SimpleNamespace(doctor=boom)
            if module.endswith("dos"):
                raise ImportError(name="paquete")
            return types.SimpleNamespace(doctor=lambda ctx: [("bien", True, "")]) if module.endswith("tres") else types.SimpleNamespace()
        ctx = self.ctx("listo\n900000000\n", unity=Path("no"), work=Path(__file__).resolve().parent)
        with mock.patch.object(requirements, "ORDER", ["uno", "dos", "tres", "cuatro"]), mock.patch.object(requirements.importlib, "import_module", test):
            steps = requirements.check(ctx)[-3:]
        self.assertEqual([(t, ok) for t, ok, _ in steps], [("Paso uno", False), ("Paso dos", False), ("bien", True)])


if __name__ == "__main__":
    unittest.main()
