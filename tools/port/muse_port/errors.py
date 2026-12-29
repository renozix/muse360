class PortError(Exception):
    """Fallo con un mensaje que el usuario puede entender y resolver. Se muestra sin traza."""


def need(condition, *message):
    if not condition:
        raise PortError(" ".join(map(str, message)))
