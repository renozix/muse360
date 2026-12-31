"""Pruebas de compilar, juntar funciones, traducir pilas y copiar a la USB, con datos inventados."""
import json
import os
import struct
import sys
import tempfile
import types
import unittest
from pathlib import Path

import _path  # noqa: F401
from muse_port.errors import PortError
from muse_port.steps import compile as compiler
from muse_port.steps import package

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "port" / "build"))
import fold  # noqa: E402
import symbols  # noqa: E402

BLR, NOP = 0x4E800020, 0x60000000
BASE = 0x82000000


def bl(here, to):
    return 0x48000001 | (to - here) & 0x3FFFFFC


def generated(name, digit):
    return "%s_m%s_gshared" % (name, digit * 40)


def elf(text, symbols, base=BASE, data=(), frames=b""):
    """Un ELF mínimo. symbols: (nombre, desplazamiento, tamaño, ligadura, sección 1 o 2)."""
    strings, table = b"\0", bytes(16)
    for name, at, size, bind, section in symbols:
        start = 0 if section == 0 else (base if section == 1 else 0x90000000) + at
        table += struct.pack(">IIIBBH", len(strings), start if base else at, size, bind << 4 | (2 if section == 1 else 1), 0, section)
        strings += name.encode() + b"\0"
    names = b"\0.text\0.data\0.eh_frame\0.symtab\0.strtab\0.shstrtab\0"
    parts = [(".text", 1, 6, base, struct.pack(">%dI" % len(text), *text), 0), (".data", 1, 3, 0x90000000, struct.pack(">%dI" % len(data), *data), 0),
             (".eh_frame", 1, 2, 0x8F000000, frames, 0), (".symtab", 2, 0, 0, table, 5), (".strtab", 3, 0, 0, strings, 0), (".shstrtab", 3, 0, 0, names, 0)]
    out, headers = bytearray(52), bytes(40)
    for name, kind, flags, address, blob, link in parts:
        headers += struct.pack(">10I", names.index(name.encode() + b"\0"), kind, flags, address, len(out), len(blob), link, 0, 4, 0)
        out += blob + bytes(-len(blob) % 4)
    struct.pack_into(">I", out, 32, len(out))
    struct.pack_into(">HH", out, 48, len(parts) + 1, len(parts))
    return bytes(out + headers)


A, B, C, D, E = (generated("F", d) for d in "ABCDE")


def program(extra=()):
    """A y B iguales; C llama a A y D llama a B, así que también lo son; E es distinta; main las usa todas."""
    at = lambda i: BASE + 4 * i
    text = [NOP, BLR, NOP, BLR, bl(at(4), at(0)), BLR, bl(at(6), at(2)), BLR, 0x38600001, BLR, bl(at(10), at(4)), bl(at(11), at(6)), bl(at(12), at(8)), BLR]
    names = [(A, 0, 8, 1, 1), (B, 8, 8, 1, 1), (C, 16, 8, 1, 1), (D, 24, 8, 1, 1), (E, 32, 8, 1, 1), ("main", 40, 16, 1, 1), ("table", 0, 8, 1, 2)]
    return text, [*names, *extra], [at(2), at(6)]


class Fold(unittest.TestCase):
    def test_twins_follow_calls(self):
        text, names, data = program()
        found, spare = fold.twins(fold.Elf(elf(text, names, data=data)))
        self.assertEqual(found, {B: A, D: C})
        self.assertEqual(spare, 16)

    def test_ordinary_names_stay(self):
        text, names, data = program()
        names[1] = ("Hecha_a_mano", *names[1][1:])
        self.assertEqual(fold.twins(fold.Elf(elf(text, names, data=data)))[0], {})

    def test_call_to_an_empty_function_is_not_compared(self):
        text, names, data = program([("vacia", 8, 0, 1, 1)])
        self.assertEqual(fold.twins(fold.Elf(elf(text, names, data=data)))[0], {B: A})

    def test_functions_that_catch_stay(self):
        text, names, data = program()
        common = struct.pack(">II", 16, 0) + b"\1zLR\0" + bytes(7)
        start = len(common)
        there = 0x8F000000 + start + 8
        entry = struct.pack(">IIi", 12, start + 4, BASE + 8 - there) + bytes(4)
        frames = common + entry + bytes(8)
        self.assertEqual(fold.Elf(elf(text, names, frames=frames)).catchers(), {BASE + 8})
        self.assertEqual(fold.twins(fold.Elf(elf(text, names, data=data, frames=frames)))[0], {})

    def test_conditional_jump_out_of_the_function(self):
        text = [0x41820008, BLR, NOP, BLR]                  # beq a la función siguiente
        self.assertIsNone(fold.body(fold.Elf(elf(text, [(A, 0, 8, 1, 1)])), BASE, 8, BASE, 52))

    def test_renamed_object(self):
        text, names, _ = program()
        names.append((B, 0, 0, 1, 0))
        out = fold.renamed(elf(text, names, base=0), {B.encode(): A.encode()})
        table = next(s for s in fold.Elf(out).sections if s[1] == 2)
        rows = [struct.unpack_from(">IIIBBH", out, table[4] + 16 * i) for i in range(1, len(names) + 1)]
        text_of = lambda r: fold.Elf(out).text(fold.Elf(out).sections[5][4] + r[0])
        self.assertEqual([text_of(r) for r in rows if text_of(r) in (A, B)], [A, A, A])
        self.assertEqual([r[3] >> 4 for r in rows if text_of(r) == A], [1, 2, 1])      # la primera manda, la copia es débil, la referencia no cambia
        self.assertEqual(fold.renamed(elf(text, names, base=0), {b"otra": b"una"}), elf(text, names, base=0))

    def folded(self, wrong=0):
        """El mismo programa sin B ni D, como lo dejaría el enlazador."""
        at = lambda i: BASE + 4 * i
        text = [NOP, BLR, bl(at(2), at(0)), BLR, 0x38600001, BLR, bl(at(6), at(2)), bl(at(7), at(2 + wrong)), bl(at(8), at(4)), BLR]
        names = [(A, 0, 8, 1, 1), (C, 8, 8, 1, 1), (E, 16, 8, 1, 1), ("main", 24, 16, 1, 1), ("table", 0, 8, 1, 2)]
        return elf(text, names, data=[at(0), at(2)])

    def test_check(self):
        text, names, data = program()
        before = fold.Elf(elf(text, names, data=data))
        twins = fold.twins(before)[0]
        wrong, looked, detours = fold.differences(before, fold.Elf(self.folded()), twins)
        self.assertEqual((wrong, detours), ([], 0))
        self.assertEqual(looked, 5)
        wrong, _, _ = fold.differences(before, fold.Elf(self.folded(wrong=2)), twins)
        self.assertEqual(len(wrong), 1)
        self.assertIn("main", wrong[0])


class Symbols(unittest.TestCase):
    def test_translate(self):
        table = symbols.functions("82000010 T uno(int)\n82000040 t dos\n90000000 D dato\n         U falta\n")
        log = ["otra cosa", "pila: 82000014", "pila: 82000040\r\n", "pila: 81000000", "pila: hilo 3"]
        self.assertEqual(list(symbols.translate(log, table)), ["82000014 uno(int)+0x4", "82000040 dos+0x0", "81000000 ?", "pila: hilo 3"])


RULES = {"fast": ["Juego", "Juego2"], "fast_generics": ["Cosas.Lista`1<System.Object>"]}


class Compile(unittest.TestCase):
    def test_owner(self):
        names = {"Juego", "Juego2", "Juego.Sonido"}
        for file, want in {"Juego.cpp": "Juego", "Juego13.cpp": "Juego", "Juego21.cpp": "Juego2", "Juego_CodeGen.c": "Juego", "Juego.Sonido.cpp": "Juego.Sonido",
                           "Generics7.cpp": "Generics"}.items():
            self.assertEqual(compiler.owner(file, names), want)

    def test_level(self):
        method = "// System.Void %s::Poner(T)\nIL2CPP_EXTERN_C IL2CPP_METHOD_ATTR void Lista_Poner (int32_t a)%s\n"
        here, there = method % ("Cosas.Lista`1<System.Object>", "\n{\n}"), method % ("Cosas.Lista`1<System.Object>", " ;")
        level = lambda name, text="": compiler.level(name, lambda: text, {"Juego", "Otro"}, RULES)
        self.assertEqual([level("Juego3.cpp"), level("Juego_CodeGen.c"), level("Otro.cpp")], ["-O2", "-Os", "-Os"])
        self.assertEqual(level("Generics4.cpp", here), "-O2")
        self.assertEqual(level("Generics4.cpp", there), "-Os")          # solo la declara: está en otro archivo
        self.assertEqual(level("Generics4.cpp", here.replace("Object>", "Int32>")), "-Os")

    def test_only_what_changes(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name, text in {"cpp/Juego.cpp": '#include "propio.h"\n', "cpp/Otro.cpp": "int a;\n", "cpp/Juego_CodeGen.c": "", "cpp/Otro_CodeGen.c": "",
                               "hooks/propio.h": '#include "dentro.h"\n', "hooks/dentro.h": "1\n", "runtime/src/a.h": "", "tools/runtime/include/b.h": ""}.items():
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text(text, encoding="utf-8")
            for name in ("runtime/cc.sh", "runtime/dot64.sed", "runtime/flags.sh", "runtime/flags/generated.flags", "build/compile.sh"):
                (root / "tools" / name).parent.mkdir(parents=True, exist_ok=True)
                (root / "tools" / name).write_text("", encoding="utf-8")
            ctx = types.SimpleNamespace(root=root, work=root / "work", tools=root / "tools", cpp=root / "cpp", runtime=root / "runtime", game_code=root / "code",
                                        game_port=root, names=root / "names", settings={"compile": {"fast": ["Juego"], "fast_generics": []}})
            keys = lambda: {name: key for _, key, name, _ in compiler.plan(ctx)}
            before = keys()
            self.assertEqual(before, keys())
            (root / "hooks/dentro.h").write_text("2\n", encoding="utf-8")
            self.assertEqual([n for n, k in keys().items() if before[n] != k], ["Juego.cpp"])
            (root / "runtime/src/a.h").write_text("2\n", encoding="utf-8")
            self.assertFalse(set(before.values()) & set(keys().values()))
            (root / "code").mkdir()
            (root / "code/atajos.h").write_text('#include "../motor/lejos.h"\n', encoding="utf-8")
            (root / "motor").mkdir()
            (root / "motor/lejos.h").write_text("1\n", encoding="utf-8")
            self.assertIn((root / "motor/lejos.h").resolve(), compiler.sources(ctx))
            ctx.settings["compile"]["fast"] = ["Falta"]
            with self.assertRaises(PortError):
                compiler.plan(ctx)


class Package(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root, self.said = Path(folder.name), []
        self.run_folder, self.usb = self.root / "run", self.root / "usb" / "muse360"
        self.write("run/default.xex", b"programa"), self.write("run/Data/Metadata/m.dat", b"meta"), self.write("run/datos/d/1.mub", b"uno"), self.write("run/datos/d/2.mub", b"dos")
        self.usb.parent.mkdir()

    def write(self, name, data):
        (self.root / name).parent.mkdir(parents=True, exist_ok=True)
        (self.root / name).write_bytes(data)

    def mirror(self):
        package.mirror(self.run_folder, self.usb, self.said.append)

    def test_copies_only_what_changed_and_keeps_what_is_yours(self):
        self.mirror()
        self.assertEqual({n: p.read_bytes() for n, p in package.listing(self.usb).items()}, {n: p.read_bytes() for n, p in package.listing(self.run_folder).items()})
        mine = {"save/a.sav": b"partida", "importar.sav": b"de PC", "default.log": b"registro"}
        for name, data in mine.items():
            self.write("usb/muse360/" + name, data)
        self.write("usb/muse360/datos/x/viejo.mub", b"sobra")
        (self.run_folder / "datos/d/2.mub").unlink()
        self.write("run/datos/d/1.mub", b"otro mas largo")
        self.mirror()
        for name, data in mine.items():
            self.assertEqual((self.usb / name).read_bytes(), data)
        self.assertEqual(sorted(package.listing(self.usb / "datos")), ["d/1.mub"])
        self.assertFalse((self.usb / "datos/x").exists())
        self.assertIn("1 archivos copiados", self.said[-1])

    def test_program_is_compared_by_content(self):
        self.mirror()
        t = (self.run_folder / "default.xex").stat()
        self.write("run/default.xex", b"PROGRAMA")
        os.utime(self.run_folder / "default.xex", (t.st_atime, t.st_mtime))
        self.mirror()
        self.assertEqual((self.usb / "default.xex").read_bytes(), b"PROGRAMA")

    def test_nothing_to_copy(self):
        (self.run_folder / "default.xex").unlink()
        with self.assertRaises(PortError):
            self.mirror()
        self.assertFalse(self.usb.exists())

    def test_never_goes_through_a_link(self):
        self.write("aparte/importante.txt", b"no se toca")
        self.usb.mkdir()
        try:
            os.symlink(self.root / "aparte", self.usb / "datos", target_is_directory=True)
        except OSError:
            self.skipTest("este usuario no puede crear enlaces")
        with self.assertRaises(PortError):
            self.mirror()
        self.assertTrue((self.root / "aparte/importante.txt").is_file())

    def test_clock_of_fat(self):
        source, target = self.run_folder / "default.xex", self.root / "copia"
        target.write_bytes(source.read_bytes())
        now = source.stat().st_mtime
        for gap, want in ((0, True), (1.5, True), (3601, True), (30, False)):
            os.utime(target, (now, now + gap))
            self.assertEqual(package.same(source, target), want)

    def test_run_folder(self):
        ctx = types.SimpleNamespace(run=self.root / "out", metadata=self.root / "metadata", streaming=self.root / "streaming", content=self.root / "content",
                                    temp=self.root / "temp", log=self.said.append)
        self.write("metadata/Metadata/global-metadata.dat", b"m"), self.write("streaming/aa/catalog.json", b"{}"), self.write("content/inicio.txt", b"x")
        self.write("temp/fold/default.xex", b"p"), self.write("out/datos/viejo", b"sobra")
        package.run(ctx)
        self.assertEqual(sorted(package.listing(ctx.run)), ["Data/Metadata/global-metadata.dat", "Data/StreamingAssets/aa/catalog.json", "datos/inicio.txt", "default.xex"])
        self.assertTrue(all(p.exists() for p in package.outputs(ctx)))
        self.write("metadata/StreamingAssets/aa/catalog.json", b"repetido")
        with self.assertRaises(PortError):
            package.run(ctx)

    def test_drive_letter(self):
        for bad in ("", "FF", "C:\\Users", "1"):
            with self.assertRaises(PortError):
                package.copy_to_usb(types.SimpleNamespace(run=self.run_folder, log=print, suffix=""), bad)


if __name__ == "__main__":
    unittest.main()
