/* Included by strategy.c. Only the foe's previously seen party members
 * are candidates. Rebuild switch-in state without touching the history. */
extern unsigned ctr_difficulty;

static const AiMon *expert_entry(const AiView *v, const AiMon *seen, AiMon *m)
{
    if (ctr_difficulty < 3 || v->wild) return seen;
    *m = *seen;
    m->active = m->turns_out = 0;
    m->vflags = V_FIRST_TURN;
    for (int i = 0; i < STAGE_COUNT; ++i) m->stage[i] = 0;
    if (m->ability == ABILITY_NATURAL_CURE) m->status = ST_NONE;
    int hp = m->hp;
    if (m->ability == ABILITY_REGENERATOR)
        hp = clamp(hp + m->maxhp / 3, 0, m->maxhp);
    int grounded = v->gravity || m->item == ITEM_IRON_BALL ||
                   (!has_type(m, TYPE_FLYING) && m->ability != ABILITY_LEVITATE &&
                    m->item != ITEM_AIR_BALLOON);
    if (m->ability != ABILITY_MAGIC_GUARD) {
        if (v->foe_side.stealth_rock) {
            int rocks = m->maxhp * ai_type_mult16(TYPE_ROCK, m) / 128;
            hp -= rocks ? rocks : 1;
        }
        if (grounded && v->foe_side.spikes) {
            int spikes = m->maxhp / (v->foe_side.spikes == 1 ? 8 : v->foe_side.spikes == 2 ? 6 : 4);
            hp -= spikes ? spikes : 1;
        }
    }
    m->hp = hp > 0 ? (u16)hp : 0;
    return m;
}

/* A predicted switch into a status immunity wastes this turn. Only change
 * the switch column so the normal hit still counts if the opponent stays. */
static int expert_blocked(const AiView *v, const AiMon *m, u16 mv)
{
    switch (mv) {
    case MOVE_WILL_O_WISP:
        if (has_type(m, TYPE_FIRE) || m->ability == ABILITY_WATER_VEIL) return 1;
        break;
    case MOVE_TOXIC: case MOVE_POISONPOWDER: case MOVE_POISON_GAS:
        if (has_type(m, TYPE_STEEL) || has_type(m, TYPE_POISON) ||
            m->ability == ABILITY_IMMUNITY || m->ability == ABILITY_POISON_HEAL) return 1;
        break;
    case MOVE_THUNDER_WAVE: case MOVE_GLARE: case MOVE_STUN_SPORE:
        if ((mv == MOVE_THUNDER_WAVE && has_type(m, TYPE_GROUND)) ||
            m->ability == ABILITY_LIMBER) return 1;
        break;
    case MOVE_HYPNOSIS: case MOVE_SPORE: case MOVE_SLEEP_POWDER: case MOVE_YAWN:
    case MOVE_LOVELY_KISS: case MOVE_GRASSWHISTLE: case MOVE_DARK_VOID: case MOVE_SING:
        if (m->ability == ABILITY_INSOMNIA || m->ability == ABILITY_VITAL_SPIRIT) return 1;
        break;
    default:
        return 0;
    }
    return m->status || m->ability == ABILITY_MAGIC_BOUNCE || ai_is_immune(v, &v->self, m, mv);
}
