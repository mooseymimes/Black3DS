/* Host test for the summary editor's limits and touch math. */
#include "summary_rules.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The game's EV setter: trims to the room left out of 510, then to 255. */
static void game_ev(int *ev, int stat, int value)
{
    int sum=0;
    for (int i=0;i<6;++i) sum+=ev[i];
    if (value-ev[stat]>510-sum) value=ev[stat]+510-sum;
    ev[stat]=value>255 ? 255 : value;
}

static void limits(void)
{
    SumEdit e={0};
    assert(sum_set(&e,SUM_EV,0,999) && e.value[SUM_EV][0]==255);
    assert(sum_set(&e,SUM_EV,1,255) && !sum_set(&e,SUM_EV,2,1) && sum_total(&e)==510);
    assert(sum_set(&e,SUM_EV,0,250) && sum_set(&e,SUM_EV,2,50) && e.value[SUM_EV][2]==5);
    assert(sum_set(&e,SUM_EV,0,-3) && !e.value[SUM_EV][0]);
    assert(sum_set(&e,SUM_IV,3,40) && e.value[SUM_IV][3]==31 && !sum_set(&e,SUM_IV,3,31));
    /* A save edited elsewhere may exceed the total. It can only go down. */
    memset(e.value[SUM_EV],200,6);
    assert(sum_total(&e)==1200 && sum_set(&e,SUM_EV,0,201) && !e.value[SUM_EV][0]);
    srand(1);
    memset(&e,0,sizeof e);
    for (int n=0;n<200000;++n) {
        int mode=rand()&1;
        sum_set(&e,mode,rand()%6,rand()%600-100);
        assert(sum_total(&e)<=510);
        for (int i=0;i<6;++i) assert(e.value[SUM_IV][i]<=31);
    }
}

static void order(void)
{
    /* Why the writer clears all six EVs first. */
    int direct[6]={0,0,252,252,6,0}, cleared[6]={0};
    const int want[6]={252,252,0,0,0,6};
    for (int i=0;i<6;++i) game_ev(direct,i,want[i]);
    assert(memcmp(direct,want,sizeof want));
    for (int i=0;i<6;++i) game_ev(cleared,i,want[i]);
    assert(!memcmp(cleared,want,sizeof want));
}

static void track(void)
{
    for (int mode=0;mode<2;++mode) {
        int seen[256]={0}, last=0;
        assert(sum_track_value(mode,0)==0 && sum_track_value(mode,255)==sum_max(mode));
        for (int x=0;x<256;++x) {
            int v=sum_track_value(mode,x);
            assert(v>=last && v<=sum_max(mode));
            seen[last=v]=1;
        }
        for (int v=0;v<=sum_max(mode);++v) {
            int x=sum_track_pos(mode,v);
            assert(x>=SUM_TRACK_X && x<=SUM_TRACK_X+SUM_TRACK_W);
            if (mode==SUM_IV) assert(seen[v] && sum_track_value(mode,x)==v);
            else assert(abs(sum_track_value(mode,x)-v)<=1);
        }
    }
}

static void abilities(void)
{
    SumEdit e={0};
    sum_abilities(&e,65,0,65,0,34);
    assert(e.abilities==2 && e.ability==0 && e.id[1]==34 && e.hidden[1] && !e.hidden[0]);
    sum_abilities(&e,34,1,65,0,34);
    assert(e.ability==1 && e.hidden[1]);
    sum_abilities(&e,9,0,9,9,9);
    assert(e.abilities==1 && !e.hidden[0]);
    sum_abilities(&e,99,0,1,2,3);       /* not a normal one for this species */
    assert(e.abilities==4 && e.id[0]==99 && e.ability==0 && e.id[3]==3 && e.hidden[3]);
    sum_abilities(&e,0,0,1,2,0);
    assert(e.abilities==2 && e.ability==0);
}

static void steps(void)
{
    SumEdit a={0}, b={0};
    assert(sum_step(0,25,-1)==24 && sum_step(24,25,1)==0 && sum_step(0,0,1)==0 && sum_step(0,1,1)==0);
    assert(!sum_dirty(&a,&b));
    a.nature=1; assert(sum_dirty(&a,&b)); a.nature=0;
    a.value[SUM_IV][5]=1; assert(sum_dirty(&a,&b) && !sum_changed(&a,&b,SUM_EV));
}

int main(void)
{
    limits(); order(); track(); abilities(); steps();
    puts("summary rules: ok");
    return 0;
}
