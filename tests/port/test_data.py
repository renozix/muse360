"""Datos de Unity -> .mub con una compilación inventada: un archivo suelto y un bundle, escritos aquí byte a byte."""
import array
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import _path  # noqa: F401
import lz4.block
from muse_port.data import bake, media, mub, reader, schema, typetree, unity
from muse_port.errors import PortError

UNITY, PLATFORM, ALIGN = "2019.4.1f1", 19, unity.ALIGN
PPTR = [(0, "int", "m_FileID", 4, 0), (0, "SInt64", "m_PathID", 8, 0)]


def under(level, nodes):
    return [(n[0] + level, *n[1:]) for n in nodes]


def struct_of(kind, name, *children):
    return [(0, kind, name, -1, 0)] + [n for c in children for n in under(1, c)]


def leaf(kind, name, align=0):
    return [(0, kind, name, typetree.SIZES.get(kind, 1), align)]


def array_of(kind, name, item, align=ALIGN):
    return [(0, kind, name, -1, 0), (1, "Array", "Array", -1, align), (2, "int", "size", 4, 0)] + under(2, item)


def string(name):
    return array_of("string", name, leaf("char", "data"))


def pptr(name):
    return struct_of("PPtr<Object>", name, PPTR[:1], PPTR[1:])


def tree(nodes):
    """Lo mismo que devuelve read_tree."""
    return tuple((level, kind, name, size, i, int(kind == "Array"), 1, meta) for i, (level, kind, name, size, meta) in enumerate(nodes))


def tree_bytes(nodes):
    strings, out = b"", b""
    for i, (level, kind, name, size, meta) in enumerate(nodes):
        out += struct.pack("<hBBIIiiiQ", 1, level, int(kind == "Array"), len(strings), len(strings) + len(kind) + 1, size, i, meta, 0)
        strings += kind.encode() + b"\0" + name.encode() + b"\0"
    return struct.pack("<II", len(nodes), len(strings)) + out + strings


def text(s):
    b = s.encode()
    return struct.pack("<i", len(b)) + b + bytes(-len(b) % 4)


def serialized(types, objects, externals=(), version=UNITY, trees=1, references=b""):
    """types: [(clase, nodos)]. objects: [(pathID, tipo, bytes)]. references: los tipos referidos, ya escritos."""
    meta = version.encode() + b"\0" + struct.pack("<ibi", PLATFORM, trees, len(types))
    for class_id, nodes in types:
        meta += struct.pack("<iBh", class_id, 0, -1) + typetree.tree_hash(tree(nodes)) + (tree_bytes(nodes) + struct.pack("<i", 0) if trees else b"")
    meta += struct.pack("<i", len(objects))
    data = b""
    for path_id, kind, b in objects:
        meta += bytes(-(20 + len(meta)) % 4) + struct.pack("<qIII", path_id, len(data), len(b), kind)
        data += b + bytes(-len(b) % 8)
    meta += struct.pack("<ii", 0, len(externals))
    for path in externals:
        meta += b"\0" + bytes(16) + struct.pack("<i", 0) + path.encode() + b"\0"
    meta += struct.pack("<i", len(references) // 39) + references + b"\0"
    start = 20 + len(meta) + 15 & ~15
    return struct.pack(">IIIII", len(meta), start + len(data), 21, start, 0) + meta + bytes(start - 20 - len(meta)) + data


def unityfs(nodes, version=UNITY):
    data = b"".join(b for _, _, b in nodes)
    block = lz4.block.compress(data, store_size=False)
    info, at = bytes(16) + struct.pack(">IIIHI", 1, len(data), len(block), 0x43, len(nodes)), 0
    for name, flags, b in nodes:
        info += struct.pack(">QQI", at, len(b), flags) + name.encode() + b"\0"
        at += len(b)
    packed = lz4.block.compress(info, store_size=False)
    head = b"UnityFS\0" + struct.pack(">I", 7) + b"5.x.x\0" + version.encode() + b"\0"
    pad = bytes(-(len(head) + 20) % 16)
    return head + struct.pack(">QIII", len(head) + 20 + len(pad) + len(packed) + len(block), len(packed), len(info), 0x43) + pad + packed + block


STREAM = struct_of("StreamingInfo", "m_StreamData", leaf("unsigned int", "offset"), leaf("unsigned int", "size"), string("path"))
TEXTURE = struct_of("Texture2D", "Base", string("m_Name"), *(leaf("int", "m_" + n) for n in ("Width", "Height", "TextureFormat", "MipCount")), leaf("bool", "m_IsReadable", ALIGN),
                    *(leaf("int", "m_" + n) for n in ("ImageCount", "TextureDimension", "ColorSpace")),
                    [(0, "TypelessData", "image data", -1, 0), (1, "int", "size", 4, 0), (1, "UInt8", "data", 1, 0)], STREAM)
CLIP = struct_of("AudioClip", "Base", string("m_Name"), leaf("int", "m_SubsoundIndex"),
                 struct_of("StreamedResource", "m_Resource", string("m_Source"), leaf("UInt64", "m_Offset"), leaf("UInt64", "m_Size")))
INFO = struct_of("AssetInfo", "second", leaf("int", "preloadIndex"), leaf("int", "preloadSize"), pptr("asset"))
CATALOG = struct_of("AssetBundle", "Base", string("m_Name"), array_of("vector", "m_PreloadTable", pptr("data"), 0),
                    array_of("map", "m_Container", struct_of("pair", "data", string("first"), INFO), 0),
                    leaf("bool", "m_IsStreamedSceneAssetBundle", ALIGN), array_of("map", "m_SceneHashes", struct_of("pair", "data", string("first"), string("second")), 0))
MIXED = struct_of("Mixed", "Base", leaf("SInt16", "small", ALIGN), string("m_Name"), leaf("double", "real"),
                  array_of("vector", "points", struct_of("Point", "data", leaf("UInt8", "tag"), leaf("UInt16", "half"), leaf("float", "x"))),
                  array_of("vector", "names", string("data")), array_of("vector", "raw", leaf("UInt8", "data")), pptr("target"))


def texture_bytes(name, form, width, height, image, stream=(0, 0, "")):
    return (text(name) + struct.pack("<4i4B3i", width, height, form, 1, 1, 0, 0, 0, 1, 2, 1) + struct.pack("<i", len(image)) + image + bytes(-len(image) % 4)
            + struct.pack("<II", *stream[:2]) + text(stream[2]))


def fsb(samples, rate=44100):
    data = array.array("h", samples).tobytes()
    word = unity_rate(rate) << 1 | len(samples) << 34
    return b"FSB5" + struct.pack("<6I", 1, 1, 8, 0, len(data), media.FSB_PCM16) + bytes(32) + struct.pack("<Q", word) + data


def unity_rate(rate):
    return media.RATES.index(rate)


def mixed_bytes(points):
    out = struct.pack("<hxx", -2) + text("sí") + struct.pack("<d", 1.5) + struct.pack("<i", len(points))
    for tag, half, x in points:
        out += struct.pack("<BHf", tag, half, x)
    return out + bytes(-len(out) % 4) + struct.pack("<i", 2) + text("a") + text("bcde") + text("xyz") + struct.pack("<iq", 1, -7)


class Schema(unittest.TestCase):
    def swapped(self, points):
        root = schema.from_tree(tree(MIXED))
        old = mixed_bytes(points)
        new, _, _ = schema.Swapper(root).run(old)
        nodes = [reader.Node(*r) for r in schema.rows(root)]
        self.assertEqual(len(new), len(old))
        value, end = reader.value(nodes, 0, bytes(new), 0)
        self.assertEqual((value, end), (schema.read(root, old)[0], len(old)))
        return value

    def test_every_kind_of_field(self):
        # Pocos elementos y muchos van por caminos distintos.
        for count in (0, 1, 3, 40):
            points = [(i, 300 + i, i / 4) for i in range(count)]
            v = self.swapped(points)
            self.assertEqual([tuple(p.values()) for p in v["points"]], points)
            self.assertEqual((v["small"], v["m_Name"], v["real"], v["names"], v["raw"], v["target"]), (-2, "sí", 1.5, ["a", "bcde"], b"xyz", (1, -7)))

    def test_nan_keeps_its_bits(self):
        root = schema.from_tree(tree(struct_of("One", "Base", leaf("float", "x"))))
        self.assertEqual(schema.Swapper(root).run(b"\x01\x02\xa0\x7f")[0], b"\x7f\xa0\x02\x01")

    def test_wrong_size_or_padding(self):
        root = schema.from_tree(tree(MIXED))
        good = mixed_bytes([])
        for bad in (good + bytes(4), good[:-4], b"\xfe\xff\x01\x00" + good[4:]):
            with self.assertRaises(PortError):
                schema.Swapper(root).run(bad)

    def test_taken_field(self):
        root = schema.from_tree(tree(struct_of("Font", "Base", array_of("vector", "m_FontData", leaf("char", "data")), leaf("int", "after"))))
        new, taken, _ = schema.Swapper(root).run(text("abcde") + struct.pack("<i", 9), ("m_FontData",))
        self.assertEqual((bytes(new), taken), (struct.pack(">ii", 0, 9), {"m_FontData": b"abcde"}))

    def test_types_file(self):
        root = schema.from_tree(tree(MIXED))
        lines = schema.rows(root)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "tipos.mue"
            schema.write_types({schema.key(lines): (5, lines)}, path)
            self.assertEqual(reader.Schemas(path).types, {schema.key(lines): (5, lines)})
            path.write_bytes(path.read_bytes()[:-2] + b"?\0")
            with self.assertRaises(PortError):
                reader.Schemas(path)


class TypeTree(unittest.TestCase):
    def test_md4(self):
        # Vectores de la RFC 1320.
        for data, want in ((b"", "31d6cfe0d16ae931b73c59d7e0c089c0"), (b"message digest", "d9130a8164549fe818874806e1c7014b"),
                           (b"1234567890" * 8, "e33b4ddc9c38f2199c3e7b164fcc0536")):
            self.assertEqual(typetree.md4(data).hex(), want)

    def test_script_fields(self):
        lines = [(1, "P", "UInt8", "on"), (1, "A", "", "marks"), (2, "P", "UInt16", "data"), (1, "A", "", "list"), (2, "C", "Item", "data"), (3, "S", "string", "label"), (1, "B", "Vector2", "at"),
                 (1, "O", "$Thing", "thing")]
        base = tree(struct_of("MonoBehaviour", "Base"))
        with mock.patch.object(typetree, "engine_tree", lambda *a, **k: base):
            made = typetree.script_tree(lines, UNITY)
        self.assertEqual([(n[0], n[1], n[2]) for n in made if n[0] == 1],
                         [(1, "UInt8", "on"), (1, "vector", "marks"), (1, "Item", "list"), (1, "Vector2f", "at"), (1, "PPtr<$Thing>", "thing")])
        v, _ = schema.read(schema.from_tree(made), struct.pack("<4BiHHHxx", 1, 0, 0, 0, 3, 7, 8, 9) + struct.pack("<i", 1) + text("uno") + struct.pack("<ffiq", 1, 2, 0, 5))
        self.assertEqual(v, {"on": 1, "marks": [7, 8, 9], "list": [{"label": "uno"}], "at": {"x": 1, "y": 2}, "thing": (0, 5)})

    def test_unprovable_script(self):
        fields, script_id = b"h" * 16, b"i" * 16
        base = tree(struct_of("MonoBehaviour", "Base"))

        def made(assembly):
            name = assembly, "Space", "Thing"
            return bake.schemas({(114, script_id, fields): None}, {script_id: name}, {name: ("", [(1, "P", "int", "x")])}, UNITY)[1]
        with mock.patch.object(typetree, "engine_tree", lambda *a, **k: base):
            self.assertEqual(made("UnityEngine.SomeModule.dll"), [("UnityEngine.SomeModule.dll", "Space", "Thing")])
            with self.assertRaises(PortError):
                made("Game.dll")


    def test_curve_in_a_script(self):
        # El hash cuenta un campo de cada punto que los datos no traen.
        base = tree(struct_of("MonoBehaviour", "Base"))
        with mock.patch.object(typetree, "engine_tree", lambda *a, **k: base):
            made = typetree.script_tree([(1, "B", "AnimationCurve", "curve")], UNITY)
            at = next(i for i, n in enumerate(made) if n[1] == "Keyframe")
            whole = [*made[1:at], (*made[at][:3], 32, *made[at][4:]), *made[at + 1:at + 5], (5, "int", "tangentMode", 4, 0, 0, 1, 0), *made[at + 5:]]
            self.assertEqual(typetree.script_hash(made, UNITY), typetree.md4(typetree._hashed(base) + typetree._hashed(whole)))

    def test_gradient(self):
        base = tree(struct_of("MonoBehaviour", "Base"))
        with mock.patch.object(typetree, "engine_tree", lambda *a, **k: base):
            made = schema.from_tree(typetree.script_tree([(1, "B", "Gradient", "colors")], UNITY)).children[-1]
        v, end = schema.read(made, struct.pack("<32f16Hi4B", *range(32), *range(16), 1, 2, 3, 0, 0))
        self.assertEqual((end, v["key7"]["a"], v["ctime1"], v["atime7"], v["m_Mode"], v["m_NumAlphaKeys"]), (168, 31, 1, 15, 1, 3))

    def test_mixer_classes(self):
        k, nodes = (241, None, b"h" * 16), tree(struct_of("AudioMixerController", "Base", leaf("int", "x")))
        for known, good in ((nodes, True), (tree(struct_of("AudioMixerController", "Base", leaf("int", "y"))), False)):
            with mock.patch.object(typetree, "engine_tree", lambda *a, **more: known):
                if good:
                    self.assertEqual(bake.schemas({k: nodes}, {}, {}, UNITY)[1], [("", "UnityEngine", "AudioMixerController")])
                else:
                    self.assertRaises(PortError, bake.schemas, {k: nodes}, {}, {}, UNITY)


class References(unittest.TestCase):
    """Un script con dos campos con SerializeReference."""

    def setUp(self):
        base = tree(struct_of("MonoBehaviour", "Base"))
        with mock.patch.object(typetree, "engine_tree", lambda *a, **k: base):
            self.root = schema.from_tree(typetree.script_tree([(1, "P", "int", "n"), (1, "R", "", "a"), (1, "R", "", "b")], UNITY))

    def object(self, ids=(0, 1), end=("Terminus", "UnityEngine.DMAT", "FAKE_ASM"), version=1):
        names = [("One", "Space", "Game"), ("Two", "", "Game"), end]
        return struct.pack("<4i", 5, *ids, version) + b"".join(text(s) for n in names for s in n)

    def test_reads(self):
        b = self.object((1, 0))
        new, _, _ = schema.Swapper(self.root).run(b)
        v = schema.read(self.root, b)[0]
        self.assertEqual(reader.value([reader.Node(*r) for r in schema.rows(self.root)], 0, bytes(new), 0), (v, len(b)))
        self.assertEqual((v["a"], v["b"]), ({"id": 1}, {"id": 0}))
        self.assertEqual(schema.referred(self.root, v), {("One", "Space", "Game"), ("Two", "", "Game")})

    def test_stops(self):
        for bad in (self.object((0, 0)), self.object((0, -1)), self.object(end=("Three", "", "Game")), self.object(version=2)):
            self.assertRaises(PortError, schema.referred, self.root, schema.read(self.root, bad)[0])

    def test_types_of_a_file(self):
        source = unity.Source("", UNITY, PLATFORM, (UNITY, PLATFORM))
        one = lambda i: struct.pack("<iBh", -1, 0, i) + bytes(32)
        make = lambda **more: unity.SerializedFile(serialized([(900, MIXED)], [], **more), "x", source)
        self.assertEqual(make(trees=0, references=one(0) + one(1)).references, 2)
        self.assertRaises(PortError, make, references=one(0))
        self.assertRaises(PortError, make, trees=0, references=one(1))


class Media(unittest.TestCase):
    def fields(self, form, width, height, **more):
        return {"m_TextureFormat": form, "m_Width": width, "m_Height": height, "m_MipCount": 1, "m_ImageCount": 1, "m_TextureDimension": 2, "m_IsReadable": 0, "m_ColorSpace": 1, **more}

    def test_small_texture_stays_raw(self):
        for form, texel in ((media.U_RGBA32, b"\1\2\3\4"), (media.U_ARGB32, b"\4\1\2\3")):
            self.assertEqual(media.texture(self.fields(form, 2, 1), texel * 2), (media.ARGB8, 0, (2, 1, 1, 1), b"\4\1\2\3" * 2))
        self.assertEqual(media.texture(self.fields(media.U_RGB24, 1, 1), b"\1\2\3")[3], b"\xff\1\2\3")

    def test_wrong_size(self):
        with self.assertRaises(PortError):
            media.texture(self.fields(media.U_DXT1, 4, 4), bytes(9))

    def test_crunch_levels(self):
        # La biblioteca recibe un archivo por nivel, con su tamaño y su sitio.
        b = struct.pack(">2sHHIHHHBB", b"Hx", 78, 0, 80, 0, 8, 4, 2, 1).ljust(70, b"\0") + struct.pack(">2I", 78, 79) + b"ab"
        seen = []

        def unpack(one):
            seen.append((struct.unpack_from(">HHB", one, 12), struct.unpack_from(">I", one, 70)[0]))
            return b"%d" % len(seen)
        with mock.patch.dict(sys.modules, texture2ddecoder=SimpleNamespace(unpack_unity_crunch=unpack)):
            self.assertEqual(media.uncrunched(b, 8, 4, 2), b"12")
            self.assertRaises(PortError, media.uncrunched, b, 8, 8, 2)
        self.assertEqual(seen, [((8, 4, 1), 78), ((4, 2, 1), 79)])

    def test_blocks_repeat_the_last_texel(self):
        out, w, h = media.whole_blocks(b"aaaabbbb", 2, 1)
        self.assertEqual((out, w, h), (b"aaaabbbbbbbbbbbb" * 4, 4, 4))

    def test_vorbis_index(self):
        packets = [bytes([(i & 1) << 1, i]) for i in range(130)]
        identification = bytes(28) + bytes([0xB8, 1])       # bloques de 256 y 2048
        samples = 129 * (256 + 2048) // 4
        out, (ident, setup, entries, count, biggest) = media.vorbis(packets, identification, b"setup", samples)
        self.assertEqual((ident, setup, entries, count, biggest), (30, 5, 3, 130, 2))
        self.assertEqual(struct.unpack_from(">6I", out, 32 + 8), (0, 0, 63 * 576, 64 * 4, 127 * 576, 128 * 4))
        self.assertEqual(out[32 + 8 + 24:][:4], struct.pack(">H", 2) + packets[0])
        with self.assertRaises(PortError):
            media.vorbis(packets, identification, b"setup", samples + 1)

    def test_setups_named(self):
        def one(crc):
            head = struct.pack("<Q", 1 | 8 << 1 | 100 << 34) + struct.pack("<II", 11 << 25 | 4 << 1, crc)
            b = b"FSB5" + struct.pack("<6I", 1, 1, len(head), 0, 5, media.FSB_VORBIS) + bytes(32) + head + b"12345"
            return b + bytes(-len(b) % 16)
        self.assertEqual(media.setups_named(one(7) + one(8) + one(7)), {7, 8})

    def test_markers(self):
        def one(size):
            head = struct.pack("<Q", 1 | 8 << 1 | 2 << 34) + struct.pack("<I", 4 << 25 | size << 1) + bytes(size)
            return b"FSB5" + struct.pack("<6I", 1, 1, len(head), 0, 4, media.FSB_PCM16) + bytes(32) + head + b"\1\0\2\0"
        self.assertEqual(media.audio(one(media.FSB_MARKER), {}), (media.PCM16, 0, (1, 44100, 2, 0, 0), b"\0\1\0\2"))
        self.assertRaises(PortError, media.audio, one(8), {})


class Whole(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.data = self.root / "Game_Data"
        (self.data / "StreamingAssets" / "aa" / "x").mkdir(parents=True)
        self.source = unity.Source(self.data.as_posix(), UNITY, PLATFORM, (UNITY, PLATFORM))
        self.sound = fsb([1, -2, 300, 4])
        self.dxt = bytes(range(8))
        catalog = (text("cat") + struct.pack("<iiq", 1, 1, 77) + struct.pack("<i", 1) + text("Assets/Pic.png") + struct.pack("<iiiq", 0, 1, 0, 5) + struct.pack("<4Bi", 0, 0, 0, 0, 0))
        series = serialized([(28, TEXTURE), (83, CLIP), (142, CATALOG)], [
            (1, 2, catalog), (5, 0, texture_bytes("pic", media.U_DXT1, 4, 4, b"", (4, 8, "archive:/CAB-a/CAB-a.resS"))),
            (6, 1, text("snd") + struct.pack("<i", 0) + text("archive:/CAB-a/CAB-a.resource") + struct.pack("<QQ", 0, len(self.sound)))], ["Resources/Other"])
        self.bundle = "StreamingAssets/aa/x/One.bundle"
        self.nodes = [("CAB-a", 4, series), ("CAB-a.resS", 0, bytes(4) + self.dxt), ("CAB-a.resource", 0, self.sound)]
        (self.data / self.bundle).write_bytes(unityfs(self.nodes))
        (self.data / "level0").write_bytes(serialized([(900, MIXED)], [(-3, 0, mixed_bytes([(1, 2, 3.0)] * 10000)), (2, 0, mixed_bytes([]))]))

    def bake(self, name):
        found, _ = bake.survey_file(self.source, name)
        trees, scripts, names, _ = bake.gather([(found, set())])
        types, _ = bake.schemas(trees, scripts, {}, UNITY)
        out = self.root / "baked"
        out.mkdir(exist_ok=True)
        schema.write_types({key: (k[0], schema.rows(root)) for k, (root, key) in types.items()}, out / "tipos.mue")
        made = bake.Baker(self.source, types, scripts, {}, out.as_posix()).file(name)
        self.schemas = reader.Schemas(out / "tipos.mue").types
        bake.check_file(out.as_posix(), made, name, self.schemas)
        return reader.Mub(out / made)

    def value(self, m, series, o):
        s = m.series[series]
        return reader.value(self.schemas[s.types[o.type].key][1], 0, m.data(s)[o.offset:o.offset + o.size], 0)[0]

    def test_loose_file(self):
        m = self.bake("level0")
        s, = m.series
        self.assertEqual((m.name, m.flags, s.name, s.flags, s.main, [o.path_id for o in s.objects]), ("level0", 0, "level0", reader.SCENE, -1, [-3, 2]))
        self.assertGreater(s.blocks, 1)
        self.assertEqual(self.value(m, 0, s.objects[0])["points"][-1], {"tag": 1, "half": 2, "x": 3.0})

    def test_bundle(self):
        m = self.bake(self.bundle)
        s, = m.series
        self.assertEqual((m.flags, s.main, s.externals[0].file, m.preload), (reader.FROM_BUNDLE, 0, "other", [(1, 0, 77)]))
        self.assertEqual(m.container, [reader.Entry("Assets/Pic.png", mub.fnv32("assets/pic.png"), 0, 0, 5, 0, 1)])
        picture, sound = m.resources
        self.assertEqual((picture.kind, picture.path_id, picture.format, picture.params[:5]), (b"TEX2", 5, media.DXT1, (4, 4, 1, 1, media.U_DXT1)))
        self.assertEqual(m.resource(0), media.swap16(self.dxt))
        self.assertEqual((sound.kind, sound.format, sound.params[:3], m.resource(1)), (b"AUDI", media.PCM16, (1, 44100, 4), struct.pack(">4h", 1, -2, 300, 4)))

    def test_same_bytes_twice(self):
        self.assertEqual(self.bake(self.bundle).bytes, self.bake(self.bundle).bytes)

    def test_other_unity(self):
        (self.data / self.bundle).write_bytes(unityfs(self.nodes, "2019.4.2f1"))
        (self.data / "level0").write_bytes(serialized([], [], version="2020.1.0f1"))
        for name in (self.bundle, "level0"):
            with self.assertRaisesRegex(PortError, "es de Unity"):
                bake.survey_file(self.source, name)

    def test_files(self):
        for name in ("level0.resS", "app.info"):
            (self.data / name).write_bytes(b"")
        (self.data / "Resources").mkdir()
        self.assertEqual(self.source.files()[0], "level0")
        self.assertEqual(self.source.files()[-1], self.bundle)
        self.assertNotIn("level0.resS", self.source.files())

    def test_copy_step(self):
        from muse_port.steps import copy
        (self.data / "globalgamemanagers").write_bytes(serialized([], []))
        (self.data / "Managed").mkdir()
        (self.data / "Managed" / "Assembly-CSharp.dll").write_bytes(b"x")
        sizes = [p.stat().st_size for p in self.root.rglob("*") if p.is_file()]
        want = {"files": len(sizes), "bytes": sum(sizes)}
        ctx = SimpleNamespace(game=self.root, game_data=self.data, work=self.root / "work", settings={"unity_data": UNITY, "copy": want})
        with mock.patch.object(copy, "check_steam"):
            copy.run(ctx)
            self.assertEqual(json.loads((ctx.work / "copy.json").read_text()), {"unity": UNITY, **want})
            with self.assertRaisesRegex(PortError, "archivos"):
                copy.run(ctx)                               # copy.json ya cuenta como un archivo de más
            (self.root / "GameAssembly.dll").write_bytes(b"")
            with self.assertRaisesRegex(PortError, "IL2CPP"):
                copy.run(ctx)
        with mock.patch.object(copy, "check_steam", side_effect=PortError("Steam no lo tiene")), self.assertRaisesRegex(PortError, "Steam"):
            copy.run(ctx)


class Vertices(unittest.TestCase):
    def test_streams_and_indices(self):
        # Flujo 0: tres float y cuatro bytes; flujo 1: dos half. Tres vértices.
        first = b"".join(struct.pack("<3f4B", i, i + 1, i + 2, 9, 8, 7, i) for i in range(3))
        second = b"".join(struct.pack("<2H", 100 + i, 200 + i) for i in range(3))
        vertices, channels, indices = first + second, bytes([0, 0, 0, 3, 0, 12, 2, 4, 1, 0, 1, 2]), struct.pack("<4H", 0, 1, 2, 500)
        b = bytearray(channels + vertices + indices)
        at = len(channels)
        bake.swap_vertices(b, {"m_VertexCount": (0, 3), "m_Channels": (0, 3), "m_DataSize": (at, len(vertices)), "m_IndexBuffer": (at + len(vertices), 8)}, 2)
        want = b"".join(struct.pack(">3f4B", i, i + 1, i + 2, 9, 8, 7, i) for i in range(3)) + b"".join(struct.pack(">2H", 100 + i, 200 + i) for i in range(3))
        self.assertEqual(bytes(b), channels + want + struct.pack(">4H", 0, 1, 2, 500))


class Names(unittest.TestCase):
    def test_output_name(self):
        # Vector público de FNV-1a de 64 bits.
        self.assertEqual(mub.fnv64("foobar"), 0x85944171F73967E8)
        self.assertEqual(mub.output_name("FooBar"), "d/8/85944171f73967e8.mub")


if __name__ == "__main__":
    unittest.main()
