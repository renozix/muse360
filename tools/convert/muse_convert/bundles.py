"""Lectura de AssetBundles con UnityPy. Es el único módulo que lo importa.

Comprueba la versión de Unity antes de leer: si no es la conocida, se detiene
con un mensaje claro en lugar de interpretar datos con otra forma.
"""
from pathlib import Path

from .errors import ConvertError, MissingTool, UnexpectedFormat

EXPECTED_UNITY = (2019, 4)


def _unitypy():
    try:
        import UnityPy
    except ImportError as exc:
        raise MissingTool("Falta UnityPy. Instala las dependencias del conversor: "
                          "pip install -r tools/convert/requirements.txt") from exc
    return UnityPy


class Bundle:
    """Un bundle abierto. Los objetos se buscan por su ruta de contenedor."""

    def __init__(self, path):
        self.path = Path(path)
        if not self.path.is_file():
            raise UnexpectedFormat("No existe el bundle: %s" % self.path.name)
        unitypy = _unitypy()
        self.env = self._read("el archivo", lambda: unitypy.load(str(self.path)))
        objects = self._read("la lista de objetos", lambda: list(self.env.objects))
        if not objects:
            raise UnexpectedFormat("El bundle no contiene objetos: %s" % self.path.name)
        version = self._read("la versión de Unity",
                             lambda: objects[0].assets_file.unity_version)
        try:
            major, minor = (int(part) for part in version.split(".")[:2])
        except (AttributeError, ValueError):
            raise UnexpectedFormat("Versión de Unity ilegible en %s: %r" % (self.path.name, version))
        if (major, minor) != EXPECTED_UNITY:
            raise UnexpectedFormat(
                "El juego usa Unity %s y el conversor solo conoce %d.%d. Hay que revisar los "
                "formatos antes de continuar (bundle %s)."
                % (version, EXPECTED_UNITY[0], EXPECTED_UNITY[1], self.path.name))
        self.unity_version = version

    def _read(self, what, action):
        """Ejecuta una lectura de UnityPy; cualquier fallo suyo sale como error de formato."""
        try:
            return action()
        except ConvertError:
            raise
        except (MemoryError, RecursionError):
            raise   # son del equipo, no del archivo
        except Exception as exc:
            raise UnexpectedFormat("No se pudo leer %s de %s (%s: %s)"
                                   % (what, self.path.name, type(exc).__name__, exc)) from exc

    def paths(self):
        return self._read("el índice de rutas", lambda: list(self.env.container.keys()))

    def _find(self, container_path, type_name):
        """Devuelve el lector del único objeto con esa ruta y ese tipo."""
        def search():
            wanted = container_path.lower()
            matches = []
            for path, ref in self.env.container.items():
                if path.lower() != wanted:
                    continue
                reader = ref.deref() if hasattr(ref, "deref") else ref
                if reader.type.name == type_name:
                    matches.append(reader)
            if not matches:
                # Algunas rutas apuntan a varios objetos (Sprite y Texture2D); se busca por nombre.
                stem = container_path.rsplit("/", 1)[-1].rsplit(".", 1)[0].lower()
                for reader in self.env.objects:
                    if reader.type.name != type_name:
                        continue
                    name = reader.peek_name() if hasattr(reader, "peek_name") else None
                    if name is not None and name.lower() == stem:
                        matches.append(reader)
            return matches

        matches = self._read("el índice de objetos", search)
        if not matches:
            raise UnexpectedFormat("No hay %s en %s dentro de %s"
                                   % (type_name, container_path, self.path.name))
        if len(matches) > 1:
            raise UnexpectedFormat("Hay %d objetos %s para %s dentro de %s"
                                   % (len(matches), type_name, container_path, self.path.name))
        return matches[0]

    def typetree(self, container_path, type_name="MonoBehaviour"):
        reader = self._find(container_path, type_name)
        tree = self._read("el typetree de %s" % container_path, reader.read_typetree)
        if not isinstance(tree, dict):
            raise UnexpectedFormat("El typetree de %s no es un objeto (en %s)"
                                   % (container_path, self.path.name))
        return tree

    def text(self, container_path):
        reader = self._find(container_path, "TextAsset")
        script = self._read("el texto de %s" % container_path, lambda: reader.read().m_Script)
        try:
            if isinstance(script, str):
                return script.encode("utf-8", "surrogateescape").decode("utf-8-sig")
            return bytes(script).decode("utf-8-sig")
        except (UnicodeError, TypeError, ValueError) as exc:
            raise UnexpectedFormat("El texto de %s no es UTF-8 (%s; en %s)"
                                   % (container_path, exc, self.path.name)) from exc

    def audio_wav(self, container_path):
        """WAV decodificado del AudioClip (FSB5 a PCM mediante FMOD)."""
        reader = self._find(container_path, "AudioClip")
        samples = self._read("el audio de %s" % container_path, lambda: reader.read().samples)
        if not samples:
            raise UnexpectedFormat("El AudioClip %s no tiene muestras (en %s)"
                                   % (container_path, self.path.name))
        if len(samples) != 1:
            raise UnexpectedFormat("El AudioClip %s tiene %d pistas y se esperaba una (en %s)"
                                   % (container_path, len(samples), self.path.name))
        return next(iter(samples.values()))

    def image(self, container_path):
        """Imagen de Pillow de la Texture2D, con el origen arriba a la izquierda."""
        reader = self._find(container_path, "Texture2D")
        return self._read("la imagen de %s" % container_path, lambda: reader.read().image)


def odin_payload(tree, what):
    """Extrae los bytes binarios de Odin de un typetree y valida su forma."""
    try:
        data = tree["serializationData"]
        fmt = data["SerializedFormat"]
        raw = data["SerializedBytes"]
    except (KeyError, TypeError):
        raise UnexpectedFormat("%s no tiene serializationData; el formato cambió" % what)
    if fmt != 0:
        raise UnexpectedFormat("%s usa SerializedFormat=%r; solo se conoce el binario (0)" % (what, fmt))
    if data.get("ReferencedUnityObjects"):
        raise UnexpectedFormat("%s referencia objetos de Unity desde Odin; caso no soportado" % what)
    try:
        if not isinstance(raw, (list, tuple, bytes, bytearray)):
            raise TypeError("no es una lista")
        payload = bytes(raw)
    except (TypeError, ValueError):
        raise UnexpectedFormat("%s tiene un bloque de Odin que no es una lista de bytes" % what)
    if not payload:
        raise UnexpectedFormat("%s tiene un bloque de Odin vacío" % what)
    return payload
