"""Convierte los datos de Unity a los formatos del motor: baked/d/*/*.mub, tipos.mue e indice.json (engine/data/FORMAT.md)."""
import json
import re
import shutil
import subprocess
from importlib import metadata

from .. import managed
from ..errors import PortError, need

TITLE = "convertir los datos de Unity (unos minutos)"
NEEDS = ["copy"]
SETTINGS = "unity_data", "data_platform", "default_resources"
SPACE = 4 << 30


def make_layouts(ctx, names):
    """Lo que managed/schema dice de cada clase: sus campos, sacados de los ensamblados del juego."""
    from ..data.typetree import read_layouts
    temp = ctx.temp / "bake"
    temp.mkdir(parents=True, exist_ok=True)
    (temp / "classes.txt").write_text("".join("|".join(n) + "\n" for n in names), encoding="utf-8", newline="\n")
    managed.run(ctx, "schema", ctx.game_data / "Managed", temp / "classes.txt", temp / "layouts.txt")
    return read_layouts(temp / "layouts.txt")


def packages(ctx):
    """[(paquete, versión que se pide, versión que hay o None)] de requirements.txt."""
    out = []
    for line in (ctx.tools / "requirements.txt").read_text(encoding="utf-8").splitlines():
        m = re.match(r"([\w.-]+)==(\S+)", line)
        if m:
            try:
                have = metadata.version(m.group(1))
            except metadata.PackageNotFoundError:
                have = None
            out.append((m.group(1), m.group(2), have))
    return out


def sources(ctx):
    code = ctx.tools / "muse_port"
    return [json.dumps([ctx.settings[k] for k in SETTINGS]), code / "data", code / "managed.py", ctx.tools / "managed" / "schema", ctx.tools / "requirements.txt"]


def outputs(ctx):
    return [ctx.baked / "tipos.mue", ctx.baked / "indice.json"]


def run(ctx):
    bad = [detail for _, ok, detail in doctor(ctx) if not ok]
    need(not bad, "; ".join(bad))
    from ..data import bake
    from ..data.unity import Source
    bake.run(Source.of(ctx), ctx.baked, ctx.jobs, lambda names: make_layouts(ctx, names), ctx.log)


def doctor(ctx):
    missing = ["%s==%s" % (name, want) for name, want, have in packages(ctx) if have != want]
    out = [("Paquetes de Python", not missing, "faltan o son de otra versión %s: python -m pip install -r tools/port/requirements.txt" % ", ".join(missing) if missing else "instalados")]
    found = shutil.which("ffmpeg")
    vorbis = found and b"libvorbis" in subprocess.run([found, "-v", "error", "-encoders"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout
    out.append(("ffmpeg", bool(vorbis), "con libvorbis" if vorbis else "hace falta en el PATH un ffmpeg con libvorbis"))
    try:
        sdk = ctx.call(["dotnet", "--version"]).strip()
        ok = sdk.split(".")[0].isdigit() and int(sdk.split(".")[0]) >= 8
    except (OSError, PortError):
        sdk, ok = "", False
    out.append((".NET SDK", ok, sdk if ok else "hace falta el SDK de .NET 8 o posterior en el PATH"))
    place = next(p for p in (ctx.work, *ctx.work.parents) if p.is_dir())
    free = shutil.disk_usage(place).free
    enough = free >= SPACE or (ctx.baked / "indice.json").is_file()
    out.append(("Espacio para los datos", enough, "%.1f GB libres%s" % (free / 1e9, "" if enough else "; hacen falta %.1f" % (SPACE / 1e9))))
    return out
