"""Comprueba que el repositorio no lleve contenido ajeno, binarios ni datos privados.

    python tools/ci/check_repo.py

Revisa los archivos que git versiona. Sale con código 1 si encuentra algo.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAX_BYTES = 512 * 1024

BANNED_SUFFIXES = {
    ".mpk", ".bundle", ".assets", ".ress", ".resource", ".skel", ".atlas", ".fsb", ".bank",
    ".xex", ".xbe", ".iso", ".elf", ".exe", ".dll", ".so", ".lib", ".a", ".o", ".obj", ".pdb",
    ".wav", ".ogg", ".mp3", ".xma", ".dds", ".bmp", ".sav", ".zip", ".7z", ".rar", ".log",
}

PRIVATE = [
    ("ruta de un usuario de Windows", re.compile(r"[A-Za-z]:[\\/]+Users[\\/]+(?!<)\w+", re.I)),
    ("carpeta que no está en el repositorio", re.compile(r"(?<![\w./~])local[/\\]\w")),
    ("nombre de código generado", re.compile(r"\w_[mt][0-9A-F]{40}")),
    ("clave privada", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
    ("credencial de GitHub", re.compile(r"\bgh[pousr]_[A-Za-z0-9]{30,}|\bgithub_pat_\w{30,}")),
]


def tracked():
    out = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, check=True, stdout=subprocess.PIPE).stdout
    return [name for name in out.decode("utf-8").split("\0") if name]


def problems(name, data):
    path = Path(name)
    if path.suffix.lower() in BANNED_SUFFIXES or name.endswith(".chart.json"):
        yield "tipo de archivo no permitido"
    if len(data) > MAX_BYTES:
        yield "ocupa %d KiB; el máximo es %d" % (len(data) // 1024, MAX_BYTES // 1024)
    if b"\0" in data:
        yield "es binario"
        return
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        yield "no es texto UTF-8"
        return
    for label, pattern in PRIVATE:
        for match in pattern.finditer(text):
            yield "línea %d: %s" % (text.count("\n", 0, match.start()) + 1, label)


def main():
    names = tracked()
    if not names:
        print("git no versiona ningún archivo: no hay nada que comprobar.")
        return 1
    found = 0
    for name in names:
        path = ROOT / name
        if not path.is_file():
            continue
        for problem in problems(name, path.read_bytes()):
            print("%s: %s" % (name, problem))
            found += 1
    print("%d archivos revisados, %d problemas" % (len(names), found))
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
