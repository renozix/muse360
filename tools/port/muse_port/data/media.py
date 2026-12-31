"""Texturas y audio: de los formatos de PC a los que lee la consola. Los números de formato y las marcas son los de engine/data/FORMAT.md."""
import array
import struct
import subprocess
import zlib

from ..errors import need

# ---- Texturas
DXT1, DXT5, ARGB8, ARGB4, A8 = 1, 5, 6, 7, 8
RECOMPRESSED, READABLE, LINEAR, HDR = 1, 2, 4, 8
KEEP_RAW = 64 * 64              # hasta estos texeles, una textura sin comprimir se queda así
# TextureFormat de Unity
U_ALPHA8, U_ARGB4444, U_RGB24, U_RGBA32, U_ARGB32, U_DXT1, U_DXT5, U_BC6H, U_BC7, U_DXT1_CRUNCHED, U_DXT5_CRUNCHED = 1, 2, 3, 4, 5, 10, 12, 24, 25, 28, 29
TEXEL = {U_ALPHA8: 1, U_ARGB4444: 2, U_RGB24: 3, U_RGBA32: 4, U_ARGB32: 4}
BLOCK = {U_DXT1: 8, U_DXT5: 16, U_BC6H: 16, U_BC7: 16}
CRUNCH_SHAPE, CRUNCH_LEVELS = 12, 70                     # en su cabecera: ancho, alto y niveles; y dónde empieza cada nivel
SAME = {U_DXT1: DXT1, U_DXT5: DXT5, U_ARGB4444: ARGB4}     # solo cambian de orden de bytes


def swap16(b):
    a = array.array("H", bytes(b))
    a.byteswap()
    return a.tobytes()


def level_size(form, width, height):
    if form in BLOCK:
        return (width + 3) // 4 * ((height + 3) // 4) * BLOCK[form]
    need(form in TEXEL, "formato de textura de Unity desconocido:", form)
    return width * height * TEXEL[form]


def shuffled(b, step, order):
    """Reordena los bytes de cada texel. order: de qué byte sale cada uno; None es 255."""
    count = len(b) // step
    out = bytearray(b"\xff" * (len(order) * count))
    for i, j in enumerate(order):
        if j is not None:
            out[i::len(order)] = b[j::step]
    return bytes(out)


def to_rgba(form, b, width, height):
    if form == U_RGBA32:
        return bytes(b)
    if form == U_ARGB32:
        return shuffled(b, 4, (1, 2, 3, 0))
    if form == U_RGB24:
        return shuffled(b, 3, (0, 1, 2, None))
    import texture2ddecoder
    decode = {U_BC7: texture2ddecoder.decode_bc7, U_BC6H: texture2ddecoder.decode_bc6}[form]
    return shuffled(decode(bytes(b), width, height), 4, (2, 1, 0, 3))


def whole_blocks(rgba, width, height):
    """Amplía una imagen a múltiplo de 4 repitiendo su último texel."""
    w, h = width + 3 & ~3, height + 3 & ~3
    if (w, h) == (width, height):
        return rgba, w, h
    lines = [rgba[i * width * 4:(i + 1) * width * 4] for i in range(height)]
    lines = [x + x[-4:] * (w - width) for x in lines]
    return b"".join(lines + lines[-1:] * (h - height)), w, h


def uncrunched(b, width, height, levels):
    """Los niveles de una textura Crunch, seguidos y en DXT. La biblioteca solo da el primero: para sacar cada uno se le pasa el
    archivo con la cabecera (que es big-endian) diciendo que ese es el único que hay."""
    import texture2ddecoder
    magic, _, _, size, _, *shape = struct.unpack_from(">2sHHIHHHBB", b)
    need(magic == b"Hx" and size == len(b) and shape == [width, height, levels, 1], "cabecera de Crunch desconocida")
    out = b""
    for i, at in enumerate(struct.unpack_from(">%dI" % levels, b, CRUNCH_LEVELS)):
        one = bytearray(b)
        struct.pack_into(">HHB", one, CRUNCH_SHAPE, max(1, width >> i), max(1, height >> i), 1)
        struct.pack_into(">I", one, CRUNCH_LEVELS, at)
        out += texture2ddecoder.unpack_unity_crunch(bytes(one))
    return out


def texture(t, image, cube=False):
    """t: los campos de un Texture2D. Devuelve (formato, marcas, (ancho, alto, niveles, caras), bytes)."""
    form, width, height, levels, faces = t["m_TextureFormat"], t["m_Width"], t["m_Height"], t["m_MipCount"], 6 if cube else 1
    need(min(width, height, levels) > 0 and t["m_ImageCount"] == faces and t["m_TextureDimension"] == 2, "textura de una clase desconocida")
    if form in (U_DXT1_CRUNCHED, U_DXT5_CRUNCHED):
        need(not cube, "cubo en Crunch")
        image, form = uncrunched(bytes(image), width, height, levels), U_DXT1 if form == U_DXT1_CRUNCHED else U_DXT5
    parts, at = [], 0
    for _ in range(faces):
        for i in range(levels):
            w, h = max(1, width >> i), max(1, height >> i)
            size = level_size(form, w, h)
            parts.append((w, h, image[at:at + size]))
            at += size
    need(at == len(image), "una textura ocupa", len(image), "bytes y tenía que ocupar", at)
    flags = (READABLE if t["m_IsReadable"] else 0) | (LINEAR if t["m_ColorSpace"] == 0 else 0) | (HDR if form == U_BC6H else 0)
    shape = width, height, levels, faces
    if form in SAME:
        return SAME[form], flags, shape, b"".join(swap16(b) for _, _, b in parts)
    if form == U_ALPHA8:
        return A8, flags, shape, b"".join(bytes(b) for _, _, b in parts)
    parts = [(w, h, to_rgba(form, b, w, h)) for w, h, b in parts]
    if width * height <= KEEP_RAW and form in TEXEL:
        return ARGB8, flags, shape, b"".join(shuffled(b, 4, (3, 0, 1, 2)) for _, _, b in parts)
    import etcpak
    opaque = all(b[3::4].count(255) == w * h for w, h, b in parts)
    compress = etcpak.compress_bc1 if opaque else etcpak.compress_bc3
    out = b"".join(swap16(compress(*whole_blocks(b, w, h))) for w, h, b in parts)
    return DXT1 if opaque else DXT5, flags | RECOMPRESSED, shape, out


# ---- Audio
PCM16, VORBIS = 1, 2
REENCODED, DECODED = 1, 2
SHORT = 10.0                    # segundos: por debajo, lo que hay que descodificar se queda en PCM
SEEK_STEP = 64                  # paquetes entre dos entradas del índice
RATES = 4000, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000
FSB_PCM16, FSB_IMA_ADPCM, FSB_VORBIS = 2, 7, 15
FSB_HEADER = 60
FSB_MARKER = 260                # una marca del archivo de sonido: su muestra y un nombre de 256 bytes


def ffmpeg(*args, data=None):
    done = subprocess.run(["ffmpeg", "-v", "error", "-nostdin", *args], input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    need(done.returncode == 0, "ffmpeg falló:", done.stderr[:200].decode("utf-8", "replace"))
    return done.stdout


class Fsb:
    """Un FSB5 con un sonido. crc: el del setup de Vorbis, que FSB5 nombra y no trae."""

    def __init__(self, b):
        need(bytes(b[:4]) == b"FSB5", "el audio no es FSB5")
        version, count, headers, names, data, self.mode = struct.unpack_from("<6I", b, 4)
        need(version == 1 and count == 1, "FSB5 de versión", version, "con", count, "sonidos")
        o = FSB_HEADER + 8
        word, = struct.unpack_from("<Q", b, FSB_HEADER)
        more, rate, channels, at, self.samples = word & 1, word >> 1 & 15, word >> 5 & 3, word >> 7 & 0x7FFFFFF, word >> 34
        need(channels < 2 and at == 0 and rate < len(RATES), "cabecera FSB5 desconocida")
        self.channels, self.rate, self.loop, self.crc = channels + 1, RATES[rate], (0, 0), None
        while more:
            word, = struct.unpack_from("<I", b, o)
            more, size, kind = word & 1, word >> 1 & 0xFFFFFF, word >> 25
            o += 4
            if kind == 2:
                self.rate, = struct.unpack_from("<I", b, o)
            elif kind == 3:
                self.loop = struct.unpack_from("<2I", b, o)
            elif kind == 4:                                 # marcas del editor de audio: no cambian lo que suena
                need(size and size % FSB_MARKER == 0, "marca de FSB5 desconocida")
            else:
                need(kind == 11, "FSB5 con un bloque desconocido:", kind)
                self.crc, = struct.unpack_from("<I", b, o)
            o += size
        start = FSB_HEADER + headers + names
        need(o <= FSB_HEADER + headers and not any(b[o:FSB_HEADER + headers]) and start + data <= len(b), "cabecera FSB5 desconocida")
        self.size, self.data = start + data, b[start:start + data]


def setups_named(b):
    """CRC de los setup de Vorbis que nombran los FSB5 seguidos de un archivo de recursos."""
    found, at = set(), 0
    while at < len(b):
        one = Fsb(b[at:])
        found.add(one.crc)
        at += one.size + 15 & ~15
    return found - {None}


def ogg_packets(b):
    out, packet, at = [], b"", 0
    while at < len(b):
        need(b[at:at + 4] == b"OggS", "página de Ogg desconocida")
        body = at + 27 + b[at + 26]
        for size in b[at + 27:body]:
            packet += b[body:body + size]
            body += size
            if size < 255:
                out.append(packet)
                packet = b""
        at = body
    return out


# FMOD codificó con libvorbis: el setup depende solo de la frecuencia, los canales y la calidad, así que basta con codificar silencio.
SETUP_TRIES = [(rate, channels, quality / 100) for rate in (44100, 48000, 32000, 22050) for channels in (2, 1) for quality in range(-100, 1001, 10)]


def make_setup(rate, channels, quality):
    """(CRC, (cabecera de identificación, setup)) de una calidad de libvorbis; None si ffmpeg no la acepta."""
    silence = "anullsrc=r=%d:cl=%s" % (rate, "mono" if channels == 1 else "stereo")
    done = subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-f", "lavfi", "-i", silence, "-t", "0.02", "-c:a", "libvorbis", "-q:a", "%.2f" % quality, "-f", "ogg", "-"],
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    if not done.stdout:
        return None
    packets = ogg_packets(done.stdout)
    return zlib.crc32(packets[2]), (packets[0], packets[2])


def fsb_packets(b):
    out, at = [], 0
    while at + 2 <= len(b):
        size, = struct.unpack_from("<H", b, at)
        if size == 0:
            break
        need(at + 2 + size <= len(b), "paquete de Vorbis cortado")
        out.append(bytes(b[at + 2:at + 2 + size]))
        at += 2 + size
    need(not any(b[at:]), "datos detrás del último paquete de Vorbis")
    return out


def vorbis(packets, identification, setup, samples):
    """El recurso Vorbis y sus parámetros. Cada paquete añade un cuarto de la suma de su bloque y el anterior."""
    blocks = 1 << (identification[28] & 15), 1 << (identification[28] >> 4)
    index, body, position, before = [], bytearray(), 0, 0
    for i, p in enumerate(packets):
        need(p[0] & 1 == 0, "paquete de Vorbis que no es de audio")
        if i % SEEK_STEP == 0:
            index.append(struct.pack(">II", position, len(body)))
        body += struct.pack(">H", len(p)) + p
        block = blocks[p[0] >> 1 & 1]
        position += (before + block) // 4 if before else 0
        before = block
    need(0 <= position - samples < 8192, "un audio tiene", samples, "muestras y sus paquetes dan", position)
    pad = lambda b: b + bytes(-len(b) % 4)
    return pad(identification) + pad(setup) + b"".join(index) + bytes(body), (len(identification), len(setup), len(index), len(packets), max(map(len, packets), default=0))


def fmod_pcm(b):
    """Descodifica un FSB5 con FMOD, que viene con fmod_toolkit. Devuelve (canales, frecuencia, PCM de 16 bits)."""
    from fmod_toolkit import raw_to_wav
    wav, = raw_to_wav(bytes(b), "x", 2, 48000).values()
    need(wav[:4] == b"RIFF" and wav[8:16] == b"WAVEfmt ", "FMOD no dio un WAV")
    size, kind, channels, rate, _, _, bits = struct.unpack_from("<IHHIIHH", wav, 16)
    need(kind == 1 and bits == 16, "FMOD dio un WAV de", bits, "bits")
    at = 20 + size
    while wav[at:at + 4] != b"data":
        at += 8 + struct.unpack_from("<I", wav, at + 4)[0]
    return channels, rate, bytes(wav[at + 8:at + 8 + struct.unpack_from("<I", wav, at + 4)[0]])


def audio(b, setups):
    """b: FSB5. Devuelve (formato, marcas, parámetros, bytes)."""
    f = Fsb(b)
    shape, size = (f.channels, f.rate, f.samples, *f.loop), f.samples * f.channels * 2
    if f.mode == FSB_PCM16:
        need(len(f.data) >= size, "audio PCM cortado")
        return PCM16, 0, shape, swap16(f.data[:size])
    if f.mode == FSB_VORBIS and f.crc in setups:
        made, setup = setups[f.crc]
        identification = b"\x01vorbis" + struct.pack("<IBIiiiBB", 0, f.channels, f.rate, 0, 0, 0, made[28], 1)
        out, more = vorbis(fsb_packets(f.data), identification, setup, f.samples)
        return VORBIS, 0, shape + more, out
    # Sin su setup no se pueden aprovechar los paquetes: se descodifica, y si es largo se vuelve a codificar.
    need(f.mode in (FSB_IMA_ADPCM, FSB_VORBIS), "FSB5 con un códec desconocido:", f.mode)
    channels, rate, pcm = fmod_pcm(b)
    need((channels, rate) == (f.channels, f.rate) and abs(len(pcm) // (2 * channels) - f.samples) <= 4096, "FMOD no dio el audio esperado")
    pcm = pcm[:size].ljust(size, b"\0")
    if f.samples / rate < SHORT:
        return PCM16, DECODED, shape, swap16(pcm)
    ogg = ogg_packets(ffmpeg("-f", "s16le", "-ar", str(rate), "-ac", str(channels), "-i", "pipe:0", "-c:a", "libvorbis", "-q:a", "7",
                             "-fflags", "+bitexact", "-flags", "+bitexact", "-f", "ogg", "pipe:1", data=pcm))
    out, more = vorbis(ogg[3:], ogg[0], ogg[2], f.samples)
    return VORBIS, REENCODED, shape + more, out
