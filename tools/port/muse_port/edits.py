"""Cambios sobre código que no es nuestro, sin citarlo.

El C++ que sale de convertir el juego y las fuentes de Unity no se pueden publicar, ni enteras ni a trozos. Por eso cada cambio
se guarda como la posición de lo que se quita, la huella de lo que tenía que haber ahí y solo el texto que ponemos nosotros. Si la
huella no coincide, no se toca nada: el cambio se hizo para otra versión.

Un archivo de cambios es JSON: una lista de cambios con el mismo motivo.

    {"why": "...", "include": ["muse_fast.h"], "changes": [
        {"name": "Clase_Metodo", "sha256": "...", "edits": [{"line": 3, "column": 0, "cut": 12, "put": ["línea", ""]}]},
        {"file": "libil2cpp/vm/Monitor.cpp", "sha256": "...", "edits": [...]},
        {"file": "Biblioteca.cpp", "append": ["línea", ""]}]}

- name: una función del C++ generado, sin las huellas que il2cpp añade a los nombres; la huella de su texto dice cuál es si hay varias
  con el mismo nombre. file: un archivo entero, con su ruta dentro de la carpeta que se cambia, o con append, líneas que se añaden al
  final de un archivo generado.
- line y column cuentan desde 0 en el texto original, y cut son los caracteres que se quitan, con los saltos de línea como uno.
- put son las líneas que se ponen. @{línea:columna} se cambia por la palabra que hay en esa posición del original, y @{Nombre_m},
  por ese principio y su huella, que tiene que ser la única del archivo; si hay varias, @{Función:línea:columna} la toma de otra
  función. Así no se guarda ningún nombre con la huella de 40 cifras que añade il2cpp.
- include: encabezados nuestros que se añaden a cada archivo cambiado, detrás de la primera tanda de #include.

    python -m muse_port.edits make <original> <cambiado> <salida.json> --why "..." [--include x.h] [--only Nombre ...]

compara dos carpetas y escribe el archivo de cambios. --only deja solo esas funciones (sin huellas) o archivos.
"""
import argparse
import bisect
import difflib
import hashlib
import json
import re
from pathlib import Path

from .errors import PortError, need

DEFINITION = re.compile(r"^IL2CPP_EXTERN_C[^\n;]*?\b(\w+?)_m[0-9A-F]{40}(\w*) \([^\n]*\)\n\{\n.*?^\}$", re.M | re.S)
MARK = re.compile(r"[0-9A-F]{40}")
GENERATED = re.compile(r"\w*[0-9A-F]{40}\w*")
WORD = re.compile(r"\w+|\s+|[^\w\s]")
REFERENCE = re.compile(r"@\{(?:([A-Za-z_]\w*):)?(\d+):(\d+)\}|@\{(\w+)\}")
CODE = (".cpp", ".c", ".h")


def read(path):
    return Path(path).read_bytes().decode("utf-8-sig").replace("\r\n", "\n")


def write(path, text):
    Path(path).write_bytes(text.encode("utf-8"))


def sha(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def functions(text):
    """(nombre sin huellas, principio, fin) de cada función del C++ generado."""
    return [(MARK.sub("", m.group(1) + m.group(2)), m.start(), m.end()) for m in DEFINITION.finditer(text)]


class Lines:
    def __init__(self, text):
        self.text, self.starts = text, [0]
        for m in re.finditer("\n", text):
            self.starts.append(m.end())

    def at(self, line, column):
        need(0 <= line < len(self.starts), "posición fuera del texto")
        return self.starts[line] + column

    def place(self, offset):
        line = bisect.bisect_right(self.starts, offset) - 1
        return line, offset - self.starts[line]


def named(head, text):
    """Los nombres de text que empiezan por head y siguen con una huella, hasta ella."""
    return set(re.findall(r"\b%s[0-9A-F]{40}" % re.escape(head), text))


# ---- Aplicar
def expand(put, original, whole):
    """El texto que se pone, con las referencias resueltas. whole es el archivo entero."""
    def one(m):
        other, line, column, head = m.groups()
        if head:
            found = named(head, whole)
            need(len(found) == 1, "se esperaba un nombre que empiece por", head, "y hay", len(found))
            return found.pop()
        text = original
        if other:
            found = [whole[i:j] for n, i, j in functions(whole) if n == other]
            need(len(found) == 1, "se esperaba una función", other, "y hay", len(found))
            text = found[0]
        word = re.compile(r"\w+").match(text, Lines(text).at(int(line), int(column)))
        need(word and (not other or MARK.search(word.group(0))), "no está el nombre que se esperaba en", m.group(0))
        return word.group(0)
    return REFERENCE.sub(one, "\n".join(put))


def patched(original, change, whole=None):
    lines, parts, last = Lines(original), [], 0
    for e in change["edits"]:
        at = lines.at(e["line"], e["column"])
        need(at >= last, "cambios desordenados o cruzados")
        parts += [original[last:at], expand(e["put"], original, original if whole is None else whole)]
        last = at + e["cut"]
    return "".join(parts) + original[last:]


def with_includes(text, names):
    missing = "".join('#include "%s"\n' % n for n in names if '#include "%s"\n' % n not in text)
    if not missing:
        return text
    m = re.search(r"(?:^#include [^\n]*\n|^#[^\n]*\n|^\s*\n|^//[^\n]*\n)*^#include [^\n]*\n", text, re.M)
    need(m, "el archivo no tiene ningún #include")
    return text[:m.end()] + missing + text[m.end():]


def load(folder):
    out = []
    for path in sorted(Path(folder).glob("*.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        out.append((path.stem, data))
    need(out, "no hay archivos de cambios en", folder)
    return out


def plan(root, groups, kept=None):
    """{archivo: (original, nuevo)} con todos los cambios de groups. No escribe nada: o casan todos o falla. kept son los originales
    de los archivos que ya se cambiaron."""
    root, kept, wanted, whole, tails, includes = Path(root), kept or {}, {}, {}, {}, {}
    for title, group in groups:
        for change in group["changes"]:
            if "append" in change:
                tails.setdefault(change["file"], []).append((change, group.get("include", [])))
            elif "file" in change:
                need(change["file"] not in whole, "dos grupos cambian", change["file"])
                whole[change["file"]] = (title, change)
                includes.setdefault(change["file"], []).extend(group.get("include", []))
            else:
                key = change["name"], change["sha256"]
                need(key not in wanted, "dos grupos cambian la misma función:", change["name"])
                wanted[key] = (title, change, group.get("include", []))
    source = lambda name: kept[name] if name in kept else read(root / name)
    out = {}
    for name, (title, change) in whole.items():
        text = source(name)
        need(sha(text) == change["sha256"], "%s: %s no es el archivo para el que se hizo el cambio" % (title, name))
        out[name] = text, with_includes(patched(text, change), includes[name])
    if wanted or tails:
        names, left = {n for n, _ in wanted}, dict(wanted)
        for path in sorted(root.glob("*.cpp")):
            text = source(path.name)
            parts, last, extra = [], 0, []
            for name, begin, end in functions(text):
                if name not in names:
                    continue
                body = text[begin:end]
                hit = wanted.get((name, sha(body)))
                if hit is None:
                    continue
                left.pop((name, sha(body)), None)
                parts += [text[last:begin], patched(body, hit[1], text)]
                last = end
                extra += hit[2]
            tail = tails.pop(path.name, [])
            if parts or tail:
                need(path.name not in out, "un archivo cambiado entero y por funciones:", path.name)
                parts.append(text[last:])
                for change, more in tail:
                    parts.append(expand(change["append"], "", text))
                    extra += more
                out[path.name] = text, with_includes("".join(parts), list(dict.fromkeys(extra)))
        if left:
            raise PortError("%d funciones del C++ generado no son las esperadas, la primera %s (%s). ¿Es otra versión del juego o de Unity?" % (len(left), next(iter(left))[0], next(iter(left.values()))[0]))
        need(not tails, "no existe", ", ".join(tails))
    return out


def apply(root, groups, keep):
    """Aplica los cambios sobre root y guarda en keep los originales. Repetirlo parte siempre de esos originales, y solo escribe los
    archivos que quedan distintos."""
    root, keep = Path(root), Path(keep)
    kept = {p.relative_to(keep).as_posix(): read(p) for p in keep.rglob("*") if p.is_file()} if keep.is_dir() else {}
    done = plan(root, groups, kept)
    for name in kept.keys() - done.keys():
        write(root / name, kept[name])
        (keep / name).unlink()
    for name, (old, new) in done.items():
        if name not in kept:
            (keep / name).parent.mkdir(parents=True, exist_ok=True)
            write(keep / name, old)
        if read(root / name) != new:
            write(root / name, new)
    return sorted(done)


# ---- Escribir
def refer(put, original, whole):
    """Cambia los nombres generados del texto nuevo por referencias."""
    def place(word, text):
        there = re.search(r"\b%s\b" % word, text)
        return there and "%d:%d" % Lines(text).place(there.start())

    def one(m):
        here = place(m.group(0), original)
        if here:
            return "@{%s}" % here
        head, _, tail = re.match(r"(\w*?)([0-9A-F]{40})(\w*)$", m.group(0)).groups()
        if not MARK.search(tail) and len(named(head, whole)) == 1:
            return "@{%s}%s" % (head, tail)
        found = functions(whole)
        names = [n for n, _, _ in found]
        for name, begin, end in found:
            there = names.count(name) == 1 and place(m.group(0), whole[begin:end])
            if there:
                return "@{%s:%s}" % (name, there)
        raise PortError("no sé cómo nombrar " + m.group(0))
    return GENERATED.sub(one, put)


def differences(a, b):
    """Los trozos distintos de dos listas, juntando los que solo separan signos o espacios."""
    out = []
    for op, i, j, k, l in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
        if op == "equal":
            continue
        if out and not re.search(r"\w", "".join(a[out[-1][1]:i])):
            i, k = out[-1][0], out.pop()[2]
        out.append((i, j, k, l))
    return out


def compare(old, new, whole=None):
    """Los cambios que llevan de old a new: líneas enteras, y palabra a palabra dentro de las que cambian."""
    a, b, lines, edits = old.splitlines(True), new.splitlines(True), Lines(old), []
    for i, j, k, l in differences(a, b):
        x, y, at = WORD.findall("".join(a[i:j])), WORD.findall("".join(b[k:l])), len("".join(a[:i]))
        offsets = [at]
        for w in x:
            offsets.append(offsets[-1] + len(w))
        for i, j, k, l in differences(x, y):
            line, column = lines.place(offsets[i])
            put = refer("".join(y[k:l]), old, old if whole is None else whole)
            edits.append({"line": line, "column": column, "cut": offsets[j] - offsets[i], "put": put.split("\n")})
    return edits


def around(text, found):
    """Lo que hay fuera de las funciones, sin los #include."""
    out, last = [], 0
    for _, begin, end in found:
        out.append(text[last:begin])
        last = end
    return [re.sub(r"^#include [^\n]*\n", "", t, flags=re.M) for t in [*out, text[last:]]]


def make(before, after, only=None):
    """Lista de cambios entre dos carpetas: por funciones en el C++ generado y por archivos en lo demás."""
    before, after, changes = Path(before), Path(after), []
    for path in sorted(p for p in after.rglob("*") if p.suffix in CODE):
        name = path.relative_to(after).as_posix()
        if not (before / name).is_file():
            continue
        old, new = read(before / name), read(path)
        if old == new:
            continue
        a, b = functions(old), functions(new)
        if a and [n for n, _, _ in a] == [n for n, _, _ in b]:
            for (n, i, j), (_, k, l) in zip(a, b):
                if old[i:j] != new[k:l] and (not only or n in only):
                    changes.append({"name": n, "sha256": sha(old[i:j]), "edits": compare(old[i:j], new[k:l], old)})
            if not only or name in only:
                x, y = around(old, a), around(new, b)
                need(x[:-1] == y[:-1] and y[-1].startswith(x[-1]), name, "cambia fuera de las funciones: solo se puede añadir al final o en un encabezado propio")
                if x[-1] != y[-1]:
                    changes.append({"file": name, "append": refer(y[-1][len(x[-1]):], "", old).split("\n")})
        elif not only or name in only:
            changes.append({"file": name, "sha256": sha(old), "edits": compare(old, new)})
    return changes


def save(path, why, changes, include=()):
    data = {"why": why, **({"include": list(include)} if include else {}), "changes": changes}
    Path(path).write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8", newline="\n")


def main(argv=None):
    p = argparse.ArgumentParser(prog="muse_port.edits")
    p.add_argument("command", choices=["make"])
    p.add_argument("before"), p.add_argument("after"), p.add_argument("out")
    p.add_argument("--why", required=True), p.add_argument("--include", action="append", default=[]), p.add_argument("--only", nargs="*")
    o = p.parse_args(argv)
    changes = make(o.before, o.after, o.only)
    save(o.out, o.why, changes, o.include)
    print("cambios: %d" % len(changes))


if __name__ == "__main__":
    main()
