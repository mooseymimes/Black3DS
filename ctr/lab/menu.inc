/* Included by graphics_draw.inc. Keep the actual title menu alive behind
 * the Lab until both teams are ready. Consume every press through release. */
#include "session.h"

enum { LAB_RULES, LAB_TEAM, LAB_DEX, LAB_FILTER };
enum { LAB_COLS=7, LAB_PAGE=28 };
enum { LAB_RULE_COUNT=6, LAB_RULE_TOP=26, LAB_RULE_STEP=19,
       LAB_TEAM_TOP=LAB_RULE_TOP+LAB_RULE_COUNT*LAB_RULE_STEP+1 };
static struct {
    bool open, initialized, dirty;
    int screen, mode, row, side, option, slot, cursor, region, type, filter;
    int count, repeat, previous, result;
    bool alphabetical;
    uint16_t list[LAB_SPECIES];
    LabSide sides[2];
    LabRules rules;
} lab;
static u32 lab_upper[192][256];
static const char *const lab_formats[]={"SINGLE","DOUBLE","PARTNER"};
static const char *const lab_levels[]={"EASY","ORIGINAL","SMART","HARD","EXPERT"};
static const char *const lab_pools[]={"ALL SPECIES","FULLY EVOLVED","FINAL / NO LEGENDS"};
static const char *const lab_skies[]={"CLEAR","RAIN","SUN","SANDSTORM","HAIL","RANDOM"};
static const char *const lab_rooms[]={"OFF","TRICK ROOM","WONDER ROOM","MAGIC ROOM","RANDOM"};
static const char *const lab_modes[]={"RANDOM","PICK","MY PARTY"};
static const char *const lab_regions[]={"ALL","KANTO","JOHTO","HOENN","SINNOH","UNOVA"};

static bool lab_visible(void) { return lab.open; }

void lab_menu_reset(void)
{
#ifdef CTR_CARDS
    extern void cards_reset(void);
    cards_reset();
#endif
    lab_cancel();
    memset(&lab,0,sizeof lab);
}

int lab_title_tick(int enter)
{
    if (enter || lab.result) {
        lab.open=lab.dirty=true;
        lab.result=0;
        if (!lab.initialized) {
            lab.initialized=true;
            lab.rules=(LabRules){.ai=ctr_difficulty+1,.pool=1};
            lab.sides[0]=lab.sides[1]=(LabSide){0,3,50,1,0,{0}};
        }
        lab.screen=LAB_RULES;
        graphics_event("lab open",lab.mode);
        return 1;
    }
    if (!lab.open) return 0;
    if (lab_session.phase==LS_LAUNCH) {
        lab_session.phase=LS_HOST;
        lab.open=false;
        graphics_event("lab battle",lab_match.format*10+lab_match.ai);
        return 2;
    }
    return 1;
}

static int wrap_lab(int n,int count)
{
    return (n%count+count)%count;
}

static const LabRules *lab_rules(void)
{
    return lab_session.phase==LS_SETUP || lab_session.phase==LS_ERROR ?
           &lab.rules : &lab_session.rules;
}

static void lab_catalogue(unsigned focus)
{
    static const unsigned end[]={0,151,251,386,493,649};
    unsigned lo=lab.region ? end[lab.region-1]+1 : 1;
    unsigned hi=lab.region ? end[lab.region] : LAB_SPECIES;
    lab.cursor=lab.count=0;
    for (unsigned sp=lo;sp<=hi;++sp) {
        if (lab.type && lab_type(sp,0)+1!=(unsigned)lab.type && lab_type(sp,1)+1!=(unsigned)lab.type)
            continue;
        int i=lab.count++;
        if (lab.alphabetical) {
            while (i && strcmp(lab_name(lab.list[i-1]),lab_name(sp))>0) {
                lab.list[i]=lab.list[i-1];
                --i;
            }
        }
        lab.list[i]=sp;
    }
    for (int i=0;i<lab.count;++i)
        if (lab.list[i]==focus) lab.cursor=i;
}

static void lab_team_open(int side)
{
    lab.screen=LAB_TEAM;
    lab.side=side;
    lab.option=lab.slot=0;
    LabSide *s=&lab.sides[side];
    if (lab_rules()->format && s->size<2) s->size=2;
}

static void lab_go(int quick)
{
    if (lab_session.phase==LS_INVITE) {
        lab_accept(lab.sides);
        return;
    }
    uint32_t seed=(uint32_t)svcGetSystemTick();
    lab_begin(lab.mode,&lab.rules,lab.sides,quick,seed);
    graphics_event("lab setup",lab.mode*10+quick);
}

static void lab_switch_mode(int mode)
{
    lab.mode=mode;
    lab.row=0;
    if (mode!=LAB_SOLO && lab.sides[0].mode==2) lab.sides[0].mode=0;
}

static void lab_setup_input(unsigned key,bool tap,int x,int y)
{
    bool invite=lab_session.phase==LS_INVITE;
    bool join=lab.mode==LAB_JOIN;
    if ((key&G_B) || (tap && y>=168 && x>=194)) {
        if (invite) lab_cancel();
        else lab.open=false;
        return;
    }
    if (!invite && ((key&(G_L|G_R)) || (tap && y<24))) {
        lab_switch_mode(tap ? (x<87 ? 0 : x<171 ? 1 : 2) :
                        wrap_lab(lab.mode+(key&G_L ? -1:1),3));
        return;
    }
    if (key&KEY_START || (tap && y>=168 && x<(join ? 194 : 96))) { lab_go(0); return; }
    if (!join && ((key&G_X) || (tap && y>=168))) { lab_go(1); return; }
    if (join) {
        if (key&G_A || (tap && y>=76 && y<111)) lab_go(0);
        else if (!lab_session.quick && ((key&G_Y) || (tap && y>=115 && y<157))) lab_team_open(0);
        return;
    }
    bool solo=lab.mode==LAB_SOLO;
    int rows=LAB_RULE_COUNT+(solo ? 2 : 1);
    if (key&G_UP) { lab.row=wrap_lab(lab.row-1,rows); return; }
    if (key&G_DOWN) { lab.row=wrap_lab(lab.row+1,rows); return; }
    if (tap && y>=LAB_RULE_TOP && y<LAB_TEAM_TOP-1) lab.row=(y-LAB_RULE_TOP)/LAB_RULE_STEP;
    else if (tap && y>=LAB_TEAM_TOP && y<166) lab.row=LAB_RULE_COUNT+(solo && x>=128);
    else if (tap) return;
    if (lab.row>=LAB_RULE_COUNT) {
        int side=lab.row-LAB_RULE_COUNT;
        if (tap || (key&G_A)) lab_team_open(side);
        else if (solo && (key&(G_LEFT|G_RIGHT))) lab.row=LAB_RULE_COUNT+!side;
        return;
    }
    if (!(key&(G_LEFT|G_RIGHT|G_A)) && !tap) return;
    int delta=(key&G_LEFT) || (tap && x<136) ? -1 : 1;
    LabRules *r=&lab.rules;
    uint8_t *field[]={&r->format,&r->ai,&r->pool,&r->weather,&r->room,&r->fast};
    const int counts[]={3,5,3,6,5,2};
    *field[lab.row]=wrap_lab(*field[lab.row]+delta,counts[lab.row]);
    if (r->format) for (int i=0;i<2;++i) if (lab.sides[i].size<2) lab.sides[i].size=2;
}

static void lab_team_input(unsigned key,bool tap,int x,int y)
{
    LabSide *s=&lab.sides[lab.side];
    if ((key&(G_B|KEY_START)) || (tap && y>=168)) { lab.screen=LAB_RULES; return; }
    int rows=s->mode==2 ? 1 : 6;
    if (key&G_UP) lab.option=wrap_lab(lab.option-1,rows);
    if (key&G_DOWN) lab.option=wrap_lab(lab.option+1,rows);
    if (tap && y>=26 && y<126) {
        lab.option=(y-26)/20;
        if (lab.option>=rows) { lab.option=0; return; }
    } else if (tap && y>=128 && y<167 && rows>1) {
        if (x<5 || x>=251) return;
        lab.slot=(x-5)/41;
        if (lab.slot>=s->size) s->size=lab.slot+1;
        lab.option=5;
    } else if (tap) return;
    int delta=(key&G_LEFT) || (tap && x<136) ? -1 : 1;
    if (lab.option==5) {
        if (key&(G_LEFT|G_RIGHT)) lab.slot=wrap_lab(lab.slot+delta,s->size);
        if (tap || (key&G_A)) {
            s->mode=1;
            lab.screen=LAB_DEX;
            lab_catalogue(s->picks[lab.slot]);
        }
        return;
    }
    if (!tap && !(key&(G_LEFT|G_RIGHT|G_A))) return;
    switch (lab.option) {
    case 0: s->mode=wrap_lab(s->mode+delta,lab.side || lab.mode!=LAB_SOLO ? 2 : 3); break;
    case 1: {
        int min=1+!!lab_rules()->format;
        s->size=min+wrap_lab(s->size-min+delta,7-min);
        if (lab.slot>=s->size) lab.slot=s->size-1;
        break;
    }
    case 2: s->level=5*(1+wrap_lab(s->level/5-1+delta,20)); break;
    case 3: s->items^=1; break;
    case 4: s->varied^=1; break;
    }
}

static void lab_pick(unsigned sp)
{
    LabSide *s=&lab.sides[lab.side];
    s->picks[lab.slot]=sp;
    graphics_event("lab pick",sp);
    if (++lab.slot>=s->size) {
        lab.slot=0;
        lab.screen=LAB_TEAM;
    }
}

static void lab_dex_input(unsigned key,bool tap,int x,int y)
{
    if ((key&G_B) || (tap && y>=168 && x>=199)) { lab.screen=LAB_TEAM; return; }
    if ((key&G_X) || (tap && y<25)) {
        lab.screen=LAB_FILTER;
        lab.filter=lab.region;
        return;
    }
    if ((key&G_Y) || (tap && y>=168 && x>=129)) { lab_pick(0); return; }
    if (!lab.count) return;
    int page=lab.cursor/LAB_PAGE;
    if (tap && y>=27 && y<163) {
        if (x<2 || x>=254) return;
        int n=page*LAB_PAGE+(y-27)/34*7+(x-2)/36;
        if (n<lab.count) lab_pick(lab.list[n]);
        return;
    }
    if (key&G_A) { lab_pick(lab.list[lab.cursor]); return; }
    int delta=key&G_LEFT ? -1 : key&G_RIGHT ? 1 : key&G_UP ? -7 : key&G_DOWN ? 7 : 0;
    if ((key&(G_L|G_R)) || (tap && y>=168)) {
        int step=(key&G_L) || (tap && x<64) ? -1 : 1;
        page=wrap_lab(page+step,(lab.count+LAB_PAGE-1)/LAB_PAGE);
        lab.cursor=page*LAB_PAGE+lab.cursor%LAB_PAGE;
        if (lab.cursor>=lab.count) lab.cursor=lab.count-1;
    } else if (delta) lab.cursor=wrap_lab(lab.cursor+delta,lab.count);
}

static void lab_filter_input(unsigned key,bool tap,int x,int y)
{
    if ((key&(G_B|G_X|KEY_START)) || (tap && y>=168 && x>=124)) { lab.screen=LAB_DEX; return; }
    if (key&G_LEFT) lab.filter=wrap_lab(lab.filter-1,24);
    if (key&G_RIGHT) lab.filter=wrap_lab(lab.filter+1,24);
    if (key&G_UP) lab.filter=wrap_lab(lab.filter-3,24);
    if (key&G_DOWN) lab.filter=wrap_lab(lab.filter+3,24);
    if (tap && y>=26 && y<68) lab.filter=(y-26)/21*3+x*3/256;
    else if (tap && y>=74 && y<164) lab.filter=6+(y-74)/15*3+x*3/256;
    else if (tap && y<168) return;
    if (key&G_Y || (tap && y>=168)) lab.alphabetical=!lab.alphabetical;
    else if (key&G_A || tap) {
        if (lab.filter<6) lab.region=lab.filter;
        else lab.type=lab.filter-6;
    } else return;
    lab_catalogue(0);
}

static bool lab_poll(unsigned raw,unsigned down,int x,int y)
{
    int phase=lab_session.phase;
    if (phase!=LS_SETUP) lab_session_poll();
    if (!lab.open) {
        if (phase==LS_HOST || phase==LS_DONE || phase==LS_ERROR) {
            if (lab_session.phase==LS_DONE || lab_session.phase==LS_ERROR) lab.result=1;
        }
        return false;
    }
    if (lab.previous!=lab_session.phase) {
        lab.dirty=true;
        lab.previous=lab_session.phase;
    }
    if (!(raw&(G_UP|G_DOWN|G_LEFT|G_RIGHT)) || down) lab.repeat=0;
    else if (++lab.repeat>=18 && !(lab.repeat%5)) down|=raw&(G_UP|G_DOWN|G_LEFT|G_RIGHT);
    bool tap=down&G_TOUCH;
    if (down) lab.dirty=true;
    switch (lab_session.phase) {
    case LS_SETUP: case LS_INVITE:
        if (lab.screen==LAB_TEAM) lab_team_input(down,tap,x,y);
        else if (lab.screen==LAB_DEX) lab_dex_input(down,tap,x,y);
        else if (lab.screen==LAB_FILTER) lab_filter_input(down,tap,x,y);
        else lab_setup_input(down,tap,x,y);
        break;
    case LS_SEARCH: case LS_WAIT:
        if ((down&G_B) || (tap && y>=168)) lab_cancel();
        break;
    case LS_ERROR: case LS_DONE:
        if (!lab_result_pending() && ((down&(G_A|G_B)) || tap)) {
            lab_cancel();
            lab.screen=LAB_RULES;
        }
        break;
    }
    return true;
}
#include "draw.inc"
