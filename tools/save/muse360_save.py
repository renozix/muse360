"""Lanzador: sin argumentos abre la ventana; con ellos, trabaja en la terminal (--help)."""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
# El lector de Odin y los errores son los del conversor.
sys.path[:0] = [str(HERE), str(HERE.parent / "convert")]

from muse_save.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
