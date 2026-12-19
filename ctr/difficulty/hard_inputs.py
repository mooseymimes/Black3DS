"""Regenerate AI tables from the local cartridge data."""
from pathlib import Path
import sys

HARD = Path(__file__).resolve().parent / "hard"
sys.dont_write_bytecode = True
sys.path.insert(0, str(HARD / "tools"))


def generate_ai_tables(dest, build):
    from gen_ids import generate
    generate(ArchiveView(build / "assets"), dest)


class ArchiveView:
    """Hard's file API backed by Eidos extracts plus in-memory replacements.

    Each generator owns a fresh view. Writes never reach the dump or the
    pristine assets packaged for the SD card.
    """
    def __init__(self, assets):
        self.root = assets / "data"
        self.replacements = {}

    def get_file(self, path):
        if path in self.replacements:
            return self.replacements[path]
        return (self.root / path).read_bytes()

    def set_file(self, path, data):
        self.replacements[path] = bytes(data)
