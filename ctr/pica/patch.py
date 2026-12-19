"""Route supported 3D scenes, direct field views and display captures to PICA200."""
from pathlib import Path
import sys
p = Path(sys.argv[1]) / 'engine/g3d/hw3d.c'
s = p.read_text()
if 'pica/geometry.inc' in s:
    raise SystemExit(0)
# Both PICA targets have their own clear. Only initialize the CPU planes for
# software passes and for snapshot/trace mode, which can access them early.
s = s.replace("    if (!(g_clean.on &&", "    if ((g_snap_on || g_tr.on) && !(g_clean.on &&")
s = s.replace("    g_clean.on = !(d3 & 0x4000u);", "    g_clean.on = (g_snap_on || g_tr.on) && !(d3 & 0x4000u);")
s = s.replace("static void render_frame(void)\n{", '#include "pica/geometry.inc"\n\nstatic void render_frame(void)\n{')
s = s.replace('    g_clean.on = 0;                     /* the rasteriser', '    int accelerated = 0;\n    g_clean.on = 0;                     /* the rasteriser')
s = s.replace("    ctr_reset_view();", """    pica_pending = 0;
#ifdef CTR_SKIN
    ctr_skin_reset();
    ctr_skin_invalidate();
    ctr_rigid_invalidate();
#endif
#ifdef CTR_LATE
    ctr_late_clear();
#endif
    ctr_reset_view();""")
sort = "    g3d_geom_sort(&g_hw.geom, (int)(g_hw.swap_param & 1u));"
assert s.count(sort)==1
s = s.replace(sort, """    /* Preserve GX state, capture views and small scenes. The swap
     * consumes this list immediately and clears it on return. */
    if (ctr_views && g_hw.geom.n_polys>=1024 && !g_snap_on && !g_tr.on) {
        unsigned removed=ctr_cull_wide(&g_hw.geom);
        if (ctr_collect) ctr_clipped+=removed;
    }
""" + sort)
s = s.replace('    int ctr_views = ctr_begin_view', '''    /* An unconsumed swap can now be replaced. No GPU work was submitted. */
    pica_pending = 0;
#ifdef CTR_SKIN
    ctr_skin_begin_swap();
#endif
    const unsigned long long view_start=CTR_START();
#ifdef CTR_SCENERY
    const int ctr_views = ctr_scenery_view
#else
    const int ctr_views = ctr_begin_view
#endif
    ''')
mark = "    t->highlight = (d3 >> 1) & 1u;"
assert s.count(mark)==1
s=s.replace(mark, mark + """
    CTR_END(METRIC_VIEW,view_start);
    ctr_weather_swap(ctr_views);
    const unsigned long long sort_start=CTR_START();""")
s=s.replace(sort,sort+"\n    CTR_END(METRIC_SORT,sort_start);")
start = s.index("        if (ctr_views == 2) {")
stop = s.index("        eidos_prof_end", start)
sw = s[start:stop]
assert sw.count("g3d_raster_geom(")==2
s = s[:start] + """        const unsigned long long stage_start=CTR_START();
        accelerated = !g_tr.on && !g_snap_on && pica_scene(t, cc, cd, d3, ctr_views);
        CTR_END(METRIC_STAGE,stage_start);
        if (!accelerated) {
#ifdef CTR_SKIN
            ctr_skin_materialize();
#endif
            clear_planes(t, d3, cc, cd);
""" + ''.join("    " + line for line in sw.splitlines(True)) + "        }\n" + s[stop:]
s = s.replace('    if (ctr_views) ctr_keep_eye(t, 0);',
              '    if (!accelerated && ctr_views) ctr_keep_eye(t, 0);')
s = s.replace('    return g_hw.have_frame ? g_hw.front.rgba : NULL;',
              '''    if (pica_pending) pica_resolve(&g_hw.front);
    return g_hw.have_frame ? g_hw.front.rgba : NULL;''')
s = s.replace('    cache_clear();\n    rear_passes(t, d3, cc, cd);', '    cache_clear();\n    if (!accelerated) rear_passes(t, d3, cc, cd);')
assert s.count("pica_scene(")==1 and s.count("if (!accelerated)")==2
assert s.count("pica_resolve(")==1 and s.count('pica_pending = 0;')==2
s = s.replace('    render_frame();\n    g_hw.frames++;',
              '''    unsigned long long begin = CTR_START();
    render_frame();
    ctr_battler_reset();
    ctr_sheet_count=0;
#ifdef CTR_SCENERY
    ctr_scenery_finish(pica_pending!=0);
#endif
#ifdef CTR_SKIN
    ctr_skin_finish(pica_pending!=0);
    ctr_rigid_reset();
#endif
    CTR_END(METRIC_PREPARE, begin);
    g_hw.frames++;''')
assert 'CTR_END(METRIC_PREPARE' in s
p.write_text(s)

boot = Path(sys.argv[1]) / 'demo/eidos_boot.c'
b = boot.read_text()
for original, replacement in [
    ('#include "present.h"', '#include "present.h"\n#include "telemetry.h"'),
    ('    boot_capture_step(run);', '''    unsigned long long capture_begin = CTR_START();
    boot_capture_step(run);
    CTR_END(METRIC_COMPOSE, capture_begin);'''),
    ('    audio_device = ctr_present_audio(bw_snd_render, BW_AUDIO_RATE);',
     '''    unsigned long long sound_begin = CTR_START();
    audio_device = ctr_present_audio(bw_snd_render, BW_AUDIO_RATE);
    CTR_END(METRIC_AUDIO, sound_begin);'''),
    ('        ctr_present_draw(run->top, run->bottom, left, right);',
     '''        unsigned long long draw_begin = CTR_START();
        ctr_present_draw(run->top, run->bottom, left, right);
        CTR_END(METRIC_PRESENT, draw_begin);'''),
]:
    if original not in b and replacement in b:
        continue
    assert b.count(original)==1, original
    b=b.replace(original,replacement)
boot.write_text(b)
