"""Hook only the generated battle units, after Eidos finishes its rewrites."""
from pathlib import Path
import sys


def hook(path):
    text = path.read_text()
    if "ctr_battle_reset" in text or "ctr_battle_choose" in text:
        return

    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(f"Missing or ambiguous battle hook: {old}")
        text = text.replace(old, new)

    if path.name == "btl_main.c":
        anchor = "      GFL_HEAP_CreateChildHeap(1, 0x12, 0x20000);"
        replace(anchor, "      { extern void ctr_battle_reset(void); ctr_battle_reset(); }\n" + anchor)
    elif path.name == "btl_client.c":
        anchor = "int BTL_CLIENT_StepAutoChooseActions(BtlClient *client, u32 *state)\n{"
        replace(anchor, """extern int ctr_battle_switching(BtlClient *);
extern int ctr_battle_choose(BtlClient *, const u8 *);
extern int ctr_battle_order(BtlClient *, u8 *, unsigned, struct BtlPokeParam *);
""" + anchor)
        anchor = "BTL_MAIN_GetCompetitor(client->main) && BTL_CLIENT_ChooseAiSwitchTarget("
        replace(anchor, anchor.replace(" && ", " && !ctr_battle_switching(client) && "))
        anchor = "            TR_AI_Start((struct ScriptVm *)client->recorder,moveAvailability,target);"
        replace(anchor, """            if (ctr_battle_choose(client, moveAvailability)) goto complete;
""" + anchor)
        anchor = "if (targetMon) BTL_CLIENT_SortMonsByMovePower(client,partyOrder,ableCount,targetMon);"
        replace(anchor, """if (targetMon && !ctr_battle_order(client,partyOrder,ableCount,targetMon))
                BTL_CLIENT_SortMonsByMovePower(client,partyOrder,ableCount,targetMon);""")
    else:
        raise ValueError(path)
    path.write_text(text)


if __name__ == "__main__":
    hook(Path(sys.argv[1]))
