/* Planned follow-ups for trainer battles: set-up moves and two-turn combos.
 *
 * decide.c judges a move by what it does this turn. A move that only pays off on a later turn
 * (a Defense drop before physical hits, Toxic before Venoshock, Rain Dance before Thunder,
 * Lock-On before Fissure, Rest with Sleep Talk, Baton Pass of our boosts ...) is valued here by
 * the KO race it leads to: how many turns we need to knock the foe out and whether it knocks us
 * out first, with and without the move. Following setup_value's tempo idea, a plan is worth
 * our best attack now plus 15 per turn it saves (so a faster plan outscores just attacking),
 * or plus 40 when it turns a lost race into a won one.
 *
 * The adjuster only ever raises a score, and only when the move's partner is in our moveset
 * (or, for Baton Pass, a bench mon can use the boosts), so mons without a combo decide as before.
 * "What if" mons are formula-only copies (active = 0): the engine simulator only knows the real
 * battle, and the race with and without the move must be measured the same way.
 *
 * Doubles: decide.c asks once per target with `foe` = that target (at its HP after the
 * partner's expected hit) and `foe2` = the other foe; the foe side of the race is then both
 * foes' best hits on us every turn.
 */
#ifndef PLAN_H
#define PLAN_H

#include "strategy.h"

/* score[] = decide.c's scores for the four slots; returns slot's adjusted score */
int ai_plan_adjust(const AiView *v, int slot, const s16 score[4]);
/* what the plan behind slot's move is worth against v->foe, 0 = no plan (score[slot] unusable,
 * no partner move, or the race does not get better) */
int ai_plan_value(const AiView *v, int slot, const s16 score[4]);
/* mv is one of the moves a plan is built around */
int ai_plan_move(u16 mv);

/* the race behind it (exposed for tests): turns for us / the foe to score a KO, 99 = never */
typedef struct {
    int our_turns, foe_turns;
    int our_pct;                /* our damage per turn with that move, % of the foe's hp (max 100) */
    int first;                  /* we move first */
    u16 best;                   /* our move for the race */
} AiRace;
void ai_plan_race_now(const AiView *v, AiRace *r);

/* Fill the damage forecast for a committed human ally's move. */
void ai_partner_plan(const AiView *v, AiPlan *plan);
/* Net end-of-turn HP lost (negative for healing). */
int ai_plan_residual(const AiView *v, const AiMon *m, int turn);

#endif
