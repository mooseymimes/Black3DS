"""Extend a private copy of the Hard AI sources for Expert trainers."""
from pathlib import Path
from shutil import copyfile


def apply(ai_dir):
    here = Path(__file__).resolve().parent
    for target, rules in {
        "decide": [
            ("static int damaging_move_score(", '#include "expert_turn.inc"\n\nstatic int damaging_move_score('),
            ("    if (md->priority < 0) moves_first = 0;",
             """    if (md->priority < 0) moves_first = 0;
    if (ctr_difficulty >= 3 && !v->wild && danger && moves_first && ko_maybe &&
        expert_interrupted(v, md->priority, we_faster, 0, 0))
        moves_first = 0;"""),
            ("    g_ai_dbg[0] = v->can_switch", """    if (ctr_difficulty >= 3 && !v->wild && (!can_ko_now || !we_faster))
        expert_followup(v, foe_max, we_faster, out->score, &best, &best_slot);

    g_ai_dbg[0] = v->can_switch"""),
        ],
        "strategy": [
            ("/* the seen mon the player", '#include "expert_entry.inc"\n\n/* the seen mon the player'),
            ("        alive++;\n        pct = hit_pct", """        AiMon entering;
        if (ctr_difficulty >= 3 && !v->wild) {
            c = expert_entry(v, c, &entering);
            if (!c->hp) continue;
        }
        alive++;
        pct = hit_pct"""),
            ("    md = ai_move(mv);\n    if (IN(mv, s_reactive))", """    AiMon entering;
    const AiMon *incoming = pred >= 0 ? expert_entry(v, &h->seen[pred], &entering) : 0;
    md = ai_move(mv);
    if (IN(mv, s_reactive))"""),
            ("pct = hit_pct(v, s, &h->seen[pred], &v->foe_side, mv);",
             "pct = hit_pct(v, s, incoming, &v->foe_side, mv);"),
            ("    if (mv == MOVE_ENCORE) *cs = 0;",
             """    if (ctr_difficulty >= 3 && !v->wild && incoming && expert_blocked(v, incoming, mv))
        *cs = 0;
    else if (mv == MOVE_ENCORE) *cs = 0;"""),
            ("    *cs = pred >= 0 ? ai_switch_score(v, &v->party[sw->slot], &h->seen[pred], 0, 0) - AI_SW_COST : a / 2;",
             """    AiMon entering;
    const AiMon *incoming = pred >= 0 ? expert_entry(v, &h->seen[pred], &entering) : 0;
    *cs = incoming ? ai_switch_score(v, &v->party[sw->slot], incoming, 0, 0) - AI_SW_COST : a / 2;"""),
        ],
    }.items():
        path = ai_dir / (target + ".c")
        text = path.read_text()
        for old, new in rules:
            if text.count(old) != 1:
                raise ValueError(f"Unexpected {path.name} revision for Expert: {old!r}")
            text = text.replace(old, new)
        path.write_text(text)
    for name in ("expert_turn.inc", "expert_entry.inc"):
        copyfile(here / name, ai_dir / name)
