"""Sombreadores: lector, traductor, intérprete y biblioteca, con programas montados aquí a mano."""
import hashlib
import json
import math
import struct
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

import _path  # noqa: F401
from muse_port.errors import PortError
from muse_port.shaders import donor, dxbc, extract, interpret, pack
from muse_port.shaders.translate import Translator, Unsupported, as_float, constants

FILES = {name: number for number, name in dxbc.FILES.items()}


def number(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


def register(file, *index, mask=None, swizzle="xyzw"):
    """Un operando: con mask se escribe y con swizzle se lee."""
    if file in ("t", "s"):
        token = 0 if file == "s" else 2 | 1 << 2 | 0xE4 << 4
    elif mask:
        token = 2 | sum(1 << 4 + "xyzw".index(c) for c in mask)
    else:
        token = 2 | 1 << 2 | sum("xyzw".index(c) << 4 + 2 * i for i, c in enumerate(swizzle))
    return [token | FILES[file] << 12 | len(index) << 20, *index]


def literal(*values):
    return [2 | FILES["l"] << 12, *map(number, values)]


def instruction(op, *operands, control=0, extra=()):
    words = [w for o in operands for w in o] + list(extra)
    return [dxbc.OPCODES.index(op) | control << 11 | len(words) + 1 << 24, *words]


def signature(entries):
    head, names = struct.pack("<II", len(entries), 8), b""
    for name, index, system, place, mask in entries:
        head += struct.pack("<6I", 8 + 24 * len(entries) + len(names), index, system, 3, place, mask)
        names += name.encode() + b"\0"
    return head + names


def program(pixel, inputs, outputs, *body):
    code = [w for i in body for w in i]
    chunks = [(b"ISGN", signature(inputs)), (b"OSGN", signature(outputs)), (b"SHEX", struct.pack("<%dI" % (len(code) + 2), (0 if pixel else 1) << 16 | 0x50, len(code) + 2, *code))]
    at, offsets, data = 32 + 4 * len(chunks), [], b""
    for tag, content in chunks:
        offsets.append(at + len(data))
        data += tag + struct.pack("<I", len(content)) + content
    return b"DXBC" + bytes(16) + struct.pack("<3I", 1, at + len(data), len(chunks)) + struct.pack("<%dI" % len(offsets), *offsets) + data


VERTEX = program(False, [("POSITION", 0, 0, 0, 15), ("TEXCOORD", 0, 0, 1, 3)], [("SV_POSITION", 0, 1, 0, 15), ("TEXCOORD", 0, 0, 1, 3)],
                 instruction("dcl_constantbuffer", register("cb", 2, 4)),
                 instruction("dcl_output_siv", register("o", 0, mask="xyzw"), extra=[1]),
                 instruction("mov", register("o", 0, mask="xyzw"), register("v", 0)),
                 instruction("mad", register("o", 1, mask="xy"), register("v", 1), register("cb", 2, 3), register("cb", 2, 3, swizzle="zwzw")),
                 instruction("ret"))
PIXEL = program(True, [("SV_POSITION", 0, 1, 0, 15), ("TEXCOORD", 0, 0, 1, 3)], [("SV_TARGET", 0, 0, 0, 15)],
                instruction("dcl_resource", register("t", 3), control=3),
                instruction("sample", register("r", 0, mask="xyzw"), register("v", 1), register("t", 3), register("s", 1)),
                instruction("lt", register("r", 1, mask="x"), register("r", 0, swizzle="wwww"), literal(0.25, 0.25, 0.25, 0.25)),
                instruction("discard", register("r", 1, swizzle="xxxx"), control=1 << 7),
                instruction("ge", register("r", 1, mask="y"), register("r", 0, swizzle="xxxx"), literal(0.5, 0.5, 0.5, 0.5)),
                instruction("movc", register("o", 0, mask="xyzw"), register("r", 1, swizzle="yyyy"), register("r", 0), literal(0, 0, 0, 1)),
                instruction("ret"))


class Translate(unittest.TestCase):
    def test_vertex(self):
        t = Translator(VERTEX)
        text = t.glsl()
        self.assertFalse(t.pixel)
        self.assertEqual(t.registers, {(2, 3): 0})
        self.assertEqual(t.locations, {0: 0, 1: 1})
        self.assertIn("uniform C { vec4 c[1]; };", text)
        self.assertIn("vec2 t1 = v1.xy * c[0].xy + c[0].zw;", text)
        self.assertIn("gl_Position = v0.xyzw;", text)
        self.assertIn("layout(location = 0) out vec4 o1;", text)

    def test_pixel(self):
        t = Translator(PIXEL)
        text = t.glsl()
        self.assertEqual(t.samples, {(3, 1): 0})
        self.assertIn("layout(set = 1, binding = 0) uniform sampler2D s0;", text)
        self.assertIn("if (t1.w < 0.25) discard;", text)
        self.assertIn("if (t1.x >= 0.5)", text)

    def test_immediate_table(self):
        vectors = [number(x) for x in (0.5, 0, 0, 0, 0.25, 0, 0, 0)]
        table = [dxbc.OPCODES.index("customdata") | 3 << 11, 2 + len(vectors), *vectors]
        read = [2 | 1 << 2 | FILES["icb"] << 12 | 1 << 20, 1]           # icb[1].xxxx
        t = Translator(program(True, [], [("SV_TARGET", 0, 0, 0, 1)], table, instruction("add", register("o", 0, mask="x"), read, literal(1, 1, 1, 1)), instruction("ret")))
        self.assertIn("(c[1]).x + 1.0", t.glsl())
        self.assertEqual(t.table, {0: (0.5, 0.0, 0.0, 0.0), 1: (0.25, 0.0, 0.0, 0.0)})
        self.assertEqual(as_float(interpret.run(t, {}, None, None)[0][("o", 0, 0)]), 1.25)
        made = pack.program((True, [], [], []), {"needs": [], "resources": [["uniform", 0, 0, 4]]}, b"", t.table)
        self.assertEqual([register for register, _ in made.literals], [4, 5])

    def test_zero_never_goes_in_the_else_branch(self):
        body = instruction("movc", register("o", 0, mask="x"), register("v", 1), register("v", 1), literal(0, 0, 0, 0))
        text = Translator(program(True, [("TEXCOORD", 0, 0, 1, 1)], [("SV_TARGET", 0, 0, 0, 1)], body)).glsl()
        self.assertIn("if (!(v1.x != 0.0)) t1 = 0.0; else t1 = v1.x;", text)

    def test_unknown_instruction_is_refused(self):
        with self.assertRaises(Unsupported):
            Translator(program(True, [], [], instruction("ld", register("r", 0, mask="x"), register("v", 0), register("t", 0))))

    def test_constants_of_matrices_and_vectors(self):
        tables = {"bindings": [{"name": "Own", "m_Index": 2}], "buffers": [{"name": "Own", "m_VectorParams": [{"name": "_Tint", "m_Index": 56, "m_ArraySize": 0, "m_Dim": 2}],
                  "m_MatrixParams": [{"name": "_Turn", "m_Index": 0, "m_ArraySize": 0, "m_RowCount": 4}]}]}
        self.assertEqual(constants(tables, {(2, 1): 0, (2, 3): 1}), [(0, 0, "_Turn", 4, 4), (1, 0, "_Turn", 12, 4), (1, 2, "_Tint", 0, 2)])


class Interpret(unittest.TestCase):
    def color(self, texel):
        found, killed = interpret.run(Translator(PIXEL), {1: [0.5] * 4}, None, lambda pair, at, *_: texel)
        return killed, [as_float(found[("o", 0, c)]) for c in range(4)]

    def test_pixel(self):
        self.assertEqual(self.color([0.75, 0.5, 0.25, 1.0]), (False, [0.75, 0.5, 0.25, 1.0]))
        self.assertEqual(self.color([0.25, 0.5, 0.25, 1.0]), (False, [0.0, 0.0, 0.0, 1.0]))
        self.assertTrue(self.color([1.0, 1.0, 1.0, 0.125])[0])

    def test_infinite_numbers(self):
        infinite = float("inf")
        self.assertTrue(math.isnan(interpret.UNARY["frc"](infinite)) and math.isnan(interpret.SINE(infinite)))
        self.assertEqual([interpret.UNARY[n](-infinite) for n in ("round_ni", "round_pi", "round_z", "round_ne")], [-infinite] * 4)

    def test_vertex(self):
        found, _ = interpret.run(Translator(VERTEX), {0: [1, 2, 3, 4], 1: [2, 3, 0, 0]}, lambda b, i, c: number([4.0, 5.0, 0.5, 0.25][c]), None)
        self.assertEqual([as_float(found[("o", 1, c)]) for c in range(2)], [8.5, 15.25])


def compiled(name):
    pixel = name.endswith(".frag")
    return pack.program(pack.OWN_PROGRAMS[name], {"needs": [{"literal": [9, [2.0]]}], "resources": [["uniform", 0, 0, 1], ["sampler", 1, 0, 5]][pixel:]}, b"code" + bytes([pixel]))


class Pack(unittest.TestCase):
    def shader(self, name, passes, tags=()):
        return {"name": name, "bytes": 7, "fallback": "", "props": [], "subs": [{"tags": list(tags), "lod": 0, "passes": passes}]}

    def test_library(self):
        own = {name: compiled(name) for name in pack.OWN_PROGRAMS}
        one = pack.own_shader("Test/One", "copy.vert", "copy.frag")
        one["subs"][0]["passes"][0]["programs"].append({"stage": "pixel", "sha": "lost", "keywords": [], "textures": []})
        data, library = pack.pack({"0000000a" + "0" * 32: one}, own)
        magic, version, size, shaders, first, programs, _, names, table = struct.unpack_from(">4s8I", data)
        self.assertEqual((magic, version, size, shaders, programs), (b"MXS1", 1, len(data), 3, 4))
        self.assertEqual(library.gaps, ["Test/One"])
        record = struct.unpack_from(">9I", data, first + 2 * 36)
        at = struct.unpack_from(">I", data, table + 4 * record[0])[0]
        self.assertEqual(data[at:data.index(b"\0", at)], b"Test/One")
        self.assertEqual(record[7], 10)
        self.assertEqual(pack.pack({"0000000a" + "0" * 32: one}, own)[0], data)

    def test_comparison_register_becomes_a_literal(self):
        p = pack.program((True, [], [], [(0, 0)]), {"needs": [{"loop": [0, 4]}], "resources": [["comparison", 1, 0, 12], ["sampler", 1, 0, 3]]}, b"")
        self.assertEqual((p.literals, p.loops, p.samplers), ([(12, (1.0,))], [[0, 4]], {0: 3}))

    def test_fallback_skips_shaders_without_programs(self):
        full = self.shader("Test/Full", [{"programs": [{}]}])
        empty, user = {**self.shader("Test/Empty", [{"programs": []}]), "fallback": "Test/Full"}, {**self.shader("Test/User", []), "fallback": "Test/Empty"}
        named = {x["name"]: x for x in (full, empty, user)}
        self.assertEqual([pack.last_fallback(x, named) for x in (full, empty, user)], ["", "Test/Full", "Test/Full"])
        empty["fallback"] = "Test/Empty"
        self.assertEqual(pack.last_fallback(user, named), "Test/Empty")

    def test_queue(self):
        for text, want in (("Transparent+10", 3010), ("Geometry - 5", 1995), ("overlay", 4000)):
            self.assertEqual(pack.queue(self.shader("Q", [], [("QUEUE", text)])), want)
        self.assertEqual(pack.queue(self.shader("Q", [])), 2000)

    def test_only_what_the_console_draws(self):
        programs = [{"keywords": []}, {"keywords": ["INSTANCING_ON"]}]
        self.assertEqual(pack.drawn({"type": 0, "state": {"tags": []}, "tags": [], "programs": programs}), programs[:1])
        self.assertEqual(pack.drawn({"type": 0, "state": {"tags": [("LIGHTMODE", "Meta")]}, "tags": [], "programs": programs}), [])

    def test_variants_that_never_win_are_pruned(self):
        programs = [{"stage": stage, "keywords": words} for stage, words in
                    (("pixel", []), ("pixel", ["USED"]), ("pixel", ["DEAD"]), ("pixel", ["DEAD", "USED"]), ("vertex", ["DEAD"]), ("pixel", ["INSTANCING_ON"]))]
        p = {"type": 0, "state": {"tags": []}, "tags": [], "programs": list(programs)}
        shaders = [self.shader("Test/One", [p]), self.shader("Test/Two", [p])]
        code = b"\1\x09U\0S\0E\0D\0\0" + b"\x09D\0E\0A\0D"
        words = pack.reachable_words(shaders, set(), code)
        self.assertEqual(words, {"USED"})
        self.assertEqual(pack.reachable_words(shaders, {"DEAD"}, b""), {"DEAD"})
        self.assertEqual(pack.prune(shaders, words), 3)
        self.assertEqual(p["programs"], [programs[0], programs[1], programs[4]])

    def test_use_pass(self):
        target = {"type": 0, "state": {"name": "Shade"}, "tags": [], "programs": []}
        owner, user = self.shader("Test/Owner", [target]), self.shader("Test/User", [{"type": 1, "use": "test/owner/SHADE"}])
        pack.resolve_uses([owner, user])
        self.assertIs(user["subs"][0]["passes"][0], target)
        with self.assertRaises(PortError):
            pack.resolve_uses([self.shader("Test/User", [{"type": 1, "use": "Test/Nobody/SHADE"}])])


class Extract(unittest.TestCase):
    def test_program_code(self):
        def words(*texts):
            return struct.pack("<i", len(texts)) + b"".join(struct.pack("<i", len(t)) + t + bytes(-len(t) % 4) for t in texts)
        entry = bytes(24) + words(b"ONE", b"LONGER") + words() + struct.pack("<i", 10) + b"\1\2DXBC1234" + b"more"
        self.assertEqual(extract.program_code(entry), b"DXBC1234")

    def test_blob_in_two_segments(self):
        import lz4.block
        segments = [struct.pack("<7i", 2, 28, 3, 0, 1, 4, 1) + b"abc", b"-wxyz"]
        packed = [lz4.block.compress(s, store_size=False) for s in segments]
        tree = {"platforms": [4], "compressedBlob": b"".join(packed), "offsets": [[0, len(packed[0])]], "compressedLengths": [list(map(len, packed))], "decompressedLengths": [list(map(len, segments))]}
        self.assertEqual(extract.program_blob(tree), [b"abc", b"wxyz"])
        self.assertEqual(extract.block_size(tree), 31)

    def test_size_that_the_engine_reads(self):
        self.assertEqual(extract.block_size({"decompressedLengths": [[0, 0], [12, 7]]}), 12)
        self.assertEqual(extract.block_size({"decompressedLengths": [9]}), 9)
        self.assertEqual(extract.block_size({"decompressedLengths": []}), 0)


class Donor(unittest.TestCase):
    """Un Shader de macOS y el suyo de Windows, reducidos a lo que se compara."""

    def shader(self, sha=None, name="Test/One", keywords=(), constant="_Color", depth=4.0):
        one = {"stage": "pixel", "sha": sha, "keywords": list(keywords), "bindings": [], "textures": [{"name": "_MainTex", "m_Dim": 2, "m_MultiSampled": False}],
               "buffers": [{"name": "Globals", "m_MatrixParams": [], "m_VectorParams": [{"name": constant, "m_Dim": 4, "m_ArraySize": 0}]}]}
        if sha is None:
            one["metal"] = True
            other = {**one, "metal": False, "buffers": []}         # el de OpenGL de la misma variante, que no se compara
        state = {"name": "", "tags": [], "zTest": {"value": depth, "name": None}}
        return {"name": name, "fallback": "", "props": [], "bytes": 9 if sha else 5,
                "subs": [{"tags": [("QUEUE", "Overlay")], "lod": 0, "passes": [{"type": 0, "use": "", "grab": "", "tags": [], "state": state, "programs": [one] if sha else [one, other]}]}]}

    def fill(self, shaders, donors, unity="2019.4.41f1"):
        with tempfile.TemporaryDirectory() as folder:
            folder, codes = Path(folder), {}
            (folder / "dxbc").mkdir()
            for text in (b"one", b"two"):
                (folder / "dxbc" / (self.sha(text) + ".dxbc")).write_bytes(text)
            saved = {"format": donor.FORMAT, "unity": unity, "shaders": {str(i): x for i, x in enumerate(donors)}}
            (folder / donor.SAVED).write_text(json.dumps(saved), encoding="utf-8")
            ctx = SimpleNamespace(env={"MUSE_GAME_WINDOWS": str(folder)}, settings={"unity_data": "2019.4.41f1"}, log=lambda *_: None)
            shaders = {str(i): x for i, x in enumerate(shaders)}
            return donor.fill(ctx, shaders, codes, set(shaders)), shaders, codes

    @staticmethod
    def sha(text):
        return hashlib.sha1(text).hexdigest()[:12]

    def test_same_shader_gets_its_programs_and_keeps_its_size(self):
        one, two = self.sha(b"one"), self.sha(b"two")
        empty, shaders, codes = self.fill([self.shader(keywords=["B"])], [self.shader(two, keywords=["A"]), self.shader(one, keywords=["B"])])
        self.assertEqual((empty, codes, shaders["0"]["bytes"]), ([], {one: b"one"}, 5))
        self.assertEqual(shaders["0"]["subs"][0]["passes"][0]["programs"][0]["sha"], one)

    def test_what_does_not_match_is_an_error(self):
        one = self.sha(b"one")
        for other in (self.shader(one, constant="_Tint"), self.shader(one, depth=8.0), self.shader(one, keywords=["A"]), self.shader(one, name="Test/Two")):
            with self.assertRaises(PortError):
                self.fill([self.shader()], [other])
        with self.assertRaises(PortError):
            self.fill([self.shader()], [self.shader(one)], unity="2019.4.32f1")
        with self.assertRaises(PortError):
            self.fill([self.shader()], [self.shader(one), self.shader(self.sha(b"two"))])

    def test_only_on_macos(self):
        name = next(iter(donor.ONLY_MACOS))
        empty, shaders, _ = self.fill([self.shader(name=name)], [])
        self.assertEqual((empty, shaders["0"]["subs"][0]["passes"][0]["programs"]), ([name], []))


if __name__ == "__main__":
    unittest.main()
