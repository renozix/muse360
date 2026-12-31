"""Junta las funciones iguales del C++ generado: il2cpp repite miles de genéricos que acaban en las mismas instrucciones.

    fold.py fold <programa sin juntar.elf> <carpeta de objetos> <carpeta de salida>
    fold.py check <programa sin juntar.elf> <programa.elf>

fold mira el juego ya enlazado, busca las funciones que coinciden instrucción a instrucción, con los mismos destinos de salto, y
escribe otra copia de los objetos en la que todos los nombres de un grupo apuntan a la primera; el enlazador tira las demás. El
programa que se mira tiene que llevar el motor de verdad: con huecos en su lugar, muchas llamadas distintas parecerían iguales.
check compara los dos programas: cada llamada y cada tabla tienen que apuntar a lo mismo que antes, salvo lo que se ha juntado.
Corre en Linux y solo usa la biblioteca estándar.
"""
import collections
import re
import struct
import sys
from pathlib import Path

GENERATED = re.compile(r"_m[0-9A-F]{40}|^_Z\d+RuntimeInvoker_|_gshared|AdjustorThunk")
# Cada zona tiene su propia copia. Un salto de más de 32 MB pasa por un trozo que añade el enlazador y que pisa r12 y ctr, y GCC
# (-fipa-ra) da por intactos esos registros al llamar a una función de su mismo archivo: con una copia lejana, el programa falla.
ZONE = 24 << 20
SAME_FILE = 8 << 20                                  # más lejos que esto, seguro que son archivos distintos
CODE, LOADED = 4, 2                                  # banderas de sección
OBJECT, FUNCTION, SECTION, FILE = 1, 2, 3, 4         # tipos de símbolo
LOCAL, GLOBAL, WEAK = 0, 1, 2

Symbol = collections.namedtuple("Symbol", "name address size bind kind section")


class Elf:
    """Un ELF de 32 bits big-endian, programa u objeto."""
    def __init__(self, data):
        self.data = data
        self.table, = struct.unpack_from(">I", data, 32)
        count, names = struct.unpack_from(">HH", data, 48)
        first = struct.unpack_from(">10I", data, self.table) if self.table else (0,) * 10
        count, names = count or first[5], first[6] if names == 0xFFFF else names     # con más de 65279 secciones, las cuentas van en la primera
        # nombre, tipo, banderas, dirección, posición, tamaño, enlace, información, alineación, tamaño de entrada
        self.sections = [struct.unpack_from(">10I", data, self.table + 40 * i) for i in range(count)]
        self.named = {self.text(self.sections[names][4] + s[0]): s for s in self.sections}

    def text(self, at):
        return self.data[at:self.data.index(0, at)].decode("latin-1")

    def symbols(self):
        """Los símbolos con sitio en el programa, por nombre."""
        table = next((s for s in self.sections if s[1] == 2), None)
        if table is None:
            return []
        strings, out = self.sections[table[6]][4], []
        for name, address, size, info, _, section in struct.iter_unpack(">IIIBBH", self.data[table[4]:table[4] + table[5]]):
            if 0 < section < 0xFF00 and info & 15 not in (SECTION, FILE):
                out.append(Symbol(self.text(strings + name), address, size, info >> 4, info & 15, section))
        out.sort(key=lambda s: s.name)
        return out

    def is_code(self, symbol):
        return bool(self.sections[symbol.section][2] & CODE)

    def catchers(self):
        """Direcciones de las funciones que capturan excepciones: las que tienen tabla propia en .eh_frame."""
        if ".eh_frame" not in self.named:
            return set()
        _, _, _, base, start, size = self.named[".eh_frame"][:6]
        out, common, at, data = set(), {}, start, self.data
        while at < start + size - 4:
            length, link = struct.unpack_from(">II", data, at)
            if length == 0:
                break
            if link == 0:
                common[at] = b"L" in data[at + 9:data.index(0, at + 9)]
            elif common[at + 4 - link]:
                out.add((base + at + 8 - start + struct.unpack_from(">i", data, at + 8)[0]) & 0xFFFFFFFF)
            at += length + 4
        return out


def signed(value, bit):
    return value - ((value & bit) << 1)


def far(word):
    """Lo que salta un b o un bl."""
    return signed(word & 0x3FFFFFC, 0x2000000)


def is_far(word):
    return word >> 26 == 18 and not word & 2         # el bit 2 marca un destino absoluto


def body(elf, start, size, base, offset):
    """(instrucciones con los destinos en blanco, [(posición, destino)]), o None si un salto condicional sale de la función."""
    at, targets = start - base + offset, []
    words = list(struct.unpack_from(">%dI" % (size // 4), elf.data, at))
    for i, word in enumerate(words):
        here = start + 4 * i
        if is_far(word):
            to = (here + far(word)) & 0xFFFFFFFF
            if not start <= to < start + size:
                words[i] = word & 0xFC000001
                targets.append((i, to))
        elif word >> 26 == 16 and not word & 2 and not start <= here + signed(word & 0xFFFC, 0x8000) < start + size:
            return None
    return struct.pack(">%dI" % len(words), *words), tuple(targets)


def twins(elf):
    """{nombre: nombre de la función que se queda}, y los bytes que sobran."""
    base, offset = elf.named[".text"][3:5]
    functions, empty = {}, set()                     # empty: funciones sin cuerpo, lo que il2cpp no implementa
    for s in elf.symbols():
        if s.size == 0 and (elf.is_code(s) or s.bind == WEAK):
            empty.add(s.address)
        elif s.bind == GLOBAL and elf.is_code(s):
            functions.setdefault(s.address, s)
    catchers, bodies = elf.catchers(), {}
    for at, s in functions.items():
        if at in catchers or s.size & 3 or "ReversePInvokeWrapper" in s.name or not GENERATED.search(s.name):
            continue
        found = body(elf, at, s.size, base, offset)
        # Una función vacía comparte dirección con la siguiente: no se sabe a cuál de las dos se llama.
        if found and not any(to in empty for _, to in found[1]):
            bodies[at] = found
    # Dos funciones que llaman a otras dos iguales son iguales también: se repite hasta que no cambia nada.
    keep = {}
    while True:
        seen, now = {}, {}
        for at in sorted(bodies):
            words, targets = bodies[at]
            first = seen.setdefault(((at - base) // ZONE, words, tuple((i, keep.get(to, to)) for i, to in targets)), at)
            if first != at:
                now[at] = first
        if now == keep:
            break
        keep = now
    return {functions[a].name: functions[b].name for a, b in keep.items()}, sum(functions[a].size for a in keep)


def renamed(data, names):
    """Un objeto con sus nombres cambiados según names (bytes). La copia que deja de usarse queda débil: gana la primera."""
    elf = Elf(data)
    table = next((s for s in elf.sections if s[1] == 2), None)
    if table is None:
        return data
    out, link = bytearray(data), table[6]
    strings, placed = bytearray(data[elf.sections[link][4]:elf.sections[link][4] + elf.sections[link][5]]), {}
    for at in range(table[4], table[4] + table[5], 16):
        name, info, section = *struct.unpack_from(">I", out, at), out[at + 12], *struct.unpack_from(">H", out, at + 14)
        new = names.get(bytes(strings[name:strings.index(0, name)]))
        if new is None or info >> 4 == LOCAL:
            continue
        if new not in placed:
            placed[new] = len(strings)
            strings += new + b"\0"
        struct.pack_into(">I", out, at, placed[new])
        if section:
            out[at + 12] = WEAK << 4 | info & 15
    if not placed:
        return data
    out += bytes(-len(out) % 4)
    struct.pack_into(">II", out, elf.table + 40 * link + 16, len(out), len(strings))
    return bytes(out + strings)


def fold(program, objects, out):
    names, spare = twins(Elf(Path(program).read_bytes()))
    names = {a.encode("latin-1"): b.encode("latin-1") for a, b in names.items()}
    Path(out).mkdir(parents=True, exist_ok=True)
    for path in sorted(Path(objects).glob("*.o")):
        (Path(out) / path.name).write_bytes(renamed(path.read_bytes(), names))
    print("funciones juntadas: %d (%.1f MB)" % (len(names), spare / 1048576))


class Program:
    """Lo que check compara de un programa: qué nombres hay en cada dirección y dónde está cada nombre."""
    def __init__(self, elf):
        self.data, self.at, self.places = elf.data, {}, {}
        self.sections = [(s[3], s[3] + s[5], s[4]) for s in elf.sections if s[3] and s[1] == 1]
        for s in elf.symbols():
            if s.size:
                self.at.setdefault(s.address, set()).add(s.name)
                if s.bind != LOCAL:
                    self.places[s.name] = s.address, s.size, elf.is_code(s)

    def words(self, start, size):
        for low, high, offset in self.sections:
            if low <= start < high:
                return struct.unpack_from(">%dI" % (size // 4), self.data, offset + start - low)
        return None

    def jump(self, start):
        """Destino del trozo que añade el enlazador para un salto lejano, o None: lis r12, addi r12, mtctr, bctr."""
        code = self.words(start, 16)
        if code and code[0] >> 16 == 0x3D80 and code[3] == 0x4E800420:
            return ((code[0] << 16) + signed(code[1] & 0xFFFF, 0x8000)) & 0xFFFFFFFF
        return None


def differences(before, after, names):
    """Lo que no apunta a lo mismo en los dos programas, cuántas piezas se han mirado y cuántas llamadas pasan por un salto lejano."""
    a, b, wrong, looked, detours = Program(before), Program(after), [], 0, 0
    loaded = [(s[3], s[3] + s[5]) for s in before.sections if s[2] & LOADED and s[5]]
    for name, (start, size, code) in a.places.items():
        if name not in b.places:
            continue
        there, other, _ = b.places[name]
        if size != other:
            wrong.append("%s: cambia de tamaño" % name)
            continue
        old, new = a.words(start, size), b.words(there, size)
        if old is None or new is None or old == new and not code:
            continue
        looked += 1
        for i, (u, v) in enumerate(zip(old, new)):
            distance = None
            if code:
                if u >> 26 != v >> 26:
                    wrong.append("%s: cambia la instrucción %d" % (name, i))
                    break
                if u >> 26 != 18:
                    continue
                u, v = (start + 4 * i + far(u)) & 0xFFFFFFFF, (there + 4 * i + far(v)) & 0xFFFFFFFF
                if start <= u < start + size:
                    continue
                distance = abs(u - start)
            was = a.at.get(u)
            if not was or not any(low <= u < high for low, high in loaded):
                continue
            wanted = was | {names.get(n, n) for n in was}
            if wanted & b.at.get(v, set()):
                continue
            if code and distance > SAME_FILE and wanted & b.at.get(b.jump(v), set()):
                detours += 1
            else:
                wrong.append("%s: la palabra %d ya no apunta a %s" % (name, i, min(was)))
    return wrong, looked, detours


def check(before, after):
    before, after = Elf(Path(before).read_bytes()), Elf(Path(after).read_bytes())
    wrong, looked, detours = differences(before, after, twins(before)[0])
    for line in wrong[:25]:
        print(line)
    print("piezas comparadas: %d, mal: %d, llamadas con salto lejano: %d" % (looked, len(wrong), detours))
    return 1 if wrong or not looked else 0


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "fold":
        fold(*sys.argv[2:])
    elif len(sys.argv) == 4 and sys.argv[1] == "check":
        sys.exit(check(*sys.argv[2:]))
    else:
        sys.exit(__doc__)
