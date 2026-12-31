"""Rutas, ajustes y ejecución de programas que comparten todos los pasos.

Los ajustes salen, por este orden, de las variables de entorno, del archivo .env de la raíz y del valor por defecto:

    MUSE_VERSION     versión del juego: 2021 (por defecto) o 6.10
    MUSE_GAME        carpeta de esa versión (la que contiene *_Data, o la aplicación si es la de macOS)
    MUSE_GAME_WINDOWS  copia de Windows de donde salen los sombreadores, si la del juego es de macOS (muse_port/shaders/donor.py)
    MUSE_UNITY       carpeta Editor/Data de Unity
    MUSE_WORK        carpeta de trabajo en Windows (por defecto out/port; out/port_610 con la 6.10)
    MUSE_WSL         distribución de WSL (por defecto, la predeterminada)
    MUSE_LINUX_WORK  carpeta de trabajo en Linux (por defecto $HOME/muse_port; $HOME/muse_port_610 con la 6.10)
    XSDK_ROOT        carpeta de xsdk en Linux (por defecto $HOME/xsdk)
    XSDK_TOOLCHAIN   carpeta del compilador en Linux (por defecto $HOME/xsdk-gcc)
    JOBS             tareas a la vez
"""
import json
import os
import subprocess
import sys
from pathlib import Path

from .errors import PortError, need

ROOT = Path(__file__).resolve().parents[3]
TOOLS = ROOT / "tools" / "port"
VERSIONS = {"2021": "musedash", "6.10": "musedash_610"}    # versión del juego: su carpeta en games/
WSL = {"WSL_UTF8": 1}                                   # sin esto, los errores de wsl.exe salen en UTF-16


def read_env(path):
    values = {}
    if path.is_file():
        for line in path.read_text(encoding="utf-8-sig").splitlines():
            name, equal, value = line.strip().partition("=")
            if equal and not name.startswith("#"):
                values[name.strip()] = value.strip().strip('"')
    return values


def linux_path(path):
    """Ruta de Windows vista desde WSL."""
    text = str(Path(path).absolute()).replace("\\", "/")
    return "/mnt/" + text[0].lower() + text[2:] if text[1:2] == ":" else text


def steam_libraries():
    """Bibliotecas de Steam del equipo, sin repetir."""
    sys.path.insert(0, str(ROOT / "tools" / "convert"))
    from muse_convert import locate
    places = []
    for steam in locate._steam_roots():
        places += [Path(steam), *map(Path, locate.library_folders(steam))]
    return list(dict.fromkeys(places))


def data_folders(place):
    """La carpeta de datos: *_Data en Windows y dentro de la aplicación en macOS."""
    return [*place.glob("*_Data"), *place.glob("*.app/Contents/Resources/Data")]


class Context:
    def __init__(self, env=None):
        self.env = {**read_env(ROOT / ".env"), **(os.environ if env is None else env)}
        self.root, self.tools, self.engine = ROOT, TOOLS, ROOT / "engine"
        self.version = self.env.get("MUSE_VERSION") or next(iter(VERSIONS))
        need(self.version in VERSIONS, "MUSE_VERSION tiene que ser", " o ".join(VERSIONS) + ", y es", self.version)
        self.game_code = ROOT / "games" / VERSIONS[self.version]   # código propio que se compila con el motor
        self.suffix = VERSIONS[self.version][len("musedash"):]     # distingue lo de cada versión: carpetas de trabajo y de la consola
        self.game_port = self.game_code / "port"               # ajustes y cambios de este juego
        self.settings = json.loads((self.game_port / "game.json").read_text(encoding="utf-8"))
        self.work = Path(self.env.get("MUSE_WORK") or ROOT / "out" / ("port" + self.suffix)).absolute()
        self.jobs = int(self.env.get("JOBS") or max(1, (os.cpu_count() or 2) - 2))
        self.python = sys.executable
        w = self.work
        self.input = w / "in"                  # ensamblados que entran al enlazador de C#
        self.linked = w / "linked"             # ensamblados recortados
        self.cpp = w / "cpp"                   # C++ generado, ya con los cambios
        self.cpp_original = w / "cpp_original" # los archivos cambiados, como salieron de il2cpp
        self.names = w / "names"               # muse_names.gen.h: nombres del C++ generado que usan los hooks
        self.gen = w / "gen"                   # declaraciones generadas y shaders.bin
        self.baked = w / "baked"               # todos los datos convertidos
        self.content = w / "content"           # los que van a la consola
        self.streaming = w / "streaming"       # StreamingAssets de la consola: el catálogo y lo que lee suelto
        self.metadata = w / "metadata"         # carpeta Data de il2cpp, en big-endian
        self.runtime = w / "runtime"           # libil2cpp y sus externos, con los cambios
        self.run = w / "run"                   # resultado: default.xex, Data y datos
        self.temp = w / "temp"                 # temp/<paso>
        self.logs = w / "logs"
        self.stamps = w / "stamps"
        self._linux = self._toolchain = None

    # ---- Entradas del usuario
    @property
    def game(self):
        """Carpeta de la copia del juego de esta versión. Solo lectura."""
        given = self.env.get("MUSE_GAME")
        steam = self.settings["steam"]
        places = [Path(given)] if given else [p / "steamapps" / "content" / ("app_%s" % steam["app"]) / ("depot_%s" % steam["depot"]) for p in steam_libraries()]
        for place in places:
            if len(data_folders(place)) == 1:
                return place
        raise PortError("no encuentro la versión %s del juego. Descárgala como explica docs/PORT_BUILD.md o indica su carpeta en MUSE_GAME" % self.version)

    @property
    def game_data(self):
        return data_folders(self.game)[0]

    @property
    def unity(self):
        """Carpeta Editor/Data de la versión exacta de Unity. Solo lectura."""
        version = self.settings["unity_editor"]
        given = self.env.get("MUSE_UNITY")
        places = [Path(given)] if given else [Path(os.environ.get("ProgramFiles", "C:/Program Files")) / "Unity" / "Hub" / "Editor" / version / "Editor" / "Data"]
        for place in places:
            if (place / "il2cpp" / "libil2cpp").is_dir():
                return place
        raise PortError("no encuentro Unity %s con el módulo Windows Build Support (IL2CPP); indica su carpeta Editor/Data en MUSE_UNITY" % version)

    # ---- Ejecución
    def log(self, *text):
        print("   ", *text, flush=True)

    def call(self, args, log=None, cwd=None, env=None, check=True):
        """Corre un programa de Windows. Con log, su salida va a logs/<log>.txt; sin él, se devuelve."""
        text = [str(a) for a in args]
        full = {**os.environ, **{k: str(v) for k, v in (env or {}).items()}}
        try:
            if log is None:
                done = subprocess.run(text, cwd=cwd, env=full, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                out = done.stdout.decode("utf-8", "replace")
            else:
                self.logs.mkdir(parents=True, exist_ok=True)
                path = self.logs / (log + ".txt")
                with open(path, "wb") as f:
                    done = subprocess.run(text, cwd=cwd, env=full, stdout=f, stderr=subprocess.STDOUT)
                out = path.read_text(encoding="utf-8", errors="replace")
        except FileNotFoundError:
            raise PortError("no encuentro el programa %s: doctor dice qué falta" % text[0]) from None
        if check and done.returncode != 0:
            raise PortError("%s terminó con %d:\n%s" % (Path(text[0]).name, done.returncode, "\n".join(out.splitlines()[-25:])))
        return out

    def script(self, path, *args, log=None, env=None, check=True):
        """Corre un guion de bash o de Python en Linux. Las rutas (Path) se traducen solas; env también."""
        convert = lambda v: linux_path(v) if isinstance(v, Path) else str(v)
        values = {"MUSE_ROOT": self.root, "MUSE_WORK": self.work, "MUSE_GAME_CODE": self.game_code, "JOBS": self.jobs, **self.linux, **(env or {})}
        line = ["python3" if Path(path).suffix == ".py" else "bash", convert(Path(path)), *map(convert, args)]
        if sys.platform == "win32":
            distro = ["-d", self.env["MUSE_WSL"]] if self.env.get("MUSE_WSL") else []
            return self.call(["wsl.exe", *distro, "--exec", "env", *("%s=%s" % (k, convert(v)) for k, v in values.items()), *line], log=log, env=WSL, check=check)
        return self.call(line, log=log, env={k: convert(v) for k, v in values.items()}, check=check)

    @property
    def linux(self):
        """MUSE_LINUX_WORK, XSDK_ROOT y XSDK_TOOLCHAIN ya resueltas en Linux."""
        if self._linux is None:
            if sys.platform == "win32":
                distro = ["-d", self.env["MUSE_WSL"]] if self.env.get("MUSE_WSL") else []
                home = self.call(["wsl.exe", *distro, "--exec", "sh", "-c", 'printf %s "$HOME"'], env=WSL)
                home = (home.strip().splitlines() or [""])[-1]          # wsl.exe puede poner avisos suyos delante
            else:
                home = str(Path.home())
            need(home.startswith("/"), "WSL no responde:", home)
            values = {}
            for name, folder in (("MUSE_LINUX_WORK", "~/muse_port" + self.suffix), ("XSDK_ROOT", "~/xsdk"), ("XSDK_TOOLCHAIN", "~/xsdk-gcc")):
                value = (self.env.get(name) or folder).rstrip("/")
                values[name] = home + value[1:] if value == "~" or value.startswith("~/") else value
                need(values[name].startswith("/"), name, "tiene que ser una ruta completa de Linux, como /home/usuario/carpeta o ~/carpeta:", value)
            self._linux = values
        return self._linux

    @property
    def toolchain(self):
        """Huella del compilador de la consola y de xsdk: si cambian, hay que repetir lo que se compiló con ellos."""
        if self._toolchain is None:
            try:
                out = self.script(self.tools / "runtime" / "workspace.sh", check=False).split()
            except PortError:                                                      # sin WSL se puede mirar qué falta
                out = []
            self._toolchain = out[-1] if out else ""
        return self._toolchain
