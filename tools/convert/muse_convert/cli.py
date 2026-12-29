"""Línea de comandos del conversor."""
import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

from . import __version__, chart as chart_mod
from . import convert, demo, locate, pack, scan as scan_mod
from .errors import ConvertError, InstallNotFound
from .source import Source

DEFAULT_OUT = "local/packs"
DEMO_OUT = "local/demo"

# Códigos de salida: 0 correcto, 1 el pack o el recorrido tienen problemas,
# 2 error esperado (datos, argumentos, archivos), 3 fallo interno del conversor.
EXIT_OK, EXIT_PROBLEMS, EXIT_ERROR, EXIT_INTERNAL = 0, 1, 2, 3


def _source(args):
    return Source.open(args.game)


def _repo_root():
    """Raíz del repositorio si el conversor se ejecuta desde una copia de trabajo."""
    parents = Path(__file__).resolve().parents
    if len(parents) < 4:
        return None
    root = parents[3]
    return root if (root / ".git").exists() else None


def _git_ignores(root, target):
    """True si git ya ignora el archivo. Sin git, o ante cualquier duda, False."""
    try:
        done = subprocess.run(["git", "-C", str(root), "check-ignore", "-q", str(target)],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
    except (OSError, subprocess.SubprocessError):
        return False
    return done.returncode == 0


def _warn_if_versionable(*targets):
    """Avisa si un archivo con datos del juego queda en el repositorio y git no lo ignora."""
    try:
        root = _repo_root()
        if root is None:
            return
        for target in targets:
            target = Path(target).resolve()
            if root not in target.parents or (root / "local") in target.parents:
                continue
            if _git_ignores(root, target):
                continue
            print("aviso: %s contiene datos derivados del juego y está dentro del repositorio; "
                  "no lo versiones. La carpeta local/ está pensada para esto." % target,
                  file=sys.stderr)
    except (OSError, ValueError):
        pass    # un aviso nunca debe impedir el trabajo


def _write_json(path, install, payload, **options):
    """Escribe un informe JSON fuera de la instalación del juego."""
    path = Path(path)
    convert.guard_output(path, install)
    _warn_if_versionable(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(payload, handle, ensure_ascii=False, indent=1, **options)
        handle.write("\n")


def cmd_locate(args):
    source = _source(args)
    install = source.install
    print("instalación:", install.root)
    print("catálogo:   ", install.catalog)
    print("ubicaciones:", len(source.catalog.locations))
    print("charts:     ", len(source.chart_paths()))
    return 0


def cmd_songs(args):
    source = _source(args)
    needle = (args.filter or "").lower()
    rows = []
    for song in source.songs():
        if needle and needle not in song.title.lower() and needle not in song.note_json.lower():
            continue
        rows.append({"uid": song.uid, "chart": song.note_json, "title": song.title,
                     "artist": song.artist, "slots": source.slots(song)})
    if args.json:
        _write_json(args.json, source.install, rows)
    for row in rows:
        print("%-8s %-28s %-9s %s" % (row["uid"], row["chart"],
                                      ",".join(str(s) for s in row["slots"]), row["title"]))
    print("%d canciones" % len(rows))
    return 0


def _convert(args, chart_only):
    source = _source(args)
    song = source.find_song(args.song)
    result = convert.convert_song(source, song, args.difficulty, args.out,
                                  with_cover=not getattr(args, "no_cover", False),
                                  chart_only=chart_only)
    _warn_if_versionable(*[result[key] for key in ("chart", "pack") if key in result])
    stats = result["stats"]
    print("canción:", song.uid, "dificultad", args.difficulty)
    print("notas:  ", stats["notes"], stats["by_type"], "eventos:", stats["events"])
    print("chart:  ", result["chart"], result["chart_sha256"])
    if not chart_only:
        print("pack:   ", result["pack"], "%d bytes" % result["pack_size"], result["pack_sha256"])
        print("audio:  ", result["audio_frames"], "frames a 48000 Hz; portada:", result["cover"])
    return 0


def cmd_chart(args):
    return _convert(args, True)


def cmd_pack(args):
    return _convert(args, False)


def _installed_game(game):
    """Instalación que la demo debe respetar, o None si no hay ninguna.

    La demo no necesita el juego: solo se busca para no escribir dentro de él. Una
    ruta dada con --game que no sirve sí es un error.
    """
    if game:
        return locate.find_game(game)
    for use_env in (True, False):
        try:
            return locate.find_game(None, use_env=use_env)
        except InstallNotFound:
            if use_env and os.environ.get(locate.ENV_VAR):
                print("aviso: %s no apunta a una instalación válida; la demo la ignora."
                      % locate.ENV_VAR, file=sys.stderr)
        except Exception as exc:
            print("aviso: no se pudo buscar el juego (%s: %s); la demo se escribe sin "
                  "comprobar que la salida queda fuera de él." % (type(exc).__name__, exc),
                  file=sys.stderr)
            return None
    return None


def cmd_demo(args):
    out = Path(args.out)
    install = _installed_game(args.game)
    if install is not None:
        convert.guard_output(out, install)
    chart, audio, cover = demo.build_demo(with_cover=not args.no_cover)
    out.mkdir(parents=True, exist_ok=True)
    chart_path = out / ("demo" + convert.CHART_EXT)
    pack_path = out / ("demo" + convert.PACK_EXT)
    chart_mod.write_json(chart_path, chart)
    size = pack.write_pack(pack_path, chart, audio, cover)
    print("chart:", chart_path)
    print("pack: ", pack_path, "%d bytes" % size, convert.file_sha256(pack_path))
    return 0


def cmd_verify(args):
    chart = chart_mod.read_json(args.chart) if args.chart else None
    data, problems = convert.verify_pack(args.pack, chart)
    meta, audio = data["meta"], data["audio"]
    print("pack:   versión %d.%d, %d notas, %d eventos" % (data["version"] + (len(data["notes"]),
                                                                             len(data["events"]))))
    print("audio:  %d frames, %d Hz, %d canales, %d bits, %.3f s"
          % (audio["frames"], audio["sample_rate"], audio["channels"], audio["bits"],
             meta["duration_us"] / 1e6))
    print("portada:", "%dx%d %s" % (data["cover"]["width"], data["cover"]["height"],
                                     data["cover"]["format"]) if data["cover"] else "sin portada")
    print("sha256: ", convert.file_sha256(args.pack))
    for problem in problems:
        print("PROBLEMA:", problem)
    print("resultado:", "con problemas" if problems else "correcto")
    return EXIT_PROBLEMS if problems else EXIT_OK


def cmd_scan(args):
    source = _source(args)
    if args.json:
        convert.guard_output(args.json, source.install)
    report = scan_mod.scan(source, workers=args.workers)
    if args.json:
        _write_json(args.json, source.install, report, sort_keys=True)
    print("bundles:", report["bundles"], "charts:", report["charts"], "fallidos:", report["failed"])
    print("notas:  ", report["notes"], report["by_type"])
    print("eventos:", report["events"], "descartadas:", report["dropped"])
    print("máximos: %d notas en un chart, %.1f s" % (report["max_notes"], report["max_last_us"] / 1e6))
    if report["earliest_note_us"] is not None:
        print("primera nota más temprana: %.3f s" % (report["earliest_note_us"] / 1e6))
    print("tabla de notas: %d uids, %d repetidos con otra velocidad"
          % (report["note_rows"], report["note_speed_conflicts"]))
    for line in report["errors"][:args.show_errors]:
        print("ERROR:", line)
    return EXIT_PROBLEMS if report["failed"] else EXIT_OK


def build_parser():
    parser = argparse.ArgumentParser(
        prog="muse360_convert",
        description="Genera packs de Muse360 a partir de la copia del juego instalada por el usuario.")
    parser.add_argument("--version", action="version", version=__version__)
    parser.add_argument("--game", metavar="CARPETA",
                        help="carpeta de la instalación; por defecto se busca en Steam "
                             "o en la variable MUSE360_GAME_DIR")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("locate", help="muestra la instalación encontrada").set_defaults(func=cmd_locate)

    songs = sub.add_parser("songs", help="lista las canciones disponibles")
    songs.add_argument("--filter", metavar="TEXTO", help="solo títulos o nombres que lo contengan")
    songs.add_argument("--json", metavar="ARCHIVO", help="guarda la lista en JSON")
    songs.set_defaults(func=cmd_songs)

    for name, func, text in (("chart", cmd_chart, "escribe solo el chart.json de una canción"),
                             ("pack", cmd_pack, "escribe el chart.json y el pack de una canción")):
        one = sub.add_parser(name, help=text)
        one.add_argument("song", help="uid, nombre de chart o título exacto")
        one.add_argument("--difficulty", type=int, default=2, metavar="N", help="ranura 1 a 5 (2)")
        one.add_argument("--out", default=DEFAULT_OUT, metavar="CARPETA",
                         help="carpeta de salida (%s)" % DEFAULT_OUT)
        if name == "pack":
            one.add_argument("--no-cover", action="store_true", help="no incluye la portada")
        one.set_defaults(func=func)

    demo_cmd = sub.add_parser("demo", help="genera el pack de demostración original")
    demo_cmd.add_argument("--out", default=DEMO_OUT, metavar="CARPETA",
                          help="carpeta de salida (%s)" % DEMO_OUT)
    demo_cmd.add_argument("--no-cover", action="store_true", help="no incluye la portada")
    demo_cmd.set_defaults(func=cmd_demo)

    verify = sub.add_parser("verify", help="valida un pack y lo compara con su chart.json")
    verify.add_argument("pack", help="archivo .mpk")
    verify.add_argument("--chart", metavar="ARCHIVO", help="chart.json con el que debe coincidir")
    verify.set_defaults(func=cmd_verify)

    scan = sub.add_parser("scan", help="lee todos los charts y cuenta notas y fallos")
    scan.add_argument("--workers", type=int, metavar="N",
                      help="procesos en paralelo, de 1 a %d" % scan_mod.MAX_WORKERS)
    scan.add_argument("--json", metavar="ARCHIVO", help="guarda el informe en JSON")
    scan.add_argument("--show-errors", type=int, default=20, metavar="N",
                      help="errores que se muestran (20)")
    scan.set_defaults(func=cmd_scan)
    return parser


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except ConvertError as exc:
        print("error:", exc, file=sys.stderr)
        return EXIT_ERROR
    except OSError as exc:
        print("error de archivo:", exc, file=sys.stderr)
        return EXIT_ERROR
    except Exception as exc:  # no debe ocurrir: se distingue de "el pack tiene problemas"
        print("fallo interno del conversor (%s: %s). Es un defecto: conviene informar de él."
              % (type(exc).__name__, exc), file=sys.stderr)
        return EXIT_INTERNAL
