"""Errores del conversor. Todos llevan un mensaje que dice qué cambió o qué falta."""


class ConvertError(Exception):
    """Fallo esperado: el mensaje se muestra tal cual al usuario."""


class InstallNotFound(ConvertError):
    """No se encontró la instalación del juego."""


class UnexpectedFormat(ConvertError):
    """Los datos no tienen la forma que el conversor conoce."""


class MissingTool(ConvertError):
    """Falta una herramienta externa (por ejemplo ffmpeg)."""
