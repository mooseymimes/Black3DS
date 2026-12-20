/* test_party_exp.py compiles the original and patched calculations together.
 * Stand in for save objects, roster access, command delivery and EV writes.
 * The curve, rounding, award loop and egg/faint checks use the local game. */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
enum { BTL_BPP_VALUE_LEVEL=15, BTL_BPP_VALUE_FORM=19, SHARE=216, LUCKY_EGG=231 };
#define LANGUAGE 1
#define LANGUAGE_JAPANESE 0
typedef struct BtlPokeParam {
    struct BtlPokeParam *mon;
    u8 id, hp, egg, level, owned, language, count, fought[6];
    u16 item;
    u32 gained, ev_calls;
} BtlPokeParam;
struct BtlSideSlot { u8 n; BtlPokeParam members[6]; };
struct MyStatus { unsigned language, competitor, total; };
typedef struct {
    struct MyStatus *mainModule;
    struct BtlSideSlot *pokeCon;
    unsigned cmdQueue, levelUpResult;
} BtlServerFlow;
typedef struct { u32 exp; u8 hasBonusFlag, effort[6], reserved; } ExpShareRecord;
struct Entry_p11 { u32 value; u8 flag, a, b, c, d, e, f, reserved; };
_Static_assert(sizeof(ExpShareRecord)==12 && sizeof(struct Entry_p11)==12,"award size");

static unsigned ctr_party_exp, lab, power=1, yield=100;
static int lab_ai_active(void) { return lab; }
static void MI_CpuFill8(void *p, int v, unsigned n) { memset(p,v,n); }
static int FX_Sqrt(int x) { return (int)sqrt((double)x*4096); }
static u32 BTL_POKEPARAM_GetValue(BtlPokeParam *m, int key)
{
    if (key==13) return m->hp;
    if (key==BTL_BPP_VALUE_LEVEL) return m->level;
    assert(key==BTL_BPP_VALUE_FORM);
    return 0;
}
static u32 POKE_TOOL_GetPartyValue(void *mon, int key, int unused)
{
    assert(!unused && (key==12 || key==0x4c));
    BtlPokeParam *m=mon;
    return key==12 ? m->language : m->egg;
}
static BtlPokeParam *BTL_SLOT_GetPoke(struct BtlSideSlot *p, u8 i)
{
    assert(i<p->n);
    return p->members+i;
}
static BtlPokeParam *BTL_SIDE_GetPokeByIdThunk(struct BtlSideSlot *p, unsigned id)
{
    for (int i=0; i<p->n; ++i)
        if (p->members[i].id==id) return p->members+i;
    assert(0);
    return NULL;
}
static void BTL_SERVER_FLOW_AddDefeatEffortValues(BtlPokeParam *m, BtlPokeParam *foe, u8 *record)
{
    assert(m!=foe);
    ++m->ev_calls;
    record[5]=m->id+1;
}
static int BTL_POKEPARAM_AddExp(BtlPokeParam *m, u32 *remaining, unsigned *levels)
{
    assert(*remaining && m->level<100 && m->hp && !m->egg);
    /* Exercise repeated native award calls for a multilevel gain. */
    unsigned part=*remaining>100 ? 100 : *remaining;
    *remaining-=part;
    m->gained+=part;
    if (*remaining) ++*levels;
    return !!*remaining;
}
static u32 POKE_TOOL_GetPersonalParam(int species, u16 form, int key)
{
    assert(species==1 && form==0 && key==9);
    return yield;
}
static void BTL_SERVER_CMD_PushVariable(unsigned queue, unsigned code, unsigned msg,
                                        int id, u32 exp, unsigned end)
{
    assert(!queue && code==0x5a && (msg==0x2a || msg==0x2b) && id<6 && exp && end);
}
static void BTL_SERVER_CMD_Push(unsigned queue, unsigned code, ...)
{
    assert(!queue && (code==0x3e || code==0x45));
}
#define BTL_SLOT_GetPokeParam BTL_SLOT_GetPoke
#define BTL_SLOT_GetCount(p) ((p)->n)
#define BTL_POKEPARAM_GetPokeId(m) ((m)->id)
#define BTL_POKEPARAM_GetMon(m) ((m)->mon)
#define BTL_POKEPARAM_GetItem(m) ((m)->item)
#define BTL_POKEPARAM_GetSpecies(m) 1
#define BTL_POKEPARAM_GetFoughtCount(m) ((m)->count)
#define BTL_POKEPARAM_GetFoughtPokeId(m,i) ((m)->fought[i])
#define BTL_POKEPARAM_GetMaxLevelExp(m) ((void)(m),1000000u)
#define BTL_MAIN_GetCompetitor(p) ((p)->competitor)
#define BTL_MAIN_GetPlayerStatus(p) (p)
#define MYSTATUS_GetLanguage(p) ((p)->language)
#define POKE_TOOL_IsOwnedByPlayer(m,p) (((BtlPokeParam *)(m))->owned)
#define GPOWER_ApplyExpRate(x) ((x)*power)
#define BTL_MAIN_TrainerRecordAddDelta(p,k,x) ((p)->total+=(x))

#include "native_exp.inc"

static struct BtlSideSlot party;
static struct MyStatus status;
static BtlServerFlow flow;
static BtlPokeParam fainted;
static ExpShareRecord awards[6];

static void setup(unsigned count)
{
    assert(count<=6);
    status=(struct MyStatus){.language=2};
    party=(struct BtlSideSlot){.n=count};
    flow=(BtlServerFlow){.mainModule=&status,.pokeCon=&party};
    fainted=(BtlPokeParam){.level=25};
    for (unsigned i=0; i<count; ++i) {
        BtlPokeParam *m=party.members+i;
        /* Battle IDs differ from the current party order after a switch. */
        *m=(BtlPokeParam){.mon=m,.id=(4+5*i)%6,.hp=100,.level=25,.owned=1,.language=2};
    }
    power=1;
    yield=100;
    ctr_party_exp=1;
    lab=0;
}

static void fought(int position)
{
    assert(fainted.count<6);
    fainted.fought[fainted.count++]=BTL_SLOT_GetPoke(&party,position)->id;
}

static void distribute(void)
{
    memset(awards,0xa5,sizeof awards);
    for (int i=0; i<6; ++i) party.members[i].ev_calls=0;
    BTL_SERVER_FLOW_CalcPartyExpShares(&flow,&party,&fainted,awards);
    for (int i=0; i<6; ++i) {
        assert(party.members[i].ev_calls==!!awards[i].exp);
        if (i>=party.n) assert(!awards[i].exp);
    }
}

static void original_parity(void)
{
    for (unsigned n=1; n<=6; ++n) {
        for (unsigned mask=0; mask<(1u<<n); ++mask) {
            for (unsigned decider=0; decider<4; ++decider) {
                setup(n);
                status.competitor=decider==2 ? 2 : mask&1;
                ctr_party_exp=decider==0 ? 0 : decider==3 ? 2 : 1;
                lab=decider==1;
                for (unsigned j=0; j<n; ++j) {
                    BtlPokeParam *m=party.members+j;
                    m->level=4+14*j;
                    if (mask&(1u<<j)) fought(j);
                    if ((mask+j)%7==0) m->hp=0;
                    if ((mask+j)%3==0) m->item=SHARE;
                    if ((mask+j)%5==0) m->item=LUCKY_EGG;
                    m->owned=j%2;
                }
                ExpShareRecord original[6];
                original_shares(&flow,&party,&fainted,original);
                distribute();
                assert(!memcmp(awards,original,sizeof original));
            }
        }
    }
}

static void full_and_half(void)
{
    for (unsigned trainer=0; trainer<=1; ++trainer) {
        setup(6);
        status.competitor=trainer;
        BtlPokeParam *m=party.members;
        fought(2);
        fought(0);
        fought(4);
        m[0].item=m[1].item=SHARE;
        m[3].level=10;
        m[4].hp=0;
        m[5].egg=1;
        distribute();
        unsigned base=trainer ? 750 : 500;
        assert(awards[0].exp==base+1 && awards[2].exp==base+1);
        assert(awards[1].exp==(base+1)/2);
        unsigned low=BTL_SERVER_FLOW_CalcLevelScaledExp(&m[3],base,10,25);
        assert(awards[3].exp==low/2 && awards[3].exp>awards[1].exp);
        assert(!awards[4].exp && !awards[5].exp);
        struct Entry_p11 entries[6];
        memcpy(entries,awards,sizeof entries);
        assert(BTL_SERVER_FLOW_ApplyPartyExp(&flow,&party,entries));
        unsigned total=0;
        for (int i=0; i<6; ++i) {
            assert(m[i].gained==awards[i].exp);
            total+=m[i].gained;
        }
        assert(status.total==total && flow.levelUpResult>0);
    }
}

static void bonuses_and_limits(void)
{
    setup(6);
    BtlPokeParam *m=party.members;
    fought(0);
    m[0].item=m[2].item=LUCKY_EGG;
    m[1].owned=m[2].owned=0;
    m[2].language=1;
    m[4].level=100;
    power=2;
    distribute();
    assert(awards[0].exp==2*BTL_CALC_MulRatio(501,0x1800));
    assert(awards[1].exp==2*BTL_CALC_MulRatio(250,0x1800));
    assert(awards[2].exp==2*BTL_CALC_MulRatio(BTL_CALC_MulRatio(250,0x1b33),0x1800));
    assert(awards[3].exp==500 && !awards[3].hasBonusFlag);
    for (int i=0; i<3; ++i) assert(awards[i].hasBonusFlag);
    struct Entry_p11 entries[6];
    memcpy(entries,awards,sizeof entries);
    assert(BTL_SERVER_FLOW_ApplyPartyExp(&flow,&party,entries));
    assert(!m[4].gained && m[5].gained==500);

    setup(2);
    fought(0);
    m[0].hp=0;
    fainted.level=1;
    yield=20;
    m[1].level=99;
    distribute();
    assert(!awards[0].exp && awards[1].exp==1);
    m[1].hp=0;
    distribute();
    assert(!awards[0].exp && !awards[1].exp);
}

int main(void)
{
    original_parity();
    full_and_half();
    bonuses_and_limits();
    puts("Party EXP passed 504 vanilla comparisons, switched IDs, training bonuses, EV dispatch and caps.");
}
