/* Portable battle AI core for Pokemon Black.
 *
 * Everything here is pure C with no game dependencies: the ROM adapter fills an AiView
 * from the battle engine and acts on the AiDecision; host tests fill it by hand.
 * No floats, no allocation. Integer division is fine (libgcc on ARM).
 */
#ifndef AI_H
#define AI_H

typedef unsigned char u8;
typedef signed char s8;
typedef unsigned short u16;
typedef signed short s16;
typedef unsigned int u32;
typedef signed int s32;

#include "ids.h"

/* mirrors the a/0/2/1 move record (see tools/gamedata.py) */
typedef struct {
    u8 type, category, power, accuracy;
    s8 priority;
    u8 hit_min, hit_max;
    u16 inflict;
    u8 inflict_chance, flinch;
    u16 effect;
    s8 recoil, heal;
    u8 target, crit_stage;
    u8 stats[3];
    s8 stages[3];
    u8 stat_chance;
    u32 flags;
} AiMoveData;

enum { CAT_STATUS = 0, CAT_PHYSICAL = 1, CAT_SPECIAL = 2 };
enum { STAT_ATK = 0, STAT_DEF, STAT_SPA, STAT_SPD, STAT_SPE, STAT_COUNT };
enum { STAGE_ATK = 0, STAGE_DEF, STAGE_SPA, STAGE_SPD, STAGE_SPE, STAGE_ACC, STAGE_EVA, STAGE_COUNT };
enum { ST_NONE = 0, ST_PARALYSIS, ST_SLEEP, ST_FREEZE, ST_BURN, ST_POISON, ST_TOXIC };
enum { WEATHER_NONE = 0, WEATHER_SUN, WEATHER_RAIN, WEATHER_HAIL, WEATHER_SAND };

/* volatile condition bits */
#define V_CONFUSED      (1u << 0)
#define V_SUBSTITUTE    (1u << 1)
#define V_LEECH_SEED    (1u << 2)
#define V_TAUNT         (1u << 3)
#define V_ENCORE        (1u << 4)
#define V_TRAPPED       (1u << 5)  /* cannot switch (Mean Look, Wrap, Shadow Tag ...) */
#define V_FLASH_FIRE    (1u << 6)
#define V_CHOICE_LOCKED (1u << 7)  /* locked_move valid */
#define V_PROTECTED     (1u << 8)  /* used Protect/Detect last turn */
#define V_CHARGING      (1u << 9)  /* mid two-turn move / recharge */
#define V_PERISH        (1u << 10)
#define V_CURSED        (1u << 11)
#define V_YAWN          (1u << 12)
#define V_INFATUATED    (1u << 13)
#define V_DISABLED      (1u << 14) /* disabled_move valid */
#define V_TORMENT       (1u << 15)
#define V_FOCUS_ENERGY  (1u << 16)
#define V_INGRAIN       (1u << 17)
#define V_AQUA_RING     (1u << 18)
#define V_FIRST_TURN    (1u << 19) /* entered this turn (Fake Out works) */
#define V_EMBARGO       (1u << 20)
#define V_HEAL_BLOCK    (1u << 21)
#define V_UNBURDEN      (1u << 22) /* actually lost an item since entering */

typedef struct {
    u16 species;
    u8 level;
    u8 types[2];
    u16 ability;
    u16 item;
    u16 hp, maxhp;
    u16 stat[STAT_COUNT];   /* actual stats (no stages) */
    s8 stage[STAGE_COUNT];  /* -6..+6 */
    u8 status;
    u8 status_turns;        /* sleep turns left / toxic counter */
    u16 moves[4];
    u8 pp[4];
    u32 vflags;
    u16 locked_move;        /* choice / encore lock */
    u16 disabled_move;
    u16 last_move;
    u8 turns_out;
    u8 present;             /* slot holds a usable mon */
    u8 poke_id;             /* engine pokeID (ROM adapter) */
    u8 active;              /* on the field (engine simulator usable) */
    u16 weight;             /* tenths of a kg, before ability and item modifiers */
    u8 hidden_type, hidden_power; /* Hidden Power from IVs, zero if unknown */
    u16 friendship;         /* friendship + 1, zero if unknown */
} AiMon;

typedef struct {
    u8 reflect, light_screen, safeguard, mist, tailwind;
    u8 spikes, toxic_spikes, stealth_rock;
} AiSide;

#define AI_MAX_PARTY 6

struct AiHabits;

/* what one AI mon decided this turn, so its doubles partner can coordinate (positions 0..3) */
typedef struct {
    u8 valid;
    u8 kind;                    /* AI_ACT_MOVE / AI_ACT_SWITCH */
    u8 poke_id;                 /* engine pokeID of the mon that decided */
    u8 target_pos;
    u16 move;
    u16 dmg[4];                 /* expected damage dealt to the mon at each position */
    u8 ko_sure, ko_maybe;       /* bit per position: min roll / max roll knocks it out */
    u8 follow_id, follow_pos;   /* allied battler and target for a planned follow-up */
    u16 follow_move;            /* zero when there is no recommendation */
} AiPlan;

typedef struct {
    AiMon self;                 /* AI's active mon */
    AiMon foe;                  /* player's active mon (doubles: the first live opposing mon) */
    AiMon party[AI_MAX_PARTY];  /* AI party, indexed by party slot */
    u8 party_count;
    u8 self_slot;               /* party slot of self */
    u8 foe_remaining;           /* player's non-fainted mons */
    AiSide self_side, foe_side;
    u8 weather;
    u8 trick_room;
    u8 gravity;
    u16 turn;
    u8 can_switch;              /* engine-level permission */
    u8 is_trainer_boss;
    u32 rng;                    /* seed from the game RNG */
    u8 recent_switch;           /* AI switched this slot in last turn (anti ping-pong) */
    u8 foe_pos;                 /* engine battle position of foe */
    /* doubles (rule 1); all zero in singles, so the singles logic never sees them */
    AiMon foe2;                 /* the other opposing active mon (present = 0 if empty / fainted) */
    AiMon ally;                 /* our partner on the field (present = 0 if none) */
    u8 self_pos, foe2_pos, ally_pos;
    u8 foe_bench, foe2_bench;   /* alive mons of that foe's party not on the field (two foes out) */
    AiPlan plan;                /* the partner's decision this turn, if it already chose */
    u8 dmg_scale;               /* internal: % applied to our damage (spread moves); 0 = 100 */
    /* wild battles: the mon's own temperament instead of a trainer's plan */
    u8 wild;
    u8 nature;                  /* 0 Hardy .. 24 Quirky */
    u8 trait;                   /* characteristic: stat (0 HP 1 Atk 2 Def 3 Spe 4 SpA 5 SpD) * 5 + IV % 5 */
    u8 grudge_pos;              /* foe whose last move targeted us (0xFF = none) */
    /* trainer battles: what this player has done so far (strategy.h); 0 = priors only */
    const struct AiHabits *habits;
    u8 magic_room;              /* held item effects temporarily disabled */
} AiView;

enum { AI_ACT_MOVE = 0, AI_ACT_SWITCH = 1 };

typedef struct {
    u8 kind;
    u8 move_slot;
    u8 switch_slot;
    u8 target_pos;              /* battle position for the FIGHT action */
    s16 score[4];
    s16 switch_score;
    u8 slot_target[4];          /* best target per move slot */
    AiPlan plan;                /* doubles: what this decision expects to do */
    u16 sw_bait;                /* singles: the foe's best attack on the switch-in we weighed, 0 = none */
} AiDecision;

enum { WILD_ATTACK = 0, WILD_DEFEND, WILD_SUPPORT };

/* environment hooks (ROM adapter or host test) */
const AiMoveData *ai_move(u16 move);
/* engine damage simulation (minimum roll, one hit) for active mons; -1 = unavailable */
int ai_sim_damage(const AiView *v, const AiMon *atk, const AiMon *def, u16 move);

/* damage.c */
void ai_damage_range(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *def_side,
                     u16 move, int crit, u16 *out_min, u16 *out_max);
int ai_type_mult16(u8 atk_type, const AiMon *def);   /* 16 = neutral */
int ai_effective_speed(const AiView *v, const AiMon *m, const AiSide *side);
u8 ai_move_type(const AiView *v, const AiMon *atk, u16 move);
int ai_uses_gem(const AiView *v, const AiMon *atk, u16 move);
int ai_is_immune(const AiView *v, const AiMon *atk, const AiMon *def, u16 move);
int ai_acc_pct(const AiView *v, const AiMon *atk, const AiMon *def, u16 move);   /* hit chance % */

/* decide.c */
void ai_choose_action(const AiView *v, AiDecision *out);   /* doubles when foe2 or ally is present */
void ai_choose_wild(const AiView *v, AiDecision *out);     /* temperament-driven, never switches */
int ai_wild_class(u16 move);
int ai_wild_cleverness(const AiView *v);
void ai_wild_leanings(const AiView *v, int w[3]);
int ai_choose_replacement(const AiView *v);   /* party slot after a faint, -1 if none */
int ai_replacement_score(const AiView *v, int slot);

#endif
