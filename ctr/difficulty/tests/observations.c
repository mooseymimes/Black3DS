/* Run from a fresh temporary directory using the generated private AI tables. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ai.h"
#include "strategy.h"

extern const AiMoveData g_host_moves[];
extern const int g_host_move_count;
static AiHabits s_hab;
unsigned ctr_difficulty = 3;
static void ctr_event(const char *event, int n, int unused) { assert(!event); }
const AiMoveData *ai_move(u16 id) {
    assert(id < g_host_move_count);
    return g_host_moves + id;
}
int ai_sim_damage(const AiView *v, const AiMon *a, const AiMon *b, u16 move) {
    assert(!a->active || !b->active);
    return -1;
}
#include "../observations.inc"
#include "planner.inc"

int main(void)
{
    AiMon a = {.species=SPECIES_CHARIZARD,.level=50,.poke_id=5,.present=1,.active=1,
        .item=ITEM_CHOICE_BAND,.ability=ABILITY_FLASH_FIRE,.hp=80,.maxhp=160,
        .vflags=V_CHOICE_LOCKED|V_FLASH_FIRE,.locked_move=MOVE_TACKLE,
        .moves={MOVE_TACKLE,MOVE_TAIL_WHIP},.pp={2,3},.stat={88,77,66,55,44},
        .hidden_power=70,.hidden_type=TYPE_DARK,.friendship=180};
    AiMon b=a;
    b.hp=100; b.maxhp=200; b.moves[0]=MOVE_SURF; b.pp[0]=17; b.stat[2]=222;
    b.item=ITEM_LEFTOVERS; b.ability=ABILITY_BLAZE; b.friendship=10;
    AiMon real=a;
    estimate_foe(&a,a.species,0,0);
    estimate_foe(&b,b.species,0,0);
    assert(!memcmp(&a,&b,sizeof a));
    assert(!a.active && !a.item && !a.ability && !a.hidden_type && !a.hidden_power);
    assert(!a.locked_move && !a.vflags && !a.friendship && a.moves[0]);
    assert(!revealed[5].moves[0]);
    ctr_ai_reveal(5,0,MOVE_TACKLE);
    ctr_ai_reveal(5,0,MOVE_TACKLE);
    ctr_ai_reveal(5,1,real.ability);
    ctr_ai_reveal(5,2,real.item);
    ctr_ai_reveal(24,0,MOVE_SURF);
    ctr_ai_reveal(5,0,65535);
    assert(!revealed[5].moves[1] && !revealed[4].moves[0]);
    real.last_move=MOVE_TACKLE;
    estimate_foe(&real,real.species,0,0);
    assert(real.moves[0]==MOVE_TACKLE && real.last_move==MOVE_TACKLE);
    assert(real.ability==ABILITY_FLASH_FIRE && real.item==ITEM_CHOICE_BAND);
    assert(real.vflags==V_FLASH_FIRE);
    real.item=0;
    estimate_foe(&real,SPECIES_SQUIRTLE,0,1);
    assert(!real.item && real.types[0]==TYPE_WATER && real.moves[0]==MOVE_TACKLE);

    load_profile(1,42);
    s_hab.turn=4;
    s_hab.seen_n=1;
    s_hab.seen[0]=real;
    s_hab.act_n=4;
    s_hab.status_n=1;
    ctr_ai_finish();
    ai_habits_reset(&s_hab);
    load_profile(1,42);
    assert(s_hab.act_n==3 && s_hab.status_n==1 && !s_hab.seen_n && !s_hab.turn);
    ctr_ai_finish();
    ai_habits_reset(&s_hab);
    load_profile(1,43);
    assert(!s_hab.act_n);
    ctr_ai_finish();
    load_profile(0,0);
    assert(!s_hab.act_n);
    ctr_ai_finish();
    FILE *file=fopen(profiles[1],"r+b");
    assert(file && !fseek(file,8,SEEK_SET) && fputc(255,file)!=EOF && !fclose(file));
    load_profile(1,42);
    assert(!s_hab.act_n);
    puts("Hidden data, reveals, disguises and history isolation passed.");
    planner_tests();
}
