import io
import math
import shutil
import struct
import unittest
import wave

import _path  # noqa: F401
from muse_convert import demo, media
from muse_convert.errors import UnexpectedFormat

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None


def sine_wav(rate=44100, seconds=0.5, channels=2):
    frames = int(rate * seconds)
    buf = io.BytesIO()
    with wave.open(buf, "wb") as out:
        out.setnchannels(channels)
        out.setsampwidth(2)
        out.setframerate(rate)
        data = b"".join(struct.pack("<h", int(12000 * math.sin(2 * math.pi * 440 * i / rate))) * channels
                        for i in range(frames))
        out.writeframes(data)
    return buf.getvalue()


class MediaTest(unittest.TestCase):
    def test_swap16(self):
        self.assertEqual(media.swap16(b"\x01\x02\x03\x04"), b"\x02\x01\x04\x03")
        self.assertEqual(media.swap16(media.swap16(bytes(range(32)))), bytes(range(32)))
        with self.assertRaises(UnexpectedFormat):
            media.swap16(b"\x01\x02\x03")

    def test_pcm_from_samples_is_big_endian(self):
        audio = media.pcm_from_samples([1, -2], [256, 0])
        self.assertEqual(audio["data"], b"\x00\x01\x01\x00\xff\xfe\x00\x00")
        self.assertEqual(audio["frames"], 2)

    @unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg no está instalado")
    def test_audio_to_pcm_resamples(self):
        first = media.audio_to_pcm(sine_wav())
        self.assertEqual((first["sample_rate"], first["channels"], first["bits"]), (48000, 2, 16))
        self.assertAlmostEqual(first["frames"], 24000, delta=64)
        self.assertEqual(len(first["data"]), first["frames"] * 4)
        self.assertEqual(first["data"], media.audio_to_pcm(sine_wav())["data"])
        samples = struct.unpack(">%dh" % (first["frames"] * 2), first["data"])
        self.assertGreater(max(samples), 10000)
        self.assertEqual(samples[0::2][:2000], samples[1::2][:2000])
        with self.assertRaises(UnexpectedFormat):
            media.audio_to_pcm(b"esto no es audio")

    @unittest.skipUnless(Image, "Pillow no está instalado")
    def test_cover_dxt5(self):
        image = Image.new("RGBA", (30, 18), (200, 40, 10, 255))
        cover = media.image_to_cover(image)
        self.assertEqual((cover["width"], cover["height"]), (32, 20))
        self.assertEqual(len(cover["data"]), 8 * 5 * 16)
        self.assertEqual(cover["flags"] & 1, 1)
        block = media.swap16(cover["data"][:16])
        # Bloque DXT5 de color sólido: alfa opaco y los dos colores de referencia casi iguales.
        self.assertEqual(block[0], 255)
        c0, c1 = struct.unpack_from("<HH", block, 8)
        self.assertLessEqual(abs((c0 >> 11) - (c1 >> 11)), 1)
        self.assertGreater(c0 >> 11, 20)
        big = media.image_to_cover(Image.new("RGBA", (1024, 512), (0, 0, 0, 255)))
        self.assertEqual((big["width"], big["height"]), (512, 256))
        self.assertEqual(cover["data"], media.image_to_cover(image)["data"])

    @unittest.skipUnless(Image, "Pillow no está instalado")
    def test_demo_is_deterministic(self):
        chart1, audio1, cover1 = demo.build_demo()
        chart2, audio2, cover2 = demo.build_demo()
        self.assertEqual(chart1, chart2)
        self.assertEqual(audio1["data"], audio2["data"])
        self.assertEqual(cover1["data"], cover2["data"])
        self.assertEqual(audio1["frames"], 64 * 24000)


if __name__ == "__main__":
    unittest.main()
