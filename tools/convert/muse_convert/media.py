"""Audio y portada: de formatos de PC a los que guarda el pack.

Audio: PCM de 16 bits, estéreo, 48 kHz, big-endian.
Portada: DXT5 con las palabras de 16 bits invertidas (orden de la consola).
"""
import array
import io
import shutil
import struct
import subprocess
import sys

from .errors import MissingTool, UnexpectedFormat

SAMPLE_RATE = 48000
CHANNELS = 2
BITS = 16
COVER_MAX = 512


def find_ffmpeg():
    path = shutil.which("ffmpeg")
    if not path:
        raise MissingTool("No se encontró ffmpeg en el PATH; hace falta para convertir el audio.")
    return path


def pillow():
    """Módulos de Pillow que usa el conversor, o un error que dice cómo instalarlos."""
    try:
        from PIL import Image, ImageDraw
    except ImportError as exc:
        raise MissingTool("Falta Pillow. Instala las dependencias del conversor: "
                          "pip install -r tools/convert/requirements.txt") from exc
    return Image, ImageDraw


def audio_to_pcm(source_bytes):
    """Convierte un archivo de audio en memoria a PCM s16 big-endian 48 kHz estéreo."""
    command = [find_ffmpeg(), "-v", "error", "-nostdin", "-i", "pipe:0", "-map", "0:a:0",
               "-map_metadata", "-1", "-ac", str(CHANNELS), "-ar", str(SAMPLE_RATE),
               "-af", "aresample=resampler=swr:dither_method=none",
               "-fflags", "+bitexact", "-flags", "+bitexact",
               "-f", "s16be", "pipe:1"]
    done = subprocess.run(command, input=source_bytes, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)
    if done.returncode != 0:
        raise UnexpectedFormat("ffmpeg no pudo convertir el audio: %s"
                               % done.stderr.decode("utf-8", "replace").strip()[:400])
    frame = CHANNELS * (BITS // 8)
    data = done.stdout[:len(done.stdout) - len(done.stdout) % frame]
    if not data:
        raise UnexpectedFormat("El audio convertido está vacío")
    return {"sample_rate": SAMPLE_RATE, "channels": CHANNELS, "bits": BITS,
            "frames": len(data) // frame, "data": data}


def pcm_from_samples(left, right=None):
    """Empaqueta listas de muestras enteras (-32768..32767) como PCM big-endian estéreo."""
    right = left if right is None else right
    if len(left) != len(right):
        raise ValueError("los canales no miden lo mismo")
    inter = array.array("h", bytes(4 * len(left)))
    inter[0::2] = array.array("h", left)
    inter[1::2] = array.array("h", right)
    if sys.byteorder == "little":
        inter.byteswap()
    return {"sample_rate": SAMPLE_RATE, "channels": CHANNELS, "bits": BITS,
            "frames": len(left), "data": inter.tobytes()}


def swap16(data):
    """Invierte los bytes de cada palabra de 16 bits."""
    if len(data) % 2:
        raise UnexpectedFormat("Datos de textura con longitud impar")
    words = array.array("H", data)
    words.byteswap()
    return words.tobytes()


def image_to_cover(image, max_size=COVER_MAX):
    """Codifica una imagen de Pillow como DXT5 lista para la consola."""
    image = image.convert("RGBA")
    width, height = image.size
    if max(width, height) > max_size:
        scale = max_size / float(max(width, height))
        width, height = max(4, int(width * scale)), max(4, int(height * scale))
    width, height = (width + 3) & ~3, (height + 3) & ~3
    if (width, height) != image.size:
        image = image.resize((width, height), pillow()[0].LANCZOS)
    buf = io.BytesIO()
    image.save(buf, "DDS", pixel_format="DXT5")
    dds = buf.getvalue()
    if dds[:4] != b"DDS " or struct.unpack_from("<I", dds, 4)[0] != 124:
        raise UnexpectedFormat("El codificador no produjo un DDS válido")
    fourcc = dds[84:88]
    offset = 128 + (20 if fourcc == b"DX10" else 0)
    if fourcc not in (b"DXT5", b"DX10"):
        raise UnexpectedFormat("DDS con formato inesperado: %r" % fourcc)
    data = dds[offset:]
    expected = (width // 4) * (height // 4) * 16
    if len(data) < expected:
        raise UnexpectedFormat("Datos DXT5 incompletos (%d de %d bytes)" % (len(data), expected))
    return {"width": width, "height": height, "format": "DXT5", "mips": 1, "flags": 1,
            "data": swap16(data[:expected])}
