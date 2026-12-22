"""Stage sparse polygon sorting and the wide renderer's fused cull pass."""
from pathlib import Path
import sys


def cull_pass(path):
    text = path.read_text()
    geometry = '#include "pica/geometry.inc"'
    include = '#include "system/sortfast/cull.inc"'
    if geometry not in text or include in text:
        return
    begin = text.index("    for (i = 0; i < g_hw.geom.n_polys; i++) {",
                       text.index("    t->highlight = (d3 >> 1) & 1u;"))
    guard = text.index("    /* Preserve GX state, capture views and small scenes.", begin)
    sort = "    g3d_geom_sort(&g_hw.geom, (int)(g_hw.swap_param & 1u));"
    end = text.index(sort, guard)
    attr = text[begin:guard]
    cull = text[guard:end]
    call = "ctr_cull_wide(&g_hw.geom)"
    if (attr.count("G3D_HW_UNSUP_SHADOW") != 1 or attr.count("G3D_ATTR_ALPHA") != 1
            or cull.count(call) != 1 or not cull.endswith("    }\n")):
        raise ValueError("Unexpected wide geometry pass")
    # Preserve the complete eligibility test and the original path for
    # captures, diagnostics, small scenes and inactive widescreen.
    cull = cull.replace(call, "ctr_sort_visible(&g_hw.geom,g_hw.swap_param&1u,d3,&unsup)")
    small = "g_hw.geom.n_polys>=1024"
    if cull.count(small) != 1:
        raise ValueError("Unexpected small scene test")
    cull = cull.replace(small, "(g_hw.geom.n_polys>=1024 || CTR_OBJECTS)")
    fallback = "#ifdef CTR_SCENERY\n        ctr_scenery_restore();\n#endif\n"
    # Deferred captures start with opaque, unlit, non-shadow, alpha-31
    # materials. Only the suffix can need alpha repair or reordering.
    fallback += """        u32 opaque=0;
#ifdef CTR_SKIN
        opaque=ctr_skin_opaque_prefix();
#endif
"""
    attr = attr.replace("for (i = 0;", "for (i = opaque;", 1)
    fallback += "".join("    " + line for line in attr.splitlines(True))
    fallback += """        if (opaque) {
            G3dGeom tail=g_hw.geom;
            tail.polys+=opaque;
            tail.n_polys-=opaque;
            tail.cap_polys-=opaque;
            g3d_geom_sort(&tail, (int)(g_hw.swap_param & 1u));
        } else {
        """ + sort + "\n        }"
    text = text[:begin] + cull.rstrip() + " else {\n" + fallback + "\n    }" + text[end+len(sort):]
    path.write_text(text.replace(geometry, geometry + "\n" + include))


def patch(root):
    cull_pass(root / "engine/g3d/hw3d.c")
    path = root / "engine/g3d/raster.c"
    text = path.read_text()
    if "typedef struct CtrSavedPoly" in text:
        return
    start = text.index("void g3d_geom_sort(G3dGeom *g, int manual)\n{")
    stop = text.index("/*\n * A frame's polygons, in bands", start)
    if "for (j = 0; !manual && k[i].translucent" not in text[start:stop]:
        raise ValueError("Apply ctr/system/geometry.py before the sparse sort")
    replacement = Path(__file__).with_name("sort.inc").read_text()
    text = text[:start] + replacement + "\n\n" + text[stop:]
    # Keep Eidos' merge and comparison functions unchanged.
    before = "    u32 translucent;\n    s32 ytop, xtop;"
    if text.count(before) != 1:
        raise ValueError("Unexpected SortKey layout")
    path.write_text(text.replace(before, "    s32 ytop, xtop;"))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
