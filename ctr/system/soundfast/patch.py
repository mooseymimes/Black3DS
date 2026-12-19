"""Patch the active DS sound driver in a private Eidos build tree."""
from pathlib import Path
import sys


def control(root):
    driver = root / "sdk/arm7/snd_driver.c"
    if not driver.exists():  # stand-alone mixer tests
        return
    memory = root / "sdk/dsmem.c"
    transport = root / "sdk/arm7/snd.c"
    mem, snd, wire = (p.read_text() for p in (memory, driver, transport))
    if "ctr_snd_main_span" in snd:
        return

    def edit(src, before, after):
        if src.count(before) != 1:
            raise ValueError("Unexpected Eidos sound driver near " + before)
        return src.replace(before, after)

    # gamefast's translation patch provides ctr_main_alias. It is set even
    # for partial overlap, and cleared only when the registry resets.
    mem += """
/* Driver snapshots need a fixed byte count, never the whole DS extent. */
int ctr_snd_main_span(const void *host, size_t count)
{
    return g_ready && !ctr_main_alias && count <= BW_DS_MAIN_SIZE &&
           (uintptr_t)host - (uintptr_t)g_main <= BW_DS_MAIN_SIZE - count;
}
"""
    snd = edit(snd, "static void *default_resolve(u64 value, size_t *avail)",
               """#include "system/crest.h"
extern int ctr_snd_main_span(const void *, size_t);
static void *default_resolve(u64 value, size_t *avail, size_t need)""")
    snd = edit(snd, "    ds = bw_ds_addr_of(h);\n    if (ds != 0)",
               """    /* Keep the exact DS/native pointer choice and any I/O side effects.
     * The driver-info command only checks for DI_SIZE bytes. A main-RAM
     * span without aliases passes every extent probe up to that boundary. */
    if (need && ctr_snd_main_span(h, need)) {
        *avail = need;
        return h;
    }
    ds = bw_ds_addr_of(h);
    if (ds != 0)""")
    snd = edit(snd, "default_resolve(value, avail);", "default_resolve(value, avail, 0);")
    snd = edit(snd, "u8 *info = (u8 *)bw_snd_resolve(c->arg[0], &avail);",
               """u8 *info = CTR_CREST_ACTIVE && !g.resolver
        ? default_resolve(c->arg[0], &avail, DI_SIZE)
        : bw_snd_resolve(c->arg[0], &avail);""")

    # A constant stride permits the compiler to replace division with a
    # multiply. Mask the difference to handle a pool crossing the FIFO wrap.
    wire = edit(wire, "static BwSndCommandWire *find_list(u32 data)",
                """#include "system/crest.h"
static BwSndCommandWire *find_list(u32 data)""")
    wire = edit(wire, "    for (i = 0; i < count; i++) {",
                """    if (CTR_CREST_ACTIVE && stride == sizeof(BwSndCommandWire) &&
        count <= (FIFO_DATA_MASK + 1u) / sizeof(BwSndCommandWire)) {
        u32 off = (data - (u32)(uintptr_t)base) & FIFO_DATA_MASK;
        if (off % sizeof(BwSndCommandWire) || off / sizeof(BwSndCommandWire) >= count)
            return NULL;
        return (BwSndCommandWire *)(void *)(base + off);
    }
    for (i = 0; i < count; i++) {""")
    for path, text in ((memory, mem), (driver, snd), (transport, wire)):
        path.write_text(text)


def patch(root):
    control(root)
    file = root / "sdk/arm7/snd_hw.c"
    source = file.read_text()
    if "static void ctr_mix_reference(" in source:
        return
    original = "void bw_sndhw_mix(s16 *out, u32 frames)"
    if source.count(original) != 1 or "static void chan_tick(Chan *c, u32 ticks)" not in source:
        raise ValueError("Unexpected Eidos sound model")
    source = source.replace(original, "static void ctr_mix_reference(s16 *out, u32 frames)")
    mixer = Path(__file__).with_name("mixer.inc").read_text()
    stage = Path(__file__).with_name("stage.inc").read_text()
    file.write_text(source + "\n" + mixer.replace('#include "stage.inc"', stage))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
