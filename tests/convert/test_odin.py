import struct
import unittest
from decimal import Decimal

import _path  # noqa: F401
import synth
from muse_convert import odin
from muse_convert.errors import UnexpectedFormat


class OdinTest(unittest.TestCase):
    def test_primitives(self):
        out = synth.OdinWriter()
        out.fixed(0x0F, "<b", "sbyte", -5)
        out.fixed(0x11, "<B", "byte", 250)
        out.short("short", -1234)
        out.fixed(0x15, "<H", "ushort", 65000)
        out.int("int", -70000)
        out.fixed(0x19, "<I", "uint", 4000000000)
        out.fixed(0x1B, "<q", "long", -2 ** 40)
        out.fixed(0x1D, "<Q", "ulong", 2 ** 63)
        out.fixed(0x1F, "<f", "float", 0.5)
        out.fixed(0x21, "<d", "double", 1.25)
        out.fixed(0x25, "<H", "char", 65)
        out.bool("yes", True)
        out.bool("no", False)
        out.null("nothing")
        out.text("wide", "ñandú 日本")
        out.text("narrow", "abc", wide=False)
        out.tag(0x29, "guid")
        out.buf += bytes(range(16))
        root, nodes = odin.parse(bytes(out.buf))
        self.assertEqual(nodes, {})
        self.assertEqual(root, {
            "sbyte": -5, "byte": 250, "short": -1234, "ushort": 65000, "int": -70000,
            "uint": 4000000000, "long": -2 ** 40, "ulong": 2 ** 63, "float": 0.5, "double": 1.25,
            "char": 65, "yes": True, "no": False, "nothing": None, "wide": "ñandú 日本",
            "narrow": "abc", "guid": bytes(range(16)).hex()})

    def test_decimal(self):
        for text in ("0", "1", "-0.950", "347.0787115881183", "79228162514264337593543950335",
                     "-0.0000000000000000000000000001", "12.345000"):
            out = synth.OdinWriter()
            out.decimal("value", text)
            root, _nodes = odin.parse(bytes(out.buf))
            self.assertEqual(root["value"], Decimal(text), text)
        # Orden en memoria: banderas, hi, lo, mid. 1.5 = 15 con escala 1.
        raw = struct.pack("<IIII", 1 << 16, 0, 15, 0)
        self.assertEqual(odin.decimal_from_bits(raw), Decimal("1.5"))
        with self.assertRaises(UnexpectedFormat):
            odin.decimal_from_bits(struct.pack("<IIII", 29 << 16, 0, 1, 0))
        with self.assertRaises(UnexpectedFormat):
            odin.decimal_from_bits(struct.pack("<IIII", 1, 0, 1, 0))

    def test_nodes_types_and_references(self):
        out = synth.OdinWriter()
        list_id = out.start_ref("items", synth.LIST_TYPE)
        out.start_array(3)
        first = out.start_ref(None, synth.ENTRY_TYPE)
        out.int("n", 1)
        out.start_struct("pos", "Demo.Vec, Demo")
        out.fixed(0x1F, "<f", "x", 2.0)
        out.end_node()
        out.end_node()
        out.start_ref(None, synth.ENTRY_TYPE)      # segundo uso del tipo: va por identificador
        out.int("n", 2)
        out.end_node()
        out.internal_ref(None, first)
        out.end_array()
        out.end_node()
        out.internal_ref("again", first)
        out.start_ref("boxed", "System.Int32, mscorlib")
        out.fixed(0x17, "<i", None, 7)
        out.end_node()
        out.start_ref("bytes", "System.Byte[], mscorlib")
        out.raw("<Bii", 0x08, 3, 2)
        out.buf += b"\x01\x00\x02\x00\x03\x00"
        out.end_node()
        root, nodes = odin.parse(bytes(out.buf))
        items = odin.as_list(root["items"], "items")
        self.assertEqual(root["items"]["$id"], list_id)
        self.assertEqual(root["items"]["$type"], synth.LIST_TYPE)
        self.assertEqual([items[0]["$type"], items[1]["$type"]], [synth.ENTRY_TYPE] * 2)
        self.assertEqual(items[0]["pos"], {"$type": "Demo.Vec, Demo", "x": 2.0})
        self.assertIs(odin.resolve(items[2], nodes), items[0])
        self.assertIs(odin.resolve(root["again"], nodes), items[0])
        self.assertEqual(root["boxed"]["$items"], [7])
        self.assertEqual(root["bytes"]["$items"][0]["$primitive"], b"\x01\x00\x02\x00\x03\x00")
        with self.assertRaises(UnexpectedFormat):
            odin.resolve(odin.Ref(99), nodes)
        with self.assertRaises(UnexpectedFormat):
            odin.as_list(root["boxed"], "boxed")

    def test_external_references_and_end_marker(self):
        out = synth.OdinWriter()
        out.tag(0x0B, "byIndex")
        out.raw("<i", 3)
        out.tag(0x32, "byName")
        out.string("thing")
        out.raw("<B", 0x31)
        root, _nodes = odin.parse(bytes(out.buf))
        self.assertEqual((root["byIndex"].kind, root["byIndex"].value), ("index", 3))
        self.assertEqual((root["byName"].kind, root["byName"].value), ("string", "thing"))

    def test_rejects_malformed_streams(self):
        good = synth.stage_payload([synth.entry(None, 0), synth.entry("a", "1.5")])
        odin.parse(good)
        cases = {
            "truncado": good[:-7],
            "etiqueta desconocida": b"\x34",
            "etiqueta cero": b"\x00",
            "sobran bytes": good + b"\x31\x00",
            "tipo suelto": struct.pack("<Bi", 0x30, 0),
        }
        out = synth.OdinWriter()
        out.start_ref("list", synth.LIST_TYPE)
        out.start_array(2)
        out.fixed(0x17, "<i", None, 1)
        out.end_array()
        out.end_node()
        cases["longitud de arreglo"] = bytes(out.buf)
        out = synth.OdinWriter()
        out.tag(0x01, "node")
        out.raw("<Bi", 0x30, 5)
        out.raw("<i", 0)
        out.end_node()
        cases["tipo sin definir"] = bytes(out.buf)
        out = synth.OdinWriter()
        out.int("same", 1)
        out.int("same", 2)
        cases["campo repetido"] = bytes(out.buf)
        out = synth.OdinWriter()
        out.tag(0x27, "text")
        out.raw("<Bi", 2, 0)
        cases["ancho de cadena"] = bytes(out.buf)
        for name, data in cases.items():
            with self.assertRaises(UnexpectedFormat, msg=name):
                odin.parse(data)

    @staticmethod
    def nested(depth):
        out = synth.OdinWriter()
        for _ in range(depth):
            out.start_struct("n", None)
        for _ in range(depth):
            out.end_node()
        return bytes(out.buf)

    def test_depth_limit_on_a_well_formed_stream(self):
        root, _nodes = odin.parse(self.nested(odin.MAX_DEPTH - 50))
        self.assertIn("n", root)
        with self.assertRaises(UnexpectedFormat) as ctx:
            odin.parse(self.nested(odin.MAX_DEPTH + 50))
        self.assertIn("anidamiento", str(ctx.exception))

    def test_narrow_strings_are_latin1(self):
        out = synth.OdinWriter()
        out.text("n", "ñ\xff", wide=False)
        self.assertEqual(odin.parse(bytes(out.buf))[0]["n"], "ñ\xff")

    def test_reference_to_node_zero(self):
        out = synth.OdinWriter()
        first = out.start_ref("a", synth.ENTRY_TYPE)
        out.end_node()
        out.internal_ref("b", first)
        root, nodes = odin.parse(bytes(out.buf))
        self.assertEqual(first, 0)
        self.assertIs(odin.resolve(root["b"], nodes), root["a"])

    def test_rejects_ambiguous_nodes(self):
        cases = {}
        out = synth.OdinWriter()
        out.start_ref("a", synth.ENTRY_TYPE)
        out.int("same", 1)
        out.int("same", 2)
        out.end_node()
        cases["campo repetido dentro de un nodo"] = bytes(out.buf)
        out = synth.OdinWriter()
        out.start_ref("a", synth.ENTRY_TYPE)
        out.end_node()
        out.next_node = 0
        out.start_ref("b", synth.ENTRY_TYPE)
        out.end_node()
        cases["identificador de nodo repetido"] = bytes(out.buf)
        for reserved in ("$array", "$items", "$type", "$id"):
            out = synth.OdinWriter()
            out.start_ref("a", synth.ENTRY_TYPE)
            out.int(reserved, 1)
            out.end_node()
            cases["nombre reservado " + reserved] = bytes(out.buf)
            out = synth.OdinWriter()
            out.int(reserved, 1)
            cases["nombre reservado en la raíz " + reserved] = bytes(out.buf)
        for name, data in cases.items():
            with self.assertRaises(UnexpectedFormat, msg=name):
                odin.parse(data)

    def test_dictionary_entries_keep_their_names(self):
        # Odin escribe cada par de un diccionario como un nodo con los campos $k y $v.
        out = synth.OdinWriter()
        out.start_ref("d", synth.LIST_TYPE)
        out.start_array(2)
        for key in (1, 2):
            out.start_struct(None, None)
            out.int("$k", key)
            out.text("$v", "valor %d" % key)
            out.end_node()
        out.end_array()
        out.end_node()
        root, nodes = odin.parse(bytes(out.buf))
        pairs = odin.as_list(odin.resolve(root["d"], nodes), "d")
        self.assertEqual([(p["$k"], p["$v"]) for p in pairs], [(1, "valor 1"), (2, "valor 2")])


if __name__ == "__main__":
    unittest.main()
