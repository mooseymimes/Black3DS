"""Patch a private copy of the pinned Eidos 2D compositor."""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
MARKER = "/* Black3DS G2D fast paths */"


def patch(root):
    folder = root / "engine" / "g2d"

    def edit(file, rules):
        path = folder / file
        text = path.read_text(encoding="utf-8")
        if MARKER in text:
            # Permit restaging just the row mixer in an existing build.
            if file == "bg.c":
                offset = text.find("/* WIN0 and WIN1 can select")
                if offset < 0:
                    offset = text.index("/* Included by Eidos engine/g2d/bg.c after row_plan.")
                end = text.index("static void compose_rows(const ComposeCtx *c,", offset)
                replacement = (HERE / "rows.inc").read_text(encoding="utf-8") + "\n"
                if text[offset:end] != replacement:
                    path.write_text(text[:offset] + replacement + text[end:], encoding="utf-8")
            return
        for before, after in rules:
            if text.count(before) != 1:
                raise RuntimeError(f"Unexpected {file} near {before!r}")
            text = text.replace(before, after)
        path.write_text(text + "\n" + MARKER + "\n", encoding="utf-8")

    def inject(name, before):
        return before, (HERE / name).read_text(encoding="utf-8") + "\n" + before

    edit("bg.c", [
        inject("rows.inc", "static void compose_rows(const ComposeCtx *c, u32 y0, u32 y1)"),
        ("            compose_row(c, &rb, y);",
         "            if (!ctr_fast_row(c, y)) compose_row(c, &rb, y);"),
    ])
    edit("hwcompose.c", [
        ("        j->sub_rc = render_engine(j->hw, G2D_HW_SUB, j->sub_scale, NULL,\n"
         "                                  j->sub_out, &j->sub_flags, NULL, 1);",
         "        ctr_sub_frame(j);"),
        inject("sub.inc", "static void engine_task(void *arg, unsigned i)"),
        # Priority, palette selector and semi are read only where index is
        # nonzero. The desktop GPU export also reads transparent pixels.
        ("""        memset(e->obj_prio, 0, SCREEN_PX);
        memset(e->obj_src, 0, SCREEN_PX);
        memset(e->obj_semi, 0, SCREEN_PX);""",
         """        if (e->exp_slot >= 0) {
            memset(e->obj_prio, 0, SCREEN_PX);
            memset(e->obj_src, 0, SCREEN_PX);
            memset(e->obj_semi, 0, SCREEN_PX);
        }"""),
        # Don't copy 768 KiB of unused memory in 3D-only scenes.
        ("""        gather(e->bgv, hw->bg_page[en], e->bg_size / G2D_HW_PAGE_SIZE);
        /* The window mirrors: what follows its end is its start again. */
        memcpy(e->bgv + e->bg_size, e->bgv, BG_GUARD);
        gather(e->objv, hw->obj_page[en], e->obj_size / G2D_HW_PAGE_SIZE);""",
         """        u32 bg_bits = e->main && (e->dispcnt & 8u) ? 0xe00u : 0xf00u;
        if (e->exp_slot >= 0 || (e->dispcnt & bg_bits)) {
            gather(e->bgv, hw->bg_page[en], e->bg_size / G2D_HW_PAGE_SIZE);
            memcpy(e->bgv + e->bg_size, e->bgv, BG_GUARD);
        }
        if (e->dispcnt & 0x1000u)
            gather(e->objv, hw->obj_page[en], e->obj_size / G2D_HW_PAGE_SIZE);"""),
        # A single OBJ plane is already a screen-sized pose.
        ("        e->poses[i].indices = (u8 *)calloc(SCREEN_PX, 1);",
         "        e->poses[i].indices = e->n_objs == 1 ? e->obj_index : (u8 *)calloc(SCREEN_PX, 1);"),
        ("            free(e->poses[i].indices);",
         "            if (e->n_objs != 1) free(e->poses[i].indices);"),
        ("        e->objs[i].semi = (int)(k & 1u);\n        i++;\n    }",
         "        e->objs[i].semi = (int)(k & 1u);\n        i++;\n    }\n    if (e->n_objs == 1) return 0;"),
    ])


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
