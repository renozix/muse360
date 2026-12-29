"""Recorre todos los charts de la copia instalada y cuenta lo que encuentra.

Sirve para comprobar que el lector entiende el juego completo, no solo una
canción. El informe contiene solo conteos y mensajes de error.
"""
import os
from collections import Counter
from concurrent.futures import ProcessPoolExecutor

from . import bundles
from . import chart as chart_mod
from .errors import ConvertError

_TABLE = None
MAX_WORKERS = 61   # límite de ProcessPoolExecutor en Windows


def _init(table):
    global _TABLE
    _TABLE = table


def scan_bundle(job):
    """Procesa los charts de un bundle. Devuelve conteos serializables."""
    bundle_path, chart_paths = job
    out = {"charts": 0, "failed": 0, "notes": 0, "events": 0, "by_type": Counter(),
           "dropped": Counter(), "errors": [], "max_notes": 0, "max_last_us": 0,
           "earliest_note_us": None}
    try:
        bundle = bundles.Bundle(bundle_path)
    except ConvertError as exc:
        out["failed"] = len(chart_paths)
        out["charts"] = len(chart_paths)
        out["errors"].append(str(exc))
        return out
    for path in chart_paths:
        out["charts"] += 1
        try:
            tree = bundle.typetree(path)
            chart = chart_mod.build_chart(tree, bundles.odin_payload(tree, path), _TABLE, {})
        except ConvertError as exc:
            out["failed"] += 1
            out["errors"].append("%s: %s" % (path.rsplit("/", 1)[-1], exc))
            continue
        except (MemoryError, RecursionError):
            raise   # son del equipo, no del chart: seguir daría un informe falso
        except Exception as exc:  # un fallo inesperado en un chart no detiene el recorrido
            out["failed"] += 1
            out["errors"].append("%s: fallo interno %s: %s"
                                 % (path.rsplit("/", 1)[-1], type(exc).__name__, exc))
            continue
        stats = chart["stats"]
        out["notes"] += stats["notes"]
        out["events"] += stats["events"]
        out["by_type"].update(stats["by_type"])
        out["dropped"].update(chart["source"]["dropped"])
        out["max_notes"] = max(out["max_notes"], stats["notes"])
        out["max_last_us"] = max(out["max_last_us"], stats["last_us"])
        if stats["notes"]:
            out["earliest_note_us"] = _earliest(out["earliest_note_us"], stats["first_us"])
    return out


def _earliest(current, value):
    if value is None:
        return current
    return value if current is None else min(current, value)


def scan(source, workers=None):
    """Analiza todos los charts del catálogo. Devuelve el informe agregado."""
    if workers is not None and not 1 <= workers <= MAX_WORKERS:
        raise ConvertError("El número de procesos debe estar entre 1 y %d" % MAX_WORKERS)
    table, conflicts = source.note_table()
    groups, unresolved = {}, []
    for path in source.chart_paths():
        try:
            groups.setdefault(str(source.bundle_file(path)), []).append(path)
        except ConvertError as exc:     # un chart sin bundle localizable cuenta como fallido
            unresolved.append("%s: %s" % (path.rsplit("/", 1)[-1], exc))
    jobs = sorted(groups.items())
    report = {"bundles": len(jobs), "charts": len(unresolved), "failed": len(unresolved),
              "notes": 0, "events": 0,
              "by_type": Counter(), "dropped": Counter(), "errors": unresolved, "max_notes": 0,
              "max_last_us": 0, "earliest_note_us": None, "note_rows": len(table),
              "note_speed_conflicts": len(conflicts)}

    def merge(part):
        for key in ("charts", "failed", "notes", "events"):
            report[key] += part[key]
        report["by_type"].update(part["by_type"])
        report["dropped"].update(part["dropped"])
        report["errors"].extend(part["errors"])
        report["max_notes"] = max(report["max_notes"], part["max_notes"])
        report["max_last_us"] = max(report["max_last_us"], part["max_last_us"])
        report["earliest_note_us"] = _earliest(report["earliest_note_us"], part["earliest_note_us"])

    if workers == 1:
        _init(table)
        for job in jobs:
            merge(scan_bundle(job))
    else:
        workers = workers or min(os.cpu_count() or 1, 16)
        with ProcessPoolExecutor(max_workers=workers, initializer=_init, initargs=(table,)) as pool:
            for part in pool.map(scan_bundle, jobs, chunksize=8):
                merge(part)
    report["by_type"] = dict(sorted(report["by_type"].items()))
    report["dropped"] = dict(sorted(report["dropped"].items()))
    report["errors"].sort()
    return report
