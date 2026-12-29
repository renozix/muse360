"""Construye el port de Xbox 360 a partir de la copia del juego de cada usuario. Guía: docs/PORT_BUILD.md.

    python tools/port/muse360_port.py doctor            qué falta en el equipo
    python tools/port/muse360_port.py build             todos los pasos; los que están al día se saltan
    python tools/port/muse360_port.py build --only bake un paso concreto, aunque esté al día
    python tools/port/muse360_port.py status            qué pasos están al día
    python tools/port/muse360_port.py usb F             copia el resultado a una memoria USB
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from muse_port.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
