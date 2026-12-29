"""Qué pasos están al día: se guarda la huella de lo que usó cada uno y la de los pasos de los que depende."""
import hashlib
import json
from pathlib import Path


def digest(ctx, items):
    h = hashlib.sha256()
    for item in items:
        if not isinstance(item, Path):
            h.update(b"t" + str(item).encode() + b"\0")
            continue
        if not item.exists():                               # lo hará un paso anterior
            h.update(b"-" + item.name.encode() + b"\0")
            continue
        files = sorted(p for p in item.rglob("*") if p.is_file() and "__pycache__" not in p.parts) if item.is_dir() else [item]
        for f in files:
            inside = ctx.root in f.parents and ctx.work not in f.parents
            h.update(b"f" + (f.relative_to(ctx.root).as_posix() if inside else f.name).encode() + b"\0")
            # Lo del repositorio, por contenido; lo demás son gigas: por tamaño y fecha.
            h.update(hashlib.sha256(f.read_bytes().replace(b"\r\n", b"\n")).digest() if inside else b"%d %d" % (f.stat().st_size, f.stat().st_mtime_ns))
    return h.hexdigest()


def load(ctx, name):
    path = ctx.stamps / (name + ".json")
    return json.loads(path.read_text(encoding="utf-8")) if path.is_file() else None


def current(ctx, name, module):
    needs = {n: (load(ctx, n) or {}).get("run") for n in module.NEEDS}
    return {"sources": digest(ctx, [Path(module.__file__), *module.sources(ctx)]), "needs": needs}


def fresh(ctx, name, module):
    old = load(ctx, name)
    if old is None or not all(p.exists() for p in module.outputs(ctx)):
        return False
    now = current(ctx, name, module)
    return None not in now["needs"].values() and old["sources"] == now["sources"] and old["needs"] == now["needs"]


def save(ctx, name, used):
    """used es lo que daba current al empezar el paso."""
    data = {**used, "run": hashlib.sha256(json.dumps(used, sort_keys=True).encode()).hexdigest()}
    ctx.stamps.mkdir(parents=True, exist_ok=True)
    (ctx.stamps / (name + ".json")).write_text(json.dumps(data, indent=1), encoding="utf-8")


def drop(ctx, name):
    (ctx.stamps / (name + ".json")).unlink(missing_ok=True)
