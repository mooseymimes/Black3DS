/* Included by decide.c. These are private, deterministic projections: do not
 * call the server simulator, consume battle RNG, or edit a party/history.
 * The AI runs serially. Keep large views off the ARM11 battle thread stack.
 * Hard looks two turns ahead against a likely reply. Expert looks three
 * turns ahead and scores two replies per move, weighting the worse line.
 * Even with five switches this visits at most 18 + 144 + 1152 states. */
static AiView future[4];

static int bound(int x, int min, int max)
{
    return x < min ? min : x > max ? max : x;
}

static void gain(AiMon *m, int hp)
{
    if (m->hp && (hp < 0 || !(m->vflags & V_HEAL_BLOCK)))
        m->hp = (u16)bound(m->hp + hp, 0, m->maxhp);
}

static void consume(AiMon *m)
{
    m->item = 0;
    if (m->ability == ABILITY_UNBURDEN) m->vflags |= V_UNBURDEN;
}

static void berry(const AiView *v, AiMon *m, const AiMon *foe)
{
    if (v->magic_room || m->ability == ABILITY_KLUTZ) return;
    if (!m->hp || m->hp * 2 > m->maxhp || foe->ability == ABILITY_UNNERVE ||
        (m->vflags & (V_EMBARGO | V_HEAL_BLOCK))) return;
    if (m->item != ITEM_SITRUS_BERRY && m->item != ITEM_ORAN_BERRY) return;
    gain(m, m->item == ITEM_ORAN_BERRY ? 10 : m->maxhp / 4);
    consume(m);
}

static int guard(u16 move)
{
    return move == MOVE_PROTECT || move == MOVE_DETECT;
}

static int priority(const AiMon *m, u16 move)
{
    const AiMoveData *md = ai_move(move);
    return move ? md->priority + (md->category == CAT_STATUS && m->ability == ABILITY_PRANKSTER) : -10;
}

static int available(const AiMon *m, int i)
{
    u16 mv = m->moves[i];
    if (m->vflags & V_CHARGING) return mv && m->last_move == mv && !IN(mv, s_recharge);
    if (!usable(m, i) || (mv == MOVE_FAKE_OUT && !(m->vflags & V_FIRST_TURN))) return 0;
    if (guard(mv) && m->vflags & V_PROTECTED) return 0;
    if (mv == MOVE_SNORE || mv == MOVE_SLEEP_TALK) return m->status == ST_SLEEP;
    if (m->status == ST_SLEEP || m->status == ST_FREEZE) return 0;
    return 1;
}

/* Rank known or estimated replies once for a state, before seeing our choice. */
static int replies(const AiView *v, int slots[2])
{
    int first = -1, second = -1;
    const AiMon *m = &v->foe, *def = &v->self;
    slots[0] = slots[1] = -1;
    for (int i = 0; i < 4; ++i) {
        if (!available(m, i)) continue;
        u16 mv = m->moves[i];
        int score = 0;
        if (is_damaging(mv)) {
            int hit = exp_damage(v, m, def, &v->self_side, mv, 0, 0);
            score = hit * 100 / def->hp;
            if (hit >= def->hp) score += 50 + priority(m, mv) * 15;
            if (mv == MOVE_FAKE_OUT && hit && def->ability != ABILITY_INNER_FOCUS) score += 65;
        } else if (inflicts_status(mv) && !def->status) score = IN(mv, s_sleep) ? 68 : 38;
        else if (IN(mv, s_recover) && m->hp * 2 < m->maxhp) score = 58;
        else if (ai_move(mv)->stats[0]) score = 34;
        else if (guard(mv) && ai_plan_residual(v, def, 1) > 0) score = 40;
        if (score > first) {
            second = first; slots[1] = slots[0];
            first = score; slots[0] = i;
        } else if (score > second) {
            second = score; slots[1] = i;
        }
    }
    return ctr_difficulty >= 3 && second > 0 ? 2 : 1;
}

static void boost(AiMon *m, int st, int amount)
{
    if (m->ability == ABILITY_CONTRARY) amount = -amount;
    if (m->ability == ABILITY_SIMPLE) amount *= 2;
    m->stage[st] = (s8)bound(m->stage[st] + amount, -6, 6);
}

/* Apply an action after priority/speed order is fixed. Handle reliable effects
 * and expected damage. Rare effects and unsupported status moves retain their
 * immediate planner score, but confer no speculative benefit in later turns. */
static int act(AiView *v, AiMon *m, AiMon *f, int slot, u16 reply, int first)
{
    AiSide *own = m == &v->self ? &v->self_side : &v->foe_side;
    AiSide *other = m == &v->self ? &v->foe_side : &v->self_side;
    if (slot < 0 || !m->hp || !f->hp || !available(m, slot)) return 0;
    u16 mv = m->moves[slot];
    const AiMoveData *md = ai_move(mv);
    m->last_move = mv;
    int has_item = !v->magic_room && !(m->vflags & V_EMBARGO) && m->ability != ABILITY_KLUTZ;
    if (!(m->vflags & V_CHARGING)) {
        if (m->pp[slot]) --m->pp[slot];
        if (has_item && (m->item == ITEM_CHOICE_BAND || m->item == ITEM_CHOICE_SCARF || m->item == ITEM_CHOICE_SPECS)) {
            m->locked_move = mv;
            m->vflags |= V_CHOICE_LOCKED;
        }
        if (IN(mv, s_twoturn) && !(mv == MOVE_SOLARBEAM && v->weather == WEATHER_SUN)) {
            if (!has_item || m->item != ITEM_POWER_HERB) { m->vflags |= V_CHARGING; return 0; }
            consume(m);
        }
    }
    m->vflags &= ~V_CHARGING;
    if (guard(mv)) { m->vflags |= V_PROTECTED; return 0; }
    int damaging = is_damaging(mv);
    int targets_foe = damaging || md->target == 0 || md->target == 3 || md->target == 4 || md->target == 5;
    if (targets_foe && f->vflags & V_PROTECTED) return 0;
    if (damaging) {
        if ((mv == MOVE_SUCKER_PUNCH && (!first || !reply || !is_damaging(reply))) ||
            (mv == MOVE_DREAM_EATER && f->status != ST_SLEEP)) return 0;
        int hit = exp_damage(v, m, f, other, mv, 0, 0);
        if (!hit) {
            if (f->ability == ABILITY_FLASH_FIRE && ai_move_type(v, m, mv) == TYPE_FIRE) f->vflags |= V_FLASH_FIRE;
            return 0;
        }
        if (ai_uses_gem(v, m, mv)) consume(m);
        if (f->vflags & V_SUBSTITUTE) { f->vflags &= ~V_SUBSTITUTE; return 0; }
        gain(f, -hit);
        if (IN(mv, s_drain)) gain(m, hit / 2);
        if (m->ability != ABILITY_MAGIC_GUARD) {
            if (md->recoil < 0 && m->ability != ABILITY_ROCK_HEAD) gain(m, hit * md->recoil / 100);
            if (has_item && m->item == ITEM_LIFE_ORB) gain(m, -m->maxhp / 10);
        }
        if (IN(mv, s_recharge)) m->vflags |= V_CHARGING;
        if (mv == MOVE_EXPLOSION || mv == MOVE_SELFDESTRUCT || mv == MOVE_FINAL_GAMBIT) m->hp = 0;
        berry(v, f, m);
        berry(v, m, f);
        if (mv == MOVE_FAKE_OUT && first && f->ability != ABILITY_INNER_FOCUS && f->ability != ABILITY_SHIELD_DUST) {
            if (f->ability == ABILITY_STEADFAST) boost(f, STAGE_SPE, 1);
            return 1;
        }
        if (md->stat_chance != 100 || m->ability == ABILITY_SHEER_FORCE) return 0;
    } else if (targets_foe && ((f->vflags & V_SUBSTITUTE) || ai_acc_pct(v, m, f, mv) < 70)) return 0;
    else if (IN(mv, s_recover)) gain(m, m->maxhp / 2);
    else if (mv == MOVE_REFLECT) own->reflect = 1;
    else if (mv == MOVE_LIGHT_SCREEN) own->light_screen = 1;
    else if (mv == MOVE_TAILWIND) own->tailwind = 1;
    else if (mv == MOVE_TRICK_ROOM) v->trick_room ^= 1;
    else if (mv == MOVE_RAIN_DANCE) v->weather = WEATHER_RAIN;
    else if (mv == MOVE_SUNNY_DAY) v->weather = WEATHER_SUN;
    else if (mv == MOVE_SANDSTORM) v->weather = WEATHER_SAND;
    else if (mv == MOVE_HAIL) v->weather = WEATHER_HAIL;
    else if (mv == MOVE_TAUNT) f->vflags |= V_TAUNT;
    else if (inflicts_status(mv) && !f->status && !other->safeguard) {
        if (IN(mv, s_para) && f->ability != ABILITY_LIMBER &&
            !(mv == MOVE_THUNDER_WAVE && (has_type(f, TYPE_GROUND) || ai_is_immune(v, m, f, mv))))
            f->status = ST_PARALYSIS;
        if (mv == MOVE_WILL_O_WISP && !has_type(f, TYPE_FIRE) && f->ability != ABILITY_WATER_VEIL)
            f->status = ST_BURN;
        if ((mv == MOVE_TOXIC || mv == MOVE_POISONPOWDER || mv == MOVE_POISON_GAS) &&
            !has_type(f, TYPE_STEEL) && !has_type(f, TYPE_POISON) && f->ability != ABILITY_IMMUNITY)
            f->status = mv == MOVE_TOXIC ? ST_TOXIC : ST_POISON;
        if (IN(mv, s_sleep) && mv != MOVE_YAWN && f->ability != ABILITY_INSOMNIA &&
            f->ability != ABILITY_VITAL_SPIRIT) f->status = ST_SLEEP;
    }
    for (int k = 0; k < 3; ++k) {
        int st = md->stats[k] - 1, delta = md->stages[k];
        if (st < 0 || st >= STAGE_COUNT || !delta) continue;
        if (!targets_foe || IN(mv, s_selfdrop) || (damaging && delta > 0)) boost(m, st, delta);
        else if (!other->mist && f->ability != ABILITY_CLEAR_BODY && f->ability != ABILITY_WHITE_SMOKE &&
                 !(damaging && f->ability == ABILITY_SHIELD_DUST)) boost(f, st, delta);
    }
    return 0;
}

static void finish_turn(AiView *v, AiMon *m, const AiMon *before)
{
    gain(m, -ai_plan_residual(v, m, 1));
    if (m->status == ST_TOXIC && m->status_turns < 15) ++m->status_turns;
    if (m->ability == ABILITY_SPEED_BOOST) boost(m, STAGE_SPE, 1);
    if (before->status == ST_SLEEP || before->status == ST_FREEZE) m->status = ST_NONE;
    if (before->vflags & V_CHARGING) m->vflags &= ~V_CHARGING;
    m->vflags &= ~V_FIRST_TURN;
    if (m->turns_out < 255) ++m->turns_out;
}

static void step(AiView *w, const AiView *v, int a, int b)
{
    *w = *v;
    AiMon *s = &w->self, *f = &w->foe;
    s->active = f->active = 0;
    s->vflags &= ~V_PROTECTED;
    f->vflags &= ~V_PROTECTED;
    u16 x = a < 0 ? 0 : s->moves[a], y = b < 0 ? 0 : f->moves[b];
    int speed = priority(s, x) - priority(f, y);
    if (speed > 0 || (!speed && outspeeds(w, s, &w->self_side, f, &w->foe_side))) {
        if (!act(w, s, f, a, y, 1)) act(w, f, s, b, x, 0);
    } else {
        if (!act(w, f, s, b, x, 1)) act(w, s, f, a, y, 0);
    }
    finish_turn(w, s, &v->self);
    finish_turn(w, f, &v->foe);
}

/* Maximize the next move independently at each child. Reward quick KOs and
 * retaining HP. Do not assume an unknown replacement after either side falls. */
static int line(const AiView *v, int slot, const int reply[2], int count, int depth)
{
    int value[2];
    for (int r = 0; r < count; ++r) {
        AiView *w = &future[depth];
        step(w, v, slot, reply[r]);
        int points = ((int)v->foe.hp - w->foe.hp) * 100 / v->foe.maxhp
                   - ((int)v->self.hp - w->self.hp) * 100 / v->self.maxhp;
        if (!w->foe.hp) points += 115 + depth * 14;
        if (!w->self.hp) points -= 115 + depth * 14;
        if (w->self.hp && w->foe.hp && depth > 1) {
            int next[2], n = replies(w, next), best = NEVER;
            for (int i = 0; i < 4; ++i) {
                if (!available(&w->self, i)) continue;
                int score = line(w, i, next, n, depth - 1);
                if (score > best) best = score;
            }
            if (best == NEVER) best = line(w, -1, next, n, depth - 1);
            points += best;
        }
        value[r] = points;
    }
    if (count == 1) return value[0];
    int worst = value[0] < value[1] ? value[0] : value[1];
    return (2 * worst + value[0] + value[1]) / 4;
}

static void enter(const AiView *v, AiMon *m)
{
    const AiSide *side = &v->self_side;
    m->active = m->turns_out = 0;
    m->vflags = V_FIRST_TURN;
    for (int i = 0; i < STAGE_COUNT; ++i) m->stage[i] = 0;
    if (m->ability == ABILITY_MAGIC_GUARD) return;
    if (side->stealth_rock) gain(m, -bound(m->maxhp * ai_type_mult16(TYPE_ROCK, m) / 128, 1, m->maxhp));
    if (side->spikes && (v->gravity || m->item == ITEM_IRON_BALL ||
        (m->ability != ABILITY_LEVITATE && !has_type(m, TYPE_FLYING) && m->item != ITEM_AIR_BALLOON)))
        gain(m, -bound(m->maxhp / (side->spikes == 1 ? 8 : side->spikes == 2 ? 6 : 4), 1, m->maxhp));
}

/* Is this a reliable finisher after a free entry? Do not look at any
 * unrevealed reserve. Reset old field boosts on both prospective entrants. */
static int finisher(const AiView *v, const AiMon *member, const AiMon *foe)
{
    AiMon m = *member;
    enter(v, &m);
    if (!m.hp) return 0;
    int faster = outspeeds(v, &m, &v->self_side, foe, &v->foe_side);
    int incoming = 0, p = 0;
    for (int i = 0; i < 4; ++i) {
        if (!available(foe, i)) continue;
        u16 lo, hi, mv = foe->moves[i];
        ai_damage_range(v, foe, &m, &v->self_side, mv, 0, &lo, &hi);
        if (hi > incoming) incoming = hi;
        if (hi >= m.hp && priority(foe, mv) > p) p = priority(foe, mv);
    }
    for (int i = 0; i < 4; ++i) {
        if (!available(&m, i)) continue;
        u16 lo, hi, mv = m.moves[i];
        if (!is_damaging(mv) || IN(mv, s_twoturn) || ai_acc_pct(v, &m, foe, mv) < 90) continue;
        if (m.hp <= incoming && priority(&m, mv) < p + !faster) continue;
        ai_damage_range(v, &m, foe, &v->foe_side, mv, 0, &lo, &hi);
        if (lo >= foe->hp) return 1;
    }
    return 0;
}

static int reserve_value(const AiView *v, const AiMon *m)
{
    if (ctr_difficulty < 3 || !v->habits || v->foe_remaining <= 1) return 0;
    int wins = 0;
    for (int i = 0; i < v->habits->seen_n; ++i) {
        AiMon f = v->habits->seen[i];
        if (!up(&f) || f.poke_id == v->foe.poke_id) continue;
        f.vflags = V_FIRST_TURN;
        f.turns_out = f.active = 0;
        for (int j = 0; j < STAGE_COUNT; ++j) f.stage[j] = 0;
        wins += finisher(v, m, &f);
    }
    return wins * 24 + (wins >= v->foe_remaining - 1 ? 42 : 0);
}

static int may_switch(const AiView *v)
{
    return v->can_switch && !(v->self.vflags & V_TRAPPED) && !v->recent_switch;
}

static int replacement_value(const AiView *v, const AiMon *c)
{
    if (!up(&v->foe)) return 0;
    AiMon candidate = *c;
    enter(v, &candidate);
    if (!candidate.hp) return -400;
    int worth = reserve_value(v, c);
    if (finisher(v, c, &v->foe)) return 40 + worth / 2;
    return -worth / 2;
}

static void tactical_singles(const AiView *v, AiDecision *out)
{
    if (!up(&v->self) || !up(&v->foe)) return;
    /* A choice to pass boosts changes our active slot mid-turn, beyond the
     * scope of this duel. Keep the party-aware estimate from plan.c. Likewise
     * retain a mixed switch when a known baiter targets our replacement. */
    if (out->kind == AI_ACT_MOVE && v->self.moves[out->move_slot] == MOVE_BATON_PASS &&
        out->score[out->move_slot] > 0) return;
    if (g_ai_mix.p_bait && !g_ai_mix.gated && g_ai_mix.sw_slot >= 0) return;
    int depth = ctr_difficulty >= 3 ? 3 : 2;
    int reply[2], nr = replies(v, reply), pick = -1, score = NEVER;
    int keep = may_switch(v) ? reserve_value(v, &v->self) : 0;
    int weight = (100 - g_ai_mix.p_switch) / (depth == 3 ? 2 : 3);
    int best_line = NEVER;
    for (int i = 0; i < 4; ++i) {
        if (out->score[i] <= NEVER / 2 || !available(&v->self, i)) continue;
        int eval = line(v, i, reply, nr, depth);
        if (eval > best_line) best_line = eval;
        /* Retain the mixed choice on close lines, including reads on player switches. */
        int now = g_ai_mix.ev[i] + (i == out->move_slot ? 6 : 0) + eval * weight / 100;
        if (eval < -90) now -= keep;
        if (now > score) { score = now; pick = i; }
    }
    int sw = -1, sw_score = NEVER;
    if (may_switch(v)) {
        int revenge = -1;
        if (keep && best_line < -90) {
            for (int i = 0; i < v->party_count; ++i)
                if (i != v->self_slot && up(&v->party[i]) && finisher(v, &v->party[i], &v->foe)) {
                    revenge = i;
                    break;
                }
        }
        for (int i = 0; i < v->party_count; ++i) {
            const AiMon *c = &v->party[i];
            if (i == v->self_slot || !up(c)) continue;
            AiView *w = &future[0];
            *w = *v;
            w->self = *c;
            enter(v, &w->self);
            if (!w->self.hp) continue;
            int taken, matchup = ai_switch_score(v, c, &v->foe, 0, &taken);
            int risk = taken * c->maxhp / c->hp;
            int cv = reserve_value(v, c);
            /* Only spend a weakened teammate when another can take the free
             * entry and our lead would otherwise be lost before its matchup. */
            int sacrifice = revenge >= 0 && i != revenge && cv == 0 && keep >= 42 &&
                            c->hp * 3 <= c->maxhp && risk >= 100;
            if (risk > 65 && !sacrifice) continue;
            int eval = line(w, -1, reply, nr, depth);
            int now = matchup - AI_SW_COST + eval * weight / 100 - cv * risk / 100;
            if (sacrifice && eval < -90) now = -20;
            if (now > sw_score) { sw_score = now; sw = i; }
        }
    }
    if (sw >= 0 && sw_score > score) {
        out->kind = AI_ACT_SWITCH;
        out->switch_slot = (u8)sw;
        out->switch_score = (s16)sw_score;
    } else if (pick >= 0) {
        out->kind = AI_ACT_MOVE;
        out->move_slot = (u8)pick;
    }
}

/* Doubles. Each lead move is compared with every useful partner move and
 * target. The partner receives a suggestion, subject to its real legal mask. */
static AiView *partner_view(const AiView *v)
{
    AiView *w = &future[0];
    *w = *v;
    w->self = v->ally; w->ally = v->self;
    w->self_pos = v->ally_pos; w->ally_pos = v->self_pos;
    w->plan = (AiPlan){0};
    for (int i = 0; i < w->party_count; ++i)
        if (w->party[i].poke_id == w->self.poke_id) w->self_slot = (u8)i;
    return w;
}

void ai_partner_plan(const AiView *v, AiPlan *plan)
{
    if (!up(&v->ally) || !plan->valid || plan->kind != AI_ACT_MOVE) return;
    AiView *w = partner_view(v);
    Tgt t[2];
    int n = targets(w, t);
    plan_hits(w, plan, t, n);
}

typedef struct {
    AiPlan plan;
    int value, fire;
    u8 slot;
} PairRow;

static int make_rows(const AiView *v, const AiDecision *out, const AiMixDbl *mix, PairRow *rows)
{
    Tgt t[2];
    int n = targets(v, t);
    int threat = hit_pct(v, &v->foe, &v->self, &v->self_side) + hit_pct(v, &v->foe2, &v->self, &v->self_side);
    for (int i = 0; i < mix->n; ++i) {
        PairRow *row = &rows[i];
        int slot = mix->slot[i];
        u16 move = v->self.moves[slot];
        u8 pos = mix->aim[i] == AIM_FOE ? v->foe_pos : mix->aim[i] == AIM_FOE2 ? v->foe2_pos :
                 out->slot_target[slot];
        row->slot = (u8)slot;
        row->plan = (AiPlan){.move=move, .target_pos=pos, .valid=1, .poke_id=v->self.poke_id};
        plan_hits(v, &row->plan, t, n);
        row->value = mix->ev[i];
        row->fire = ai_move(move)->target == 4 && is_damaging(move) ? friendly_fire(v, move, 75) : 0;
        /* If either ally can reliably take out the same foe before it acts,
         * both are protected. Don't prefer a weaker pairing merely because
         * one attacker got the personal survival bonus. */
        if (!v->plan.valid && up(&v->ally) && threat * v->self.maxhp >= 100 * v->self.hp)
            for (int k = 0; k < n; ++k) {
                if (t[k].pos >= 4 || !(row->plan.ko_sure & (1 << t[k].pos))) continue;
                int prior = priority(&v->self, move);
                int faster = outspeeds(v, &v->self, &v->self_side, t[k].m, &v->foe_side);
                if (prior > 0 || (!prior && faster))
                    row->value -= (100 - mix->p[foe_index(v, &t[k])]) / 2;
            }
    }
    return mix->n;
}

static int joint_value(const PairRow *a, const PairRow *b, const Tgt *t, int n)
{
    const AiPlan *x = &a->plan, *y = &b->plan;
    int score = a->value + b->value;
    if (guard(y->move)) score += a->fire;
    else if (a->fire > 0) score -= a->fire;
    if (guard(x->move)) score += b->fire;
    else if (b->fire > 0) score -= b->fire;
    if (x->target_pos == y->target_pos && inflicts_status(x->move) && inflicts_status(y->move))
        score -= 120;
    if (x->move == y->move && !is_damaging(x->move) && ai_move(x->move)->target >= 10) score -= 100;
    if (x->move == MOVE_HELPING_HAND) score -= a->value;
    if (y->move == MOVE_HELPING_HAND) score -= b->value;
    for (int i = 0; i < n; ++i) {
        int p = t[i].pos, hp = t[i].m->hp;
        if (p >= 4) continue;
        int one = x->dmg[p], two = y->dmg[p];
        if (x->move == MOVE_HELPING_HAND) { score += two * 50 / hp; two += two / 2; }
        if (y->move == MOVE_HELPING_HAND) { score += one * 50 / hp; one += one / 2; }
        if (one + two >= hp) {
            /* Single-actor KOs already include their individual bonus and
             * the target's switch probability. Only credit new joint KOs. */
            if (x->dmg[p] < hp && y->dmg[p] < hp)
                score += 35 * (100 - g_ai_mixd.p[i]) / 100;
            if (x->ko_sure & (1 << p)) score += 8;
            if (one + two > hp) score -= (one + two - hp) * 110 / hp;
            if (one >= hp && two >= hp) score -= 90;
            if ((x->target_pos == p && inflicts_status(x->move)) ||
                (y->target_pos == p && inflicts_status(y->move))) score -= 90;
        }
    }
    return score;
}

/* Only leave a bad matchup. Include both opponents, entry damage and a
 * possible spread hit from our own partner. Never spend the same slot twice. */
static int dbl_switch(const AiView *v, const AiPlan *ally, int *value)
{
    if (!may_switch(v)) return -1;
    int threat = hit_pct(v, &v->foe, &v->self, &v->self_side)
               + hit_pct(v, &v->foe2, &v->self, &v->self_side);
    int spread = ally && ally->kind == AI_ACT_MOVE && ally->move &&
                 ai_move(ally->move)->target == 4 && is_damaging(ally->move);
    if (!spread && threat * v->self.maxhp < 70 * v->self.hp && !(v->self.vflags & V_PERISH)) return -1;
    int slot = -1, best = NEVER;
    for (int i = 0; i < v->party_count; ++i) {
        AiMon c = v->party[i];
        if (i == v->self_slot || !up(&c) || c.active || (up(&v->ally) && c.poke_id == v->ally.poke_id)) continue;
        enter(v, &c);
        if (!c.hp) continue;
        int incoming = hit_pct(v, &v->foe, &c, &v->self_side) + hit_pct(v, &v->foe2, &c, &v->self_side);
        int off = hit_pct(v, &c, &v->foe, &v->foe_side);
        if (up(&v->foe2)) {
            int other = hit_pct(v, &c, &v->foe2, &v->foe_side);
            if (other > off) off = other;
        }
        if (spread && c.ability != ABILITY_TELEPATHY)
            incoming += exp_damage(v, &v->ally, &c, &v->self_side, ally->move, 0, 0) * 75 / c.maxhp;
        if (incoming * c.maxhp >= 65 * c.hp) continue;
        int health = c.hp * 100 / c.maxhp;
        int score = bound(off, 0, 100) - incoming - 18 + health / 5;
        if (threat * v->self.maxhp >= 100 * v->self.hp) score += 16;
        if (score > best) { best = score; slot = i; }
    }
    *value = best;
    return slot;
}

static void tactical_doubles(const AiView *v, AiDecision *out, const Tgt *t, int n)
{
    static PairRow lead[AI_MIX_MAX], partner[AI_MIX_MAX];
    int nx = make_rows(v, out, &g_ai_mixd, lead);
    int a = g_ai_mixd.pick, b = -1, sw = -1, score = a >= 0 ? lead[a].value : NEVER;
    if (up(&v->ally) && !v->plan.valid) {
        AiView *w = partner_view(v);
        AiMixDbl other = {0};
        AiDecision d = {0};
        rank_doubles(w, &d, &other);
        int ny = make_rows(w, &d, &other, partner);
        if (ny) score = NEVER;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                int value = joint_value(&lead[i], &partner[j], t, n);
                if (value > score) { score = value; a = i; b = j; sw = -1; }
            }
            int sc = NEVER;
            int slot = dbl_switch(v, &partner[j].plan, &sc);
            int value = sc + partner[j].value + partner[j].fire;
            if (slot >= 0 && partner[j].plan.move != MOVE_HELPING_HAND && value > score) {
                sw = slot; b = j; score = value;
            }
        }
    } else {
        for (int i = 0; i < nx; ++i) {
            if (v->plan.valid && v->plan.follow_id == v->self.poke_id &&
                v->plan.follow_move == lead[i].plan.move && v->plan.follow_pos == lead[i].plan.target_pos) {
                a = i; score = lead[i].value;
                break;
            }
            if (partner_plan(v) && v->plan.move == MOVE_HELPING_HAND && is_damaging(lead[i].plan.move)) {
                int boosted = lead[i].value * 3 / 2;
                if (boosted > score) { score = boosted; a = i; }
            }
        }
        int sc = NEVER;
        int slot = dbl_switch(v, &v->plan, &sc);
        if (slot >= 0 && sc > score && v->plan.move != MOVE_HELPING_HAND) { sw = slot; score = sc; }
    }
    if (sw >= 0) {
        out->kind = AI_ACT_SWITCH;
        out->switch_slot = (u8)sw;
        out->switch_score = (s16)score;
        fill_plan(v, out, t, n);
    } else if (a >= 0) {
        out->plan = lead[a].plan;
        out->move_slot = lead[a].slot;
        out->target_pos = out->plan.target_pos;
    }
    if (b >= 0) {
        out->plan.follow_id = v->ally.poke_id;
        out->plan.follow_move = partner[b].plan.move;
        out->plan.follow_pos = partner[b].plan.target_pos;
    }
}
