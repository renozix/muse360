"""Lanzador del conversor: python tools/convert/muse360_convert.py --help"""
import os
import sys

# También corre en los procesos hijos del escaneo, que reimportan este archivo.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from muse_convert.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
