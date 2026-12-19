"""Use a direct packet reader for complete aligned 3DS GX FIFO lists."""
from pathlib import Path
import sys


def patch(root):
    src = root / "engine/g3d"
    path = src / "hw3d.c"
    hw = path.read_text()
    if "static void ctr_fifo_batch(" in hw:
        return
    gx = (src / "gx.c").read_text()
    # Keep exactly the same counts as the original single-word decoder.
    table = gx[gx.index("#define G3D_OPCODE_LIMIT"):gx.index("u32 g3d_gx_param_count(")]
    if "static u32 param_count(u8 op)" not in table:
        raise ValueError("Unexpected GX opcode table")
    function = "void g3d_hw_fifo_send(const void *src, u32 bytes)"
    old = """        for (i = 0; i + 4u <= bytes; i += 4u) {
            fifo_word(bw_rd32(p + i));
        }"""
    if hw.count(old) != 1 or hw.count(function) != 1:
        raise ValueError("Expected a single GX list sender")
    batch = Path(__file__).with_name("batch.inc").read_text()
    mesh = Path(__file__).with_name("mesh.inc").read_text()
    batch = "#ifndef CTR_MESH_REFERENCE\n" + mesh + "\n#endif\n" + batch
    hw = hw.replace(function, table + batch + "\n" + function)
    hw = hw.replace(old, """#if !defined(BLACK3DS_GX_DEBUG) && !defined(CTR_FIFO_REFERENCE)
        if (!g_tr.on && ((uintptr_t)p & 3u) == 0)
            ctr_fifo_batch((const u32 *)p, bytes / 4u);
        else
#endif
        for (i = 0; i < (bytes & ~3u); i += 4u) {
            fifo_word(bw_rd32(p + i));
        }""")
    path.write_text(hw)


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
