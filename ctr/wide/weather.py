"""Publish the live field weather OBJ ranges and widen only their cell culling."""
from pathlib import Path
import sys


CMAKE = r"""
foreach(unit dsaddr/game/arm9/clact ovl/boot/src/src/game/ov021/weather ovl/boot/src/src/game/ov021/weather_task)
    add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/${unit}.c" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/wide/weather.py" "${CMAKE_BINARY_DIR}/${unit}.c"
        DEPENDS "${CTR_ROOT}/wide/weather.py")
endforeach()
"""


def hook(path):
    text = path.read_text()
    marker = "/* Black3DS field weather sprites */"
    if marker in text:
        return

    def edit(anchor, replacement):
        nonlocal text
        if text.count(anchor) != 1:
            raise ValueError(f"Missing or ambiguous weather hook in {path}: {anchor}")
        text = text.replace(anchor, replacement)

    if path.name == "clact.c":
        # The weather's SurfaceInit uses mode 1, CLACT_IsCellInView.
        # Only CLACT itself knows the layout of the renderer and registry.
        edit("    return ay > 0 && ax < view->height && by > 0 && bx < view->width;",
             """    extern int ctr_weather_margin(const void *);
    int margin = ctr_weather_margin(view);
    return ay > 0 && ax < view->height && by > -margin && bx < view->width + margin;""")
        text += """
void ctr_weather_renderer(void *ptr)
{
    extern void ctr_weather_surface(const void *);
    struct Renderer *r = ptr;
    ctr_weather_surface(r && r->n_surfaces == 1 ? r->surfaces : 0);
}

void ctr_weather_register(const void *owner, unsigned id)
{
    extern void ctr_weather_tiles(const void *, unsigned, unsigned);
    struct ClactRes *res = &g_ClactSystem->res;
    if (id >= res->n_chars || res->chars[id].free)
        ctr_weather_tiles(owner, 0, 0);
    else
        ctr_weather_tiles(owner, CLACT_GetCharacterVramAddress(id, 0), res->chars[id].vram_size);
}
"""
    elif path.name == "weather.c":
        anchor = "    CLACT_SetUnitRenderer( (struct Unit *)sys->textureBank, (void *)sys->textureList);"
        edit(anchor, anchor + """
    { extern void ctr_weather_renderer(void *);
      ctr_weather_renderer(sys->textureList); }""")
        anchor = "    CLACT_DeleteRenderer((struct Renderer *)sys->textureList);"
        edit(anchor, """    { extern void ctr_weather_renderer(void *);
      ctr_weather_renderer(0); }
""" + anchor)
    elif path.name == "weather_task.c":
        anchor = "        resources->loaded = 1;"
        edit(anchor, anchor + """
        { extern void ctr_weather_register(const void *, unsigned);
          ctr_weather_register(resources, resources->charResId); }""")
        anchor = "        CLACT_ReleaseCharacter(resources->charResId);"
        edit(anchor, """        { extern void ctr_weather_tiles(const void *, unsigned, unsigned);
          ctr_weather_tiles(resources, 0, 0); }
""" + anchor)
    else:
        raise ValueError(path)
    path.write_text(marker + "\n" + text)


def edges(path):
    text = path.read_text()
    if "ctr_weather_canvas(" in text:
        return
    def edit(anchor, replacement):
        nonlocal text
        if text.count(anchor) != 1:
            raise ValueError(f"Unexpected OBJ decoder near {anchor}")
        text = text.replace(anchor, replacement)

    anchor = "static int build_objs(Engine *e)\n{"
    edit(anchor, anchor + """
    if (e->main) ctr_weather_begin();
    int weather = e->main && e->scale == 1 && !g_obj_dx && !g_obj_dy && ctr_weather_active();""")
    edit("if ((x >= SCREEN_W && x + (w << twice) <= 512u) ||", """const u32 right = x + (w << twice);
        int edge = weather && (right > SCREEN_W && (x < SCREEN_W+CTR_BORDER || right > 512-CTR_BORDER))
            && mode <= 1 && !(a0 & 0x1000) && !(bpp8 && (e->dispcnt & 0x80000000u))
            && ctr_weather_sprite(e->dispcnt, a2);
        if ((!edge && x >= SCREEN_W && right <= 512u) ||""")
    anchor = "        paint_obj(e, canvas, rgb_ok"
    edit(anchor, """        if (edge) ctr_weather_canvas(canvas, cw, ch, a0, a1, a2, &e->obj_pal);
""" + anchor)
    anchor = "            ctr_compose_eye(&desc, rgba, reg16(e, REG_MASTER_BRIGHT));"
    edit(anchor, "            if (!(e->dispcnt & 0x1000u)) ctr_weather_begin();\n" + anchor)
    path.write_text(text)


if __name__ == "__main__":
    target = Path(sys.argv[1])
    if target.is_dir():
        edges(target / "engine/g2d/hwcompose.c")
        cmake = target / "CMakeLists.txt"
        if CMAKE not in cmake.read_text():
            with cmake.open("a") as out:
                out.write(CMAKE)
    else:
        hook(target)
