/* Included by decide.c. Use the existing move legality, speed and damage
 * helpers. The engine caches damage rolls for the active pair this turn. */
extern unsigned ctr_difficulty;

/* A potential KO does not protect us from a faster KO. In particular a
 * fast attacker cannot simply ignore Mach Punch or ExtremeSpeed. */
static int expert_interrupted(const AiView *v, int priority, int faster, int turn_two, int prior)
{
    const AiMon *f = &v->foe;
    if (f->status == ST_SLEEP || f->status == ST_FREEZE) return 0;
    for (int i = 0; i < 4; ++i) {
        u16 mv = f->moves[i], lo, hi;
        if (!usable(f, i) || !ai_is_damaging(mv)) continue;
        int p = ai_move(mv)->priority;
        if (p < priority || (p == priority && faster)) continue;
        if (mv == MOVE_FAKE_OUT && (turn_two || !(f->vflags & V_FIRST_TURN))) continue;
        if (ai_acc_pct(v, f, &v->self, mv) < 80) continue;
        ai_damage_range(v, f, &v->self, &v->self_side, mv, 0, &lo, &hi);
        if (hi + prior >= v->self.hp) return 1;
    }
    return 0;
}

/* Estimate HP going into turn two after the opening hit and common heals.
 * Ignore residual chip on the opponent so a planned finish errs low. */
static int expert_hp(const AiView *v, int damage)
{
    const AiMon *f = &v->foe;
    int left = f->hp - damage;
    if (left <= 0 || (f->vflags & V_HEAL_BLOCK)) return left;
    if (left * 2 <= f->maxhp && v->self.ability != ABILITY_UNNERVE) {
        if (f->item == ITEM_SITRUS_BERRY) left += f->maxhp / 4;
        if (f->item == ITEM_ORAN_BERRY) left += 10;
    }
    if (f->item == ITEM_LEFTOVERS ||
        (f->item == ITEM_BLACK_SLUDGE && has_type(f, TYPE_POISON))) left += f->maxhp / 16;
    return left > f->maxhp ? f->maxhp : left;
}

/* Singles. When two hits from the foe could end the fight, look for a
 * flinch or speed change that lets us land a second attack first. Only
 * evaluate pairs from our four moves. No future action gets committed. */
static void expert_followup(const AiView *v, int foe_max, int faster, s16 score[4],
                            int *best, int *best_slot)
{
    const AiMon *s = &v->self, *f = &v->foe;
    if (foe_max * 2 < s->hp || (f->vflags & V_SUBSTITUTE) ||
        s->ability == ABILITY_SHEER_FORCE || s->item == ITEM_CHOICE_BAND ||
        s->item == ITEM_CHOICE_SCARF || s->item == ITEM_CHOICE_SPECS ||
        (s->vflags & (V_CHOICE_LOCKED | V_ENCORE))) return;

    for (int i = 0; i < 4; ++i) {
        u16 mv = s->moves[i], lo, hi;
        if (score[i] <= NEVER / 2) continue;
        int flinch = mv == MOVE_FAKE_OUT;
        int boost = mv == MOVE_FLAME_CHARGE;
        if (!flinch && !boost && mv != MOVE_ICY_WIND && mv != MOVE_LOW_SWEEP &&
            mv != MOVE_BULLDOZE && mv != MOVE_ELECTROWEB && mv != MOVE_ROCK_TOMB) continue;
        AiMon me = *s, foe = *f;
        if (flinch) {
            if (!(s->vflags & V_FIRST_TURN) || f->ability == ABILITY_INNER_FOCUS ||
                f->ability == ABILITY_SHIELD_DUST) continue;
            if (f->ability == ABILITY_STEADFAST && foe.stage[STAGE_SPE] < 6)
                ++foe.stage[STAGE_SPE];
        } else {
            if (foe_max >= s->hp || faster) continue;
            if (boost) {
                if (s->ability == ABILITY_CONTRARY || me.stage[STAGE_SPE] == 6) continue;
                ++me.stage[STAGE_SPE];
            } else {
                if (v->foe_side.mist || foe.stage[STAGE_SPE] == -6 ||
                    f->ability == ABILITY_CLEAR_BODY || f->ability == ABILITY_WHITE_SMOKE ||
                    f->ability == ABILITY_SHIELD_DUST || f->ability == ABILITY_DEFIANT ||
                    f->ability == ABILITY_CONTRARY) continue;
                --foe.stage[STAGE_SPE];
            }
        }
        if (f->ability == ABILITY_SPEED_BOOST && foe.stage[STAGE_SPE] < 6)
            ++foe.stage[STAGE_SPE];
        int first = outspeeds(v, &me, &v->self_side, &foe, &v->foe_side);
        if (!flinch && !first) continue;
        ai_damage_range(v, s, f, &v->foe_side, mv, 0, &lo, &hi);
        int left = expert_hp(v, lo);
        if (!lo || left <= 0) continue;
        for (int j = 0; j < 4; ++j) {
            u16 next = s->moves[j];
            if (score[j] <= NEVER / 2 || !ai_is_damaging(next) ||
                (i == j && (s->pp[i] < 2 || (s->vflags & V_TORMENT))) ||
                next == MOVE_FAKE_OUT || next == MOVE_SUCKER_PUNCH || next == MOVE_FOCUS_PUNCH ||
                next == MOVE_SELFDESTRUCT || next == MOVE_EXPLOSION || next == MOVE_FINAL_GAMBIT ||
                IN(next, s_twoturn)) continue;
            int priority = ai_move(next)->priority;
            if (priority < 0 || (!priority && !first)) continue;
            int accuracy = ai_acc_pct(v, s, f, mv) * ai_acc_pct(v, s, f, next) / 100;
            if (accuracy < 80) continue;
            ai_damage_range(v, s, f, &v->foe_side, next, 0, &lo, &hi);
            if (lo < left) continue;
            /* A priority attack can still pick us off before the follow-up. */
            if (expert_interrupted(v, priority, first, 1, flinch ? 0 : foe_max)) continue;
            int value = (flinch ? 152 : 116) * accuracy / 100;
            if (value > score[i]) score[i] = (s16)value;
            if (score[i] > *best) { *best = score[i]; *best_slot = i; }
        }
    }
}
