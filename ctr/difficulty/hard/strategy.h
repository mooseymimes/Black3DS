/* Mixed strategy + per-battle player model (trainer singles and doubles).
 *
 * decide.c scores every move as if the foe stays in and attacks. Here the foe gets three
 * replies: attack (that column is decide.c's score), switch out, or stay and use a
 * non-attacking move. A per-battle habit record turns what this player has done so far into
 * a probability for each reply; our moves are ranked by expected value over the three, and
 * when the top moves are close one is picked at random in proportion to how close it is. How
 * close counts as close shrinks with the chance the foe reacts at all, and a move that another
 * move beats against every reply is never mixed in, so decisions without a real
 * stay-or-switch dilemma do not change.
 *
 * Singles: where decide.c would consider switching out, its best switch-in is a fifth option
 * with the same three replies (its score converted to the move scale by the old fixed rule's
 * margin), and a fourth reply splits off the foe's attacks: aimed at the switch-in we would
 * bring, which a player who has learned our switches does. That share comes from what this
 * player did when a switch was on the table (prior 0), so a predictable switch stops being free
 * to bait.
 *
 * Doubles: the options are (move, target) pairs and each live foe has its own two reply
 * columns (it switches out / it stays passive), so a move aimed at one foe only changes in
 * that foe's columns, a spread move changes by that foe's share, and a self / field move gets
 * 1/n of an undisturbed turn per foe that does not attack.
 *
 * Deliberately not an equilibrium solve: the switch column is a blind estimate (the player's
 * bench is hidden), and an equilibrium turns its errors into strategy. An explicit foe model
 * plus a soft response only lets that column shift the expected value by its probability.
 */
#ifndef STRATEGY_H
#define STRATEGY_H

#include "ai.h"

#define AI_MIX_MARGIN 12        /* moves within this many points of the best can be picked ... */
#define AI_MIX_FULL_REACT 40    /* ... once the foe switches or stays passive this often (%), less below */
#define AI_MIX_GATE_PCT 85      /* the best move is taken outright above this share */
#define AI_SW_PRIOR_THREAT 20   /* % chance a threatened foe switches, before any evidence */
#define AI_SW_PRIOR_CALM 5
#define AI_PRIOR_WEIGHT 4       /* the priors count as this many observed turns */
#define AI_FREE_TURN 25         /* worth of an undisturbed turn to set-up / hazard moves */
#define AI_MIX_MAX 8            /* doubles options: 4 moves x 2 targets */
#define AI_SW_COST 25          /* a switch-in's matchup score minus this = its value on the move scale */
#define AI_BAIT_CAP 60          /* most of its attacks we ever expect aimed at our switch-in (%) */
#define AI_ROW_SWITCH 4         /* ai_mix_choose_sw's answer for "switch out" */

/* the best switch-in, offered to the mix as a fifth option (decide.c fills it) */
typedef struct {
    s8 slot;                    /* party slot, -1 = switching is not on the table */
    s16 score;                  /* decide.c's switch score: the switch-in's matchup against the foe */
    u16 bait;                   /* the foe's best attack on the switch-in, if not its best on us (0) */
    s16 relief[4];              /* change in each move's score if that attack hits us instead */
} AiSwitchOpt;

/* the state the player chose their reply in, for the foe at one position */
typedef struct {
    u8 valid;
    u8 foe_id;
    u8 foe_status;
    u8 foe_locked;              /* choice-locked / encored: repeats are forced, not habits */
    u8 threatened;              /* we (or our partner) had a big or super-effective hit on it */
    u8 we_phazed;               /* our move forces it out, so its next switch is not theirs */
    u8 bench;                   /* alive mons behind it: fewer next time = a faint replacement */
    u16 turn;
    u16 foe_last;               /* its last move at that decision */
    u16 foe_best;               /* its strongest attack against us then */
    u16 foe_bait;               /* singles: its best attack on the switch-in we weighed then, 0 = none */
} AiHabSnap;

typedef struct AiHabits {
    AiHabSnap snap[2];          /* per foe position (pos >> 1; singles: [0]) */
    u16 turn;                   /* last turn seen (going back = a new battle) */
    /* counters, saturating at 255 */
    u8 threat_n, threat_sw;     /* threatened turns we could judge / of which it switched */
    u8 calm_n, calm_sw;
    u8 act_n;                   /* foe moves observed */
    u8 status_n;                /* ... of which non-attacking */
    u8 repeat_n;                /* ... the same move as its previous one */
    u8 greedy_n;                /* ... its strongest attack */
    u8 bait_n, bait_hit;        /* moves seen while it could aim at our switch-in / of which it did */
    /* the player's mons seen this battle (a human sees them too); active = 0 always */
    u8 seen_n;
    AiMon seen[AI_MAX_PARTY];
    u32 decided;                /* bit per AI pokeID that already decided in `turn` (twice = new battle) */
} AiHabits;

typedef struct {
    u8 p_switch, p_status;      /* foe model, percent (the rest: it attacks) */
    u8 threatened;
    u8 gated;                   /* 1 = dominant move, no randomness */
    s8 predicted;               /* seen[] index of the expected switch-in, -1 = unknown */
    s16 ev[5];                  /* [AI_ROW_SWITCH] = switching out */
    s16 col_switch[5], col_status[5];
    u8 p_bait;                  /* % of all replies: it attacks our expected switch-in */
    s8 sw_slot;                 /* party slot of the switch row, -1 = none */
} AiMixInfo;

extern AiMixInfo g_ai_mix;     /* the last singles mixed choice (debug) */

/* one doubles option: a move slot and what it is aimed at */
enum { AIM_FOE = 0, AIM_FOE2 = 1, AIM_FOES = 2, AIM_NONE = 3 };
typedef struct {
    u8 slot;
    u8 aim;                     /* AIM_FOE / AIM_FOE2: that foe; AIM_FOES: several; AIM_NONE: self, ally, field */
    s16 stay;                   /* decide.c's score: both foes stay in and attack */
    s16 part[2];                /* AIM_FOES: each foe's share of stay (foe, foe2) */
    s16 fixed;                  /* AIM_NONE: the share no foe reply changes (helping or dodging the partner) */
} AiMixCand;

typedef struct {
    u8 n, gated;
    s8 pick;
    u8 p[2], q[2], thr[2];      /* foe model per foe (foe, foe2), percent */
    s8 pred[2];
    u8 slot[AI_MIX_MAX], aim[AI_MIX_MAX];
    s16 stay[AI_MIX_MAX], ev[AI_MIX_MAX];
    s16 col[4][AI_MIX_MAX];     /* foe switches, foe passive, foe2 switches, foe2 passive */
} AiMixDbl;

extern AiMixDbl g_ai_mixd;     /* the last doubles mixed choice (debug) */

/* the moves decide.c scores as damaging (power, or fixed damage) */
int ai_is_damaging(u16 mv);

void ai_habits_reset(AiHabits *h);
/* before deciding: learn from what the foes did since the previous decision (both AI mons of a
 * doubles side call it; the second call in a turn counts nothing) */
void ai_habits_observe(AiHabits *h, const AiView *v);
/* after deciding: remember the state the player is now choosing in */
void ai_habits_note(AiHabits *h, const AiView *v, const AiDecision *d);

int ai_threatened(const AiView *v);
int ai_foe_can_switch(const AiView *v);
void ai_foe_model(const AiView *v, const AiHabits *h, int threatened, int *p_switch, int *p_status);
int ai_bait_rate(const AiHabits *h);   /* % of its attacks the foe aims at our switch-in */
/* stay[] = decide.c's scores (NEVER-ish = unusable); returns the move slot to use */
int ai_mix_choose(const AiView *v, const AiHabits *h, const s16 stay[4], u32 *seed, AiMixInfo *info);
/* the same with switching out as a fifth option (sw = 0: none); returns a move slot or AI_ROW_SWITCH */
int ai_mix_choose_sw(const AiView *v, const AiHabits *h, const s16 stay[4], const AiSwitchOpt *sw, u32 *seed,
                     AiMixInfo *info);
/* doubles: returns the index of the chosen option, -1 if none is usable */
int ai_mix_choose_dbl(const AiView *v, const AiHabits *h, const AiMixCand *c, int n, u32 *seed, AiMixDbl *info);
/* decide.c: matchup of bench mon c against foe f on the switch scale (f_best = f's best move on our
 * active mon, 0 = none); *taken = the worst hit it takes coming in, % of max hp, hazards included */
int ai_switch_score(const AiView *v, const AiMon *c, const AiMon *f, u16 f_best, int *taken);
#endif
