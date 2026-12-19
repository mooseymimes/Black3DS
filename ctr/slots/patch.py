"""Attach the 3DS card menu to Black's title after the Lab hooks."""
from pathlib import Path
import struct
import sys

CMAKE = r"""
foreach(unit CreateRowWindows StateSelectRow MenuExit)
    set(card_unit "${lab_menu}/port/patch_ov088_STARTMENU_${unit}.c")
    add_custom_command(OUTPUT "${card_unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/slots/patch.py" "${card_unit}"
        DEPENDS "${CTR_ROOT}/slots/patch.py")
endforeach()
set(card_sources "${CTR_ROOT}/slots/metadata.c" "${CTR_ROOT}/slots/store.c" "${CTR_ROOT}/slots/trade.c")
target_sources(eidos_boot PRIVATE ${card_sources})
set_property(SOURCE ${card_sources} APPEND PROPERTY COMPILE_DEFINITIONS
    BW_WASM_NATIVE_LAYOUT=1 BW_WASM_PORT_SOURCE=1)
set_property(SOURCE ${card_sources} APPEND PROPERTY COMPILE_OPTIONS -fshort-enums)
set_property(SOURCE "${CTR_ROOT}/entry.c" "${CTR_ROOT}/present/present.c"
    APPEND PROPERTY COMPILE_DEFINITIONS CTR_CARDS=1)
"""

# Switch both the live chip and the game's SaveControl on the game thread.
# Hold the intro in memory until first save, as in Eidos' New Game path.
GAME = """
int bw_cards_choose(int n, int start_new)
{
    int prev = bw_slots_current();
    if (n < 1 || n > 3 || g_pending || g_try) return 0;
    if (!start_new) return bw_slots_added(n);
    if (bw_slots_used(n)) return 0;
    g_current = n;
    apply(1);
    reload(0);
    hold_new_game(n, prev);
    return 1;
}
"""


def replace(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise RuntimeError(f"Expected exactly one {old!r} in {path}")
    path.write_text(text.replace(old, new))


def portraits(build):
    # Front trainer bitmap (NCGR, 256-pixel stride), graphic sets 0 and 1.
    # Generate only into the private build tree, alongside the Lab icons.
    root = Path(__file__).resolve().parents[3]
    sys.path[:0] = [str(Path(__file__).resolve().parents[1] / "difficulty/hard/tools"), str(root / "aletheia-main/tools/assets")]
    from ndsrom import Narc
    from narc import decompress_lz11

    files = Narc.parse((build / "assets/data/a/0/7/2").read_bytes()).files
    lines = []
    for i in (0, 8):
        image = decompress_lz11(files[i+1])
        palette = files[i+7]
        if image[:4] != b"RGCN" or len(image) != 16448 or palette[:4] != b"RLCN":
            raise ValueError("Unexpected Black trainer bitmap")
        colors = []
        for color in struct.unpack_from("<16H", palette, 40):
            rgb = sum(((color >> (5*c)) & 31) * 255 // 31 << (8*c) for c in range(3))
            colors.append(hex(0xff000000 | rgb))
        lines.append("{{" + ",".join(colors) + "},{")
        for y in range(80):
            start = 48 + y * 128
            lines.append(",".join(map(str, image[start:start+40])) + ",")
        lines.append("}},")
    return "\n".join(lines) + "\n"


def prepare(src, build):
    replace(src / "demo/eidos_boot.c",
            "int r = bw_saves_tidy(bw_save_dir(), note, sizeof note);",
            "int r = 0; /* Card numbers are permanent, including empty slots. */")
    with (src / "sdk/save_slots.c").open("a") as f:
        f.write(GAME)
    data = portraits(build)
    dest = src / "sdk/ctr_card_art.h"
    if not dest.is_file() or data != dest.read_text():
        dest.write_text(data)
    with (src / "CMakeLists.txt").open("a") as f:
        f.write(CMAKE)


def hook(path):
    text = path.read_text()
    if "/* CTR Cards */" in text:
        return
    if "/* CTR Lab */" not in text:
        raise RuntimeError("Run Lab title hooks before Cards")
    if path.name.endswith("CreateRowWindows.c"):
        replace(path, "a = MSGDATA_AllocString(p->f5c, 1);",
                'a = ascii_obj("SAVE CARDS / NEW GAME", 21);')
    elif path.name.endswith("MenuExit.c"):
        # Recreate the same menu proc (including BG maps, row sprites,
        # and unlock flags). A text-only rebuild leaves a ghost Continue.
        replace(path, "    default:", """    case BW_TITLE_SEL_SETTINGS:
        PROCSYS_ReplaceGlobal((int)ov088_id, d_021BD66C, 0);
        break;
    default:""")
    else:
        replace(path, "    extern int lab_title_tick(int);", """    extern int cards_title_tick(int);
    int cards = cards_title_tick(0);
    if (cards == 2) return autostart(p);
    if (cards == 3) {
        if (!SAVE_CONTROL_HasFlashSave(*(void **)p)) {
            extern void SAVE_CONTROL_ResetToNewGame(void *);
            SAVE_CONTROL_ResetToNewGame(*(void **)p);
        }
        *(u8 *)(p + 0x129) = BW_TITLE_SEL_SETTINGS;
        return STARTMENU_BeginFadeIn(p, 1);
    }
    if (cards) return 5;
    extern int lab_title_tick(int);""")
        text = path.read_text()
        start = text.index("        case 1:", text.index("int STARTMENU_StateSelectRow("))
        end = text.index("        case 2:", start)
        replace(path, text[start:end], """        case 1:
            cards_title_tick(1);
            return 5;
""")
    path.write_text("/* CTR Cards */\n" + path.read_text())


if __name__ == "__main__":
    if len(sys.argv) == 3:
        prepare(Path(sys.argv[1]), Path(sys.argv[2]))
    else:
        hook(Path(sys.argv[1]))
