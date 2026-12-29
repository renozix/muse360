"""Traduce las líneas «pila: <dirección>» del registro de la consola a funciones del programa.

    python tools/port/muse360_port.py symbols <default.log>

Corre en Linux: symbols.py <registro> [programa con símbolos]. El programa tiene que ser el de esa misma compilación: el paso fold deja
el último en $MUSE_LINUX_WORK/program/game.elf.
"""
import bisect
import os
import re
import subprocess
import sys

STACK = re.compile(r"pila: ([0-9a-f]{8})$")


def functions(nm):
    """[(dirección, nombre)] de las funciones que lista nm -C, en orden."""
    lines = (line.split(None, 2) for line in nm.splitlines())
    return sorted((int(p[0], 16), p[2]) for p in lines if len(p) == 3 and p[1] in "tTwW")


def translate(log, table):
    starts = [address for address, _ in table]
    for line in log:
        line = line.strip()
        m = STACK.match(line)
        if m:
            address = int(m.group(1), 16)
            i = bisect.bisect_right(starts, address) - 1
            yield "%08x %s" % (address, "%s+0x%x" % (table[i][1], address - starts[i]) if i >= 0 else "?")
        elif line.startswith("pila:"):
            yield line


def main(log, program=None):
    home = os.path.expanduser("~")
    program = program or os.path.join(os.environ.get("MUSE_LINUX_WORK") or home + "/muse_port", "program", "game.elf")
    if not os.path.isfile(program):
        sys.exit("no está %s: construye antes el port" % program)
    nm = os.path.join(os.environ.get("XSDK_TOOLCHAIN") or home + "/xsdk-gcc", "bin", "powerpc-xsdk-elf-nm")
    listing = subprocess.run([nm, "-C", program], stdout=subprocess.PIPE, check=True, encoding="utf-8", errors="replace").stdout
    with open(log, encoding="utf-8", errors="replace") as f:
        print("\n".join(translate(f, functions(listing))) or "el registro no tiene ninguna pila")


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    main(*sys.argv[1:])
