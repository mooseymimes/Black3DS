"""The game's own allocations come from the same heap as decoded pictures.

It seldom checks the result, so a failure becomes a write to address zero.
Give up pictures and read-ahead copies first, then ask again."""
from pathlib import Path
import sys

HELPER = """/* Frees what can be made again. Zero once nothing is left. */
extern int ctr_make_room(void) __attribute__((weak));

static void *ctr_game_malloc(size_t size)
{
    void *p;
    while (!(p = malloc(size)) && ctr_make_room && ctr_make_room());
    return p;
}

"""


def main():
    path = Path(sys.argv[1]) / "sdk/os_alloc.c"
    s = path.read_text(encoding="utf-8")
    if "ctr_game_malloc" in s:
        return
    old, first = "base = (unsigned char *)malloc(", "void *bw_aligned_alloc(u32 size, u32 align)\n{"
    if s.count(old) != 2 or s.count(first) != 1:
        raise RuntimeError("Unexpected Eidos game allocator")
    s = s.replace(old, "base = (unsigned char *)ctr_game_malloc(").replace(first, HELPER + first)
    path.write_text(s, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
