"""Hace los archivos de una versión en local/release.

    python tools/ci/package.py

Necesita el runtime compilado (tools/build_runtime.ps1) y el pack de demostración (subcomando demo).
"""
import hashlib
import shutil
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from release import Project, ROOT, git  # noqa: E402

LEGAL = ("LICENSE", "THIRD_PARTY_NOTICES.md", "CHANGELOG.md", "VERSION")
STAMP = (2026, 1, 1, 0, 0, 0)
README_PC = """Muse360 %s para Windows 10 o posterior, de 64 bits

jugar-demo.cmd abre el pack de demostración, que es original.
Para otro pack: muse360.exe <archivo.mpk>
Teclas: F, D o S para el carril BASE; J, K o L para el ALTO; Enter para empezar; Esc para salir.

Los packs de tus canciones los genera el conversor desde tu propia copia del juego.
Los programas no están firmados: Windows puede avisar la primera vez.
"""


README_CONVERTER = """Muse360 %s: conversor

Hace falta Python 3.11 o posterior y ffmpeg en el PATH. En una terminal, desde esta carpeta:

    python -m venv .venv
    .venv\\Scripts\\python -m pip install -r tools/convert/requirements.txt
    .venv\\Scripts\\python tools/convert/muse360_convert.py songs
    .venv\\Scripts\\python tools/convert/muse360_convert.py pack <canción> --difficulty 2

Los packs quedan en local/packs. La instalación del juego se busca en Steam; si no aparece, indícala con
--game "<carpeta del juego>" antes del subcomando. El conversor solo la lee.

Los packs salen de tu copia del juego: no los compartas.

Para pasar tu partida de PC al port basta con Python, sin instalar nada más. Abre una ventana:

    python tools/save/muse360_save.py

Cómo se usa: https://github.com/RenoZix/muse360/blob/v%s/docs/SAVE.md

Todas las opciones: https://github.com/RenoZix/muse360/blob/v%s/README.md
"""


def windows_text(text):
    return text.replace("\n", "\r\n").encode("utf-8-sig")


def write_zip(path, entries):
    """entries: (nombre dentro del zip, bytes). Mismo contenido, mismo archivo."""
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as out:
        for name, data in sorted(entries):
            info = zipfile.ZipInfo(name, STAMP)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            out.writestr(info, data)


def pc_entries(root, version):
    top = "muse360-%s-windows-x64/" % version
    build = root / "local" / "build" / "Release"
    files = {name: build / name for name in ("muse360.exe", "muse360_headless.exe")}
    files["demo.mpk"] = root / "local" / "demo" / "demo.mpk"
    files.update({name: root / name for name in LEGAL})
    entries = [(top + name, path.read_bytes()) for name, path in files.items()]
    entries.append((top + "LEEME.txt", windows_text(README_PC % version)))
    entries.append((top + "jugar-demo.cmd", b'@start "" "%~dp0muse360.exe" "%~dp0demo.mpk"\r\n'))
    return entries


def converter_entries(root, version):
    top = "muse360-%s-conversor/" % version
    names = git("ls-files", "tools/convert", "tools/census", "tools/save", root=root).splitlines() + list(LEGAL)
    entries = [(top + name, (root / name).read_bytes()) for name in names]
    entries.append((top + "LEEME.txt", windows_text(README_CONVERTER % (version, version, version))))
    return entries


def main():
    version = Project().check()
    out = ROOT / "local" / "release"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    write_zip(out / ("muse360-%s-windows-x64.zip" % version), pc_entries(ROOT, version))
    write_zip(out / ("muse360-%s-conversor.zip" % version), converter_entries(ROOT, version))
    sums = "".join("%s  %s\n" % (hashlib.sha256(path.read_bytes()).hexdigest(), path.name) for path in sorted(out.glob("*.zip")))
    (out / "SHA256SUMS.txt").write_bytes(sums.encode("ascii"))
    print(sums, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
