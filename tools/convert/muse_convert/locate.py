"""Localiza la instalación del juego sin rutas fijas.

Orden de búsqueda: ruta dada por el usuario, variable MUSE360_GAME_DIR,
bibliotecas de Steam (registro de Windows o carpetas habituales en Linux y macOS).
La instalación se trata siempre como de solo lectura.
"""
import os
from dataclasses import dataclass
from pathlib import Path

from .errors import InstallNotFound

APP_ID = "774171"
ENV_VAR = "MUSE360_GAME_DIR"


@dataclass(frozen=True)
class GameInstall:
    root: Path          # carpeta del juego
    data_dir: Path      # <Juego>_Data
    aa_dir: Path        # StreamingAssets/aa
    catalog: Path       # aa/catalog.json

    def resolve_runtime_path(self, internal_id):
        """Convierte un internalId del catálogo en una ruta local."""
        marker = "{UnityEngine.AddressableAssets.Addressables.RuntimePath}"
        if not internal_id.startswith(marker):
            return None
        rest = internal_id[len(marker):].replace("\\", "/").lstrip("/")
        return self.aa_dir / rest

    def protected_roots(self):
        """Carpetas en las que el conversor no escribe: el juego y su biblioteca de Steam."""
        # Se mira la ruta real y la ruta tal como se escribió: una instalación relativa
        # o alcanzada por un enlace sigue teniendo una biblioteca que proteger.
        roots = [self.root.resolve()]
        for root in (self.root.resolve(), self.root.absolute()):
            for parent in root.parents:
                if parent.name.lower() == "steamapps":
                    if parent not in roots:
                        roots.append(parent)
                    break
        return roots


def parse_vdf(text):
    """Analiza el formato de texto de Valve (claves y bloques entre llaves)."""
    tokens = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in " \t\r\n":
            i += 1
        elif c == "/" and text[i:i + 2] == "//":
            while i < n and text[i] != "\n":
                i += 1
        elif c == '"':
            i += 1
            out = []
            while i < n and text[i] != '"':
                if text[i] == "\\" and i + 1 < n:
                    i += 1
                    out.append({"n": "\n", "t": "\t"}.get(text[i], text[i]))
                else:
                    out.append(text[i])
                i += 1
            i += 1
            tokens.append(("s", "".join(out)))
        elif c in "{}":
            tokens.append((c, c))
            i += 1
        else:
            j = i
            while j < n and text[j] not in ' \t\r\n{}"':
                j += 1
            tokens.append(("s", text[i:j]))
            i = j

    pos = 0

    def block():
        nonlocal pos
        result = {}
        while pos < len(tokens):
            kind, value = tokens[pos]
            if kind == "}":
                pos += 1
                return result
            if kind != "s":
                raise ValueError("VDF: se esperaba una clave")
            pos += 1
            if pos >= len(tokens):
                raise ValueError("VDF: clave sin valor: %r" % value)
            kind2, value2 = tokens[pos]
            pos += 1
            if kind2 == "{":
                result[value] = block()
            elif kind2 == "s":
                result[value] = value2
            else:
                raise ValueError("VDF: valor inesperado tras %r" % value)
        return result

    return block()


def _steam_roots():
    roots = []
    if os.name == "nt":
        try:
            import winreg
        except ImportError:  # pragma: no cover
            winreg = None
        if winreg:
            keys = (
                (winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath"),
                (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Valve\Steam", "InstallPath"),
                (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Valve\Steam", "InstallPath"),
            )
            for hive, key, value in keys:
                try:
                    with winreg.OpenKey(hive, key) as handle:
                        roots.append(Path(winreg.QueryValueEx(handle, value)[0]))
                except OSError:
                    continue
    else:
        home = Path.home()
        roots += [home / ".steam/steam", home / ".local/share/Steam",
                  home / "Library/Application Support/Steam"]
    seen, unique = set(), []
    for root in roots:
        key = os.path.normcase(str(root))
        if key not in seen and root.is_dir():
            seen.add(key)
            unique.append(root)
    return unique


def library_folders(steam_root):
    """Carpetas de biblioteca declaradas en libraryfolders.vdf, más la raíz."""
    folders = [Path(steam_root)]
    vdf = Path(steam_root) / "steamapps" / "libraryfolders.vdf"
    if vdf.is_file():
        try:
            data = parse_vdf(vdf.read_text(encoding="utf-8", errors="replace"))
        except ValueError:
            data = {}
        for section in data.values():
            if not isinstance(section, dict):
                continue
            for entry in section.values():
                if isinstance(entry, dict) and isinstance(entry.get("path"), str):
                    folders.append(Path(entry["path"]))
                elif isinstance(entry, str) and os.path.isdir(entry):
                    folders.append(Path(entry))  # formato antiguo: "1" "D:\\Lib"
    seen, unique = set(), []
    for folder in folders:
        key = os.path.normcase(str(folder))
        if key not in seen:
            seen.add(key)
            unique.append(folder)
    return unique


def _install_from_root(root):
    root = Path(root)
    if not root.is_dir():
        return None
    candidates = [root] if root.name.endswith("_Data") else sorted(root.glob("*_Data"))
    for data_dir in candidates:
        catalog = data_dir / "StreamingAssets" / "aa" / "catalog.json"
        if catalog.is_file():
            game_root = data_dir.parent
            return GameInstall(game_root, data_dir, catalog.parent, catalog)
    return None


def find_game(override=None, steam_roots=None, use_env=True):
    """Devuelve la instalación o lanza InstallNotFound con lo que se probó."""
    tried = []
    from_env = os.environ.get(ENV_VAR) if use_env else None
    for label, value in (("--game", override), (ENV_VAR, from_env)):
        if value:
            install = _install_from_root(value)
            if install:
                return install
            # Una ruta dada a mano que no sirve no se sustituye por otra copia.
            raise InstallNotFound("La ruta indicada con %s no es una instalación válida "
                                  "(falta StreamingAssets/aa/catalog.json): %s" % (label, value))
    for steam in (steam_roots if steam_roots is not None else _steam_roots()):
        for library in library_folders(steam):
            manifest = library / "steamapps" / ("appmanifest_%s.acf" % APP_ID)
            if not manifest.is_file():
                continue
            try:
                state = parse_vdf(manifest.read_text(encoding="utf-8", errors="replace"))
                installdir = state.get("AppState", {}).get("installdir")
            except ValueError:
                installdir = None
            if not installdir:
                tried.append("%s (sin installdir)" % manifest)
                continue
            root = library / "steamapps" / "common" / installdir
            install = _install_from_root(root)
            if install:
                return install
            tried.append("%s (sin catálogo)" % root)
    detail = "; ".join(tried) if tried else "no hay bibliotecas de Steam con la aplicación %s" % APP_ID
    raise InstallNotFound(
        "No se encontró el juego. Probado: %s. Usa --game CARPETA antes del subcomando "
        "o la variable %s."
        % (detail, ENV_VAR))


def require_steam_copy(steam_roots=None):
    """Exige que Steam tenga el juego instalado en este equipo y devuelve esa instalación.

    El port directo no puede preguntar a Steam desde la consola, así que la copia se
    comprueba aquí, al convertir. No vale una carpeta indicada a mano: tiene que estar en
    el manifiesto de Steam, marcada como instalada (bit 4 de StateFlags) y en su sitio.
    """
    for steam in (steam_roots if steam_roots is not None else _steam_roots()):
        for library in library_folders(steam):
            manifest = library / "steamapps" / ("appmanifest_%s.acf" % APP_ID)
            if not manifest.is_file():
                continue
            try:
                state = parse_vdf(manifest.read_text(encoding="utf-8", errors="replace")).get("AppState", {})
                flags = int(state.get("StateFlags", "0"))
            except (ValueError, AttributeError):
                continue
            if state.get("appid") != APP_ID or not flags & 4 or not state.get("installdir"):
                continue
            install = _install_from_root(library / "steamapps" / "common" / state["installdir"])
            if install:
                return install
    raise InstallNotFound("Steam no tiene instalado el juego (aplicación %s) en este equipo. "
                          "La conversión del port necesita tu copia instalada." % APP_ID)
