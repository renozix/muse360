import struct
import unittest

import _path  # noqa: F401
from muse_port.errors import PortError
from muse_port.metadata import convert, defaults, layout
from muse_port.steps import boundary

# Cabeceras inventadas con las mismas formas que las de libil2cpp.
HEADER = """
typedef int32_t NameIndex;
typedef struct Color
{
    NameIndex nameIndex;
    uint16_t parts[COLOR_PARTS];
#if RUNTIME_MONO
    int64_t other;
#else
    uint32_t token; // comentario; con punto y coma
#endif
} Color;
typedef struct Il2CppGlobalMetadataHeader
{
    int32_t sanity;
    int32_t version;
    int32_t stringOffset; // textos
    int32_t stringCount;
    int32_t colorsOffset; // Color
    int32_t colorsCount;
} Il2CppGlobalMetadataHeader;
"""
RUNTIME = """
#define COLOR_PARTS 2
typedef enum Kind { A, B } Kind;
typedef union Any { NameIndex a; Kind b; } Any;
typedef struct Mixed { Kind kind; Any any; } Mixed;
typedef struct Padded { uint8_t a; int32_t b; } Padded;
typedef struct Pointer { void* p; } Pointer;
"""


class Layout(unittest.TestCase):
    def test_sections(self):
        text, colors = layout.parse([HEADER, RUNTIME])
        self.assertEqual((text.name, text.format), ("string", ""))
        self.assertEqual((colors.name, colors.format), ("colors", "iHHI"))
        self.assertEqual(colors.fields, {"nameIndex": 0, "parts.0": 1, "parts.1": 2, "token": 3})

    def test_enum_and_union(self):
        self.assertEqual(layout.Types([HEADER, RUNTIME]).fields("Mixed"), [("kind", "i"), ("any", "i")])

    def test_padding_is_rejected(self):
        with self.assertRaises(PortError):
            layout.parse([HEADER.replace("// Color", "// Padded"), RUNTIME])

    def test_unknown_structure_is_rejected(self):
        for name in ("Pointer", "Nothing", ""):
            with self.assertRaises(PortError):
                layout.parse([HEADER.replace("// Color", "// " + name), RUNTIME])


class Convert(unittest.TestCase):
    def setUp(self):
        self.sections = layout.parse([HEADER, RUNTIME])

    def data(self, order, version=24):
        return struct.pack(order + "Ii4i", 0xFAB11BAF, version, 24, 4, 28, 24) + b"ab\0\0" + struct.pack(order + "iHHIiHHI", 1, 2, 3, 4, 5, 6, 7, 8)

    def test_metadata(self):
        self.assertEqual(convert.metadata(self.sections, self.data("<"), []), self.data(">"))

    def test_other_version(self):
        with self.assertRaises(PortError):
            convert.metadata(self.sections, self.data("<", 27), [])

    def test_spans(self):
        self.assertEqual(convert.swapped(bytes(range(9)), [(0, 1, 1), (1, 4, 2), (5, 4, 4)]), bytes([0, 2, 1, 4, 3, 8, 7, 6, 5]))

    def test_resources(self):
        def make(order):
            return struct.pack(order + "ii", 4 + 2 * 8 + 3, 2) + struct.pack(order + "ii", 2, 1) + b"a" + struct.pack(order + "ii", 3, 2) + b"bc" + b"12345"
        self.assertEqual(convert.resources(make("<")), make(">"))
        with self.assertRaises(PortError):
            convert.resources(make("<") + b"x")


class Defaults(unittest.TestCase):
    TYPES = """
extern const Il2CppType a_0_0_1;
const Il2CppType a_0_0_1 = { (void*)5, 32854, IL2CPP_TYPE_I4, 0, 0, 0 };
const Il2CppType b_0_0_1 = { (void*)6, 256, IL2CPP_TYPE_VALUETYPE, 0, 0, 0 };
const Il2CppType c_0_0_0 = { NULL, 0, IL2CPP_TYPE_STRING, 0, 0, 0 };
const Il2CppType* const  g_Il2CppTypeTable[3] = 
{
	&a_0_0_1,
	&b_0_0_1,
	&c_0_0_0,
};
const Il2CppType d_0_0_0 = { NULL, 0, IL2CPP_TYPE_I8, 0, 0, 0 };
"""

    def tables(self, values):
        rows = {"images": "nameIndex typeStart typeCount", "typeDefinitions": "fieldStart field_count", "fields": "typeIndex token",
                "fieldDefaultValues": "fieldIndex typeIndex dataIndex", "parameterDefaultValues": "typeIndex dataIndex"}
        row = {n: convert.namedtuple(n, f) for n, f in rows.items()}
        # Tres campos: un entero, una matriz constante y otro entero que comparte valor con el primero.
        return {"string": b"\0One.dll\0", "fieldAndParameterDefaultValueData": values, "images": [row["images"](1, 0, 1)], "typeDefinitions": [row["typeDefinitions"](0, 3)],
                "fields": [row["fields"](0, 100), row["fields"](1, 101), row["fields"](0, 102)],
                "fieldDefaultValues": [row["fieldDefaultValues"](*v) for v in ((0, 0, 0), (1, 1, 4), (2, 0, 0))],
                "parameterDefaultValues": [row["parameterDefaultValues"](*v) for v in ((2, 10), (0, -1))]}

    def test_type_table(self):
        self.assertEqual(defaults.type_table(self.TYPES.splitlines(True)), [(32854, "I4"), (256, "VALUETYPE"), (0, "STRING")])

    def test_spans(self):
        types, arrays = defaults.type_table(self.TYPES.splitlines(True)), defaults.constant_arrays("One.dll\t101\t6\tUInt16\t0\tA.b\n")
        values = struct.pack("<i3Hi", 7, 1, 2, 3, 2) + b"hi"
        spans = defaults.spans(self.tables(values), types, arrays)
        self.assertEqual(spans, [(0, 4, 4), (4, 6, 2), (10, 4, 4)])
        self.assertEqual(convert.swapped(values, spans), struct.pack(">i3Hi", 7, 1, 2, 3, 2) + b"hi")
        with self.assertRaises(PortError):      # la matriz pisa el texto
            defaults.spans(self.tables(values), types, {("One.dll", 101): (8, 2)})
        with self.assertRaises(PortError):      # una matriz que nadie usa
            defaults.spans(self.tables(values), types, {})

    def test_unknown_width(self):
        for line in ("One.dll\t1\t8\tIntPtr\t0\t", "One.dll\t1\t8\tInt32,Byte\t0\t", "One.dll\t1\t8\tInt32\t1\t", "One.dll\t1\t8\t\t1\t"):
            with self.assertRaises(PortError):
                defaults.constant_arrays(line)
        self.assertEqual(defaults.constant_arrays("One.dll\t1\t8\t\t0\t"), {("One.dll", 1): (8, 1)})     # si nadie la lee, da igual

    def test_unicode_levels(self):
        first, middle = 0x1100, 16      # el primer nivel tiene una entrada por cada 256 caracteres; aquí todas van al mismo bloque
        table = [first] * first + [first + middle] * middle + [0xAABB] * 8
        positions = defaults.unicode_levels(struct.pack("<%dH" % len(table), *table))
        self.assertEqual(positions, list(range(0, 2 * (first + middle), 2)))
        table[first] = 0                # un dato que cae sobre los índices
        with self.assertRaises(PortError):
            defaults.unicode_levels(struct.pack("<%dH" % len(table), *table))


class NativeKeys(unittest.TestCase):
    def test_header(self):
        text = boundary.native_keys({(4, 0x22), (1, 0x11), (114, 1), (114, 2)}, {1: "One", 4: "Four"})
        self.assertIn("\tX(1, One, 0x0000000000000011ull) \\\n\tX(4, Four, 0x0000000000000022ull)\nenum", text)
        with self.assertRaises(PortError):
            boundary.native_keys({(4, 1), (4, 2)}, {4: "Four"})

    def test_internal_calls(self):
        self.assertEqual(boundary.internal_calls('f = (g)il2cpp_codegen_resolve_icall ("A.B::C(System.Int32)");'), {"A.B::C(System.Int32)"})


if __name__ == "__main__":
    unittest.main()
