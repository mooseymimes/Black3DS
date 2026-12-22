/* Pixel-aligned Lab panels. The same font, button caps and bevels as
 * Difficulty are drawn into private images, never the game's BG memory. */
#define LAB_SLATE RGB8(50,59,73)
#define LAB_BLUE RGB8(23,117,164)
#define LAB_CORAL RGB8(255,109,93)
#define LAB_DIM RGB8(104,123,141)
#define LAB_MINT RGB8(110,248,182)

static u32 lab_color(unsigned t)
{
    static const u32 colors[17]={
        RGB8(151,151,128),RGB8(188,73,59),RGB8(132,134,213),RGB8(171,85,181),
        RGB8(185,139,76),RGB8(171,146,59),RGB8(149,171,36),RGB8(96,85,148),
        RGB8(125,141,162),RGB8(225,83,41),RGB8(55,134,213),RGB8(67,160,77),
        RGB8(229,175,35),RGB8(223,76,128),RGB8(56,177,188),RGB8(99,79,201),RGB8(89,77,78)
    };
    return colors[t<LAB_TYPES ? t : 0];
}

static void lab_center(int cx,int y,const char *text,u32 color)
{
    label(cx-3*(int)strlen(text),y,text,1,color);
}

static void lab_ball(int cx,int cy,int r,u32 tint,u32 rim,u32 base)
{
    for (int y=-r;y<=r;++y) for (int x=-r;x<=r;++x) {
        int d=x*x+y*y, hub=r/3;
        if (d>r*r) continue;
        u32 ink=d<=(hub-1)*(hub-1) ? base :
                d<=(hub+1)*(hub+1) || d>(r-1)*(r-1) || abs(y)<=r/10 ? rim :
                y<0 ? tint : base;
        panel[cy+y][cx+x]=ink;
    }
}

static void lab_icon(int cx,int cy,unsigned species,int scale)
{
    for (int y=4;y<28;++y) for (int x=0;x<32;++x) {
        u32 pixel=lab_pixel(species,x,y);
        if (pixel) box(cx+(x-16)*scale,cy+(y-16)*scale,scale,scale,pixel);
    }
}

static void lab_header(const char *name,const char *hint)
{
    settings_background();
    lab_ball(15,11,9,LAB_CORAL,SILVER,PAPER);
    label(31,5,name,2,PAPER);
    label(249-6*(int)strlen(hint),8,hint,1,SKY);
    box(0,168,256,24,INK);
}

static void lab_button(int x,int w,const char *key,const char *text,u32 tint)
{
    bevel(x,170,w,19,3,LAB_SLATE);
    cap(x+5,key);
    lab_center(x+9+w/2,176,text,tint);
}

static void lab_choice(int y,int h,const char *name,const char *value,bool focus)
{
    bevel(6,y,244,h,4,INK);
    bevel(7,y+1,242,h-2,3,focus ? SKY : LAB_SLATE);
    label(15,y+6,name,1,focus ? INK : PAPER);
    bevel(94,y+2,135,h-4,3,INK);
    lab_center(162,y+6,value,focus ? SKY : PAPER);
    arrow(83,y+9,-1,focus ? INK : SILVER);
    arrow(241,y+9,1,focus ? INK : SILVER);
}

static void lab_roster(int y,const LabSide *s,int side,int slot)
{
    u32 accent=side ? LAB_CORAL : SKY;
    for (int i=0;i<6;++i) {
        int x=5+41*i;
        bool live=i<s->size, focus=i==slot;
        bevel(x,y,39,34,5,focus ? accent : LAB_DIM);
        bevel(x+2,y+2,35,30,4,!live ? LAB_SLATE : focus ? accent : PAPER);
        if (live) {
            unsigned sp=s->mode ? s->picks[i] : 0;
            if (sp) lab_icon(x+19,y+16,sp,1);
            else {
                lab_ball(x+19,y+16,11,RGB8(189,203,216),LAB_DIM,PAPER);
                bevel(x+13,y+10,13,13,3,LAB_SLATE);
                label(x+17,y+13,"?",1,PAPER);
            }
            if (i==1 && lab_rules()->format==2 && (!side || lab.mode!=LAB_SOLO)) {
                bevel(x+16,y+23,23,11,2,INK);
                label(x+19,y+25,"CPU",1,LAB_MINT);
            }
        } else label(x+16,y+14,"-",1,SILVER);
        if (focus) box(x+5,y+31,29,3,INK);
    }
}

static void lab_banner(int y,int side)
{
    const LabSide *s=&lab.sides[side];
    u32 accent=side ? LAB_CORAL : SKY;
    char text[32];
    bool hidden=side && lab.mode!=LAB_SOLO;
    bevel(3,y,250,57,6,LAB_SLATE);
    bevel(6,y+3,95,16,4,accent);
    lab_center(53,y+7,side ? (hidden ? "OTHER PLAYER" : "CPU TEAM") : "YOUR TEAM",INK);
    if (lab_session.quick && lab_match.local && lab_session.quick_size) {
        LabSide roll={.size=lab_session.quick_size};
        snprintf(text,sizeof text,"RANDOM  %d   LV.%d",roll.size,lab_session.quick_level);
        lab_center(173,y+8,text,PAPER);
        lab_roster(y+21,&roll,side,-1);
    } else if (hidden) {
        lab_center(174,y+8,"LOCAL WIRELESS",PAPER);
        lab_center(128,y+33,"THE OTHER PLAYER PICKS THEIR TEAM",SILVER);
    } else if (s->mode==2) {
        lab_center(174,y+8,"MY PARTY",PAPER);
        lab_center(128,y+33,"USE A COPY OF YOUR SAVED PARTY",SILVER);
    } else {
        snprintf(text,sizeof text,"%s   %d   LV.%d",lab_modes[s->mode],s->size,s->level);
        lab_center(173,y+8,text,PAPER);
        lab_roster(y+21,s,side,-1);
    }
}

static void lab_upper_draw(void)
{
    const LabRules *r=lab_rules();
    char info[48];
    box(0,0,256,192,INK);
    for (int y=0;y<192;y+=4) box(0,y,256,1,RGB8(30,35,47));
    if (lab.screen==LAB_DEX || lab.screen==LAB_FILTER) {
        unsigned sp=lab.count ? lab.list[lab.cursor] : 0;
        lab_ball(49,54,43,RGB8(204,219,230),LAB_DIM,PAPER);
        if (sp) {
            lab_icon(49,54,sp,2);
            snprintf(info,sizeof info,"NO.%03u    LV.%u",sp,lab.sides[lab.side].level);
            label(106,16,info,1,SKY);
            label(106,32,lab_name(sp),2,PAPER);
            for (int i=0;i<2;++i) {
                unsigned t=lab_type(sp,i);
                if (i && t==lab_type(sp,0)) break;
                bevel(106+69*i,57,65,17,4,lab_color(t));
                lab_center(138+69*i,62,lab_type_name(t),PAPER);
            }
        } else label(106,40,"NO MATCHES",2,PAPER);
        snprintf(info,sizeof info,"%s / %s",lab_regions[lab.region],
                 lab.type ? lab_type_name(lab.type-1) : "ALL TYPES");
        label(106,84,info,1,SILVER);
        box(5,104,246,2,SKY);
        snprintf(info,sizeof info,"%s    SLOT %d OF %d",lab.side ? "CPU TEAM" : "YOUR TEAM",
                 lab.slot+1,lab.sides[lab.side].size);
        lab_center(128,114,info,PAPER);
        lab_roster(130,&lab.sides[lab.side],lab.side,lab.slot);
        lab_center(128,175,lab.count ? "A PICK     Y RANDOM SLOT     B DONE" : "X CHANGE FILTERS",SKY);
        return;
    }
    lab_ball(15,13,10,LAB_CORAL,SILVER,PAPER);
    label(33,7,"BATTLE LAB",2,PAPER);
    bevel(168,5,82,18,4,SKY);
    lab_center(209,11,lab_formats[r->format],INK);
    lab_banner(31,0);
    lab_banner(93,1);
    snprintf(info,sizeof info,"%s   /   %s",lab_skies[r->weather],lab_rooms[r->room]);
    lab_center(128,157,info,LAB_MINT);
    const char *hint=r->format==2 ? "YOU LEAD. CPU CONTROLS SLOT TWO." :
        lab.mode==LAB_JOIN ? "JOIN A NEARBY HOST" :
        lab.mode==LAB_HOST ? "THE GUEST CHOOSES THEIR OWN TEAM" : "LAB BATTLES LEAVE YOUR SAVE INTACT";
    if (lab.screen==LAB_RULES && lab_session.phase==LS_SETUP && lab.mode!=LAB_JOIN) {
        if (lab.row==1) {
            static const char *const ai[]={"RANDOM MOVES","ORIGINAL BATTLE AI","PREDICTION AND TEAMWORK",
                "SMART TACTICS AND STRONGER FOES","EXTRA PLANNING AND STRONGER FOES"};
            hint=lab.mode==LAB_HOST && r->format!=2 ? "CPU LEVEL APPLIES TO PARTNERS" : ai[r->ai];
        }
        if (lab.row==2) hint="POOL LIMITS RANDOM PICKS ONLY";
        if (lab.row==3) hint="START WITH THIS WEATHER";
        if (lab.row==4) {
            static const char *const room[]={"NO STARTING ROOM","SLOWER BATTLERS MOVE FIRST",
                "SWAP DEFENSE AND SP. DEFENSE","DISABLE HELD ITEMS","ROLL ONE OF THE THREE ROOMS"};
            hint=room[r->room];
        }
        if (lab.row==5) hint=lab.mode==LAB_HOST ? "SHORTER WAITS FOR BOTH PLAYERS" :
                                                "FASTER TEXT AND SHORTER WAITS";
    }
    lab_center(128,176,hint,PAPER);
}

static void lab_rules_draw(void)
{
    const LabRules *r=lab_rules();
    settings_background();
    box(0,168,256,24,INK);
    bool invite=lab_session.phase==LS_INVITE;
    if (!invite) {
        label(5,9,"L",1,SILVER);
        graphics_tab(15,72,"VS CPU",lab.mode==0);
        graphics_tab(90,75,"HOST",lab.mode==1);
        graphics_tab(168,72,"JOIN",lab.mode==2);
        label(245,9,"R",1,SILVER);
    } else lab_header("MATCH FOUND","LOCAL");
    if (lab.mode==LAB_JOIN) {
        lab_center(128,37,invite ? (lab_session.quick ? "RANDOM BATTLE" : "CHALLENGE RECEIVED") :
                   "TURN ON LOCAL WIRELESS",INK);
        if (invite) {
            char summary[32];
            snprintf(summary,sizeof summary,"%s   /   FAST %s",lab_formats[r->format],r->fast ? "ON" : "OFF");
            lab_center(128,55,summary,LAB_BLUE);
        } else lab_center(128,55,"THE OTHER PLAYER SELECTS HOST",LAB_BLUE);
        bevel(11,76,234,35,6,INK);
        bevel(13,78,230,31,4,SKY);
        lab_center(128,90,invite ? "A   READY" : "A   FIND A BATTLE",INK);
        bevel(11,116,234,37,6,LAB_SLATE);
        lab_center(128,131,lab_session.quick ? "BOTH TEAMS WILL BE RANDOM" : "Y   EDIT YOUR TEAM",PAPER);
        lab_button(4,184,"A",invite ? "READY" : "FIND HOST",SKY);
    } else {
        const char *names[]={"FORMAT","CPU LEVEL","POOL","WEATHER","ROOM","FAST"};
        const char *values[]={lab_formats[r->format],lab_levels[r->ai],lab_pools[r->pool],
                              lab_skies[r->weather],lab_rooms[r->room],r->fast ? "ON" : "OFF"};
        for (int i=0;i<LAB_RULE_COUNT;++i)
            lab_choice(LAB_RULE_TOP+LAB_RULE_STEP*i,LAB_RULE_STEP-1,names[i],values[i],lab.row==i);
        int n=lab.mode==LAB_SOLO ? 2 : 1;
        for (int i=0;i<n;++i) {
            int x=6+124*i,w=n==1 ? 244 : 120;
            bool focus=lab.row==LAB_RULE_COUNT+i;
            bevel(x,LAB_TEAM_TOP,w,24,5,INK);
            bevel(x+2,LAB_TEAM_TOP+2,w-4,20,4,focus ? SKY : LAB_SLATE);
            lab_ball(x+18,LAB_TEAM_TOP+12,9,i ? LAB_CORAL : SKY,INK,PAPER);
            lab_center(x+10+w/2,LAB_TEAM_TOP+9,i ? "CPU TEAM" : "YOUR TEAM",focus ? INK : PAPER);
        }
        bevel(4,170,91,19,4,SKY);
        lab_center(50,176,lab.mode==LAB_SOLO ? "START BATTLE" : "START HOST",INK);
        lab_button(99,91,"X","RANDOM",PAPER);
    }
    lab_button(194,59,"B","BACK",SILVER);
}

static void lab_team_draw(void)
{
    const LabSide *s=&lab.sides[lab.side];
    char size[8],level[10];
    snprintf(size,sizeof size,"%d",s->size);
    snprintf(level,sizeof level,"LV.%d",s->level);
    lab_header(lab.side ? "CPU TEAM" : "YOUR TEAM","SETUP");
    const char *names[]={"TEAM","SIZE","LEVEL","ITEMS","MOVES"};
    const char *values[]={lab_modes[s->mode],size,level,s->items ? "RANDOM" : "NONE",s->varied ? "VARIED" : "BEST"};
    for (int i=0;i<(s->mode==2 ? 1 : 5);++i) lab_choice(26+i*20,19,names[i],values[i],lab.option==i);
    if (s->mode!=2) lab_roster(130,s,lab.side,lab.option==5 ? lab.slot : -1);
    else {
        lab_ball(128,85,26,LAB_CORAL,INK,PAPER);
        lab_center(128,128,"USE SAVED LEVELS AND MOVES",INK);
    }
    lab_button(5,152,"A",lab.option==5 ? "PICK MEMBER" : "CHANGE",SKY);
    lab_button(160,91,"B","DONE",PAPER);
}

static void lab_dex_draw(void)
{
    int page=lab.cursor/LAB_PAGE;
    char text[40];
    snprintf(text,sizeof text,"X FILTER   %d/%d",lab.count ? page+1 : 0,(lab.count+LAB_PAGE-1)/LAB_PAGE);
    lab_header("POKEDEX",text);
    if (!lab.count) lab_center(128,86,"NO MATCHES. PRESS X TO FILTER.",INK);
    for (int i=0;i<LAB_PAGE && i+page*LAB_PAGE<lab.count;++i) {
        int index=i+page*LAB_PAGE;
        unsigned sp=lab.list[index];
        int x=2+36*(i%7),y=27+34*(i/7);
        bool focus=lab.cursor==index;
        bevel(x,y,35,32,5,focus ? INK : LAB_DIM);
        bevel(x+1,y+1,33,30,4,focus ? SKY : PAPER);
        lab_icon(x+17,y+14,sp,1);
        box(x+6,y+28,12,2,lab_color(lab_type(sp,0)));
        box(x+18,y+28,11,2,lab_color(lab_type(sp,1)));
    }
    lab_button(3,60,"L","PREV",SKY);
    lab_button(66,60,"R","NEXT",SKY);
    lab_button(129,68,"Y","RANDOM",PAPER);
    lab_button(200,53,"B","DONE",SILVER);
}

static void lab_filter_draw(void)
{
    lab_header("FILTER","REGION AND TYPE");
    for (int i=0;i<24;++i) {
        int x=3+84*(i%3),y=i<6 ? 26+21*(i/3) : 74+15*((i-6)/3);
        int h=i<6 ? 20 : 14;
        bool active=i<6 ? i==lab.region : i-6==lab.type;
        bevel(x,y,82,h,3,lab.filter==i ? LAB_CORAL : INK);
        bevel(x+2,y+2,78,h-4,2,active ? SKY : LAB_SLATE);
        if (i>6) box(x+4,y+3,4,h-6,lab_color(i-7));
        lab_center(x+42,y+h/2-3,i<6 ? lab_regions[i] : i==6 ? "ANY TYPE" : lab_type_name(i-7),
                   active ? INK : PAPER);
    }
    lab_button(5,118,"Y",lab.alphabetical ? "SORT BY DEX" : "SORT A TO Z",SKY);
    lab_button(126,125,"B","SHOW MATCHES",PAPER);
}

static void lab_wait_draw(void)
{
    int phase=lab_session.phase, result=lab_session.outcome;
    bool guest=lab_match.guest;
    const char *message=phase==LS_SEARCH ? (guest ? "SEARCHING FOR A HOST" : "WAITING FOR A VISITOR") :
        phase==LS_WAIT ? (guest ? "WAITING FOR THE HOST" : "VISITOR IS PICKING A TEAM") : "PREPARING BATTLE";
    if (phase==LS_ERROR) message=lab_session.error;
    if (phase==LS_DONE) {
        message=result==6 ? "COULD NOT START BATTLE" : result==2 ? "DRAW" :
            result==3 ? "YOU FORFEITED" :
            result==4 ? (guest ? "HOST FORFEITED" : "VISITOR FORFEITED") :
            result==1 ? "YOU WON" : "YOU LOST";
    }
    lab_header("BATTLE LAB",lab_match.local ? "LOCAL" : "VS CPU");
    lab_ball(128,78,36,phase==LS_ERROR ? LAB_CORAL : SKY,INK,PAPER);
    lab_center(128,132,message ? message : "CHECK WIRELESS",INK);
    if (phase==LS_DONE || phase==LS_ERROR) lab_button(56,144,"A","BACK TO SETUP",SKY);
    else lab_button(56,144,"B","CANCEL",PAPER);
}

static void lab_render(void)
{
    if (!lab.dirty) return;
    lab.dirty=false;
    panel=lab_upper;
    lab_upper_draw();
    panel=lower_panel;
    if (lab_session.phase!=LS_SETUP && lab_session.phase!=LS_INVITE) lab_wait_draw();
    else if (lab.screen==LAB_TEAM) lab_team_draw();
    else if (lab.screen==LAB_DEX) lab_dex_draw();
    else if (lab.screen==LAB_FILTER) lab_filter_draw();
    else lab_rules_draw();
}
