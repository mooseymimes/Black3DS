/* cc -std=c11 -O2 -I "$BLACK_BUILD/eidos/sdk" test_draft.c -o /tmp/lab-draft
 * Run against the private generated catalog. No save, console or radio. */
#include <assert.h>
#include <stdio.h>
#include "teams.c"

enum { SAMPLES=96 };
typedef struct {
    int members, repeated, uncovered, speed, roles, rain, sun, sand, hail;
} Totals;

static void count(Totals *s, const LabMon *team, int n)
{
    unsigned seen=0, weak=0, resist=0;
    int physical=0, special=0;
    for (int i=0; i<n; ++i) {
        unsigned id=team[i].species;
        assert(id && id<=LAB_SPECIES);
        const LabProfile *p=lab_profiles+id;
        unsigned types=(1u << lab_type(id,0)) | (1u << lab_type(id,1));
        s->members++;
        s->speed+=p->speed;
        s->repeated+=!!(seen & types);
        seen|=types;
        weak|=p->weak;
        resist|=p->resist;
        unsigned attacks=0;
        for (int j=0; j<4 && team[i].moves[j]; ++j) {
            const LabMove *m=lab_moves+team[i].moves[j];
            if (m->category && m->power) attacks|=1u << m->type;
            if (m->category==1 && p->attack>=p->special) physical=1;
            if (m->category==2 && p->special>=p->attack) special=1;
        }
        s->rain+=!!(attacks & (1u<<10));
        s->sun+=!!(attacks & (1u<<9));
        s->sand+=!!(types & ((1u<<4)|(1u<<5)|(1u<<8)));
        s->hail+=!!(types & (1u<<14));
    }
    s->uncovered+=__builtin_popcount(weak & ~resist);
    s->roles+=physical && special;
}

static void compare(void)
{
    /* Same starting seeds, pools and sizes. Baseline, clear, rain, sun,
     * sandstorm, hail and Trick Room. Compare traits, not internal scores. */
    Totals totals[7]={0};
    for (unsigned i=0; i<SAMPLES; ++i) {
        unsigned pool=i%3;
        int doubles=i&1;
        LabSide pair[2]={{.size=4,.level=50,.varied=i%2,.items=1},
                         {.size=4,.level=50,.varied=!(i%2),.items=1}};
        for (int mode=0; mode<7; ++mode) {
            uint32_t seed=i*0x243f6a89u;
            if (mode) seed=lab_team_seed(pair,pool,doubles,mode==6 ? 0 : mode-1,mode==6,seed);
            for (int s=0; s<2; ++s) {
                LabMon team[6];
                assert(lab_resolve(team,&pair[s],pool,doubles,&seed)==4);
                for (int j=0; j<4; ++j) {
                    assert(eligible(team[j].species,pool,NULL));
                    for (int k=0; k<j; ++k) assert(team[j].species!=team[k].species);
                }
                count(&totals[mode],team,4);
            }
        }
    }
    for (int i=0; i<7; ++i) {
        const Totals *t=totals+i;
        printf("%d: repeats %d unprotected %d mixed %d speed %.1f water %d fire %d sand %d ice %d\n",
               i,t->repeated,t->uncovered,t->roles,(double)t->speed/t->members,
               t->rain,t->sun,t->sand,t->hail);
    }
    assert(totals[1].repeated < totals[0].repeated);
    assert(totals[1].uncovered < totals[0].uncovered);
    assert(totals[1].roles >= totals[0].roles);
    assert(totals[2].rain > totals[1].rain);
    assert(totals[3].sun > totals[1].sun);
    assert(totals[4].sand > totals[1].sand);
    assert(totals[5].hail > totals[1].hail);
    assert(totals[6].speed < totals[1].speed);
}

static void check_leads(void)
{
    /* Keep the Earthquake user fixed. Check the doubles bonus relative
     * to singles so all other type and role scores cancel. */
    LabMon lead[2]={{.species=445,.moves={89}},{.species=227,.moves={17}}};
    assert(team_score(lead,2,1,0,0)>team_score(lead,2,0,0,0)); /* Flying */
    lead[1]=(LabMon){.species=635,.moves={406}};
    assert(team_score(lead,2,1,0,0)>team_score(lead,2,0,0,0)); /* Levitate */
    lead[1]=(LabMon){.species=25,.moves={85}};
    assert(team_score(lead,2,1,0,0)<team_score(lead,2,0,0,0)); /* Electric */
    lead[0].moves[0]=157; /* Rock Slide hits foes only. */
    assert(team_score(lead,2,1,0,0)>team_score(lead,2,0,0,0));
    lead[1].moves[0]=87; /* Thunder */
    assert(team_score(lead,2,1,1,0)>team_score(lead,2,1,0,0));
}

int main(void)
{
    LabSide sides[2]={{.mode=2},{.mode=1,.size=4,.level=50,.picks={25,1,1,649}}};
    assert(lab_team_seed(sides,2,1,1,1,54)==54);
    sides[1].picks[1]=0;
    uint32_t seed=lab_team_seed(sides,2,1,1,1,54);
    assert(seed==lab_team_seed(sides,2,1,1,1,54));
    LabMon team[6];
    assert(lab_resolve(team,&sides[1],2,1,&seed)==4);
    assert(team[0].species==25 && team[2].species==1 && team[3].species==649);
    assert(eligible(team[1].species,2,sides[1].picks));
    for (int i=0; i<4; ++i) assert(!team[i].item && team[i].level==50);
    sides[1].size=7;
    assert(lab_team_seed(sides,0,0,0,0,42)==42);
    check_leads();
    compare();
}
