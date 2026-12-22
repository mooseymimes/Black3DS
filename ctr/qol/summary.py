"""Add the optional summary editor to the generated summary-screen units."""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
UNITS = ("p_status.c", "p_sta_skill.c", "p_sta_sub.c", "p_sta_info.c")
CMAKE = r"""
foreach(sum_unit IN ITEMS p_status.c p_sta_skill.c p_sta_sub.c p_sta_info.c)
    add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov131/${sum_unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/qol/summary.py"
            "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov131/${sum_unit}"
        DEPENDS "${CTR_ROOT}/qol/summary.py" "${CTR_ROOT}/qol/summary_page.inc"
            "${CTR_ROOT}/qol/summary_rules.h" "${CTR_ROOT}/qol/summary_skill.inc"
            "${CTR_ROOT}/qol/summary_sub.inc")
endforeach()
"""
MARKER = "/* CTR summary editor */\n"
PAGE = 5  # 4 already means "no page yet"


def swap(text, old, new, count=1):
    if text.count(old) != count:
        raise ValueError(f"Expected {count} summary hook(s) at {old!r}, found {text.count(old)}")
    return text.replace(old, new)


def status(s):
    s = swap(s, "int P_STATUS_InitWork(PStatusWork *wk)\n{", f"""enum {{ CTR_SUM_PAGE={PAGE} }};
static void sum_open(PStatusWork *wk);
static void sum_close(PStatusWork *wk);
static void sum_setup(PStatusWork *wk);
static void sum_free(PStatusWork *wk);
static void sum_show(PStatusWork *wk);
static void sum_restore(PStatusWork *wk);
static void sum_main(PStatusWork *wk);
static void sum_tabs(PStatusWork *wk);
static int sum_hit(PStatusWork *wk, const struct TpHitTable *rects);
static int sum_next(PStatusWork *wk, int last);

int P_STATUS_InitWork(PStatusWork *wk)
{{""")
    s = swap(s, "    P_STATUS_LoadPokemonState(wk);\n    if (wk->param->mode==2) {",
             "    P_STATUS_LoadPokemonState(wk);\n    sum_open(wk);\n    if (wk->param->mode==2) {")
    s = swap(s, "    P_STATUS_DeleteButtonActors(wk);\n    P_STATUS_ExitMessage(wk);",
             "    sum_close(wk);\n    P_STATUS_DeleteButtonActors(wk);\n    P_STATUS_ExitMessage(wk);")
    # Petting the Pokemon must not react to touches meant for the editor.
    call = "P_STA_SUB_Main(wk,wk->subWork);"
    s = swap(s, call, "if (wk->page!=CTR_SUM_PAGE && wk->dispPage!=CTR_SUM_PAGE) " + call, 2)
    s = swap(s, "                case 2: P_STA_RIBBON_Main(wk,wk->ribbonWork); break;",
             "                case 2: P_STA_RIBBON_Main(wk,wk->ribbonWork); break;\n"
             "                case CTR_SUM_PAGE: sum_main(wk); break;")
    s = swap(s, "        if (wk->page<lastPage && wk->isEgg==0) {\n            wk->page++;",
             "        if (sum_next(wk,lastPage)!=wk->page && wk->isEgg==0) {\n"
             "            wk->page=sum_next(wk,lastPage);")
    s = swap(s, "            wk->page--;",
             "            wk->page=wk->page==CTR_SUM_PAGE ? (wk->hasRibbon ? 2 : 1) : wk->page-1;")
    s = swap(s, "    wk->tpHit = TOUCHPANEL_HitTrg((const TouchHitTable *)&hitRects);",
             "    wk->tpHit = sum_hit(wk,&hitRects);")
    s = swap(s, "    case 7:\n        wk->retCode=1;", """    case 8:
        if (wk->page!=CTR_SUM_PAGE && wk->isEgg==0) {
            wk->page=CTR_SUM_PAGE;
            P_STATUS_RequestRefresh(wk);
            GFL_USE_PlaySeDefaultVolume(1637);
            wk->inputType=1;
        }
        break;
    case 7:
        wk->retCode=1;""")
    s = swap(s, "    case 2: P_STA_RIBBON_Deactivate(wk,wk->ribbonWork); break;",
             "    case 2: P_STA_RIBBON_Deactivate(wk,wk->ribbonWork); break;\n"
             "    case CTR_SUM_PAGE: sum_free(wk); break;")
    s = swap(s, "    case 2: P_STA_RIBBON_Init(wk,wk->ribbonWork); break;\n    case 3:",
             "    case 2: P_STA_RIBBON_Init(wk,wk->ribbonWork); break;\n"
             "    case CTR_SUM_PAGE: sum_setup(wk); break;\n    case 3:")
    # Give the sprites back before a new Pokemon replaces them.
    s = swap(s, "        if (wk->dispPos!=wk->pos) {\n            if (wk->dispPos!=255) P_STA_SUB_HideSprite",
             "        sum_restore(wk);\n"
             "        if (wk->dispPos!=wk->pos) {\n            if (wk->dispPos!=255) P_STA_SUB_HideSprite")
    s = swap(s, "        case 2: P_STA_RIBBON_Show(wk,wk->ribbonWork); break;",
             "        case 2: P_STA_RIBBON_Show(wk,wk->ribbonWork); break;\n"
             "        case CTR_SUM_PAGE: sum_show(wk); break;")
    s = swap(s, "        if (wk->prevButtonAnim==0) {", "        sum_tabs(wk);\n        if (wk->prevButtonAnim==0) {")
    s = swap(s, "    wk->isInputEnabled=enable;", "    wk->isInputEnabled=enable;\n    sum_tabs(wk);")
    return s + f'\n#include "{(HERE / "summary_page.inc").as_posix()}"\n'


def skill(s):
    s = swap(s, "    pp=P_STATUS_GetPokeParaSource(wk);\n    nature=", "    pp=ctr_sum_source(wk);\n    nature=")
    s = swap(s, "    pp=P_STATUS_GetPokeParaSource(wk);\n    maxHp=", "    pp=ctr_sum_source(wk);\n    maxHp=")
    anchor = "    P_STATUS_PrintMsgToWin(wk,work->win[STA_SKILL_WIN_ABILITY],116,5,one,15424);"
    s = swap(s, anchor, "    if (ctr_sum_skip_ability) return;\n" + anchor)
    first = "PStaSkillWork *P_STA_SKILL_Create(PStatusWork *wk)\n{"
    s = swap(s, first, "extern void *ctr_sum_source(PStatusWork *wk);\nstatic int ctr_sum_skip_ability;\n\n" + first)
    return s + f'\n#include "{(HERE / "summary_skill.inc").as_posix()}"\n'


def sub(s):
    return s + f'\n#include "{(HERE / "summary_sub.inc").as_posix()}"\n'


def info(s):
    return s + """
const void *ctr_sum_info_screen(PStaInfoWork *work)
{
    return (const unsigned char *)work->bgScrnData+12;
}
"""


def patch(path):
    if path.is_dir():
        cmake = path / "CMakeLists.txt"
        if CMAKE not in cmake.read_text():
            with cmake.open("a") as file:
                file.write(CMAKE)
        return
    source = path.read_text()
    if source.startswith(MARKER):
        return
    edit = dict(zip(UNITS, (status, skill, sub, info)))[path.name]
    path.write_text(MARKER + edit(source))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
