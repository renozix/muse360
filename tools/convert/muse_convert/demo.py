"""Pack de demostración original: chart, audio y portada generados por código.

No usa ningún archivo externo. Sirve para probar el formato y el runtime sin
depender de una instalación de juego.
"""
import array
import math

from . import media

BPM = 120.0
BEATS = 64
LEAD_IN_BEATS = 8
DEFAULT_WINDOWS = {"perfect_early": 45000, "perfect_late": 45000,
                   "great_early": 90000, "great_late": 90000}
# Un objeto se recoge al pasar: solo tiene ventana tardía.
PICKUP_WINDOWS = {"perfect_early": 0, "perfect_late": 160000,
                  "great_early": 0, "great_late": 160000}
AVOID_WINDOWS = {"perfect_early": 80000, "perfect_late": 100000,
                 "great_early": 80000, "great_late": 160000}
# Grados de una escala menor natural sobre La2; la secuencia es propia.
SCALE_HZ = (110.0, 123.47, 130.81, 146.83, 164.81, 174.61, 196.0, 220.0)
BASS_PATTERN = (0, 0, 4, 4, 5, 5, 3, 3, 0, 2, 4, 7, 5, 3, 2, 1)


def _tone(freq, frames, level, decay):
    step = 2.0 * math.pi * freq / media.SAMPLE_RATE
    return [int(level * math.exp(-decay * i / media.SAMPLE_RATE) * math.sin(step * i))
            for i in range(frames)]


def _mix_into(target, start, source):
    end = min(len(target), start + len(source))
    for i in range(start, end):
        value = target[i] + source[i - start]
        target[i] = max(-32768, min(32767, value))


def build_audio():
    beat_frames = int(round(media.SAMPLE_RATE * 60.0 / BPM))
    total = beat_frames * BEATS
    left = array.array("h", bytes(2 * total))
    right = array.array("h", bytes(2 * total))
    click = _tone(1760.0, beat_frames // 8, 9000, 60.0)
    accent = _tone(2640.0, beat_frames // 8, 12000, 60.0)
    bass = {degree: _tone(SCALE_HZ[degree], beat_frames, 7000, 5.0)
            for degree in set(BASS_PATTERN)}
    for beat in range(BEATS):
        start = beat * beat_frames
        tick = accent if beat % 4 == 0 else click
        _mix_into(left, start, tick)
        _mix_into(right, start, tick)
        tone = bass[BASS_PATTERN[beat % len(BASS_PATTERN)]]
        # El bajo se reparte entre canales para distinguirlos al probar.
        _mix_into(left if beat % 2 == 0 else right, start, tone)
        _mix_into(right if beat % 2 == 0 else left, start, [v // 3 for v in tone])
    return media.pcm_from_samples(left, right)


def _note(beat, kind, lane, beats=0.0, flags=(), windows=None, speed=1, value=100):
    beat_us = 60000000.0 / BPM
    return {"time_us": int(round(beat * beat_us)), "duration_us": int(round(beats * beat_us)),
            "lane": lane, "type": kind, "flags": list(flags),
            "windows_us": dict(windows or DEFAULT_WINDOWS), "speed": speed, "src_type": 0,
            "value": value}


def build_chart():
    """Chart propio de 64 pulsos que usa todos los tipos de nota, carriles y banderas."""
    notes = []

    def add(*args, **kwargs):
        notes.append(_note(*args, **kwargs))

    # Compases 2 a 4: toques alternos y una nota larga con toques en el otro carril.
    for beat in range(8, 12):
        add(beat, "TAP", beat % 2)
    add(12, "HOLD", 0, beats=2.0)
    add(13, "TAP", 1)
    add(13.5, "TAP", 1)
    add(14.5, "TAP", 0)
    add(15, "TAP", 1)
    for beat in range(16, 20):
        add(beat, "TAP", (beat + 1) % 2)
        if beat % 2 == 1:
            add(beat + 0.5, "TAP", beat % 2)
    # Compás 5: parejas en los dos carriles.
    for beat in (20, 22):
        add(beat, "TAP", 0, flags=("DOUBLE",))
        add(beat, "TAP", 1, flags=("DOUBLE",))
    add(21, "TAP", 0)
    add(23, "TAP", 1)
    # Compás 6: objetos que se recogen.
    for index in range(4):
        add(24 + index * 0.5, "PICKUP", index % 2, windows=PICKUP_WINDOWS, value=50)
    add(26, "TAP", 0)
    add(27, "TAP", 1)
    # Compás 7: nota larga en el carril alto; sostenerla salta el obstáculo del base.
    add(28, "HOLD", 1, beats=2.0)
    add(29, "AVOID", 0, windows=AVOID_WINDOWS)
    add(29.5, "TAP", 0)
    add(30.5, "TAP", 1)
    add(31, "TAP", 0)
    # Compás 8: obstáculos que se saltan y uno que se deja pasar.
    add(32, "AVOID", 0, windows=AVOID_WINDOWS)
    add(33, "AVOID", 0, windows=AVOID_WINDOWS)
    add(33, "TAP", 1)
    add(34, "AVOID", 1, windows=AVOID_WINDOWS)
    add(35, "TAP", 0)
    # Compás 9: ráfaga, nota de cualquier carril y ráfaga sin duración.
    add(36, "MASH", 2, beats=1.5, value=200)
    add(38, "TAP", 2)
    add(39, "MASH", 2, value=200)
    # Compás 10: velocidades distintas, una nota oculta y una con marca.
    add(40, "TAP", 0, speed=2)
    add(41, "TAP", 1, speed=3)
    add(42, "TAP", 0, flags=("HIDDEN",), speed=2)
    add(43, "TAP", 1, flags=("HEART",), speed=3)
    # Compases 11 y 12: corcheas con la marca de tramo final.
    for step in range(16):
        beat = 44 + step * 0.5
        if step % 8 == 7:
            continue
        add(beat, "TAP", (step // 2) % 2, flags=("BOSS",))
    # Compás 13: dos notas largas a la vez con una nota de cualquier carril dentro.
    add(52, "HOLD", 0, beats=3.0, flags=("DOUBLE",))
    add(52, "HOLD", 1, beats=3.0, flags=("DOUBLE",))
    add(53.5, "TAP", 2)
    # Compás 14: cierre. Una nota justo al acabar una nota larga pide su pulsación.
    add(56, "HOLD", 0, beats=1.0)
    add(57, "TAP", 0)
    add(58, "TAP", 0, flags=("DOUBLE",))
    add(58, "TAP", 1, flags=("DOUBLE",))
    notes.sort(key=lambda n: (n["time_us"], n["lane"], n["type"]))
    beat_us = int(round(60000000.0 / BPM))
    events = [{"time_us": LEAD_IN_BEATS * beat_us, "duration_us": 0, "kind": "OTHER",
               "arg": 0, "src_type": 0},
              {"time_us": 44 * beat_us, "duration_us": 8 * beat_us, "kind": "BOSS",
               "arg": 0, "src_type": 0}]
    return {
        "format": "muse360-chart",
        "version": 1,
        "meta": {"title": "Muse360 Demo", "artist": "Muse360", "charter": "Muse360",
                 "level": "1", "source_id": "demo", "scene": "", "source_md5": "",
                 "bpm": BPM, "difficulty_slot": 1, "lanes": 2, "audio_offset_us": 0},
        "notes": notes,
        "events": events,
    }


def build_cover(size=256):
    """Portada geométrica: anillos sobre un degradado."""
    Image, ImageDraw = media.pillow()
    image = Image.new("RGBA", (size, size))
    pixels = image.load()
    for y in range(size):
        for x in range(size):
            pixels[x, y] = (20 + 60 * x // size, 24 + 40 * y // size, 70 + 120 * (x + y) // (2 * size), 255)
    draw = ImageDraw.Draw(image)
    center = size // 2
    for index, radius in enumerate(range(size // 2 - 12, 12, -size // 8)):
        color = (250, 200 - 30 * index, 60 + 35 * index, 255)
        draw.ellipse((center - radius, center - radius, center + radius, center + radius),
                     outline=color, width=max(2, size // 64))
    return media.image_to_cover(image)


def build_demo(with_cover=True):
    return build_chart(), build_audio(), (build_cover() if with_cover else None)
