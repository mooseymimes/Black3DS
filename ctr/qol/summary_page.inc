/* Summary editor: an extra tab for EVs, IVs, nature and ability.
 * Appended to p_status.c by summary.py. Nothing here runs unless the
 * Quality of Life switch is on and the Pokemon belongs to the player.
 * Edits stay in sum.now until Apply writes them with the game's setters. */
#include "summary_rules.h"

struct PersonalData;

extern int ctr_qol_summary(void);
extern int bw_overlay_is_loaded(int id);
void BMP_FillRect(struct Bmp *bmp, u32 x, u32 y, u32 w, u16 h, u8 value);
void BMP_Clear(struct Bmp *bmp, u8 value);
u32 POKE_PERSONAL_GetParam(const struct PersonalData *data, u32 field);
void DC_FlushRange(void *startAddr, unsigned long nBytes);
void GX_LoadOBJ(const void *pSrc, u32 offset, u32 szByte);
void ctr_sum_top_setup(PStatusWork *wk, PStaSkillWork *work);
void ctr_sum_top_free(PStaSkillWork *work);
void ctr_sum_top_show(PStatusWork *wk, PStaSkillWork *work);
void ctr_sum_top_hide(PStaSkillWork *work);
void ctr_sum_top_print(PStatusWork *wk, PStaSkillWork *work, int ability);
int ctr_sum_top_flush(PStatusWork *wk, PStaSkillWork *work);
void ctr_sum_sub_hide(PStaSubWork *work, unsigned *saved);
void ctr_sum_sub_show(PStaSubWork *work, unsigned saved);
const void *ctr_sum_info_screen(PStaInfoWork *work);

enum { WIN_HEAD, WIN_NATURE, WIN_STAT, WIN_ABILITY=WIN_STAT+SUM_STATS, WIN_FOOT, WIN_COUNT };
enum { HIT_NONE, HIT_EV, HIT_IV, HIT_NATURE_L, HIT_NATURE_R, HIT_ABILITY_L, HIT_ABILITY_R,
       HIT_APPLY, HIT_CANCEL, HIT_MINUS, HIT_PLUS, HIT_TRACK };
/* Text palette 14: 1 dark, 2 grey, 3/4 red, 5/6 blue, 15 white. */
enum { INK_WHITE=0x3c40, INK_DARK=0x440, INK_RED=0xc80, INK_UP=0x3c60, INK_DOWN=0x3ca0,
       INK_GREY=0x820, INK_BUTTON=0x3c20 };
enum { SE_TAB=1637, SE_APPLY=1606, SE_CANCEL=1361 };

static struct {
    int on;                     /* the tab exists on this visit */
    int open, shown;            /* windows made; page on screen */
    int mode, hit, stat, held;
    int top, ability_text;      /* top-screen redraw: 0 idle, 1 wanted, 2 queued */
    int applied;
    unsigned dirty, sprites;
    SumEdit was, now;
    void *preview;
    struct ClactActor *tab;
    u32 chr;
    struct BmpWin *win[WIN_COUNT];
} sum;

static const u8 sum_ev_id[SUM_STATS]={0x0D,0x0E,0x0F,0x11,0x12,0x10};
static const u8 sum_iv_id[SUM_STATS]={0x46,0x47,0x48,0x4A,0x4B,0x49};
/* Index used by POKE_TOOL_GetNatureModifier; HP has none. */
static const u8 sum_nature_id[SUM_STATS]={0,1,2,3,4,5};
static const char *const sum_nature[SUM_NATURES]={
    "Hardy","Lonely","Brave","Adamant","Naughty","Bold","Docile","Relaxed","Impish",
    "Lax","Timid","Hasty","Serious","Jolly","Naive","Modest","Mild","Quiet","Bashful",
    "Rash","Calm","Gentle","Sassy","Careful","Quirky"};

/* The stats page asks for its Pokemon here, so it can show the preview. */
void *ctr_sum_source(PStatusWork *wk)
{
    return sum.open ? sum.preview : P_STATUS_GetPokeParaSource(wk);
}

static int sum_owned(PStatusWork *wk)
{
    PStatusProcParam *p=wk->param;
    int box=bw_overlay_is_loaded(170);
    if (!ctr_qol_summary() || !p->config || !p->ppd || p->mode || bw_overlay_is_loaded(134)) return 0;
    if (p->ppt==1) return p->ppd==GAME_DATA_GetMyParty(p->config) && (box || p->canUseButtons==1);
    return p->ppt==2 && box;
}

/* ---- Pokemon data ---- */

static void sum_read(void *pp, SumEdit *e)
{
    int i;
    struct PersonalData *species=POKE_TOOL_GetPersonalData(
        (u16)POKE_TOOL_GetPartyValue(pp,5,0),(u16)POKE_TOOL_GetPartyValue(pp,111,0));
    MI_CpuFill8(e,0,sizeof *e);
    for (i=0;i<SUM_STATS;i++) {
        e->value[SUM_EV][i]=(u8)POKE_TOOL_GetPartyValue(pp,sum_ev_id[i],0);
        e->value[SUM_IV][i]=(u8)POKE_TOOL_GetPartyValue(pp,sum_iv_id[i],0);
    }
    e->nature=(u8)POKE_TOOL_GetPartyValue(pp,112,0);
    sum_abilities(e,POKE_TOOL_GetPartyValue(pp,10,0),POKE_TOOL_GetPartyValue(pp,113,0),
                  POKE_PERSONAL_GetParam(species,0x1A),POKE_PERSONAL_GetParam(species,0x1B),
                  POKE_PERSONAL_GetParam(species,0x1C));
}

static void sum_write_box(void *box)
{
    int i;
    if (sum_changed(&sum.now,&sum.was,SUM_EV)) {
        /* The setter trims a value to the room left out of 510. Clear all
         * six first, or a valid new spread could be cut by the old one. */
        for (i=0;i<SUM_STATS;i++) POKE_TOOL_SetBoxValue(box,sum_ev_id[i],0);
        for (i=0;i<SUM_STATS;i++) POKE_TOOL_SetBoxValue(box,sum_ev_id[i],sum.now.value[SUM_EV][i]);
    }
    if (sum_changed(&sum.now,&sum.was,SUM_IV))
        for (i=0;i<SUM_STATS;i++) POKE_TOOL_SetBoxValue(box,sum_iv_id[i],sum.now.value[SUM_IV][i]);
    if (sum.now.nature!=sum.was.nature) POKE_TOOL_SetBoxValue(box,112,sum.now.nature);
    if (sum.now.ability!=sum.was.ability) {
        POKE_TOOL_SetBoxValue(box,10,sum.now.id[sum.now.ability]);
        POKE_TOOL_SetBoxValue(box,113,sum.now.hidden[sum.now.ability]);
    }
}

static void sum_write_party(void *pp)
{
    u32 decoded=POKE_TOOL_DecodePartyParam(pp);
    sum_write_box(POKE_TOOL_CastToBoxParam(pp));
    POKE_TOOL_EncodePartyParam(pp,decoded);
    POKE_TOOL_RecalcParam(pp);
}

/* Always start from the real Pokemon, so moving a slider back and forth
 * cannot add up HP changes. */
static void sum_rebuild(PStatusWork *wk)
{
    MI_CpuCopy8(P_STATUS_GetPokeParaSource(wk),sum.preview,POKE_TOOL_GetPartyParamSize());
    POKE_TOOL_DecodePartyParam(sum.preview);
    if (sum_dirty(&sum.now,&sum.was)) sum_write_party(sum.preview);
}

static void sum_apply(PStatusWork *wk)
{
    if (wk->param->ppt==2) sum_write_box(P_STATUS_GetPokePara(wk));
    sum_write_party(P_STATUS_GetPokeParaSource(wk));
    sum_read(P_STATUS_GetPokeParaSource(wk),&sum.was);
    sum.now=sum.was;
}

/* ---- Drawing ---- */

static void sum_text_buf(struct Bmp *bmp, struct Strbuf *text, void *font, int x, int y, int color, int align)
{
    /* align: 0 left, 1 centre, 2 right */
    if (align) x-=(int)PRINTSYS_MeasureWidestLine(text,font,0)*align/2;
    PRINTSYS_PrintColor(bmp,x,(s16)y,text,font,(u16)color);
}

static void sum_text(PStatusWork *wk, struct Bmp *bmp, const char *s, int x, int y, int color, int align)
{
    u16 chars[24];
    struct Strbuf *text=STRBUF_Create(24,wk->heapId);
    int n=0;
    while (s[n] && n<23) { chars[n]=(u8)s[n]; n++; }
    chars[n]=0xFFFF;
    STRBUF_SetString(text,chars);
    sum_text_buf(bmp,text,wk->font,x,y,color,align);
    STRBUF_Delete(text);
}

static char *sum_number(char *at, int value)
{
    if (value>=100) *at++=(char)('0'+value/100);
    if (value>=10) *at++=(char)('0'+value/10%10);
    *at++=(char)('0'+value%10);
    *at=0;
    return at;
}

static void sum_button(struct Bmp *bmp, int x, int w, int fill, int edge)
{
    BMP_FillRect(bmp,x+1,1,w-2,14,(u8)edge);
    BMP_FillRect(bmp,x,2,w,12,(u8)edge);
    BMP_FillRect(bmp,x+1,2,w-2,12,(u8)fill);
}

static void sum_arrow(struct Bmp *bmp, int x, int right, int color)
{
    int i;
    for (i=0;i<5;i++) BMP_FillRect(bmp,right ? x+i : x+4-i,3+i,1,(u16)(10-2*i),(u8)color);
}

static void sum_draw(PStatusWork *wk, int w)
{
    struct Bmp *bmp=BMP_WIN_GetBmp(sum.win[w]);
    char s[24], *at;
    int i;
    BMP_Clear(bmp,0);
    if (w==WIN_HEAD) {
        for (i=0;i<2;i++) {
            sum_button(bmp,6+i*34,30,sum.mode==i ? 5 : 1,sum.mode==i ? 15 : 2);
            sum_text(wk,bmp,i ? "IVs" : "EVs",21+i*34,0,sum.mode==i ? INK_WHITE : INK_GREY,1);
        }
        if (sum.mode==SUM_EV) {
            at=sum_number(s,sum_total(&sum.now));
            *at++='/'; sum_number(at,SUM_EV_TOTAL);
            sum_text(wk,bmp,s,140,0,sum_total(&sum.now)>=SUM_EV_TOTAL ? INK_UP : INK_WHITE,2);
        }
    } else if (w==WIN_NATURE) {
        sum_text(wk,bmp,"Nature",8,0,INK_WHITE,0);
        sum_arrow(bmp,82,0,1);
        sum_text(wk,bmp,sum_nature[sum.now.nature%SUM_NATURES],112,0,
                 sum.now.nature==sum.was.nature ? INK_DARK : INK_RED,1);
        sum_arrow(bmp,137,1,1);
    } else if (w<WIN_ABILITY) {
        int stat=w-WIN_STAT, value=sum.now.value[sum.mode][stat], knob=sum_track_pos(sum.mode,value);
        int bias=stat ? POKE_TOOL_GetNatureModifier(sum.now.nature,sum_nature_id[stat]) : 0;
        P_STATUS_PrintMsgToWin(wk,sum.win[w],110+stat,8,0,bias>0 ? INK_UP : bias<0 ? INK_DOWN : INK_WHITE);
        sum_number(s,value);
        sum_text(wk,bmp,s,97,0,value==sum.was.value[sum.mode][stat] ? INK_DARK : INK_RED,2);
        for (i=0;i<2;i++) {
            int x=i ? 237 : 100;
            sum_button(bmp,x,13,1,2);
            BMP_FillRect(bmp,x+3,7,7,2,15);
            if (i) BMP_FillRect(bmp,x+5,5,2,7,15);
        }
        BMP_FillRect(bmp,SUM_TRACK_X-1,6,SUM_TRACK_W+2,5,2);
        BMP_FillRect(bmp,SUM_TRACK_X,7,SUM_TRACK_W,3,15);
        if (knob>SUM_TRACK_X) BMP_FillRect(bmp,SUM_TRACK_X,7,knob-SUM_TRACK_X,3,5);
        BMP_FillRect(bmp,knob-2,2,5,13,1);
        BMP_FillRect(bmp,knob-1,3,3,11,15);
    } else if (w==WIN_ABILITY) {
        void *names=MSGDATA_CreateFromArchive(0,2,182,wk->heapId);
        struct Strbuf *text=MSGDATA_AllocString(names,sum.now.id[sum.now.ability]);
        sum_text(wk,bmp,"Ability",8,0,INK_WHITE,0);
        sum_text_buf(bmp,text,wk->font,162,0,sum.now.ability==sum.was.ability ? INK_DARK : INK_RED,1);
        STRBUF_Delete(text);
        MSGDATA_Delete(names);
        i=sum.now.abilities>1 ? 1 : 2;
        sum_arrow(bmp,80,0,i);
        sum_arrow(bmp,240,1,i);
        if (sum.now.hidden[sum.now.ability]) sum_text(wk,bmp,"*",228,0,INK_DARK,1);
    } else {
        int dirty=sum_dirty(&sum.now,&sum.was);
        if (sum.applied && !dirty) sum_text(wk,bmp,"Applied",8,0,INK_WHITE,0);
        else if (dirty) sum_text(wk,bmp,"Not applied",8,0,INK_UP,0);
        sum_button(bmp,100,68,dirty ? 5 : 1,dirty ? 15 : 2);
        sum_text(wk,bmp,"Apply",134,0,dirty ? INK_WHITE : INK_GREY,1);
        sum_button(bmp,178,68,1,dirty ? 15 : 2);
        sum_text(wk,bmp,"Cancel",212,0,dirty ? INK_WHITE : INK_GREY,1);
    }
}

static void sum_flush(PStatusWork *wk)
{
    int i;
    /* The stat names go through the shared print queue. */
    if (!sum.dirty) return;
    for (i=0;i<WIN_COUNT;i++) if (sum.dirty>>i&1) sum_draw(wk,i);
    while (!PRINTSYS_QUE_IsFinished(wk->printQue)) PRINTSYS_QUE_Main(wk->printQue);
    for (i=0;i<WIN_COUNT;i++) {
        if (!(sum.dirty>>i&1)) continue;
        BMP_WIN_TransferChars(sum.win[i]);
        BMP_WIN_MakeScreen(sum.win[i]);
    }
    BG_SYS_MarkTileDirty(1);
    sum.dirty=0;
}

/* Build the page from the tiles of the information page: dark label
 * column, light value panel, and the untouched name box at the top right. */
static void sum_background(PStatusWork *wk)
{
    static u16 map[32*24];
    int x,y;
    MI_CpuCopy8(ctr_sum_info_screen(wk->infoWork),map,sizeof map);
    for (y=0;y<21;y++) for (x=0;x<32;x++) {
        int line=y>=5 && y<19 && (y&1)==0;
        u16 dark=line ? 0x15 : 0x0D, edge=line ? 0x17 : 0x0F, light=line ? 0x18 : 0x10;
        if (y<4 && x>=19) continue;
        if (y==4 && x>=19) { map[y*32+x]=map[y*32+31]; continue; }
        if (y==4 || (y<4 && x==18)) map[y*32+x]=0;
        else if (y<2 || y>=19) map[y*32+x]=dark;
        else map[y*32+x]=x<9 ? dark : x==9 ? edge : light;
    }
    BG_SYS_DrawTileEx(2,0,0,32,24,map,0,0,32,24);
    BG_SYS_MarkTileDirty(2);
}

/* ---- Page life cycle, called from the page switches ---- */

static void sum_setup(PStatusWork *wk)
{
    int i;
    sum.preview=GFL_HEAP_Alloc(wk->heapId,POKE_TOOL_GetPartyParamSize(),1,_SourceFileName,1);
    sum_read(P_STATUS_GetPokeParaSource(wk),&sum.was);
    sum.now=sum.was;
    sum_rebuild(wk);
    sum.open=1;
    sum.win[WIN_HEAD]=BMP_WIN_Create(1,0,0,18,2,14,1);
    sum.win[WIN_NATURE]=BMP_WIN_Create(1,0,2,18,2,14,1);
    for (i=0;i<SUM_STATS;i++) sum.win[WIN_STAT+i]=BMP_WIN_Create(1,0,5+2*i,32,2,14,1);
    sum.win[WIN_ABILITY]=BMP_WIN_Create(1,0,17,32,2,14,1);
    sum.win[WIN_FOOT]=BMP_WIN_Create(1,0,19,32,2,14,1);
    sum.dirty=(1u<<WIN_COUNT)-1;
    sum.top=sum.ability_text=sum.hit=sum.held=sum.applied=0;
    ctr_sum_top_setup(wk,wk->skillWork);
}

static void sum_free(PStatusWork *wk)
{
    int i;
    if (!sum.open) return;
    for (i=0;i<WIN_COUNT;i++) BMP_WIN_Delete(sum.win[i]);
    ctr_sum_top_free(wk->skillWork);
    GFL_HEAP_Free(sum.preview);
    sum.preview=0;
    sum.open=0;
}

static void sum_restore(PStatusWork *wk)
{
    if (!sum.shown) return;
    sum.shown=0;
    BG_SYS_SetTileEntry(1,0,0,0,18,21,16);
    BG_SYS_SetTileEntry(1,0,18,5,14,16,16);
    BG_SYS_SetPlaneVisible(0,1);
    ctr_sum_sub_show(wk->subWork,sum.sprites);
    ctr_sum_top_hide(wk->skillWork);
    if (sum.tab) CLACT_SetActorAnimSeq(sum.tab,2);
}

static void sum_show(PStatusWork *wk)
{
    sum_background(wk);
    BG_SYS_SetTileEntry(1,0,18,5,14,16,16);
    ctr_sum_sub_hide(wk->subWork,&sum.sprites);
    /* With no Pokemon the 3D layer is empty. Off, the page can use the
     * fast menu renderer. */
    BG_SYS_SetPlaneVisible(0,0);
    sum_flush(wk);
    ctr_sum_top_show(wk,wk->skillWork);
    if (sum.tab) CLACT_SetActorAnimSeq(sum.tab,5);
    sum.shown=1;
}

/* ---- Input ---- */

static int sum_find(PStatusWork *wk, int x, int y)
{
    int row;
    if (y<18) {
        if (x>=3 && x<38) return HIT_EV;
        if (x>=38 && x<73) return HIT_IV;
    } else if (y<36) {
        if (x>=66 && x<98) return HIT_NATURE_L;
        if (x>=118 && x<152) return HIT_NATURE_R;
    } else if (y>=40 && y<136) {
        row=(y-40)/16;
        sum.stat=row;
        if (x>=96 && x<114) return HIT_MINUS;
        if (x>=235) return HIT_PLUS;
        if (x>=114 && x<235) return HIT_TRACK;
    } else if (y>=136 && y<152) {
        if (x>=72 && x<104) return HIT_ABILITY_L;
        if (x>=226) return HIT_ABILITY_R;
    } else if (y>=152 && y<168) {
        if (x>=98 && x<172) return HIT_APPLY;
        if (x>=176 && x<250) return HIT_CANCEL;
    }
    return HIT_NONE;
}

static void sum_edited(PStatusWork *wk, unsigned windows)
{
    sum_rebuild(wk);
    sum.applied=0;
    sum.dirty|=windows|1u<<WIN_HEAD|1u<<WIN_FOOT;
    if (!sum.top) sum.top=1;
    else if (sum.top==2) sum.top=3;     /* changed again while printing */
}

static void sum_main(PStatusWork *wk)
{
    const unsigned stats=((1u<<SUM_STATS)-1)<<WIN_STAT;
    int x=(int)wk->tpX, y=(int)wk->tpY, down=TOUCHPANEL_GetTrg()==1, repeat;
    if (down) {
        sum.hit=sum_find(wk,x,y);
        sum.held=0;
        if (sum.hit) wk->inputType=1;
    } else if (TOUCHPANEL_GetCont()!=1) sum.hit=HIT_NONE;
    else sum.held++;
    repeat=down || (sum.held>=20 && sum.held%3==0);

    switch (sum.hit) {
    case HIT_EV:
    case HIT_IV:
        if (down && sum.mode!=sum.hit-HIT_EV) {
            sum.mode=sum.hit-HIT_EV;
            sum.dirty|=stats|1u<<WIN_HEAD;
            GFL_USE_PlaySeDefaultVolume(SE_TAB);
        }
        break;
    case HIT_NATURE_L:
    case HIT_NATURE_R:
        if (down || (sum.held>=20 && sum.held%8==0)) {
            sum.now.nature=(u8)sum_step(sum.now.nature,SUM_NATURES,sum.hit==HIT_NATURE_R ? 1 : -1);
            sum_edited(wk,stats|1u<<WIN_NATURE);
            GFL_USE_PlaySeDefaultVolume(SE_TAB);
        }
        break;
    case HIT_ABILITY_L:
    case HIT_ABILITY_R:
        if (down && sum.now.abilities>1) {
            sum.now.ability=(u8)sum_step(sum.now.ability,sum.now.abilities,sum.hit==HIT_ABILITY_R ? 1 : -1);
            sum.ability_text=1;
            sum_edited(wk,1u<<WIN_ABILITY);
            GFL_USE_PlaySeDefaultVolume(SE_TAB);
        }
        break;
    case HIT_MINUS:
    case HIT_PLUS:
        if (repeat && sum_set(&sum.now,sum.mode,sum.stat,
                sum.now.value[sum.mode][sum.stat]+(sum.hit==HIT_PLUS ? 1 : -1)))
            sum_edited(wk,1u<<(WIN_STAT+sum.stat));
        break;
    case HIT_TRACK:
        if (sum_set(&sum.now,sum.mode,sum.stat,sum_track_value(sum.mode,x)))
            sum_edited(wk,1u<<(WIN_STAT+sum.stat));
        break;
    case HIT_APPLY:
    case HIT_CANCEL:
        if (down && sum_dirty(&sum.now,&sum.was)) {
            int apply=sum.hit==HIT_APPLY;
            if (sum.now.ability!=sum.was.ability) sum.ability_text=1;
            if (apply) sum_apply(wk); else sum.now=sum.was;
            sum_edited(wk,(1u<<WIN_COUNT)-1);
            sum.applied=apply;
            GFL_USE_PlaySeDefaultVolume(apply ? SE_APPLY : SE_CANCEL);
        }
        break;
    }
    sum_flush(wk);
    if (sum.top>=2 && ctr_sum_top_flush(wk,wk->skillWork)) sum.top-=2;
    if (sum.top==1 && PRINTSYS_QUE_IsFinished(wk->printQue)==1) {
        ctr_sum_top_print(wk,wk->skillWork,sum.ability_text);
        sum.ability_text=0;
        sum.top=2;
    }
}

/* ---- Tab ---- */

static void sum_put(u8 *tiles, int x, int y, int v)
{
    u8 *p=tiles+(y/8*3+x/8)*32+y%8*4+x%8/2;
    *p=x&1 ? (u8)((*p&15)|v<<4) : (u8)((*p&240)|v);
}

/* The ribbon tab's frame with three sliders in place of the ribbon. */
static void sum_tab_icon(void)
{
    static u8 tiles[6*32];
    static const u8 knob[3]={7,11,8};
    u32 base=CLACT_GetCharacterVramAddress(sum.chr,0);
    int x,y,i;
    for (y=0;y<16;y++) for (x=0;x<24;x++) {
        int ring=x-3<y-2 ? x-3 : y-2;
        sum_put(tiles,x,y,ring<0 ? 0 : ring==1 ? 6 : ring==0 || ring==2 ? 9 : 1);
    }
    for (i=0;i<3;i++) {
        for (x=6;x<=14;x++) sum_put(tiles,x,7+i*3,7);
        for (y=-1;y<=1;y++) for (x=0;x<2;x++) sum_put(tiles,knob[i]+x,7+i*3+y,6);
    }
    DC_FlushRange(tiles,sizeof tiles);
    GX_LoadOBJ(tiles,base+48*32,96);
    GX_LoadOBJ(tiles+96,base+52*32,96);
}

static void sum_open(PStatusWork *wk)
{
    struct ActorInitParam init;
    void *arc;
    MI_CpuFill8(&sum,0,sizeof sum);
    if (!sum_owned(wk)) return;
    arc=ARC_TOOL_CreateHandle(78,wk->heapId);
    sum.chr=(u32)CLACT_RegisterCharacter(arc,11,0,0,wk->heapId);
    ARC_TOOL_DeleteHandle(arc);
    if (sum.chr==(u32)-1) return;
    sum_tab_icon();
    init.x=80; init.y=168; init.anim_seq=2; init.draw_priority=10; init.bg_priority=0;
    sum.tab=CLACT_CreateActor(wk->clunit,sum.chr,wk->objRes[PSTATUS_RES_PLTT_START],
                             wk->objRes[PSTATUS_RES_CELL_START],&init,0,wk->heapId);
    if (!sum.tab) { CLACT_ReleaseCharacter(sum.chr); return; }
    CLACT_SetActorAutoAnim(sum.tab,1);
    CLACT_SetActorDrawEnable(sum.tab,0);
    sum.on=1;
}

static void sum_close(PStatusWork *wk)
{
    sum_free(wk);
    if (!sum.on) return;
    CLACT_DeleteActor(sum.tab);
    CLACT_ReleaseCharacter(sum.chr);
    sum.on=0;
}

/* Four tabs need a tighter row. Without ribbons the free third place is used. */
static void sum_tabs(PStatusWork *wk)
{
    static const u8 plain[6]={0,40,80,124,144,168}, tight[6]={0,33,66,138,154,175};
    const u8 *at=wk->hasRibbon ? tight : plain;
    int i;
    if (!sum.on) return;
    for (i=0;i<6;i++) CLACT_SetActorPosAxis(wk->buttonActor[i],at[i],0);
    CLACT_SetActorPosAxis(sum.tab,wk->hasRibbon ? 99 : 80,0);
    CLACT_SetActorDrawEnable(sum.tab,wk->isEgg==0 && wk->isInputEnabled);
}

static int sum_hit(PStatusWork *wk, const struct TpHitTable *rects)
{
    static const u8 tight[7]={0,33,66,99,136,153,175};
    u8 table[40];
    int i, hit;
    if (!sum.on) return TOUCHPANEL_HitTrg((const TouchHitTable *)rects);
    if (!wk->hasRibbon) {
        hit=TOUCHPANEL_HitTrg((const TouchHitTable *)rects);
        return hit==2 ? 8 : hit;
    }
    for (i=0;i<7;i++) {
        table[i*4]=168; table[i*4+1]=192;
        table[i*4+2]=tight[i]; table[i*4+3]=i<6 ? tight[i+1] : 197;
    }
    MI_CpuCopy8(rects->rect+6*4,table+7*4,12);     /* X, B and the end mark */
    hit=TOUCHPANEL_HitTrg((const TouchHitTable *)table);
    return hit<3 ? hit : hit==3 ? 8 : hit-1;
}

static int sum_next(PStatusWork *wk, int last)
{
    return wk->page<last ? wk->page+1 : sum.on && wk->page==last ? CTR_SUM_PAGE : wk->page;
}
