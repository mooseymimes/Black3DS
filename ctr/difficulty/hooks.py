"""Hook only the generated battle units, after Eidos finishes its rewrites."""
from pathlib import Path
import sys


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
