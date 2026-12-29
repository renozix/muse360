"""Hace importable el paquete del conversor desde las pruebas."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONVERT = ROOT / "tools" / "convert"
if str(CONVERT) not in sys.path:
    sys.path.insert(0, str(CONVERT))
