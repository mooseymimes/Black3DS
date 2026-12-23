"""Target-specific reductions for the offline handheld build."""
from pathlib import Path
import sys
root = Path(sys.argv[1])
def patch(name, before, after):
    p = root / name
    text = p.read_text()
    if after in text:
        return
    if text.count(before) != 1:
        raise ValueError(f"{p}: missing anchor {before!r}")
    p.write_text(text.replace(before, after))

# No relay, listener, HTTP mod installs or SO_*TIMEO support on this target.
patch("sdk/mod_net.c", "static int sock_startup(void)\n{\n#ifdef _WIN32",
      "static int sock_startup(void)\n{\n#ifdef __3DS__\n    return -1;\n#elif defined(_WIN32)")
patch("sdk/mod_net.c", "static void sock_set_timeouts(BwSock s, int ms)\n{\n#ifdef _WIN32",
      "static void sock_set_timeouts(BwSock s, int ms)\n{\n#ifdef __3DS__\n    (void)s; (void)ms;\n#elif defined(_WIN32)")

# MIi_CpuSend32 looks up the same translated GX port for every packet.
# The register file has a stable base between resets. Only a host alias
# can give one of these bytes a higher-priority registered DS address.
patch("sdk/dsmem.c", "static size_t           g_reg_count;",
      "static size_t           g_reg_count;\nstatic int ctr_io_alias;")
patch("sdk/dsmem.c", "    g_reg_count++;", """    g_reg_count++;
    /* Subtract in address order, avoiding end-address overflow. Once an
     * alias appears keep the general lookup until the next reset, even
     * if the entry is removed. Readers never mutate this flag. */
    const uintptr_t start = (uintptr_t)host, io = (uintptr_t)g_io_lo;
    if (start < io ? io - start < size : start - io < BW_DS_IO_SIZE)
        ctr_io_alias = 1;""")
patch("sdk/dsmem.c", "    g_reg_count = 0;", "    g_reg_count = 0;\n    ctr_io_alias = 0;")
anchor = "    /* Linear: the reverse direction is for the rare place the game keeps an"
patch("sdk/dsmem.c", anchor, """    if (!ctr_io_alias && h - (uintptr_t)g_io_lo < BW_DS_IO_SIZE)
        return BW_DS_IO_BASE + (u32)(h - (uintptr_t)g_io_lo);
""" + anchor)

# The boot asks for a piece in every 64 KiB of 16 MiB, so that the game's
# heaps can walk on from one translated address. They end below 0x02400000.
# Asking for the rest would back 11 MiB nobody uses (system/host_vm.c).
patch("demo/eidos_boot.c", "    for (addr = 0x02000000u; addr < 0x03000000u; addr += 0x10000u) {",
      "    for (addr = 0x02000000u; addr < 0x02400000u; addr += 0x10000u) {")
