"""Keep Black's own Options and title UI. No desktop session or add-on menus."""
from pathlib import Path
import sys
src = Path(sys.argv[1])
ov = Path(sys.argv[2]) if len(sys.argv) > 2 else src / "stubs/ov"

def transform(path, pairs):
    s = path.read_text()
    for before, after in pairs:
        if before not in s:
            raise ValueError(f"Missing {before} in {path}")
        s = s.replace(before, after)
    path.write_text(s)

transform(src / "demo/eidos_boot.c", [
    ("bw_port_session_leave();", "/* the offline build cannot join a session */"),
    ("(void)avatar_field_register();", "/* no remote avatars */"),
])
transform(src / "sdk/field_fade.c", [
    ("eidos_settings_get(OPT_TRANSITIONS)", "0 /* original transition timing */"),
])
transform(src / "sdk/mod_title.c", [
    ("return bw_hook_enabled(BW_HOOK_TITLE_SETTINGS);", "return 0;"),
    ('return bw_hook_enabled("ingame_settings");', "return 0;"),
])

for path in ov.glob("patch_ov088_STARTMENU_*.c"):
    text = path.read_text()
    text = text.replace("bw_mod_title_settings_on()", "0")
    text = text.replace("bw_mod_title_in_settings()", "0")
    if path.name.endswith("_MenuExit.c"):
        a = text.index("    case BW_TITLE_SEL_SETTINGS:")
        b = text.index("    default:", a)
        text = text[:a] + text[b:]
    path.write_text(text)
transform(ov / "patch_ov010_event_shortcut_menu.c", [
    ("&& bw_ingame_settings_on()", "&& 0 /* DS options */"),
])
path = ov / "patch_ov068_option_menu.c"
text = path.read_text()
for fn, body in [
    ("UpdateList", "    (void)buttons;\n    game_update_list(list, input, helpText, screen);"),
    ("DrawList", "    game_draw_list(list, highlight);"),
    ("ExitList", "    MI_CpuFill8(list, 0, sizeof(OptionMenuList));"),
]:
    a = text.index("\n{", text.rindex("\nvoid OPTION_MENU_" + fn + "(")) + 2
    b = text.index("\n}", a)
    text = text[:a] + "\n" + body + text[b:]
path.write_text(text)
