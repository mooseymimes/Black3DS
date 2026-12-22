"""Specialize field-model visibility checks in private overlay and GX sources."""
from pathlib import Path
import sys


def once(src, marker, replacement):
    if src.count(marker) != 1:
        raise ValueError(f"Unexpected map visibility anchor {marker!r}")
    return src.replace(marker, replacement)


def generated(src):
    if '#include "system/blockdraw/model.inc"' in src:
        return src
    test = 'int FIELD_G3D_MAP_TestModelBox(FieldG3dMapModel *model)\n{'
    draw = "void FIELD_G3D_MAP_DrawPlacedModels(FieldG3dMap *map, void *unused)\n{"
    anchor = draw if draw in src else test
    src = once(src, anchor, '''#include "system/blockdraw/options.h"
#include "system/blockdraw/model.inc"
''' + anchor)
    if anchor == draw:
        base = "        NNS_G3dGeBufferOP_N(0x17, gG3dBaseMtx43, 12);"
        src = once(src, base, """        const int packed=CTR_BLOCK_ACTIVE && ctr_block_packet_ready();
        if (!packed) NNS_G3dGeBufferOP_N(0x17, gG3dBaseMtx43, 12);""")
        src = once(src, """        NNS_G3dGeBufferOP_N(0x19, &mtx, 12);
        if (FIELD_G3D_MAP_TestModelBox(model) == 1) {""", """        if (!packed) NNS_G3dGeBufferOP_N(0x19, &mtx, 12);
        if ((packed ? ctr_block_placed_test(model,gG3dBaseMtx43,&mtx) :
                      FIELD_G3D_MAP_TestModelBox(model)) == 1) {""")
    return once(src, test, test + '''
    if (CTR_BLOCK_ACTIVE && ctr_block_packet_ready())
        return ctr_block_model_test(model);''')


def mapper(src):
    inc = '#include "system/blockdraw/edge.inc"'
    if inc in src:
        return src
    anchor = "void FIELD_G3D_MAPPER_LayoutWindowClipped(FieldG3dMapper *mapper, const VecFx32 *focusPos, FieldG3dMapperCell *cells){"
    src = once(src, anchor, inc + "\n" + anchor)
    for i, marker in enumerate(("    for (winRow = 0; winRow < mapper->rows; winRow++) {",
                                "    winRow = 0;")):
        src = once(src, marker,
                   f"    ctr_land_edge(mapper,focusPos->x,focusPos->z,firstCol,firstRow,{i});\n" + marker)
    return src


def configure(src):
    script = "${CTR_ROOT}/system/blockdraw/patch.py"
    marker = "        set_source_files_properties(${copy} PROPERTIES"
    if "system/blockdraw/patch.py --mapper" not in src:
        src = once(src, marker, """        if(rel STREQUAL "src/game/ov021/field_g3d_mapper.c")
            add_custom_command(OUTPUT ${copy} APPEND
                COMMAND ${Python3_EXECUTABLE} ${CTR_ROOT}/system/blockdraw/patch.py --mapper ${copy}
                DEPENDS ${CTR_ROOT}/system/blockdraw/patch.py)
        endif()
""" + marker)
    if script + " --generated" in src:
        return src
    return once(src, marker, '''        if(rel STREQUAL "src/game/ov010/field_g3d_map.c")
            add_custom_command(OUTPUT ${copy} APPEND
                COMMAND ${Python3_EXECUTABLE} ${CTR_ROOT}/system/blockdraw/patch.py --generated ${copy}
                DEPENDS ${CTR_ROOT}/system/blockdraw/patch.py)
        endif()
''' + marker)


def corners(src):
    if 'ctr_block_corners(' in src:
        return src
    marker = '''    for (i = 0; i < 8u; i++) {
        fx32 o[4];
        g3d_mtx_xform(clip, bx'''
    return once(src, marker, '''    if (entry && CTR_CADENCE_ACTIVE) {
        if (ctr_block_corners(c,clip->m,bx,by,bz,bw,bh,bd)) {
            entry->result=g_hw.box_result=1;
            return;
        }
    } else for (i = 0; i < 8u; i++) {
        fx32 o[4];
        g3d_mtx_xform(clip, bx''')


def geometry(src):
    if '#include "system/blockdraw/box.inc"' in src:
        return corners(src)
    start = src.index('static void box_test(const u32 *par)\n{')
    end = src.index('\n}', start)
    body = src[start:end]
    if 'eidos3ds_wide' not in body or '{ 0, 1, 3, 2 }' not in body:
        raise ValueError("Apply the wide projection patch before blockdraw")
    clip = "    const G3dMtx *clip = g3d_mtx_stack_clip(&g_hw.gx.mtx);"
    body = once(body, clip, clip + '''
    CtrBlockBox *entry=NULL;
    if (CTR_BLOCK_ACTIVE) {
        entry=ctr_block_probe(par,clip);
        if (!entry) return;
    }''')
    result = '    g_hw.box_result = 0;'
    body = once(body, result, '''    if (entry) {
        int early=ctr_block_bound(c);
        if (early>=0) {
            entry->result=g_hw.box_result=(u32)early;
            return;
        }
    }
''' + result)
    body += '\n    if (entry) entry->result=g_hw.box_result;'
    return src[:start] + '#include "system/blockdraw/box.inc"\n' + corners(body) + src[end:] + '''
int ctr_block_packet_ready(void)
{
    u8 *live,*synced;
    return CTR_BLOCK_ACTIVE && g_hw.ready && !g_hw.in_packet && !g_hw.in_list &&
           !g_hw.pending && !g_tr.on && !g_snap_on &&
           ctr_map_window(access_hook,&live,&synced);
}
'''


def update(path, transform):
    old = path.read_text()
    new = transform(old)
    if new != old:
        path.write_text(new)


if __name__ == "__main__":
    if sys.argv[1] == "--mapper":
        update(Path(sys.argv[2]), mapper)
    elif sys.argv[1] == "--generated":
        update(Path(sys.argv[2]), generated)
    else:
        root = Path(sys.argv[1])
        update(root / "cmake/overlays.cmake", configure)
        update(root / "engine/g3d/hw3d.c", geometry)
