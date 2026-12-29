"""Línea de órdenes. Sin argumentos abre la ventana."""
import argparse
import sys
from pathlib import Path

from muse_convert.errors import ConvertError

from . import import_file, pc_save, port_data, transfer

REPLACES = ("Al importarlo, el progreso, los récords y los logros que tenga ese perfil en el port se sustituyen por estos.")


def prepare(save, port):
    """Lee la partida y los datos del port. No escribe nada."""
    known = port_data.read_port(port)
    return transfer.transfer(pc_save.read_save(save), known)


def choose_save(value):
    """value: ruta, número de la lista o nada."""
    if value and not value.isdigit():
        if not Path(value).is_file():
            raise ConvertError("No existe el archivo indicado con --save")
        return Path(value)
    found = pc_save.find_saves()
    if not found:
        raise ConvertError("No se encontró ninguna partida de Muse Dash en este equipo. Indícala con --save ARCHIVO.")
    if value and 1 <= int(value) <= len(found):
        return found[int(value) - 1]
    if value or len(found) > 1:
        listing = "".join("\n  %d: %s" % (i, pc_save.describe(path)) for i, path in enumerate(found, 1))
        raise ConvertError("Elige una partida con --save NÚMERO:" + listing)
    return found[0]


def build_parser():
    parser = argparse.ArgumentParser(
        prog="muse360_save.py",
        description="Pasa tu partida de Muse Dash de PC al port de Xbox 360. Sin argumentos abre una ventana.")
    parser.add_argument("--port", required=True, metavar="CARPETA",
                        help="carpeta del port: la que contiene default.xex y datos")
    parser.add_argument("--save", metavar="ARCHIVO", help="partida de PC, o su número si hay varias; si falta, se busca")
    parser.add_argument("--profile", default="", metavar="NOMBRE",
                        help="nombre del perfil de la consola que puede importarla; si falta, cualquiera")
    parser.add_argument("--out", metavar="CARPETA", help="dónde escribir importar.sav; si falta, en la carpeta del port")
    parser.add_argument("--force", action="store_true", help="sustituir el importar.sav que ya haya")
    parser.add_argument("--dry-run", action="store_true", help="mostrar el resumen sin escribir nada")
    return parser


def run(args):
    profile = import_file.profile_hash(args.profile)
    save = choose_save(args.save)
    print("Partida de PC: " + pc_save.describe(save))
    result = prepare(save, args.port)
    print("\n".join(result.summary()))
    if args.dry_run:
        return
    try:
        path = import_file.write(args.out or args.port, result.entries, profile, args.force)
    except FileExistsError as error:
        raise ConvertError("%s. Usa --force para sustituirlo." % error) from None
    print("Escrito y comprobado: %s" % path)
    print("Tiene que estar junto a default.xex cuando arranques el port. " + REPLACES)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if not argv:
        try:
            from . import window
        except ImportError:
            print("error: este Python no trae tkinter. Usa la línea de órdenes: --help.", file=sys.stderr)
            return 2
        return window.main()
    args = build_parser().parse_args(argv)
    try:
        run(args)
    except ConvertError as error:
        print("error: %s" % error, file=sys.stderr)
        return 2
    except OSError as error:
        # Sin la ruta: puede llevar el identificador de la cuenta.
        print("error: %s" % (error.strerror or "fallo al leer o escribir"), file=sys.stderr)
        return 2
    return 0
