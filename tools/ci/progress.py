"""Dibuja el progreso del port con los datos de docs/PORT_STATUS.md.

    python tools/ci/progress.py

Escribe en docs/images el gráfico para tema claro y oscuro y la insignia. La tabla es la única fuente: después de
cambiarla hay que volver a correr esto, y tests/ci/test_progress.py falla si se olvida.
"""
import re
import sys
from html import escape
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
STATUS = ROOT / "docs" / "PORT_STATUS.md"
IMAGES = ROOT / "docs" / "images"
FONT = "'Segoe UI', 'Noto Sans', Helvetica, Arial, sans-serif"
THEMES = {
    "light": {"surface": "#ffffff", "border": "#e7e7e7", "ink": "#191919", "muted": "#666666", "done": "#008a17", "left": "#e7e7e7"},
    "dark": {"surface": "#191919", "border": "#303030", "ink": "#efefef", "muted": "#9c9c9c", "done": "#0aac23", "left": "#383838"},
}
WIDTH, MARGIN, BARS_X, PITCH, CELL = 1000, 32, 380, 10, 8
HEADER, ROW, FOOTER = 124, 42, 50


class ProgressError(Exception):
    pass


def read_status(text):
    """Devuelve (total, fecha, [(parte, porcentaje)])."""
    parts = [(name.strip(), int(value)) for name, value in re.findall(r"(?m)^\| ([^|]+) \| (\d+) % \|", text)]
    total = re.search(r"En conjunto, alrededor del (\d+) %", text)
    date = re.search(r"Actualizado el (\d{4}-\d{2}-\d{2})", text)
    if not parts or not total or not date:
        raise ProgressError("docs/PORT_STATUS.md no tiene la tabla, el total o la fecha con el formato esperado")
    if any(value > 100 for _, value in parts) or int(total.group(1)) > 100:
        raise ProgressError("hay un porcentaje mayor que 100")
    return int(total.group(1)), date.group(1), parts


def cells(x, y, first, last, color):
    """Bloques de `first` a `last`: 50 columnas de 2, uno por cada 1 %. El trazo redondea las esquinas."""
    if first == last:
        return ""
    path = "".join("M%d %dh%dv%dh-%dz" % (x + i // 2 * PITCH + 1, y + i % 2 * PITCH + 1, CELL - 2, CELL - 2, CELL - 2) for i in range(first, last))
    return '<path d="%s" fill="%s" stroke="%s" stroke-width="2" stroke-linejoin="round"/>\n' % (path, color, color)


def chart(total, date, parts, theme):
    height = HEADER + ROW * len(parts) + FOOTER
    label = "Progreso del port: alrededor del %d %%. " % total + "; ".join("%s, %d %%" % part for part in parts)
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d" role="img" font-family="%s">\n' % (WIDTH, height, WIDTH, height, FONT),
           "<title>%s</title>\n" % escape(label),
           '<rect x="0.5" y="0.5" width="%d" height="%d" rx="12" fill="%s" stroke="%s"/>\n' % (WIDTH - 1, height - 1, theme["surface"], theme["border"])]

    def text(x, y, size, color, value, extra=""):
        out.append('<text x="%d" y="%d" font-size="%d" fill="%s"%s>%s</text>\n' % (x, y, size, theme[color], extra, escape(value)))

    text(MARGIN, 82, 60, "ink", "%d %%" % total, ' font-weight="600"')
    text(BARS_X, 56, 22, "ink", "Progreso del port directo", ' font-weight="600"')
    text(BARS_X, 82, 16, "muted", "Cada bloque es un 1 %. Son estimaciones, no mediciones.")
    for index, (name, value) in enumerate(parts):
        top = HEADER + ROW * index
        text(MARGIN, top + 15, 16, "ink", name)
        out.append(cells(BARS_X, top, 0, value, theme["done"]))
        out.append(cells(BARS_X, top, value, 100, theme["left"]))
        text(WIDTH - MARGIN, top + 15, 18, "ink", "%d %%" % value, ' font-weight="600" text-anchor="end"')
    text(MARGIN, height - 24, 14, "muted", "Actualizado el " + date)
    return "".join(out) + "</svg>\n"


def badge(total):
    """Con las medidas de la insignia de GitHub Actions, para que queden iguales juntas."""
    value = "%d %%" % total
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="80" height="20" role="img" font-family="%s" font-size="11" fill="#ffffff" text-anchor="middle">\n'
            "<title>Port: %s</title>\n"
            '<clipPath id="r"><rect width="80" height="20" rx="3"/></clipPath>\n'
            '<g clip-path="url(#r)"><rect width="36" height="20" fill="#444d56"/><rect x="36" width="44" height="20" fill="#008a17"/></g>\n'
            '<text x="18" y="14">port</text><text x="58" y="14">%s</text>\n</svg>\n') % (FONT, value, value)


def render(status):
    total, date, parts = read_status(status)
    files = {"port-progress-%s.svg" % name: chart(total, date, parts, theme) for name, theme in THEMES.items()}
    files["port-badge.svg"] = badge(total)
    return files


def main():
    try:
        files = render(STATUS.read_text(encoding="utf-8"))
    except ProgressError as error:
        print("error: %s" % error, file=sys.stderr)
        return 1
    IMAGES.mkdir(parents=True, exist_ok=True)
    for name, content in files.items():
        (IMAGES / name).write_bytes(content.encode("utf-8"))
        print("docs/images/" + name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
