/* Test-only combatants with neutral stats and known actions. */
#include "plan.h"

static void combatant(AiMon *m, u16 species, const u16 moves[4])
{
    const PublicSpecies *s=&public_species[species];
    *m=(AiMon){.species=species,.level=50,.present=1};
    m->types[0]=s->type[0];
    m->types[1]=s->type[1];
    m->maxhp=m->hp=s->base[0]+75;
    for(int i=0; i<STAT_COUNT; ++i) m->stat[i]=s->base[i+1]+20;
    for(int i=0; i<4; ++i) {
        m->moves[i]=moves[i];
        m->pp[i]=moves[i] ? 10 : 0;
    }
}
#define MAKE(m,s,...) combatant(&(m),SPECIES_##s,(u16[4]){__VA_ARGS__})
static AiDecision choose(AiView *v,unsigned level)
{
    AiDecision d={0};
    AiView snapshot=*v;
    ctr_difficulty=level;
    ai_choose_action(v,&d);
    assert(!memcmp(v,&snapshot,sizeof *v));
    if (d.kind==AI_ACT_SWITCH) assert(v->can_switch && d.switch_slot!=v->self_slot && v->party[d.switch_slot].hp);
    else assert(d.move_slot<4 && v->self.pp[d.move_slot]);
    return d;
}
static void pair(AiView *v) {
    v->self_pos = 1; v->ally_pos = 3; v->foe_pos = 0; v->foe2_pos = 2;
    v->self.poke_id = 12; v->ally.poke_id = 13; v->foe.poke_id=0; v->foe2.poke_id=1;
}
static void joint(void) {
    AiView v={0};
    MAKE(v.self,GARCHOMP,MOVE_EARTHQUAKE,MOVE_TACKLE);
    MAKE(v.ally,HEATRAN,MOVE_PROTECT,MOVE_TACKLE);
    MAKE(v.foe,HEATRAN,MOVE_FIRE_BLAST);
    MAKE(v.foe2,TYRANITAR,MOVE_STONE_EDGE);
    pair(&v);
    AiDecision d=choose(&v,3);
    printf("Joint move %d / %d\n",d.plan.move,d.plan.follow_move);
    assert(d.plan.move==MOVE_EARTHQUAKE && d.plan.follow_move==MOVE_PROTECT);
    v.plan=d.plan;
    AiMon t=v.self;
    v.self=v.ally;
    v.ally=t;
    v.self_pos=3; v.ally_pos=1;
    d=choose(&v,3);
    assert(d.plan.move==MOVE_PROTECT);
    v.self.pp[0]=0;
    d=choose(&v,3);
    assert(d.plan.move==MOVE_TACKLE);
    v.self.pp[0]=10;
    v.plan=(AiPlan){.valid=1,.poke_id=v.ally.poke_id,.move=MOVE_EARTHQUAKE,.target_pos=6};
    ai_partner_plan(&v,&v.plan);
    assert(v.plan.dmg[0] && v.plan.dmg[2]);
    d=choose(&v,3);
    assert(d.plan.move==MOVE_PROTECT);
    puts("Joint EQ/Protect, changed-mask rejection and human ally EQ forecast OK");
}
static void dbl_switch_test(void) {
    AiView v={0};
    MAKE(v.self,MAGIKARP,MOVE_SPLASH,MOVE_TACKLE);
    MAKE(v.ally,CHARIZARD,MOVE_FIRE_BLAST,MOVE_PROTECT);
    MAKE(v.foe,JOLTEON,MOVE_THUNDERBOLT);
    MAKE(v.foe2,ELECTABUZZ,MOVE_THUNDERBOLT);
    pair(&v);
    v.party_count=3;
    v.party[0]=v.self; v.party[1]=v.ally;
    MAKE(v.party[2],GARCHOMP,MOVE_EARTHQUAKE);
    v.party[2].poke_id=14;
    v.can_switch=1;
    AiDecision d=choose(&v,3);
    printf("Doubles kind %d slot %d\n",d.kind,d.switch_slot);
    assert(d.kind==AI_ACT_SWITCH && d.switch_slot==2 && d.plan.kind==AI_ACT_SWITCH);
    v.recent_switch=1;
    assert(choose(&v,3).kind==AI_ACT_MOVE);
    v.recent_switch=0;
    v.self.vflags|=V_TRAPPED;
    assert(choose(&v,3).kind==AI_ACT_MOVE);
    puts("Doubles switching with trapped and anti-ping-pong constraints OK");
}
static void sac(void) {
    AiView v={0};
    AiHabits h={0};
    MAKE(v.self,STARMIE,MOVE_ICE_BEAM);
    MAKE(v.foe,JOLTEON,MOVE_THUNDERBOLT);
    MAKE(v.party[1],MAGIKARP,MOVE_SPLASH);
    MAKE(v.party[2],WEAVILE,MOVE_QUICK_ATTACK);
    MAKE(h.seen[0],DRAGONITE,MOVE_DRAGON_CLAW);
    h.seen[0].hp=95; h.seen_n=1; h.seen[0].poke_id=1;
    v.habits=&h; v.foe_remaining=2;
    v.foe.hp=5;
    v.self.hp=80;
    v.party[0]=v.self; v.party[1].hp=10; v.party[2].hp=10;
    v.can_switch=1;v.party_count=3;
    AiDecision d=choose(&v,3);
    printf("Sacrifice kind %d slot %d score %d\n",d.kind,d.switch_slot,d.switch_score);
    assert(d.kind==AI_ACT_SWITCH && d.switch_slot==1);
    v.habits=NULL;
    assert(choose(&v,3).kind==AI_ACT_MOVE);
    v.habits=&h;
    v.party_count=2;
    assert(choose(&v,3).kind==AI_ACT_MOVE);
    puts("Spend weakened teammate only to save our finisher and gain a free priority KO");
}
static void third(void) {
    AiView v={0};
    MAKE(v.self,EMPOLEON,MOVE_SWORDS_DANCE,MOVE_RETURN);
    MAKE(v.foe,SNORLAX,MOVE_SEISMIC_TOSS);
    v.foe_remaining=1;
    u16 lo,hi;
    ai_damage_range(&v,&v.self,&v.foe,0,MOVE_RETURN,0,&lo,&hi);
    int damage=(lo+hi)/2;
    v.foe.hp=v.foe.maxhp=damage*3+10; v.self.hp=110; v.self.stat[STAT_SPA] += 10;
    AiDecision smart=choose(&v,1),hard=choose(&v,2),expert=choose(&v,3);
    printf("Three turn choice Smart %d Hard %d Expert %d (expert scores %d/%d)\n",smart.move_slot,hard.move_slot,expert.move_slot,expert.score[0],expert.score[1]);
    assert(smart.move_slot==1 && hard.move_slot==1 && expert.move_slot==0);
}
static void planner_tests(void) {
    joint();
    dbl_switch_test();
    sac();
    third();
    puts("Targeted tests passed");
}
