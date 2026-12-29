"""Escribe y relee importar.sav, el archivo que importa el port (prefs_import, en engine/player/prefs.cpp)."""
import os
import struct
from pathlib import Path

from muse_convert.errors import ConvertError, UnexpectedFormat

from .pc_save import SUFFIX

FILE_NAME = "importar.sav"
MAX_BYTES = 1 << 20     # el port no lee un archivo mayor


def fnv64(data):
    value = 0xCBF29CE484222325
    for byte in data:
        value = (value ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return value


def profile_hash(name):
    """Huella del perfil que puede importar el archivo; 0 vale para cualquiera."""
    name = name.strip()
    if not name:
        return 0
    if len(name) > 15 or not name.isascii() or not name.isprintable():
        raise ConvertError("El nombre de perfil no es válido: tiene como mucho 15 letras o números, sin acentos.")
    return fnv64(name.lower().encode("ascii"))


def pack(entries, profile=0):
    body = b"MPF1" + struct.pack(">I", len(entries))
    try:
        for key, value in entries.items():
            key, value = key.encode("utf-8"), value.encode("utf-8")
            body += struct.pack(">II", len(key), len(value)) + key + value
    except UnicodeEncodeError:
        raise UnexpectedFormat("La partida tiene un texto que no es válido") from None
    data = b"MPI1" + struct.pack(">Q", profile) + body + struct.pack(">Q", fnv64(body))
    if len(data) >= MAX_BYTES:
        raise ConvertError("La partida ocupa más de lo que el port puede importar")
    return data


def unpack(data):
    """Lo inverso de pack, con las mismas comprobaciones que hace el port. Devuelve (entradas, huella del perfil)."""
    if not 28 <= len(data) < MAX_BYTES or data[:4] != b"MPI1" or data[12:16] != b"MPF1":
        raise UnexpectedFormat("El archivo no es un importar.sav")
    body, total = data[12:-8], struct.unpack(">Q", data[-8:])[0]
    if fnv64(body) != total:
        raise UnexpectedFormat("El importar.sav está dañado")
    entries, at = {}, 8
    try:
        for _ in range(struct.unpack_from(">I", body, 4)[0]):
            key_size, value_size = struct.unpack_from(">II", body, at)
            at += 8
            if value_size == 0 or at + key_size + value_size > len(body):
                raise ValueError
            key = body[at:at + key_size].decode("utf-8")
            entries[key] = body[at + key_size:at + key_size + value_size].decode("utf-8")
            at += key_size + value_size
        if at != len(body):
            raise ValueError
    except (struct.error, ValueError):
        raise UnexpectedFormat("El importar.sav está dañado") from None
    return entries, struct.unpack_from(">Q", data, 4)[0]


def output_path(target):
    """target puede ser una carpeta o el archivo, que tiene que llamarse importar.sav para que el port lo vea."""
    target = Path(target)
    if target.is_dir():
        target = target / FILE_NAME
    if target.name.lower() != FILE_NAME:
        raise ConvertError("El archivo de salida tiene que llamarse " + FILE_NAME)
    if not target.parent.is_dir():
        raise ConvertError("La carpeta de salida no existe")
    if any(target.resolve().parent.glob("*" + SUFFIX)):
        raise ConvertError("Esa es la carpeta de la partida de PC: elige otra, ahí no se escribe nada.")
    return target


def write(target, entries, profile=0, overwrite=False):
    """Escribe el archivo, lo relee y solo entonces le da su nombre. Devuelve la ruta."""
    target = output_path(target)
    data = pack(entries, profile)
    if target.exists() and not overwrite:
        raise FileExistsError("Ya hay un importar.sav en esa carpeta")
    temporary = target.with_name(FILE_NAME + ".nuevo")
    try:
        with open(temporary, "wb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        if unpack(temporary.read_bytes()) != (entries, profile):
            raise ConvertError("Lo escrito no se lee igual: revisa el disco o la memoria USB")
        os.replace(temporary, target)
    except OSError as error:
        raise ConvertError("No se pudo escribir importar.sav: %s" % (error.strerror or "error de escritura")) from None
    finally:
        temporary.unlink(missing_ok=True)
    return target
