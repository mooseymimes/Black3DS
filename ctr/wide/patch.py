"""Apply the stereoscopic display hooks to a fresh copy of the pinned Eidos source."""
from pathlib import Path
import sys


def edit(root, name, replacements):
    path = root / name
    old = path.read_text(encoding="utf-8")
    marker = "/* Black3DS: stereoscopic presentation */\n"
    if old.startswith(marker):
        return
    patched = old
    for anchor, replacement in replacements:
        if patched.count(anchor) != 1:
            raise SystemExit(f"{name} has changed near {anchor!r}")
        patched = patched.replace(anchor, replacement)
    path.write_text(marker + patched, encoding="utf-8")


def patch(root):
    # Use the one unused byte in a vertex to distinguish a perspective draw
    # from ortho UI drawn in the same GX stream.
    edit(root, "engine/g3d/g3d.h", [
        ("    u8   r, g, b;\n} G3dVertex;",
         "    u8   r, g, b, ctr_perspective;\n} G3dVertex;")])
    edit(root, "engine/g3d/gx.c", [
        ("    v->b = gx->cb;", """    v->b = gx->cb;
    v->ctr_perspective = gx->mtx.proj.m[3] || gx->mtx.proj.m[7] ||
                         gx->mtx.proj.m[11];""")])

    hook = ('#include "prof.h"', '#include "prof.h"\n#include "wide_internal.h"')
    edit(root, "engine/g3d/hw3d.c", [
        hook,
        ("    G3dTarget front = g_hw.front;", """    G3dTarget front = g_hw.front;
    ctr_reset_view();"""),
        # Make BOX_TEST conservative by a further eye margin. POS_TEST and
        # matrix readback are left alone for DS coordinates and hit tests.
        ("        c[i][0] = o[0]; c[i][1] = o[1];", """        c[i][0] = eidos3ds_wide ? (s64)o[0] * 128 / (CTR_WIDTH/2 + 3) : o[0];
        c[i][1] = o[1];"""),
        ("    if (t->rgba != NULL && t->width != G3D_SCREEN_W * g_scale) {",
         """    int ctr_views = ctr_begin_view(&g_hw.geom,
        g_scale == 1 && !(d3 & 0x4000u) && g_hw.viewport == FULL_VIEWPORT &&
        !g_skip_raster && ctr_direct_view(bw_io_read32(0x04000000u),
            bw_io_read16(0x04000304u), bw_io_read32(G2D_HW_DISPCAPCNT),
            bw_io_read16(0x04000010u)));
    if (t->rgba != NULL && t->height != G3D_SCREEN_H * g_scale) {"""),
        ("&& g3d_target_init(t, G3D_SCREEN_W * g_scale,",
         "&& g3d_target_init(t, g_scale == 1 ? CTR_WIDTH : G3D_SCREEN_W * g_scale,"),
        ("    g_hw.disp3dcnt = d3;", """    t->width = ctr_views ? CTR_WIDTH : G3D_SCREEN_W * g_scale;
    g_hw.disp3dcnt = d3;"""),
        ("        g3d_raster_geom(t, &g_hw.geom, lookup, NULL);",
         """        if (ctr_views == 2) {
            ctr_project_eye(&g_hw.geom, 1);
            g3d_raster_geom(t, &g_hw.geom, lookup, NULL);
            rear_passes(t, d3, cc, cd);
            ctr_keep_eye(t, 1);
            clear_planes(t, d3, cc, cd);
        }
        if (ctr_views) ctr_project_eye(&g_hw.geom, 0);
        g3d_raster_geom(t, &g_hw.geom, lookup, NULL);"""),
        ("    g_hw.unsup_frame = unsup;\n    g_hw.have_frame = 1;",
         """    if (ctr_views) ctr_keep_eye(t, 0);
    g_hw.unsup_frame = unsup;
    g_hw.have_frame = 1;""")])

    # Do not reveal unused portions of orthographic quads past the DS edges.
    edit(root, "engine/g3d/raster.c", [
        ('#include "g3d.h"', '#include "g3d.h"\n#include "wide_internal.h"'),
        ("            if (x0 > x1) {", """            if (t->width == CTR_WIDTH && !v[0].ctr_perspective) {
                if (x0 < CTR_BORDER) x0 = CTR_BORDER;
                if (x1 >= CTR_WIDTH - CTR_BORDER) x1 = CTR_WIDTH - CTR_BORDER - 1;
            }
            if (x0 > x1) {""")])

    # Reuse the decoded layer tables for the second eye while they are alive.
    # The normal composition fills out6 after the extra passes use it.
    edit(root, "engine/g2d/hwcompose.c", [
        hook,
        ("        desc.zero6 = zero6;", """        desc.zero6 = zero6;
        if (e->main && e->scale == 1 && ctr_direct_view(e->dispcnt,
                bw_rd16(e->hw->io + REG_POWCNT1),
                bw_rd32(e->hw->io + (G2D_HW_DISPCAPCNT - BW_DS_IO_BASE)),
                reg16(e, REG_BG0HOFS))) {
            ctr_compose_eye(&desc, rgba, reg16(e, REG_MASTER_BRIGHT));
        }"""),
        ("    g_gpu_hold = !adaptive || (cap & 0x80000000u) != 0;",
         """    ctr_present_eye(NULL);
    g_gpu_hold = !adaptive || (cap & 0x80000000u) != 0;"""),
        ("    g_gpu_hold = 0;\n    free(graphics6);",
         """    if (rc == 0 && main_on_top && main_3d && scale == 1 && !(cap & 0x80000000u))
        ctr_present_eye(top);
    g_gpu_hold = 0;
    free(graphics6);""")])


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
