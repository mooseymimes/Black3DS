/* DS-size RGBA. Draw into a private image so a capture or a scene change
 * can never see our controls in the game's own framebuffers. */
static u32 lower_panel[192][256];
static u32 (*panel)[256]=lower_panel;
#define RGB8(r,g,b) (0xff000000u|((b)<<16)|((g)<<8)|(r))
#define INK RGB8(14,16,23)
#define PAPER RGB8(250,252,255)
#define SKY RGB8(88,232,246)
#define SILVER RGB8(186,197,209)

static void box(int x,int y,int w,int h,u32 ink)
{
    for (int j=y; j<y+h; ++j)
        for (int i=x; i<x+w; ++i) panel[j][i]=ink;
}

static void bevel(int x,int y,int w,int h,int cut,u32 ink)
{
    for (int j=0; j<h; ++j) {
        int edge = j<cut ? cut-j : j>=h-cut ? j-h+cut+1 : 0;
        box(x+edge,y+j,w-2*edge,1,ink);
    }
}

static void label(int x,int y,const char *s,int scale,u32 color)
{
    /* Columns, low bit at the top. */
    static const u8 type[][5] = {
        {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},
        {127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},
        {62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},
        {32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
        {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},
        {127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},
        {38,73,73,73,50},{1,1,127,1,1},{63,64,64,64,63},
        {31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
        {3,4,120,4,3},{97,81,73,69,67},
        {62,81,73,69,62},{0,66,127,64,0},{98,81,73,73,70},
        {34,65,73,73,54},{24,20,18,127,16},{39,69,69,69,57},
        {62,73,73,73,50},{1,113,9,5,3},{54,73,73,73,54},
        {38,73,73,73,62},{99,19,8,100,99},{0,0,36,0,0},
        {0,0,64,0,0},{34,20,8,20,34},{0,0,0,0,0},
        {8,8,8,8,8},{0,0,3,0,0},{32,16,8,4,2},{2,1,81,9,6}
    };
    for (; *s; ++s,x+=6*scale) {
        int n = *s>='A' && *s<='Z' ? *s-'A' : *s>='0' && *s<='9' ? 26+*s-'0' :
                *s=='%' ? 36 : *s==':' ? 37 : *s=='.' ? 38 : *s=='x' ? 39 :
                *s=='-' ? 41 : *s==39 ? 42 : *s=='/' ? 43 : *s=='?' ? 44 : 40;
        for (int i=0; i<5; ++i)
            for (int j=0; j<7; ++j)
                if ((type[n][i]>>j)&1) box(x+i*scale,y+j*scale,scale,scale,color);
    }
}

static void sliders(int x,int y)
{
    for (int i=0; i<3; ++i) {
        box(x+5*i+1,y,1,11,SILVER);
        box(x+5*i,y+(int[]){6,1,4}[i],3,4,SKY);
    }
}

static void cap(int x,const char *key)
{
    bevel(x,173,13,13,3,PAPER);
    label(x+4,176,key,1,INK);
}

static void level_bars(int x,int y,unsigned level,u32 color,u32 dim)
{
    for (unsigned i=0; i<DIFFICULTIES; ++i) {
        int h=3+3*(int)i;
        box(x+5*(int)i,y+12-h,3,h,i<=level ? color : dim);
    }
}

static void footer_button(int x,int w)
{
    bevel(x,169,w,21,4,INK);
    bevel(x+1,170,w-2,19,3,SILVER);
    bevel(x+2,171,w-4,17,2,RGB8(48,52,60));
}

static void pause_buttons(void)
{
    footer_button(8,97);
    cap(13,"Y");
    sliders(32,174);
    label(50,176,"GRAPHICS",1,PAPER);
    footer_button(109,107);
    cap(114,"R");
    level_bars(130,173,ctr_difficulty,SKY,RGB8(116,126,137));
    label(152,176,"DIFFICULTY",1,PAPER);
}

static void arrow(int x,int y,int dir,u32 color)
{
    for (int i=-4; i<=4; ++i)
        box(x-dir*abs(i),y+i,3,1,color);
}

static void graphics_tab(int x,int w,const char *name,bool selected)
{
    bevel(x,4,w,16,3,selected ? SKY : RGB8(64,68,75));
    label(x+w/2-3*(int)strlen(name),9,name,1,selected ? INK : PAPER);
}

static void settings_background(void)
{
    box(0,0,256,192,INK);
    box(0,24,256,144,RGB8(234,238,242));
    for (int i=0; i<256; i+=8) box(i,24,1,144,RGB8(207,215,223));
    for (int i=24; i<168; i+=8) box(0,i,256,1,RGB8(207,215,223));
    box(0,23,256,2,SKY);
    for (int i=-5; i<=5; ++i) {
        box(235+i,179+i,3,2,RGB8(255,54,42));
        box(235-i,179+i,3,2,RGB8(255,54,42));
    }
}

static void difficulty_footer(const char *help)
{
    if (difficulty.failed) help="SAVE FAILED. CHECK YOUR SD CARD.";
    label(128-3*(int)strlen(help),154,help,1,difficulty.failed ? RGB8(162,34,29) : INK);
    bevel(6,170,99,19,3,RGB8(49,55,67));
    cap(27,"A"); label(48,176,"APPLY",1,SKY);
    bevel(112,170,99,19,3,RGB8(49,55,67));
    cap(130,"B"); label(151,176,"CANCEL",1,PAPER);
}

static void qol_page(void)
{
    static const char *names[QOL_ROWS]={
        "PARTY EXP SHARE","QUICK EXP MESSAGES","AUTO-RUN","INSTANT TEXT","SMOOTH BATTLES","SUMMARY EDITOR"};
    static const char *hints[QOL_ROWS]={
        "FOUGHT 100%   BENCH 50%",
        "SHORTEN TEAM EXP MESSAGES.",
        "WITH RUNNING SHOES HOLD B TO WALK.",
        "SHOW TEXT AT ONCE. KEEP PROMPTS.",
        "OLD 3DS - STEADIER DURING EFFECTS.",
        "ADDS A STAT EDITING TAB TO SUMMARY."};
    label(6,4,"QUALITY OF LIFE",2,PAPER);
    graphics_tab(188,62,"L  BACK",true);
    for (unsigned i=0;i<QOL_ROWS;++i) {
        int y=QOL_TOP+i*QOL_STEP;
        bool focus=difficulty.option==i;
        bool on=i==QOL_SHARE ? difficulty.share : !!(difficulty.flags&qol_bit(i));
        bool inactive=i==QOL_QUICK_EXP && !difficulty.share;
        bevel(6,y+1,244,18,4,RGB8(155,165,175));
        bevel(6,y,244,18,4,INK);
        bevel(8,y+2,240,14,3,focus ? SKY : RGB8(64,68,75));
        label(15,y+6,names[i],1,focus ? INK : inactive ? SILVER : PAPER);
        bevel(162,y+3,84,12,3,INK);
        arrow(171,y+9,-1,focus ? SKY : SILVER);
        arrow(235,y+9,1,focus ? SKY : SILVER);
        label(on ? 198 : 195,y+6,on ? "ON" : "OFF",1,on && !inactive ? SKY : SILVER);
    }
    difficulty_footer(difficulty.option==QOL_QUICK_EXP && !difficulty.share ?
                      "REQUIRES PARTY EXP SHARE." : hints[difficulty.option]);
}

static void difficulty_page(void)
{
    static const char *names[]={"ORIGINAL","SMART","HARD","EXPERT"};
    static const char *details[]={
        "STANDARD TEAMS AND AI","SMARTER TRAINERS",
        "UPGRADED TEAMS","DEEPER PLANNING"};
    static const char *hints[]={
        "PLAY THE ORIGINAL TRAINER BATTLES.",
        "NEW TACTICS WITH THE ORIGINAL TEAMS.",
        "SMARTER AI WITH NEW MOVES AND ITEMS.",
        "HARD MODE WITH BETTER PREDICTIONS."};
    settings_background();
    if (difficulty.more) { qol_page(); return; }
    level_bars(10,5,difficulty.row,SKY,RGB8(80,86,97));
    label(36,4,"DIFFICULTY",2,PAPER);
    label(174,8,"NOW",1,SILVER);
    label(198,8,names[ctr_difficulty],1,SKY);
    for (unsigned i=0; i<DIFFICULTIES; ++i) {
        int y=DIFFICULTY_TOP+(int)i*DIFFICULTY_STEP, cy=y+9;
        bool focus=i==difficulty.row;
        u32 active=focus ? SKY : PAPER;
        bevel(6,y+1,244,19,4,RGB8(155,165,175));
        bevel(6,y,244,19,4,INK);
        bevel(8,y+2,240,15,3,focus ? (difficulty.qol ? SILVER : SKY) : RGB8(64,68,75));
        bevel(101,y+3,146,13,3,INK);
        level_bars(14,cy-6,i,focus ? INK : SKY,focus ? RGB8(78,182,200) : RGB8(118,129,140));
        label(40,cy-3,names[i],1,focus ? INK : PAPER);
        label(174-3*(int)strlen(details[i]),cy-3,details[i],1,active);
    }
    label(10,114,"QUALITY OF LIFE",1,INK);
    box(105,117,47,1,RGB8(116,126,137));
    bevel(158,110,92,15,3,INK);
    label(177,114,"L  MORE",1,SKY);
    arrow(237,117,1,SKY);
    bevel(6,EXP_TOP,244,20,4,INK);
    bevel(8,EXP_TOP+2,240,16,3,difficulty.qol ? SKY : RGB8(64,68,75));
    label(15,EXP_TOP+7,"Y  PARTY EXP SHARE",1,difficulty.qol ? INK : PAPER);
    bevel(174,EXP_TOP+3,72,14,3,INK);
    label(201,EXP_TOP+7,difficulty.share ? "ON" : "OFF",1,difficulty.share ? SKY : SILVER);
    difficulty_footer(difficulty.qol ? "LEFT/RIGHT   FOUGHT 100%   BENCH 50%" : hints[difficulty.row]);
}

static void graphics_page(void)
{
    static const char *names[ROWS]={
        "SCREEN","3D STYLE","DEPTH","LIGHTING",
        "RESOLUTION","SUNLIGHT","DISTANCE HAZE","NIGHT GLOW","SHADOWS","BUMP MAPPING","WATER"};
    static const char *values[ROWS][4]={
        {"4:3","WIDE"},{"AUTO","POP OUT","SINK IN","OFF"},
        {"25%","50%","75%","100%"},{"ORIGINAL","SOFT","STRONG","DIORAMA"},
        {"320x192","400x240"}, [BUMP]={"OFF","LIGHT","FULL"}, [WATER]={"OFF","SHIMMER"}};
    static const char *hint[ROWS][4]={
        {"ORIGINAL WIDTH. STEREO IS OFF.","WIDE VIEW IN SUPPORTED SCENES."},
        {"CENTER THE ACTION AT SCREEN LEVEL.","BRING NEAR OBJECTS FORWARD.",
         "PUT THE SCENE BEHIND THE SCREEN.","KEEP BOTH EYES ON THE SAME VIEW."},
        {"SCALES THE PHYSICAL 3D SLIDER."},
        {"USE THE ORIGINAL MODEL COLORS.","GENTLE LIGHT ON 3D SURFACES.",
         "MORE CONTRAST ON 3D SURFACES.","WARM SUNLIGHT AND COOL SHADE OUTDOORS."},
        {"LOWER RESOLUTION FOR FASTER DRAWING.","SHARPER 3D ON THE TOP SCREEN."},
        {"ADJUST LIGHT AS THE DAY CHANGES."},
        {"SOFTEN DISTANT SCENERY."},
        {"BRIGHTEN LIGHTS AFTER DARK."},
        {"SOFT SHADOWS UNDER CHARACTERS."},
        {"ORIGINAL OUTDOOR SURFACES.","CACHED TEXTURE RELIEF OUTDOORS.",
         "PER PIXEL SURFACE LIGHTING. SLOWER."},
        {"KEEP THE ORIGINAL WATER.","ADD A SHIMMER TO OUTDOOR WATER."}};
    unsigned first=graphics_first(), end=first+graphics_count();
    int spacing=graphics_spacing(), height=spacing-3;
    settings_background();
    sliders(12,6);
    label(34,4,"GRAPHICS",2,PAPER);
    graphics_tab(141,46,"VIEW",first==SCREEN);
    graphics_tab(190,61,"EFFECTS",first==RESOLUTION);
    for (unsigned i=first;i<end;++i) {
        int y=GRAPHICS_TOP+spacing*(int)(i-first), cy=y+height/2;
        bool on=page.row==i;
        bool toggle=i>=SUNLIGHT && i<=SHADOWS;
        const char *v=toggle ? (page.value[i] ? "ON" : "OFF") : values[i][page.value[i]];
        bevel(6,y+2,244,height,4,RGB8(155,165,175));
        bevel(6,y,244,height,4,INK);
        bevel(8,y+2,240,height-4,3,on ? SKY : RGB8(64,68,75));
        bevel(110,y+3,137,height-6,3,INK);
        box(14,cy-4,3,9,on ? INK : SILVER);
        label(24,cy-3,names[i],1,on ? INK : PAPER);
        if (toggle) {
            bool enabled=page.value[i]!=0;
            bevel(153,cy-4,16,9,2,enabled ? RGB8(46,195,147) : RGB8(74,80,91));
            bevel(enabled ? 161 : 154,cy-3,7,7,1,enabled ? PAPER : SILVER);
            label(177,cy-3,v,1,enabled || on ? PAPER : SILVER);
        } else {
            label(179-3*(int)strlen(v),cy-3,v,1,on ? SKY : PAPER);
        }
        arrow(120,cy,-1,on ? SKY : SILVER);
        arrow(235,cy,1,on ? SKY : SILVER);
    }
    const char *help=hint[page.row][page.value[page.row]];
    if (!help) help=hint[page.row][0];
    if (!page.value[SCREEN] && page.row!=SCREEN) help="SWITCH TO WIDE TO USE THIS EFFECT.";
    else if (page.row==DEPTH && page.value[STYLE]==3) help="CHOOSE A 3D STYLE TO USE DEPTH.";
    if (page.failed) help="SAVE FAILED. CHECK YOUR SD CARD.";
    label(128-3*(int)strlen(help),first==SCREEN ? 151 : 154,help,1,INK);
    cap(10,"A"); label(29,176,"CHANGE",1,PAPER);
    cap(80,"B"); label(99,176,"BACK",1,PAPER);
    bevel(138,170,78,19,3,RGB8(49,55,67));
    cap(143,"L"); cap(159,"R"); label(179,176,"PAGE",1,SKY);
}

#ifdef CTR_LAB
#include "../lab/menu.inc"
#ifdef CTR_CARDS
#include "../slots/menu.inc"
#endif

static bool title_panel_visible(void)
{
#ifdef CTR_CARDS
    if (cards.open) return true;
#endif
    return lab_visible();
}

static void draw_title_panels(void)
{
#ifdef CTR_CARDS
    if (cards.open) { cards_render(); return; }
#endif
    lab_render();
}
#endif

/* The native pages and the DS lower engine have independent revisions.
 * The popup only covers the final three 8-row bands. Keep its image
 * private so the DS renderer can continue to reuse its own clean tiles. */
static const unsigned *panel_source_bands, *panel_display_bands;
static unsigned panel_revisions[24];
static const u8 *graphics_lower(const u8 *src)
{
    static unsigned last, source_seen[24], footer;
    static bool popup;
    panel_display_bands=NULL;
#ifdef CTR_LAB
    if (title_panel_visible()) {
        last=0;
        popup=false;
        draw_title_panels();
        return (const u8 *)panel;
    }
#endif
    if (!page.idle) { popup=false; return src; }
    unsigned state;
    if (difficulty.open) {
        /* Graphics rows use only the low 27 bits of the cache key. */
        state=0x80000000u | (difficulty.failed ? 16u : 0u) | (difficulty.qol<<5)
            | (difficulty.share<<6) | (ctr_difficulty<<2) | difficulty.row
            | (difficulty.more<<7) | (difficulty.option<<8) | (difficulty.flags<<11);
        if (last!=state) difficulty_page();
    } else if (page.open) {
        state = 1 + page.row + (page.failed ? ROWS : 0);
        for (unsigned i=0; i<ROWS; ++i) state=(state<<2)|page.value[i];
        if (last!=state) graphics_page();
    } else {
        last=0;
        unsigned key=ctr_difficulty*2u+page.failed;
        bool draw=!popup || footer!=key;
        if (panel_source_bands) {
            for (unsigned i=0;i<24;++i) {
                if (popup && source_seen[i]==panel_source_bands[i] && !(i>=21 && draw))
                    continue;
                memcpy(panel+i*8,src+i*8*256*4,8*256*4);
                source_seen[i]=panel_source_bands[i];
                ++panel_revisions[i];
                if (i>=21) draw=true;
            }
            panel_display_bands=panel_revisions;
        } else {
            memcpy(panel,src,sizeof(lower_panel));
            draw=true;
        }
        if (draw) {
            pause_buttons();
            if (page.failed) {
                box(27,172,75,15,RGB8(48,52,60));
                label(32,176,"SAVE FAILED",1,RGB8(255,128,120));
            }
        }
        popup=panel_source_bands!=NULL;
        footer=key;
        return (const u8 *)panel;
    }
    if (last!=state)
        for (unsigned i=0;i<24;++i) ++panel_revisions[i];
    last=state;
    popup=false;
    panel_display_bands=panel_revisions;
    return (const u8 *)panel;
}

#undef RGB8
#undef INK
#undef SKY
#undef SILVER
