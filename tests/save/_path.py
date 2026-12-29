"""Hace importables la herramienta, el paquete del conversor y sus datos sintéticos."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools" / "save"), str(ROOT / "tools" / "convert"), str(ROOT / "tests" / "convert")]
