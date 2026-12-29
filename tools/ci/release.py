"""Versiones del proyecto a partir de los commits.

    release.py check           comprueba que todos los números de versión coinciden
    release.py pr BASE         si la rama cambia la versión respecto a BASE, comprueba que es la que toca
    release.py text            comprueba el título y la descripción de un pull request (variables TITLE y BODY)
    release.py plan            dice qué toca: publicar la versión de VERSION o proponer la siguiente
    release.py bump            escribe la versión siguiente en los archivos y en CHANGELOG.md
    release.py notes           escribe las notas de la versión actual

`fix:` y `perf:` suben la última cifra; `feat:`, la segunda. Un cambio incompatible (`feat!:`) sube la primera, o la
segunda mientras la primera sea 0. Los demás tipos no publican nada. Solo cuenta el título del commit: la descripción
de un pull request puede citar cambios de otros proyectos.

Los cambios de una versión son los que hay desde el commit que puso la anterior, no desde su tag. Así no se pierde
ninguno si la publicación falla y entran arreglos antes de repetirla.
"""
import datetime
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
URL = "https://github.com/RenoZix/muse360"
TYPES = ("feat", "fix", "perf", "docs", "test", "refactor", "ci", "build", "chore", "revert")
SUBJECT = re.compile(r"(%s)(?:\([\w./-]+\))?(!)?: (\S.*)" % "|".join(TYPES))
VERSION = re.compile(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)")
# GitHub no arranca ningún flujo si el commit lleva una de estas marcas, y el título y la descripción acaban en él.
SKIP = re.compile(r"\[(?:skip ci|ci skip|no ci|skip actions|actions skip)\]|^skip-checks:\s*true", re.I | re.M)
MODULE = re.compile(r'(?m)^__version__ = "([^"]*)"$')
SECTIONS = (("breaking", "Cambios incompatibles"), ("feat", "Novedades"), ("fix", "Correcciones"), ("perf", "Rendimiento"))


class ReleaseError(Exception):
    pass


def parse_version(text):
    match = VERSION.fullmatch(text)
    if not match:
        raise ReleaseError("la versión %r no tiene la forma 1.2.3" % text)
    return tuple(int(part) for part in match.groups())


def parse_commit(subject):
    """Devuelve (tipo, incompatible, texto), o None si el commit no es convencional."""
    match = SUBJECT.fullmatch(subject.strip())
    if not match:
        return None
    return match.group(1), bool(match.group(2)), match.group(3)


def markdown(text):
    """Un título como texto normal: sin etiquetas, énfasis ni avisos a usuarios. Lo que va entre ` se deja igual."""
    parts = re.split(r"(`[^`]+`)", text)
    for i in range(0, len(parts), 2):
        parts[i] = re.sub(r"([\\`*_\[\]<>])", r"\\\1", parts[i]).replace("@", "@<!-- -->")
    return "".join(parts)


def next_version(current, commits):
    """Versión que sigue a `current`, o None si ningún commit publica nada."""
    major, minor, patch = parse_version(current)
    parsed = [commit for commit in (parse_commit(subject) for subject in commits) if commit]
    if any(breaking for _, breaking, _ in parsed):
        return "%d.0.0" % (major + 1) if major else "0.%d.0" % (minor + 1)
    kinds = {kind for kind, _, _ in parsed}
    if "feat" in kinds:
        return "%d.%d.0" % (major, minor + 1)
    if kinds & {"fix", "perf"}:
        return "%d.%d.%d" % (major, minor, patch + 1)
    return None


def changelog_section(version, date, commits):
    groups = {key: [] for key, _ in SECTIONS}
    for subject in commits:
        commit = parse_commit(subject)
        if not commit:
            continue
        kind, breaking, text = commit
        key = "breaking" if breaking else kind
        if key in groups:
            text, _, number = re.fullmatch(r"(.*?)( \(#(\d+)\))?", text).groups()
            link = " ([#%s](%s/pull/%s))" % (number, URL, number) if number else ""
            groups[key].append("- " + markdown(text[0].upper() + text[1:]) + link)
    lines = ["## %s (%s)" % (version, date), ""]
    for key, title in SECTIONS:
        if groups[key]:
            lines += ["### " + title, ""] + groups[key] + [""]
    return "\n".join(lines).rstrip() + "\n"


def insert_section(changelog, section):
    """La versión nueva va encima de la última."""
    at = changelog.find("\n## ")
    if at < 0:
        raise ReleaseError("CHANGELOG.md no tiene ninguna versión")
    return changelog[:at + 1] + section + "\n" + changelog[at + 1:]


def read_section(changelog, version):
    match = re.search(r"(?ms)^## %s \([^)\n]*\)\n(.*?)(?=^## |\Z)" % re.escape(version), changelog)
    if not match or not match.group(1).strip():
        raise ReleaseError("CHANGELOG.md no explica la versión %s" % version)
    return match.group(1).strip() + "\n"


def git(*args, root=ROOT):
    return subprocess.run(("git",) + args, cwd=root, check=True, stdout=subprocess.PIPE).stdout.decode("utf-8")


def unreleased(ref="HEAD", root=ROOT):
    """Títulos de los commits que siguen al que puso la versión actual."""
    last = git("log", "-1", "--format=%H", ref, "--", "VERSION", root=root).strip()
    if not last:
        raise ReleaseError("ningún commit de %s ha puesto VERSION" % ref)
    return git("log", "--reverse", "--format=%s", "%s..%s" % (last, ref), root=root).splitlines()


class Project:
    def __init__(self, root=ROOT):
        self.root = Path(root)
        self.version_file = self.root / "VERSION"
        self.module = self.root / "tools" / "convert" / "muse_convert" / "__init__.py"
        self.changelog = self.root / "CHANGELOG.md"

    @staticmethod
    def write(path, text):
        path.write_bytes(text.encode("utf-8"))

    def current(self):
        version = self.version_file.read_text(encoding="utf-8").strip()
        parse_version(version)
        return version

    def check(self):
        version = self.current()
        found = MODULE.findall(self.module.read_text(encoding="utf-8"))
        if found != [version]:
            raise ReleaseError("VERSION dice %s y el conversor, %s" % (version, ", ".join(found) or "nada"))
        read_section(self.changelog.read_text(encoding="utf-8"), version)
        return version

    def plan(self):
        """publish: versión sin tag, que se publica desde el commit actual. next: versión que hay que proponer."""
        version = self.check()
        tag = "v" + version
        published = tag in git("tag", "--list", tag, root=self.root).split()
        return {"publish": "" if published else version, "next": next_version(version, unreleased(root=self.root)) or ""}

    def check_pr(self, base):
        """La versión la calcula el flujo: ni a mano, ni atrasada respecto a la rama de destino."""
        version = self.check()
        if not git("ls-tree", "--name-only", base, "VERSION", root=self.root).strip():
            return "la rama de destino aún no tiene VERSION"
        old = git("show", base + ":VERSION", root=self.root).strip()
        if version == old:
            return "la versión no cambia"
        commits = unreleased(base, self.root)
        expected = next_version(old, commits)
        if version != expected:
            raise ReleaseError("la versión que toca es %s, no %s: vuelve a lanzar el flujo Versiones" % (expected or old, version))
        section = changelog_section(version, "", commits).split("\n", 1)[1].strip() + "\n"
        if read_section(self.changelog.read_text(encoding="utf-8"), version) != section:
            raise ReleaseError("CHANGELOG.md no recoge los cambios de la versión %s: vuelve a lanzar el flujo Versiones" % version)
        return "la versión %s es la que toca" % version

    def bump(self, date):
        version = self.plan()["next"]
        if not version:
            raise ReleaseError("no hay nada que publicar")
        section = changelog_section(version, date, unreleased(root=self.root))
        self.write(self.changelog, insert_section(self.changelog.read_text(encoding="utf-8"), section))
        self.write(self.module, MODULE.sub('__version__ = "%s"' % version, self.module.read_text(encoding="utf-8")))
        self.write(self.version_file, version + "\n")
        self.check()
        return version


def main(argv):
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    sys.stderr.reconfigure(encoding="utf-8")
    command = argv[0] if argv else ""
    project = Project()
    try:
        if command == "check" and len(argv) == 1:
            print("versión %s" % project.check())
        elif command == "pr" and len(argv) == 2:
            print(project.check_pr(argv[1]))
        elif command == "text" and len(argv) == 1:
            title, body = os.environ.get("TITLE", ""), os.environ.get("BODY", "").replace("\r\n", "\n")
            if not parse_commit(title):
                raise ReleaseError("el título tiene que ser como 'fix: arreglar algo'. Tipos: " + ", ".join(TYPES))
            if SKIP.search(title + "\n" + body):
                raise ReleaseError("el título o la descripción llevan una marca que impide a GitHub arrancar los flujos")
            print("título y descripción correctos")
        elif command == "plan" and len(argv) == 1:
            for key, value in project.plan().items():
                print("%s=%s" % (key, value))
        elif command == "bump" and len(argv) == 1:
            print(project.bump(datetime.datetime.now(datetime.timezone.utc).date().isoformat()))
        elif command == "notes" and len(argv) == 1:
            sys.stdout.write(read_section(project.changelog.read_text(encoding="utf-8"), project.check()))
        else:
            print(__doc__.strip())
            return 2
    except ReleaseError as error:
        print("error: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
