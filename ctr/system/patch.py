"""Adjust Eidos' SDK in the private 3DS build tree."""
from pathlib import Path
import sys


def patch(root: Path) -> None:
    def edit(name, *changes):
        path = root / "sdk" / name
        source = path.read_text(encoding="utf-8")
        for before, after in changes:
            if source.count(before) != 1:
                raise RuntimeError(f"Unexpected Eidos revision in {path}: {before}")
            source = source.replace(before, after)
        path.write_text(source, encoding="utf-8")

    # devkitARM's uint32_t is unsigned long. Match the game source and
    # tools/dsaddr.py's declaration of bw_ds_ptr(unsigned int) on ILP32.
    edit("types.h",
         ("typedef uint32_t u32;", "typedef unsigned int u32;"),
         ("typedef int32_t  s32;", "typedef signed int s32;"),
         ("typedef volatile uint32_t vu32;", "typedef volatile unsigned int vu32;"),
         ("typedef volatile int32_t  vs32;", "typedef volatile signed int vs32;"),
         ("typedef int32_t BOOL;", "typedef signed int BOOL;"),
         ("typedef int32_t fx32;", "typedef signed int fx32;"))

    # FAT can reject rename over an existing file. Reuse Eidos' backup
    # and interrupted-replace recovery. No other process writes this save.
    edit("plat_save.c",
         ("#if defined(__vita__)\n", "#if defined(__vita__) || defined(__3DS__)\n"),
         ("#if defined(__vita__) || defined(__SWITCH__)",
          "#if defined(__vita__) || defined(__3DS__) || defined(__SWITCH__)"))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
