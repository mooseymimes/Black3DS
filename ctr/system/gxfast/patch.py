"""Specialize GX operations in a private Eidos tree, after the FIFO patch."""
from pathlib import Path
import sys


def patch_clip(path):
    # Some standalone comparisons stage only the GX interpreter and use
    # libeidos for matrix functions. The game always stages both files.
    if not path.exists():
        return
    text = path.read_text()
    anchor = "const G3dMtx *g3d_mtx_stack_clip(G3dMtxStack *st)"
    product = "        g3d_mtx_mul(&st->clip, &st->pos, &st->proj);"
    if "ctr_clip_product(" in text:
        return
    if text.count(anchor) != 1 or text.count(product) != 1:
        raise ValueError("Unexpected GX clip product")
    helper = Path(__file__).with_name("clip.inc").read_text()
    path.write_text(text.replace(product, "        ctr_clip_product(st);").replace(
        anchor, helper + "\n" + anchor))


def patch_reserve(path):
    # The interpreter comparisons stage gx.c without the hardware path.
    if not path.exists():
        return
    text = path.read_text()
    anchor = "    g3d_gx_init(&g_hw.gx, &g_hw.geom);\n"
    if "ctr_geom_reserve(" in text:
        return
    if text.count(anchor) != 1 or text.count("void g3d_hw_reset(void)\n{") != 1:
        raise ValueError("Unexpected hardware reset")
    path.write_text(text.replace(anchor, "    ctr_geom_reserve(&g_hw.geom);\n" + anchor).replace(
        "void g3d_hw_reset(void)\n{", "extern void ctr_geom_reserve(G3dGeom *);\nvoid g3d_hw_reset(void)\n{"))


def patch(root):
    file = root / "engine/g3d/gx.c"
    patch_clip(file.with_name("mtx.c"))
    text = file.read_text()
    if "static int ctr_emit_batch(" in text:
        return

    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(f"Unexpected GX source near {old!r}")
        text = text.replace(old, new)

    def section(start, stop, new):
        a = text.index(start)
        replace(text[a:text.index(stop, a)], new)

    # ARM11 can sign-extend a halfword directly, or use two shifts for s10.
    # Do not left-shift a negative signed value when scaling s10 to fx32.
    section("    v &= 0xFFFFu;", "/* -----", """    return (s16)v;
}

static s32 sx10(u32 v)
{
    return (s32)(v << 22) >> 22;
}

static u8 c5to8(u32 v)
{
    static const u8 channel[32] = {
        """ + ", ".join(str(i * 255 // 31) for i in range(32)) + """
    };
    return channel[v & 31u];
}

""")
    for scale, shift in ((8, 3), (64, 6)):
        for operand in ("par[0]", "par[0] >> 10", "par[0] >> 20"):
            replace(f"(sx10({operand}) << {shift})", f"(sx10({operand}) * {scale})")
    section("static int grow(void **p,", "/* -----", Path(__file__).with_name("grow.inc").read_text())
    anchor = "static void emit_vertex(G3dGx *gx)"
    replace(anchor, Path(__file__).with_name("ops.inc").read_text() + "\n" + anchor)
    # No ABI call with eight arguments for each vertex. Keep the stack
    # helper, which also invalidates cached matrices on view changes.
    section("    v->ox = gx->cx;", "    v->s = gx->cs;", """    const fx32 *c = g3d_mtx_stack_clip(&gx->mtx)->m;
    const fx32 x = gx->cx, y = gx->cy, z = gx->cz;
    v->ox = x;
    v->oy = y;
    v->oz = z;
    /* Flat sprite cells share depth and w across every corner. */
    if (!z && !(c[2] | c[3] | c[6] | c[7])) {
        v->x = ctr_dot3(x, y, 0, c[0], c[4], 0) + c[12];
        v->y = ctr_dot3(x, y, 0, c[1], c[5], 0) + c[13];
        v->z = c[14];
        v->w = c[15];
    } else {
        v->x = ctr_dot3(x, y, z, c[0], c[4], c[8]) + c[12];
        v->y = ctr_dot3(x, y, z, c[1], c[5], c[9]) + c[13];
        v->z = ctr_dot3(x, y, z, c[2], c[6], c[10]) + c[14];
        v->w = ctr_dot3(x, y, z, c[3], c[7], c[11]) + c[15];
    }
""")
    if "v->ctr_perspective =" in text:
        section("    v->ctr_perspective =", "\n}", """    v->ctr_perspective = (gx->mtx.proj.m[3] | gx->mtx.proj.m[7] |
                          gx->mtx.proj.m[11]) != 0;""")
    replace("    gx->batch_open = 0;\n    switch (gx->begin_mode) {",
            """    gx->batch_open = 0;
    /* A corner that found no memory is missing from the list. The faces
     * would take whatever lies behind it, so leave out the whole batch. */
    if (gx->out && gx->batch_first + gx->batch_count > gx->out->n_verts) {
        gx->batch_count = 0;
        return;
    }
    if (ctr_emit_batch(gx)) {
        gx->batch_count = 0;
        return;
    }
    switch (gx->begin_mode) {""")
    section("    case 0x19:  /* MTX_MULT_4x3 */", "    case 0x20:  /* COLOR */",
            """    case 0x19:  /* MTX_MULT_4x3 */
    case 0x1A: { /* MTX_MULT_3x3 */
        fx32 rows[12];
        memcpy(rows, par, (op == 0x19 ? 12u : 9u) * sizeof(*rows));
        ctr_rows(ctr_matrix(&gx->mtx), rows, op == 0x19);
        if (gx->mtx.mode == G3D_MTX_MODE_POSVEC)
            ctr_rows(gx->mtx.vec.m, rows, op == 0x19);
        break;
    }
    case 0x1B:  /* MTX_SCALE */
        ctr_scale(ctr_matrix(&gx->mtx), (fx32)par[0], (fx32)par[1], (fx32)par[2]);
        break;
    case 0x1C: { /* MTX_TRANS */
        const fx32 x = (fx32)par[0], y = (fx32)par[1], z = (fx32)par[2];
        ctr_translate(ctr_matrix(&gx->mtx), x, y, z);
        if (gx->mtx.mode == G3D_MTX_MODE_POSVEC)
            ctr_translate(gx->mtx.vec.m, x, y, z);
        break;
    }

""")
    file.write_text(text)
    patch_reserve(file.with_name("hw3d.c"))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
