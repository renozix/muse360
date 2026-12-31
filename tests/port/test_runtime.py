import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import _path
from muse_port import edits
from muse_port.errors import PortError
from muse_port.steps import runtime

RUNTIME = Path(edits.__file__).resolve().parents[1] / "runtime"


def options(name):
    text = (RUNTIME / "flags" / name).read_text(encoding="utf-8")
    return [line for line in text.splitlines() if line.strip() and not line.startswith("#")]


class Edits(unittest.TestCase):
    def test_every_file_belongs_to_one_group(self):
        seen = {}
        for title, group in edits.load(RUNTIME / "edits"):
            self.assertGreater(len(group["why"]), 40, title)
            for change in group["changes"]:
                self.assertNotIn(change["file"], seen)
                seen[change["file"]] = title
                self.assertTrue(change["file"].startswith(tuple(runtime.FOLDERS)))
                self.assertRegex(change["sha256"], "^[0-9a-f]{64}$")

    def test_bdwgc_changes_say_whose_it_is(self):
        for title, group in edits.load(RUNTIME / "edits"):
            if any("bdwgc" in c["file"] for c in group["changes"]):
                self.assertIn("THIRD_PARTY_NOTICES.md", group["why"], title)


class Flags(unittest.TestCase):
    def test_generated_code_sees_the_same_runtime(self):
        """El C++ generado y libil2cpp comparten estructuras: las definiciones tienen que ser las mismas.
        Las dos que se apartan solo cambian el interior del recolector."""
        defines = lambda name: {o for o in options(name) if o.startswith("-D")} - {"-DUSE_MUNMAP=1", "-DJAVA_FINALIZATION=1"}
        self.assertEqual(defines("runtime.flags"), defines("generated.flags"))

    def test_only_known_placeholders(self):
        for name, known in ("runtime.flags", {"SOURCE", "COMPAT", "XSDK"}), ("generated.flags", {"SOURCE", "COMPAT", "XSDK", "CPP"}):
            self.assertEqual(set(re.findall(r"@(\w+)@", "\n".join(options(name)))), known)


class Sync(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.origin, self.target = Path(self.temp.name) / "unity", Path(self.temp.name) / "src"
        for folder in runtime.FOLDERS:
            (self.origin / folder).mkdir(parents=True)
            (self.origin / folder / "a.c").write_bytes(b"int a;\r\n")

    def test_writes_only_what_changes(self):
        changed = {"libil2cpp/a.c": ("int a;\n", "int b;\n")}
        self.assertEqual(runtime.sync(self.origin, self.target, changed), len(runtime.FOLDERS))
        self.assertEqual((self.target / "libil2cpp/a.c").read_bytes(), b"int b;\n")
        self.assertEqual((self.target / "external/zlib/a.c").read_bytes(), b"int a;\r\n")
        (self.target / "libil2cpp/old.c").write_bytes(b"")
        self.assertEqual(runtime.sync(self.origin, self.target, changed), 0)
        self.assertFalse((self.target / "libil2cpp/old.c").exists())
        self.assertEqual(runtime.sync(self.origin, self.target, {}), 1)
        self.assertEqual((self.origin / "libil2cpp/a.c").read_bytes(), b"int a;\r\n")

    def test_incomplete_unity(self):
        shutil.rmtree(self.origin / "external/zlib")
        with self.assertRaises(PortError):
            runtime.sync(self.origin, self.target, {})


@unittest.skipUnless(os.name == "posix" and shutil.which("bash"), "los guiones corren en Linux")
class Scripts(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name)

    def stubs(self, text):
        (self.folder / "names").write_text(text)
        done = subprocess.run(["bash", str(RUNTIME / "stubs.sh"), str(self.folder / "names"), str(self.folder / "stubs.c")], capture_output=True, text=True)
        out = self.folder / "stubs.c"
        return done.returncode, re.findall(r"^STUB\((\w+)\)$", out.read_text(), re.M) if out.exists() else None, done.stdout

    def test_stubs_from_a_linker_log(self):
        log = "ld: a.o: in function `Native_Call':\na.c:(.text+0x4): undefined reference to `lib_open'\nb.c:(.text+0x8): undefined reference to `lib_close'\nld: b.o: more undefined references to `lib_open' follow\n"
        self.assertEqual(self.stubs(log)[:2], (0, ["lib_close", "lib_open"]))

    def test_stubs_from_a_list(self):
        self.assertEqual(self.stubs("lib_b\nlib_a\r\nlib_b\n")[:2], (0, ["lib_a", "lib_b"]))
        self.assertEqual(self.stubs("")[:2], (0, []))

    def test_missing_code_of_ours_is_an_error(self):
        for name in "muse_open", "xsdk_log_write", "_ZN3Foo3barEv":
            code, names, said = self.stubs("lib_a\n%s\n" % name)
            self.assertNotEqual(code, 0)
            self.assertIsNone(names)
            self.assertIn(name, said)
        code, _, said = self.stubs("undefined reference to `Foo::bar(int)'\n")
        self.assertNotEqual(code, 0)
        self.assertIn("Foo::bar(int)", said)

    def test_flags_with_spaces_and_without_cpp_options(self):
        script = 'source "$1"; SOURCE="/a b" COMPAT=/c XSDK=/d; read_flags "$2"; printf "%s\\n" "${flags[@]}"; echo ---; printf "%s\\n" "${cflags[@]}"'
        done = subprocess.run(["bash", "-c", script, "x", str(RUNTIME / "flags.sh"), str(RUNTIME / "flags" / "runtime.flags")], capture_output=True, text=True, check=True)
        cpp, c = (part.strip().splitlines() for part in done.stdout.split("---"))
        self.assertIn("-I/a b/libil2cpp", cpp)
        self.assertEqual([o for o in cpp if o not in c], ["-std=gnu++11", "-fno-rtti"])
        done = subprocess.run(["bash", "-c", script.replace("/a b", "/a&b#c"), "x", str(RUNTIME / "flags.sh"), str(RUNTIME / "flags" / "runtime.flags")], capture_output=True, text=True, check=True)
        self.assertIn("-I/a&b#c/libil2cpp", done.stdout.splitlines())

    def test_workspace_belongs_to_one_copy(self):
        script = 'source "$1"; claim; mkdir -p "$MUSE_LINUX_WORK/x/obj"; renew "$MUSE_LINUX_WORK/x" obj; ls "$MUSE_LINUX_WORK/x/obj"; touch "$MUSE_LINUX_WORK/x/obj/a.o"'
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            def run(work):
                env = {**os.environ, "MUSE_LINUX_WORK": str(root / "work"), "MUSE_WORK": work, "XSDK_ROOT": str(root), "XSDK_TOOLCHAIN": str(root / "gcc")}
                return subprocess.run(["bash", "-c", script, "x", str(RUNTIME / "workspace.sh")], env=env, capture_output=True, text=True)
            missing = run("/uno")                                   # sin compilador se para antes de borrar nada
            self.assertEqual((missing.returncode, "XSDK_ROOT" in missing.stdout), (1, True))
            (root / "gcc" / "bin").mkdir(parents=True), (root / "build").mkdir()
            (root / "build" / "libxsdk.a").write_text("", encoding="utf-8")
            gcc = root / "gcc" / "bin" / "powerpc-xsdk-elf-gcc"
            gcc.write_text("", encoding="utf-8")
            self.assertEqual([run("/uno").stdout, run("/uno").stdout], ["", "a.o\n"])
            other = run("/dos")
            self.assertEqual(other.returncode, 1)
            self.assertIn("MUSE_LINUX_WORK", other.stdout)
            gcc.write_text("otro", encoding="utf-8")
            self.assertEqual(run("/uno").stdout, "")
            (root / "work" / "owner.txt").unlink()                  # con objetos de no se sabe quién
            self.assertEqual(run("/uno").returncode, 1)
            self.assertTrue((root / "work" / "x" / "obj" / "a.o").is_file())

    def test_dot64(self):
        """Se repite la comparación entera solo si el patrón es de 64 bits y no es una escritura condicional."""
        line = "\t%s 9,10,11\t # 12\t[c=4 l=4]  %s\n"
        text = "".join(line % o for o in (("and.", "anddi3_dot"), ("and.", "andsi3_dot"), ("extsw.", "extendsidi2_dot"), ("add", "adddi3")))
        done = subprocess.run(["sed", "-E", "-f", str(RUNTIME / "dot64.sed")], input=text, capture_output=True, text=True, check=True)
        self.assertEqual(done.stdout.count("cmpdi 0,9,0"), 1)
        self.assertTrue(done.stdout.splitlines()[1].startswith("\tcmpdi 0,9,0"))


if __name__ == "__main__":
    unittest.main()
