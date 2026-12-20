"""Stage after present/fast/patch.py and system/capture.py."""
from pathlib import Path
import runpy
import sys

HERE = Path(__file__).resolve().parent
MARKER = "/* Black3DS fused LCD display */"


def tile_rows(path):
    src = path.read_text()
    include = '#include "system/lcdfast/tiles.inc"'
    if include in src:
        return
    row = "int g2d_bg_row(const G2dBgLayer *layer, s32 y, u32 width, u16 *out)"
    pixels = "if ((src[0] | src[1] | src[2] | src[3]) != 0) {"
    if src.count(row) != 1 or src.count(pixels) != 1:
        raise RuntimeError("Unexpected 4bpp text tile decoder")
    src = src.replace(row, include + "\n\n" + row)
    path.write_text(src.replace(pixels, """if (run == 8) {
                        any |= ctr_tile4(src, out + x, base, hflip);
                    } else """ + pixels))


def sparse_pages(src):
    include = '#include "system/lcdfast/pages.inc"'
    if include in src:
        return src
    anchor = "static int alloc_engine(Engine *e)"
    background = "if (e->exp_slot >= 0 || (e->dispcnt & bg_bits)) {"
    objects = "gather(e->objv, hw->obj_page[en], e->obj_size / G2D_HW_PAGE_SIZE);"
    if any(src.count(key) != 1 for key in (anchor, background, objects)):
        raise RuntimeError("Unexpected compositor VRAM layout")
    src = src.replace(anchor, include + "\n\n" + anchor)
    src = src.replace(background, """u32 enabled = e->dispcnt & bg_bits;
        if (e->exp_slot >= 0 || (enabled && !ctr_text_pages(e, hw->bg_page[en], enabled))) {""")
    return src.replace(objects, "ctr_obj_pages(e, hw->obj_page[en]);")


def portrait_tiles(src):
    include = '#include "system/lcdfast/portrait.inc"'
    if include in src:
        return src
    begin = "static int build_raster(Engine *e, int kind, u32 n, u16 cnt, const u8 *ext)"
    draw = "    e->raster_px[slot] = px;\n    for (y = 0; y < (s32)SCREEN_H; y++) {"
    if src.count(begin) != 1 or src.count(draw) != 1:
        raise RuntimeError("Unexpected extended palette rasterizer")
    src = src.replace(begin, include + "\n\n" + begin)
    return src.replace(draw, """    e->raster_px[slot] = px;
    if (kind == RAS_AFFINE_EXT && ctr_portrait_tiles(e,n,cnt,ext,px,&mm))
        goto raster_done;
    for (y = 0; y < (s32)SCREEN_H; y++) {""").replace(
        "    if (again) {\n        /* (the check:",
        "raster_done:\n    if (again) {\n        /* (the check:")


def lcd_layers(src):
    include = '#include "system/lcdfast/layers.inc"'
    if include not in src:
        anchor = "static int compose_graphics(Engine *e, const u8 *rgba3d, u8 *rgba, u8 *out6)"
        draw = "        g2d_frame_compose_desc_scaled(&desc, SCREEN_W, SCREEN_H, e->scale, rgba);"
        if src.count(anchor) != 1 or src.count(draw) != 1:
            raise RuntimeError("Unexpected main compositor entry")
        src = src.replace(anchor, include + "\n\n" + anchor)
        src = src.replace(draw, "        if (!ctr_text_mix(e,&desc,rgba))\n    " + draw)
    if "static int ctr_sub_same(" in src:
        first = src.index("static int ctr_sub_same(")
        last = src.index('#include "system/lcdfast/sub.inc"', first)
        src = src[:first] + '#include "system/lcdfast/compare.inc"\n' + src[last:]
    prism = '#include "system/lcdfast/prism.inc"'
    if prism not in src:
        before = "    if (alloc_engine(e) != 0 || build_bgs(e, e->main ? rgba3d : NULL) != 0"
        after = "    build_windows(e, &windows);"
        if any(src.count(key) != 1 for key in (include, before, after)):
            raise RuntimeError("Unexpected main screen setup")
        src = src.replace(include, include + "\n" + prism)
        for anchor, draw in ((before, "prism_movie"), (after, "prism_continue")):
            src = src.replace(anchor, f"""    if (prism_main(e,out6) && {draw}(e,rgba)) {{
        if (rgba3d) g_main_blend3d=0;
        return 0;
    }}
""" + anchor)
    if "tempo_vs(e,rgba3d,rgba)" not in src:
        anchor = "    if (prism_main(e,out6) && prism_movie(e,rgba)) {"
        if src.count(anchor)!=1:
            raise RuntimeError("Unexpected VS compositor entry")
        src = src.replace(anchor,"""    if (CTR_TEMPO_ACTIVE && e->dispcnt==0x0011151d && prism_main(e,out6)) {
        int vs=tempo_vs(e,rgba3d,rgba);
        if (vs) {
            if (vs>0) g_main_blend3d=0;
            return vs<0 ? -1 : 0;
        }
    }
""" + anchor)
    party = '#include "system/lcdfast/party.inc"'
    if party not in src:
        anchor = "    if (prism_main(e,out6) && prism_continue(e,rgba)) {"
        if src.count(anchor)!=1 or src.count(prism)!=1:
            raise RuntimeError("Unexpected party compositor entry")
        src = src.replace(prism, prism + "\n" + party)
        src = src.replace(anchor, """    if (prism_main(e,out6) && ctr_party_screen(e,rgba)) {
        if (rgba3d) g_main_blend3d=0;
        return 0;
    }
""" + anchor)
    if "ctr_scroll_menu(e,rgba,out6)" not in src:
        anchor = "    if (prism_main(e,out6) && ctr_party_screen(e,rgba)) {"
        if src.count(anchor)!=1:
            raise RuntimeError("Unexpected scrolling menu entry")
        src = src.replace(anchor, """    if (CTR_PRISM_ACTIVE && !e->main && ctr_scroll_menu(e,rgba,out6)) return 0;
""" + anchor)
    return src


def patch(root):
    path = root / "engine/g2d/hwcompose.c"
    tile_rows(path.with_name("bg.c"))
    runpy.run_path(str(HERE / "sprites.py"))["patch"](root)
    src = path.read_text()
    if MARKER in src:
        updated = lcd_layers(sparse_pages(portrait_tiles(src)))
        if updated != src:
            path.write_text(updated)
        return
    if "int ctr_capture_only(" not in src or "static int ctr_sub_same(" not in src:
        raise RuntimeError("Apply the sub-screen and capture stages before lcdfast")

    def replace(old, new):
        nonlocal src
        if src.count(old) != 1:
            raise RuntimeError(f"Unexpected staged compositor near {old!r}")
        src = src.replace(old, new)

    anchor = "static void lcdc_display(const Engine *e, u8 *rgba, u8 *out6)"
    replace(anchor, '#include "system/lcdfast/pixels.inc"\n\n' + anchor)
    anchor = "    out6 = (u8 *)malloc((size_t)SCREEN_PX * scale * scale * 3u);"
    replace(anchor, """    /* Neutral 1x sub image for ctr_sub_frame. Keep the capture's -2
     * mode above this block, including captures made on skipped ticks. */
    if (exp_slot == -3 && !e->main && dmode == 1u && scale == 1u) {
        rc = compose_graphics(e, NULL, rgba, NULL);
        goto done;
    }
    /* The displayed bank and the capture's graphics input are separate.
     * Compute the latter first even when the LCD reads a VRAM bank. */
    if (dmode == 2u && e->main && scale == 1u) {
        if (graphics6 && compose_graphics(e, rgba3d, rgba, graphics6) != 0) {
            rc = -1;
            goto done;
        }
        ctr_lcd_bank(hw->lcdc_bank[(e->dispcnt >> 18) & 3u],
                     reg16(e, REG_MASTER_BRIGHT), rgba);
        goto done;
    }
""" + anchor)
    replace("    int dirty = ctr_changes(s->regs, regs, sizeof(s->regs));",
            """    int dirty = ctr_changes(s->regs, regs, REG_MASTER_BRIGHT);
    dirty |= ctr_changes(s->regs + REG_MASTER_BRIGHT + 2,
                         regs + REG_MASTER_BRIGHT + 2,
                         sizeof(s->regs) - REG_MASTER_BRIGHT - 2);""")
    first = src.index("static void ctr_sub_frame(EngineJobs *j)")
    last = src.index("static void engine_task(void *arg, unsigned i)", first)
    replace(src[first:last], '#include "system/lcdfast/sub.inc"\n\n')
    path.write_text(lcd_layers(sparse_pages(portrait_tiles(src))) + "\n" + MARKER + "\n")


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
