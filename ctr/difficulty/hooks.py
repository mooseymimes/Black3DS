"""Hook only the generated battle units, after Eidos finishes its rewrites."""
from pathlib import Path
import sys


# Local-only variant of the 0x2a EXP message. Its two arguments carry
# recipient count and combined EXP instead of a single battle ID and EXP.
EXP_SUMMARY = "0x802a"


def hook(path):
    text = path.read_text()
    if any(s in text for s in ("ctr_battle_reset", "ctr_battle_choose", "ctr_ai_reveal")):
        return

    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(f"Missing or ambiguous battle hook: {old}")
        text = text.replace(old, new)

    if path.name == "btl_main.c":
        anchor = "      GFL_HEAP_CreateChildHeap(1, 0x12, 0x20000);"
        replace(anchor, "      { extern void ctr_battle_reset(void); ctr_battle_reset(); }\n" + anchor)
        anchor = "        BTL_SERVER_Delete(main->server);"
        replace(anchor, "        { extern void ctr_ai_finish(void); ctr_ai_finish(); }\n" + anchor)
    elif path.name == "btl_server_flow.c":
        # Observe the execution record and announced effects. Never read the
        # player's action buffer or the slot picked for a failed move.
        for anchor, mon, event, value in (
            ("BTL_WAZAREC_Add(&flow->wazaRec, id2, flow->turnCount, BTL_POKEPARAM_GetPokeId(pokeParam));",
             "pokeParam", 0, "id2"),
            ("BTL_SERVER_CMD_Push(flow->cmdQueue, 0x57, BTL_POKEPARAM_GetPokeId(poke));",
             "poke", 1, "BTL_POKEPARAM_GetValue(poke, 0x11)"),
            ("BTL_SERVER_CMD_Push(flow->cmdQueue, 0x42, BTL_POKEPARAM_GetPokeId(poke));",
             "poke", 2, "BTL_POKEPARAM_GetItem(poke)"),
            ("BTL_SERVER_CMD_FillReserved(flow->cmdQueue, pos, 0x42, BTL_POKEPARAM_GetPokeId(pokeParam));",
             "pokeParam", 2, "(u16)t"),
        ):
            replace(anchor, anchor + f"""
        {{ extern void ctr_ai_reveal(unsigned, unsigned, unsigned);
          ctr_ai_reveal(BTL_POKEPARAM_GetPokeId({mon}), {event}, {value}); }}""")

        # Substitute only the distribution step. Keep the native per-member
        # level curve, ownership, Lucky Egg, powers, EVs and level-up sequence.
        start = "    MI_CpuFill8(expTable + i, j, 12);"
        end = "  for (j = 0; j < n; j++)\n  {\n    if (expTable[j].exp != 0)"
        replace(start, start + """
  extern int ctr_team_exp_enabled(void);
  u32 benchMask = 0;
  if (ctr_team_exp_enabled() && BTL_MAIN_GetCompetitor(flow->mainModule) <= 1) {
    for (j = 0; j < n; ++j) {
      t = BTL_SLOT_GetPokeParam(party, (u8)j);
      if (!BTL_POKEPARAM_IsAbleToBattle(t)) continue;
      id = BTL_POKEPARAM_GetPokeId(t);
      for (q = 0; q < BTL_POKEPARAM_GetFoughtCount(defeatedPoke); ++q)
        if (id == BTL_POKEPARAM_GetFoughtPokeId(defeatedPoke, q)) break;
      if (q == BTL_POKEPARAM_GetFoughtCount(defeatedPoke)) benchMask |= 1u << j;
      expTable[j].exp = scale;
    }
  } else {""")
        replace(end, "  }\n" + end)
        anchor = "      expTable[j].exp = BTL_SERVER_FLOW_CalcLevelScaledExp(t, expTable[j].exp, lvl, lvl2);"
        replace(anchor, anchor + """
      if ((benchMask & (1u << j)) && expTable[j].exp > 1) expTable[j].exp /= 2;""")

        # Group only ordinary announcements for one defeated opponent.
        # Leave every bonus message, EV/EXP command and level-up path intact.
        anchor = "    const struct Entry_p11 *entry;\n    u32 remaining;"
        replace(anchor, anchor + """
    extern int ctr_team_exp_enabled(void);
    extern int ctr_qol_fast_exp(void);
    u32 ctrCount = 0, ctrTotal = 0;
    if (ctr_team_exp_enabled() && ctr_qol_fast_exp() && BTL_MAIN_GetCompetitor(flow->mainModule) <= 1) {
        for (i = 0; i < 6; ++i) {
            entry = &expTable[i];
            if (!entry->value || entry->flag) continue;
            a = BTL_SLOT_GetPoke(party, (u8)i);
            if (BTL_POKEPARAM_GetValue(a, 15) >= 100) continue;
            ++ctrCount;
            ctrTotal += entry->value;
        }
    }""")
        anchor = "        BTL_SERVER_CMD_PushVariable(flow->cmdQueue, 0x5a, (u16)cmd, k, value, 0xffff0000);"
        replace(anchor, """        if (entry->flag || ctrCount < 2) {
    """ + anchor + f"""
        }} else if (ctrTotal) {{
            BTL_SERVER_CMD_PushVariable(flow->cmdQueue, 0x5a, {EXP_SUMMARY}, (int)ctrCount, ctrTotal, 0xffff0000);
            ctrTotal = 0;
        }}""")
    elif path.name == "btl_client.c":
        anchor = "        BTLV_CORE_PrintSideMessage(client->view, args[0], (u32 *)(args + 1));"
        replace(anchor, f"""        if (args[0] == {EXP_SUMMARY}) {{
            extern void ctr_exp_summary(struct BtlvCore *, u32, u32);
            ctr_exp_summary(client->view, args[1], args[2]);
        }} else
    """ + anchor)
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
