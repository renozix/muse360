"""Prepara la carpeta que va a la consola y la copia a una memoria USB.

    default.xex     el programa, con el nombre que buscan los lanzadores
    Data            los metadatos de il2cpp y, en StreamingAssets, lo que el juego lee suelto
    datos           los datos convertidos

El juego guarda sus cosas junto al programa (partidas, registros, importar.sav): la copia a la USB nunca toca nada fuera de esas tres.
"""
import ctypes
import hashlib
import os
import re
import shutil
import stat
import sys
from pathlib import Path

from . import fold
from ..errors import need

TITLE = "prepara la carpeta para la consola"
NEEDS = ["content", "metadata", "fold"]
PROGRAM, FOLDERS = "default.xex", ("Data", "datos")
CLUSTER, MARGIN = 64 << 10, 16 << 20
REMOVABLE = 2                                               # lo que dice GetDriveType de una memoria USB


def sources(ctx):
    return []


def outputs(ctx):
    return [ctx.run / PROGRAM, ctx.run / "Data" / "Metadata" / "global-metadata.dat", ctx.run / "Data" / "StreamingAssets" / "aa" / "catalog.json", *(ctx.run / f for f in FOLDERS)]


def is_link(path):
    s = os.lstat(path)
    return stat.S_ISLNK(s.st_mode) or getattr(s, "st_reparse_tag", 0) == getattr(stat, "IO_REPARSE_TAG_MOUNT_POINT", None)      # solo en Windows


def listing(folder):
    """{ruta relativa: archivo} de una carpeta. Se niega a pasar por enlaces: lo que hay detrás puede no ser nuestro."""
    out, pending = {}, [Path(folder)] if Path(folder).is_dir() else []
    while pending:
        here = pending.pop()
        need(not is_link(here), here, "es un enlace a otra carpeta. Quítalo y repite")
        for path in here.iterdir():
            if path.is_dir():
                pending.append(path)
            else:
                out[path.relative_to(folder).as_posix()] = path
    return out


def prune(folder, wanted):
    """Quita de una carpeta los archivos que no están en wanted y las carpetas que quedan vacías. FAT no distingue mayúsculas."""
    wanted = {n.lower() for n in wanted}
    extra = [path for name, path in listing(folder).items() if name.lower() not in wanted]
    for path in extra:
        path.unlink()
    for parent in sorted({p for path in extra for p in path.parents if Path(folder) in p.parents}, key=lambda p: -len(p.parts)):
        if parent.is_dir() and not any(parent.iterdir()):
            parent.rmdir()
    return len(extra)


# ---- Carpeta de la consola
def pieces(ctx):
    """{ruta en la consola: archivo}"""
    out = {PROGRAM: fold.program(ctx)}
    for place, folder in (("Data", ctx.metadata), ("Data/StreamingAssets", ctx.streaming), ("datos", ctx.content)):
        found = listing(folder)
        need(found, "falta", folder)
        for name, path in found.items():
            need(place + "/" + name not in out, "dos pasos dejan el mismo archivo:", place + "/" + name)
            out[place + "/" + name] = path
    return out


def place(source, target):
    """Enlace duro, que no ocupa; copia si el disco no los admite."""
    if target.exists():
        if os.path.samefile(source, target):
            return
        target.unlink()
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.link(source, target)
    except OSError:
        shutil.copy2(source, target)


def run(ctx):
    files = pieces(ctx)
    for folder in FOLDERS:
        prune(ctx.run / folder, [n[len(folder) + 1:] for n in files if n.startswith(folder + "/")])
    for name, path in files.items():
        place(path, ctx.run / name)
    ctx.log("%d archivos, %d MB en %s" % (len(files), sum(p.stat().st_size for p in files.values()) >> 20, ctx.run))


# ---- Memoria USB
def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def same(source, target):
    """Si parece el mismo archivo sin leerlo. FAT guarda la hora local de dos en dos segundos: con el cambio de hora se mueve una hora."""
    if not target.is_file():
        return False
    a, b = source.stat(), target.stat()
    gap = abs(a.st_mtime - b.st_mtime)
    return a.st_size == b.st_size and (gap <= 2 or abs(gap - 3600) <= 2)


def transfer(source, target):
    """Copia un archivo, lo vuelve a leer y compara. La hora se pone al final: si se corta, no parece terminado."""
    target.parent.mkdir(parents=True, exist_ok=True)
    with open(source, "rb") as a, open(target, "wb") as b:
        shutil.copyfileobj(a, b, 1 << 20)
        b.flush()
        os.fsync(b.fileno())
    need(sha(source) == sha(target), "lo copiado no coincide:", target, "\nLa memoria puede estar mal; repite la orden o prueba con otra")
    s = source.stat()
    os.utime(target, (s.st_atime, s.st_mtime))


def mirror(run, target, log):
    """Deja en target lo mismo que en run. Solo escribe y borra en el programa y en las carpetas de datos."""
    names = [PROGRAM] + ["%s/%s" % (f, n) for f in FOLDERS for n in sorted(listing(run / f))]
    need((run / PROGRAM).is_file() and len(names) > 1, "todavía no hay nada que copiar: constrúyelo antes con muse360_port.py build")
    for folder in FOLDERS:                                  # antes de tocar nada
        listing(target / folder)
    todo = [n for n in names if not same(run / n, target / n) or n == PROGRAM and sha(run / n) != sha(target / n)]
    sizes = lambda paths: sum(-(-p.stat().st_size // CLUSTER) * CLUSTER for p in paths if p.is_file())
    free, wanted = shutil.disk_usage(target.parent).free, sizes(run / n for n in todo) - sizes(target / n for n in todo)
    need(free >= wanted + MARGIN, "no cabe: hacen falta %d MB y quedan %d" % ((wanted + MARGIN) >> 20, free >> 20))
    target.mkdir(exist_ok=True)
    gone = sum(prune(target / f, [n[len(f) + 1:] for n in names if n.startswith(f + "/")]) for f in FOLDERS)
    total, done, said = sum((run / n).stat().st_size for n in todo) or 1, 0, 0
    for name in sorted(todo, key=lambda n: n == PROGRAM):   # el programa, al final
        transfer(run / name, target / name)
        done += (run / name).stat().st_size
        if done * 10 // total > said:
            said = done * 10 // total
            log("%d %%" % (said * 10))
    need(sha(run / PROGRAM) == sha(target / PROGRAM), "el programa copiado no coincide: repite la orden")
    bad = [n for n in names if not (target / n).is_file() or (target / n).stat().st_size != (run / n).stat().st_size]
    need(not bad, "faltan o no coinciden %d archivos, el primero" % len(bad), *bad[:1])
    log("%s: %d archivos copiados, %d ya estaban, %d de antes quitados" % (target, len(todo), len(names) - len(todo), gone))


def copy_to_usb(ctx, drive):
    name = "muse360" + ctx.suffix                           # cada versión en su carpeta: pueden convivir en la misma memoria
    letter = drive.strip().rstrip(":\\/").upper()
    need(re.fullmatch(r"[A-Z]", letter), "indica solo la letra de la unidad, por ejemplo F")
    need(sys.platform == "win32", "esta orden es para Windows; copia", ctx.run, "a mano en una carpeta", name)
    kind = ctypes.windll.kernel32.GetDriveTypeW(letter + ":\\")
    need(kind == REMOVABLE, "la unidad %s no es una memoria extraíble. Para otro disco, copia a mano %s en una carpeta %s" % (letter, ctx.run, name))
    mirror(ctx.run, Path(letter + ":\\") / name, ctx.log)
