"""Lector del formato binario de Odin Serializer.

Produce un árbol genérico: cada nodo es un dict con sus campos por nombre, más
"$type" (nombre de tipo), "$id" (identificador de referencia) y "$array"
(elementos, si el nodo envuelve un arreglo). El lector exige consumir el flujo
completo: cualquier byte que no entienda es un error, no se salta.
"""
import struct
from decimal import Decimal

from .errors import UnexpectedFormat

# Tipos de entrada. Los pares van como (con nombre, sin nombre).
START_REF = (0x01, 0x02)
START_STRUCT = (0x03, 0x04)
END_NODE = 0x05
START_ARRAY = 0x06
END_ARRAY = 0x07
PRIMITIVE_ARRAY = 0x08
INTERNAL_REF = (0x09, 0x0A)
EXTERNAL_INDEX = (0x0B, 0x0C)
EXTERNAL_GUID = (0x0D, 0x0E)
NULL = (0x2D, 0x2E)
TYPE_NAME = 0x2F
TYPE_ID = 0x30
END_STREAM = 0x31
EXTERNAL_STRING = (0x32, 0x33)

# Primitivos de tamaño fijo: código con nombre -> formato de struct.
_FIXED = {0x0F: "<b", 0x11: "<B", 0x13: "<h", 0x15: "<H", 0x17: "<i", 0x19: "<I",
          0x1B: "<q", 0x1D: "<Q", 0x1F: "<f", 0x21: "<d", 0x25: "<H"}
BOOLEAN = (0x2B, 0x2C)
DECIMAL = (0x23, 0x24)
STRING = (0x27, 0x28)
GUID = (0x29, 0x2A)

_NAMED = set()
for _pair in (START_REF, START_STRUCT, INTERNAL_REF, EXTERNAL_INDEX, EXTERNAL_GUID, NULL,
              EXTERNAL_STRING, DECIMAL, STRING, GUID, BOOLEAN):
    _NAMED.add(_pair[0])
_NAMED.update(_FIXED)
MAX_DEPTH = 200
RESERVED = ("$type", "$id", "$array", "$items")


class Ref:
    """Referencia interna a un nodo ya leído."""
    __slots__ = ("node_id",)

    def __init__(self, node_id):
        self.node_id = node_id

    def __repr__(self):
        return "Ref(%d)" % self.node_id


class External:
    """Referencia a un objeto fuera del flujo (índice, GUID o cadena)."""
    __slots__ = ("kind", "value")

    def __init__(self, kind, value):
        self.kind, self.value = kind, value

    def __repr__(self):
        return "External(%s, %r)" % (self.kind, self.value)


def decimal_from_bits(raw):
    """System.Decimal de 16 bytes tal como está en memoria: banderas, hi, lo, mid."""
    flags, hi, lo, mid = struct.unpack("<IIII", raw)
    scale = (flags >> 16) & 0xFF
    if scale > 28 or flags & 0x7F00FFFF:
        raise UnexpectedFormat("Decimal con banderas inválidas: 0x%08X" % flags)
    # Se construye por dígitos: las operaciones aritméticas de Decimal redondean a 28 cifras.
    digits = tuple(int(char) for char in str((hi << 64) | (mid << 32) | lo))
    return Decimal((1 if flags & 0x80000000 else 0, digits, -scale))


class _Reader:
    def __init__(self, data):
        self.data = data
        self.pos = 0
        self.types = {}
        self.nodes = {}

    def fail(self, message):
        raise UnexpectedFormat("Odin: %s (offset %d de %d)" % (message, self.pos, len(self.data)))

    def take(self, size):
        if size < 0 or self.pos + size > len(self.data):
            self.fail("lectura de %d bytes fuera del flujo" % size)
        chunk = self.data[self.pos:self.pos + size]
        self.pos += size
        return chunk

    def unpack(self, fmt):
        return struct.unpack(fmt, self.take(struct.calcsize(fmt)))[0]

    def string(self):
        wide = self.unpack("<B")
        length = self.unpack("<i")
        if wide == 0:
            return self.take(length).decode("latin-1")
        if wide == 1:
            return self.take(2 * length).decode("utf-16-le", "surrogatepass")
        self.fail("indicador de ancho de cadena desconocido: %d" % wide)

    def type_entry(self):
        code = self.unpack("<B")
        if code == TYPE_NAME:
            type_id = self.unpack("<i")
            name = self.string()
            self.types[type_id] = name
            return name
        if code == TYPE_ID:
            type_id = self.unpack("<i")
            if type_id not in self.types:
                self.fail("identificador de tipo %d sin definir" % type_id)
            return self.types[type_id]
        if code == NULL[1]:
            return None
        self.fail("se esperaba un tipo y llegó la entrada 0x%02X" % code)

    def node_body(self, node, depth):
        """Lee hijos hasta el fin del nodo."""
        while True:
            code = self.unpack("<B")
            if code == END_NODE:
                return node
            if code == START_ARRAY:
                if "$array" in node:
                    self.fail("nodo con dos arreglos")
                node["$array"] = self.array(depth)
                continue
            name, value = self.entry(code, depth)
            if name is None:
                node.setdefault("$items", []).append(value)
            else:
                # Un campo no puede pisar los datos que anota el propio lector. Odin sí usa
                # otros nombres con $, como $k y $v en los diccionarios.
                if name in node or name in RESERVED:
                    self.fail("campo repetido o reservado %r" % name)
                node[name] = value

    def array(self, depth):
        length = self.unpack("<q")
        if length < 0 or length > len(self.data):
            self.fail("longitud de arreglo imposible: %d" % length)
        items = []
        while True:
            code = self.unpack("<B")
            if code == END_ARRAY:
                break
            _name, value = self.entry(code, depth)
            items.append(value)
        if len(items) != length:
            self.fail("el arreglo declara %d elementos y tiene %d" % (length, len(items)))
        return items

    def entry(self, code, depth):
        """Lee una entrada de valor. Devuelve (nombre o None, valor)."""
        if depth > MAX_DEPTH:
            self.fail("anidamiento excesivo")
        named = code in _NAMED
        base = code if named else code - 1
        name = None
        if named:
            name = self.string()
        elif base not in _NAMED and code != PRIMITIVE_ARRAY:
            self.fail("entrada desconocida 0x%02X" % code)
        if code == PRIMITIVE_ARRAY:
            count = self.unpack("<i")
            width = self.unpack("<i")
            if count < 0 or width <= 0:
                self.fail("arreglo primitivo inválido")
            return None, {"$primitive": self.take(count * width), "$width": width}
        if base == START_REF[0]:
            node = {"$type": self.type_entry()}
            node_id = self.unpack("<i")
            node["$id"] = node_id
            if node_id >= 0:
                if node_id in self.nodes:
                    self.fail("identificador de nodo repetido: %d" % node_id)
                self.nodes[node_id] = node
            return name, self.node_body(node, depth + 1)
        if base == START_STRUCT[0]:
            node = {"$type": self.type_entry()}
            return name, self.node_body(node, depth + 1)
        if base == INTERNAL_REF[0]:
            return name, Ref(self.unpack("<i"))
        if base == EXTERNAL_INDEX[0]:
            return name, External("index", self.unpack("<i"))
        if base == EXTERNAL_GUID[0]:
            return name, External("guid", self.take(16).hex())
        if base == EXTERNAL_STRING[0]:
            return name, External("string", self.string())
        if base == NULL[0]:
            return name, None
        if base == DECIMAL[0]:
            return name, decimal_from_bits(self.take(16))
        if base == STRING[0]:
            return name, self.string()
        if base == GUID[0]:
            return name, self.take(16).hex()
        if base == BOOLEAN[0]:
            return name, self.unpack("<B") == 1
        if base in _FIXED:
            return name, self.unpack(_FIXED[base])
        self.fail("entrada sin manejar 0x%02X" % code)


def parse(data):
    """Analiza un bloque binario de Odin y devuelve (campos, nodos_por_id)."""
    reader = _Reader(bytes(data))
    root = {}
    try:
        while reader.pos < len(reader.data):
            code = reader.unpack("<B")
            if code == END_STREAM:
                break
            name, value = reader.entry(code, 0)
            if name is None:
                root.setdefault("$items", []).append(value)
            else:
                if name in root or name in RESERVED:
                    reader.fail("campo raíz repetido o reservado %r" % name)
                root[name] = value
    except RecursionError:
        reader.fail("anidamiento excesivo")
    if reader.pos != len(reader.data):
        reader.fail("quedan %d bytes sin leer" % (len(reader.data) - reader.pos))
    return root, reader.nodes


def resolve(value, nodes):
    """Sustituye una referencia interna por el nodo al que apunta."""
    if isinstance(value, Ref):
        if value.node_id not in nodes:
            raise UnexpectedFormat("Odin: referencia interna %d sin destino" % value.node_id)
        return nodes[value.node_id]
    return value


def as_list(node, what):
    """Elementos de un nodo que envuelve un arreglo (List<T> o T[])."""
    if not isinstance(node, dict) or "$array" not in node:
        raise UnexpectedFormat("Odin: %s no es una lista" % what)
    return node["$array"]
