"""En Linux: compara cada programa de la consola con el de Direct3D 11 del que salió.

    python3 -m muse_port.shaders.check <carpeta del paso> <casos por programa> [sha ...]

Ejecuta el microcódigo en el simulador de xsdk y el DXBC en interpret, con las mismas entradas al azar, y compara salidas y descartes.
La carpeta es la que deja el paso shaders en temp: dxbc/, xenos/ y xenos/compiled.json. Escribe los programas que no dan lo mismo, con
el motivo, y termina con 1 si hay alguno.
"""
import json
import math
import multiprocessing
import os
import random
import struct
import sys
from pathlib import Path

sys.path.insert(0, os.environ["XSDK_ROOT"] + "/xenos-toolchain")
import xdis.simulate as simulate  # noqa: E402
import xdis.xenos_ucode as xenos_ucode  # noqa: E402

from .interpret import run, to_bits  # noqa: E402
from .translate import ALL, COORDINATES, POSITION as SYSTEM_POSITION, Translator, as_float  # noqa: E402

POSITION = int(xenos_ucode.ExportRegister.kVSPosition)
TOLERANCE = 2e-3
# Error que se da al seno y al coseno. Hay sombreadores que sacan ruido de sin(x) * 43758: si uno de estos errores ya cambia el
# original tanto como la diferencia que se busca, ahí no hay nada que comparar. Con un ruido que pasa por un recorte (clamp), unos pocos
# errores pueden caer todos en el mismo lado: antes de dar un programa por malo se prueban más.
SHIFTS = (1e-6, -1e-6, 1e-5, -1e-5, 1e-4, -1e-4)
MORE_SHIFTS = tuple(k * 3.7e-6 for k in range(-30, 31) if k)
ATTEMPTS = 10    # cuántos casos se prueban, como mucho, por cada uno que hay que comparar: los que no tienen un resultado definido no cuentan
CUBE_FACES = (lambda s, t: (1.0, -t, -s), lambda s, t: (-1.0, -t, s), lambda s, t: (s, 1.0, t), lambda s, t: (s, -1.0, -t), lambda s, t: (s, -t, 1.0), lambda s, t: (-s, -t, -1.0))


def texel(binding, at, level):
    """Una textura inventada, distinta en cada binding y suave en las coordenadas."""
    u, v, w = [x if math.isfinite(x) else 0.0 for x in at] + [0.0] * (3 - len(at))
    return [simulate.single(0.5 + 0.5 * math.sin(1.3 * u + 0.7 * v * (c + 1) + 0.4 * w + binding * 1.1 + c * 0.9 + 0.1 * (level or 0))) for c in range(4)]


def vertex_elements(container):
    """Las lecturas de vértices del microcódigo, en su orden: registro, canal y formato en cada palabra."""
    words = struct.unpack(">%dI" % (len(container) // 4), container)
    record = words[6] // 4
    first, count, shared = record + 8, words[record + 6], words[record + 7]
    table = words[first + count * 2:first + count * 2 + shared] if shared else words[first:first + count]
    return sorted(table, key=lambda x: x & 0xFFF)


def vertex_input(element):
    """Location de una lectura. El compilador de xsdk nombra la 0 POSITION, la 1 COLOR y las demás TEXCOORD, como Direct3D 9."""
    usage, index = element >> 12 & 15, element >> 16 & 15
    return {0: 0, 10: 1, 5: 2 + index}[usage]


class Case:
    """Las entradas al azar de una ejecución, vistas desde los dos lados."""

    def __init__(self, translator, needs, resources, integers, rnd, turn):
        self.undefined = False      # el original leyó una textura en una coordenada que no es un número: no hay resultado que comparar
        self.translator, scale = translator, (1.0, 1.0, 4.0, 0.25)[turn % 4]
        self.constants = []
        for j in range(4 * max(len(translator.registers), 1)):
            x = float(rnd.choice([0, 1])) if j in integers else rnd.uniform(-1, 1) * scale if rnd.random() < 0.6 else rnd.uniform(0, 1)
            self.constants.append(simulate.single(x))
        if translator.table:        # una constante que elige un puesto de la tabla no es negativa; entre -1 y 0, ftoi da 0 y la consola, -1
            self.constants = [abs(x) for x in self.constants]
        for register, fixed in translator.table.items():
            self.constants[4 * register:4 * register + 4] = fixed
        self.integers = integers
        self.inputs = {e["register"]: [simulate.single(rnd.uniform(-1, 1) * scale if turn % 2 else rnd.uniform(0, 1)) for _ in range(4)] for e in translator.program["inputs"]}
        base = next((register for kind, group, binding, register in resources if (kind, group, binding) == ("uniform", 0, 0)), 0)
        self.slots = {register: binding for kind, _, binding, register in resources if kind == "sampler"}
        self.registers = {base + r: self.constants[4 * r:4 * r + 4] for r in range(len(translator.registers))}
        # La posición del píxel (gl_FragCoord) es el valor absoluto del registro que sigue a los interpoladores más c255.
        self.position = next((e["register"] for e in translator.program["inputs"] if translator.pixel and e["system"] == SYSTEM_POSITION), None)
        if self.position is not None:
            self.inputs[self.position] = [abs(x) for x in self.inputs[self.position]]
            self.registers[255] = [0.0] * 4
        self.registers.update((need["literal"][0], list(need["literal"][1])) for need in needs if "literal" in need)
        self.registers.update((register, [1.0, 0.0, 0.0, 0.0]) for kind, _, _, register in resources if kind == "comparison")
        self.loops = dict(need["loop"] for need in needs if "loop" in need)

    # ---- Direct3D 11
    def constant(self, buffer, vector, part):
        j = self.translator.registers.get((buffer, vector), -1) * 4 + part
        if j < 0:
            return 0
        return int(self.constants[j]) & ALL if j in self.integers else to_bits(self.constants[j])

    def texture(self, pair, at, dimension, level, reference):
        self.undefined = self.undefined or any(x != x for x in at)
        if dimension == "cube":
            largest = max(map(abs, at)) or 1.0
            at = [x / largest for x in at]
        found = texel(self.translator.samples[pair], at, level)
        return found if reference is None else [1.0 if reference < found[0] else 0.0] * 4

    def original(self, shift=0.0):
        return run(self.translator, self.inputs, self.constant, self.texture, shift)

    # ---- La consola
    def fetch(self, slot, at, lod):
        binding = self.slots[slot]
        level = lod.register if lod.register is not None else None if lod.computed else lod.bias
        dimension = next(self.translator.dimensions[texture] for (texture, _), k in self.translator.samples.items() if k == binding)
        if dimension == "cube":
            return texel(binding, CUBE_FACES[int(at[2])]((at[0] - 1.5) * 2, (at[1] - 1.5) * 2), level)
        return texel(binding, at[:COORDINATES[dimension]], level)

    def console(self, container):
        by_location = {location: register for register, location in self.translator.locations.items()}
        common = {"constants": self.registers, "texture_lod": self.fetch, "loops": self.loops}
        if self.translator.pixel:
            registers = {k: self.inputs[by_location[k]] if k in by_location else self.inputs.get(self.position, [0.0] * 4) for k in range(16)}
            return simulate.run_group(container, [registers] * 4, quads=True, **common)[0]
        elements = vertex_elements(container)
        return simulate.run(container, registers={0: [3.0, 0, 0, 0]}, vertex_fetch=lambda n, *_: self.inputs[by_location[vertex_input(elements[n])]], **common)


def difference(case, container):
    """Por qué no coinciden los dos lados en este caso, o None."""
    translator, (original, killed), console = case.translator, case.original(), case.console(container)
    if case.undefined:
        return None
    if translator.pixel and killed != console.killed:
        return "descarta %s y debería %s" % (console.killed, killed)
    if killed:
        return None
    for e in translator.program["outputs"]:
        r = e["register"]
        if r == ALL:
            continue
        exported = console.exports.get(r if translator.pixel else POSITION if e["system"] == 1 else translator.interpolators[r])
        for c in range(4):
            a, b = as_float(original.get(("o", r, c), 0)), exported[c] if exported else 0.0
            if not e["mask"] >> c & 1 or not math.isfinite(a) or abs(a) > 1e15:
                continue
            if math.isfinite(b) and abs(a - b) <= TOLERANCE * max(1.0, abs(a)):
                continue
            if not any(abs(as_float(case.original(shift)[0].get(("o", r, c), 0)) - a) > TOLERANCE for shift in SHIFTS + MORE_SHIFTS):
                return "o%d.%s da %g y debería %g" % (r, "xyzw"[c], b, a)
    return None


def check(job):
    folder, name, compiled, cases = job
    sha = name.partition(".")[0]
    translator = Translator((folder / "dxbc" / (sha + ".dxbc")).read_bytes())
    translator.glsl()
    container, rnd = (folder / "xenos" / (name + ".bin")).read_bytes(), random.Random(sha)
    integers = {int(constant[2:-1]) * 4 + part for constant, part in translator.integer_constants if "+" not in constant}
    try:
        done, turn = 0, 0
        while done < cases and turn < ATTEMPTS * cases:
            case = Case(translator, compiled["needs"], compiled["resources"], integers, rnd, turn)
            why = difference(case, container)
            if why:
                return sha, "%s en el caso %d" % (why, turn)
            done, turn = done + (not case.undefined), turn + 1
        if not done:
            return sha, "ningún caso da un resultado definido"
    except (NotImplementedError, KeyError, IndexError, ValueError, RuntimeError) as e:
        return sha, "no se pudo comparar: %r" % e
    return sha, None


def main():
    folder, cases, only = Path(sys.argv[1]), int(sys.argv[2]), set(sys.argv[3:])
    compiled = json.loads((folder / "xenos" / "compiled.json").read_text(encoding="utf-8"))
    jobs = [(folder, name, one, cases) for name, one in sorted(compiled.items())
            if "needs" in one and (folder / "dxbc" / (name.partition(".")[0] + ".dxbc")).is_file() and (not only or name.partition(".")[0] in only)]
    with multiprocessing.Pool(int(os.environ.get("JOBS", 1))) as pool:
        bad = {sha: why for sha, why in pool.imap_unordered(check, jobs, chunksize=4) if why}
    for sha, why in sorted(bad.items()):
        print(sha, why)
    if bad:
        print("%d de %d programas no dan lo mismo que los originales. ¿Es la revisión de xsdk que pide docs/PORT_BUILD.md?" % (len(bad), len(jobs)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
