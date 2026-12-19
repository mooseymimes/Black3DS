"""Apply the 3DS target to a private build copy of the pinned Eidos sources."""
from pathlib import Path
import sys

src = Path(sys.argv[1]).resolve()
ctr = Path(__file__).resolve().parent

def edit(file, changes):
    p = src / file
    s = p.read_text()
    for old, new in changes:
        if old not in s:
            raise RuntimeError(f"Unexpected Eidos revision, {file} lacks {old!r}")
        s = s.replace(old, new)
    p.write_text(s)

edit("CMakeLists.txt", [
    ('if(CMAKE_SYSTEM_NAME STREQUAL "WASI" OR VITA)\n        set(_eidos_pack4 ON)',
     'if(TRUE)\n        set(_eidos_pack4 ON)'),
    ('if(NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")\n    set(THREADS_PREFER_PTHREAD_FLAG ON)',
     'if(FALSE)\n    set(THREADS_PREFER_PTHREAD_FLAG ON)'),
    ('set(CMAKE_C_EXTENSIONS OFF)', 'set(CMAKE_C_EXTENSIONS ON)'),
    ('project(eidos VERSION 0.2.10 LANGUAGES C)', '''project(eidos VERSION 0.2.10 LANGUAGES C)
include_directories(${CTR_ROOT} ${CTR_ROOT}/system ${CTR_ROOT}/present ${CTR_ROOT}/wide ${CMAKE_CURRENT_SOURCE_DIR})'''),
])
with (src / "CMakeLists.txt").open("a") as f:
    f.write("""
set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/demo/eidos_boot.c APPEND PROPERTY COMPILE_DEFINITIONS main=black_game_main)
file(GLOB adapters ${CTR_ROOT}/*.c ${CTR_ROOT}/wide/*.c ${CTR_ROOT}/present/*.c)
target_sources(eidos_boot PRIVATE ${adapters})
set_property(SOURCE ${adapters} APPEND PROPERTY COMPILE_DEFINITIONS BW_WASM_PORT_SOURCE=1)
set(native ${CTR_ROOT}/entry.c ${CTR_ROOT}/present/present.c)
set_property(SOURCE ${native} APPEND PROPERTY COMPILE_DEFINITIONS BW_WASM_NATIVE_LAYOUT=1)
set_property(SOURCE ${native} ${_eidos_native_align} APPEND PROPERTY COMPILE_OPTIONS -fshort-enums)
target_link_libraries(eidos_boot PRIVATE citro3d ctru m)
target_link_options(eidos_boot PRIVATE
    -Wl,--wrap=SPL_EMITTER_FreeNodeHeap,--wrap=ov021_FIELD_3DBG_DrawBillboard)
if("$ENV{ATLAS_VARIANT}" STREQUAL "benchmark")
    add_compile_definitions(CTR_BENCHMARK=1 CTR_RELAY_COMPARE=1 CTR_GLIDE_COMPARE=1 CTR_SUMMIT_COMPARE=1 CTR_CREST_COMPARE=1 CTR_BROOK_COMPARE=1 CTR_HAVEN_COMPARE=1 CTR_CADENCE_COMPARE=1 CTR_SPRINT_COMPARE=1 CTR_PRISM_COMPARE=1 CTR_TEMPO_COMPARE=1)
endif()
""")
edit("sdk/wasm_layout.h", [('defined(__vita__)', 'defined(__vita__) || defined(__3DS__)')])
# The DS boot never invokes DSi-only key setup, which has no input in a DS dump.
edit("tools/aletheiagen.py", [('if not os.path.exists(os.path.join(out_dir, n + ".inc"))',
                              'if gendata.SPECS[n][2] != "twl" and not os.path.exists(os.path.join(out_dir, n + ".inc"))')])
# Keep small, frequently reloaded images (including battle overlay 231)
# after bw_data_load copies them to DS RAM. Reuse Eidos' original allocation.
# The byte charge fits in the existing tail padding of each OvlFile.
edit("sdk/overlay_image.c", [
    ('    u8   tried;\n} OvlFile;', '''    u8   tried;
    u16  ctr_charge;
} OvlFile;'''),
    ('static OvlFile g_files[OVL_MAX];', '''static OvlFile g_files[OVL_MAX];
static u32 ctr_overlay_bytes;

static void ctr_drop_overlay(OvlFile *f)
{
    ctr_overlay_bytes -= f->ctr_charge;
    free(f->bytes);
    *f = (OvlFile){0};
}

static void ctr_finish_overlay(OvlFile *f, int ok)
{
    if (ok && f->bytes && f->size && f->size <= 4096u) {
        /* Include alignment and one allocator header in the reuse budget. */
        u32 charge = ((f->size + 7u) & ~7u) + 8u;
        if (f->ctr_charge) return;
        if (charge <= 128u * 1024u - ctr_overlay_bytes) {
            f->ctr_charge = (u16)charge;
            ctr_overlay_bytes += charge;
            return;
        }
    }
    ctr_drop_overlay(f);
}'''),
    ('''        free(g_files[id].bytes);
        g_files[id].bytes = NULL;
        g_files[id].size = 0;
        g_files[id].tried = 0;''', '        ctr_drop_overlay(&g_files[id]);'),
    ('''    free(f->bytes);
    f->bytes = NULL;
    f->size = 0;
    f->tried = 0;''', '    ctr_drop_overlay(f);'),
    ('    rc = bw_data_load(img->data);', '''    rc = bw_data_load(img->data);
    if (d->id < OVL_MAX)
        ctr_finish_overlay(&g_files[d->id], rc == BW_DATA_OK);'''),
])
edit("sdk/mod_loader.c", [('#elif !defined(__wasi__)', '#elif !defined(__wasi__) && !defined(__3DS__)'),
                          ('#ifdef __wasi__', '#if defined(__wasi__) || defined(__3DS__)')])

# Trace code loads and hard exits without streaming game data, file paths
# or panic text. These failures can bypass the normal atexit handlers.
edit("sdk/overlay.c", [('    overlay_log("load", id);', '''    overlay_log("load", id);
    extern void ctr_event(const char *, unsigned, unsigned);
    static u32 previous = ~0u;
    const int trace = previous != id;
    if (trace) ctr_event("overlay load", id, bw_input_frame_number());'''),
    ('    FS_StartOverlay(&info);', '''    FS_StartOverlay(&info);
    if (trace) ctr_event("overlay ready", id, bw_input_frame_number());
    previous = id;''')])
edit("sdk/panic.c", [('    char msg[512];', '''    char msg[512];
    extern void ctr_event(const char *, unsigned, unsigned);
    ctr_event(what && !strcmp(what,"FS") ? "FS panic" : "panic", address, 0);''')])
edit("sdk/os_irq.c", [('void OS_Terminate(void)\n{', '''void OS_Terminate(void)
{
    extern void ctr_event(const char *, unsigned, unsigned);
    ctr_event("OS terminate", 0x02088234u, 0);''')])
