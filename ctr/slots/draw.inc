/* Black's two trainer portraits and the Lab's party icons share the same
 * ROM revision. Only the two title buffers are drawn into. */
static const struct { u32 color[16]; u8 data[3200]; } trainers[2]={
#include "ctr_card_art.h"
};

#define CARD_RED RGB8(255,63,56)
#define CARD_TEAL RGB8(29,149,170)
#define CARD_GREY RGB8(61,69,81)
#define CARD_LIGHT RGB8(220,230,236)

static void card_portrait(int cx,int bottom,int sex,int scale)
{
    for (int y=0;y<80;y++) for (int x=0;x<80;x++) {
        int v=(trainers[sex].data[y*40+x/2]>>(4*(x%2)))&15;
        if (!v) continue;
        int px=cx+(x-40)*scale,py=bottom+(y-80)*scale;
        if (px>=0 && px+scale<=256 && py>=0 && py+scale<=192)
            box(px,py,scale,scale,trainers[sex].color[v]);
    }
}

static void card_back(void)
{
    box(0,0,256,192,INK);
    for (int y=0;y<192;y+=3) box(0,y,256,1,RGB8(26,31,41));
    for (int y=0;y<192;y+=12)
        for (int x=y%24/2;x<256;x+=12) panel[y][x]=CARD_GREY;
}

static void card_header(const char *name,const char *tag)
{
    box(0,0,256,23,INK);
    box(0,22,256,1,SKY);
    lab_ball(14,11,8,LAB_CORAL,SILVER,PAPER);
    label(28,4,name,2,PAPER);
    label(249-6*(int)strlen(tag),8,tag,1,SKY);
}

static void card_badges(int cx,int y,int earned)
{
    for (int i=0;i<8;i++) {
        int x=cx-31+i*8;
        bevel(x,y,6,7,2,i<earned ? SKY : CARD_GREY);
        if (i<earned) box(x+2,y+1,2,2,PAPER);
        else bevel(x+1,y+1,4,5,1,INK);
    }
}

static void card_arrow(int x,int y,u32 color)
{
    for (int i=-5;i<=5;i++) box(x+i,y+abs(i),1,3,color);
}

static void card_front(int i)
{
    const Card *c=&cards.list[i];
    const SlotMeta *m=&c->meta;
    bool active=cards.focus==i, ready=c->state==CARD_READY, held=c->state==CARD_HELD;
    int x=CARD_LEFT+i*CARD_STEP, cx=x+40, y=active ? 26 : 31;
    u32 edge=active ? CARD_RED : RGB8(110,125,139);
    char text[24];
    bevel(x,y+3,80,130,7,INK);
    bevel(x,y,80,130,7,edge);
    bevel(x+2,y+2,76,126,5,active ? PAPER : CARD_LIGHT);
    bevel(x+3,y+3,74,124,4,INK);
    snprintf(text,sizeof text,"FILE 0%d",i+1);
    lab_center(cx,y+7,text,active ? PAPER : SILVER);
    if (ready || held) {
        box(x+4,y+18,72,55,active ? CARD_LIGHT : SILVER);
        lab_ball(cx,y+45,25,PAPER,RGB8(159,175,189),CARD_LIGHT);
        unsigned lead=m->count ? m->species[0] : 0;
        if (lead) lab_icon(cx,y+44-(active && (cards.clock/30&1) ? 1 : 0),lead,2);
        else lab_ball(cx,y+45,17,LAB_CORAL,INK,PAPER);
        box(x+4,y+73,72,15,active ? SKY : CARD_GREY);
        lab_center(cx,y+77,*m->trainer ? m->trainer : "TRAINER",active ? INK : PAPER);
        if (held) {
            lab_center(cx,y+97,"IN TRANSIT",LAB_CORAL);
            lab_center(cx,y+112,"A  RETRY",PAPER);
        } else {
            snprintf(text,sizeof text,"%u:%02u",m->hours,m->minutes);
            lab_center(cx,y+94,text,PAPER);
            card_badges(cx,y+106,m->badges);
            if (active) card_arrow(cx,y+116-(cards.clock/12%3),SKY);
        }
    } else if (c->state==CARD_FREE) {
        box(x+4,y+18,72,55,RGB8(33,39,50));
        lab_ball(cx,y+45,21,CARD_GREY,LAB_DIM,LAB_SLATE);
        lab_ball(cx,y+45,12,INK,LAB_DIM,INK);
        box(cx-6,y+44,13,3,active ? SKY : SILVER);
        box(cx-1,y+39,3,13,active ? SKY : SILVER);
        lab_center(cx,y+81,"EMPTY",SILVER);
        lab_center(cx,y+100,"NEW GAME",active ? SKY : PAPER);
        for (int j=-1;j<=1;j++) bevel(cx+7*j-1,y+115,3,3,1,LAB_DIM);
    } else {
        lab_ball(cx,y+49,20,CARD_GREY,LAB_CORAL,INK);
        lab_center(cx,y+46,"?",PAPER);
        lab_center(cx,y+81,"UNREADABLE",LAB_CORAL);
        lab_center(cx,y+100,c->state==CARD_ERROR ? "CHECK SD" : "NO SAVE",SILVER);
    }
}

static void card_details(const char *hint)
{
    const Card *c=chosen();
    const SlotMeta *m=&c->meta;
    char text[32];
    snprintf(text,sizeof text,"FILE 0%d",cards.focus+1);
    card_back();
    if (c->state==CARD_FREE) {
        lab_ball(128,99,72,LAB_SLATE,CARD_GREY,INK);
        card_portrait(46,125,0,1);
        card_portrait(208,125,1,1);
        lab_icon(97,85,495,1);
        lab_icon(128,76,498,1);
        lab_icon(159,85,501,1);
        bevel(69,106,118,23,5,INK);
        label(81,111,"NEW GAME",2,SKY);
        card_header("UNOVA",text);
        lab_center(128,153,"START A NEW ADVENTURE",PAPER);
        lab_center(128,170,"OR RECEIVE A SAVE OVER LOCAL WIRELESS",SILVER);
        return;
    }
    if (c->state==CARD_ERROR || c->state==CARD_DAMAGED) {
        card_header("SAVE CARDS",text);
        lab_ball(128,81,34,LAB_CORAL,LAB_DIM,PAPER);
        lab_center(128,135,"UNABLE TO READ THIS ADVENTURE",PAPER);
        lab_center(128,151,"BACK UP THE SAVES FOLDER FIRST",SILVER);
        return;
    }
    lab_ball(81,102,76,RGB8(51,72,89),RGB8(85,112,129),LAB_SLATE);
    card_portrait(53,180,m->gender,2);
    bevel(104,31,146,145,9,INK);
    bevel(106,33,142,141,7,CARD_GREY);
    bevel(107,34,140,139,6,INK);
    label(115,41,*m->trainer ? m->trainer : "TRAINER",2,PAPER);
    snprintf(text,sizeof text,"ID %05u",m->trainer_id);
    label(115,60,text,1,SKY);
    box(115,73,124,1,CARD_TEAL);
    label(115,81,"TIME",1,SILVER);
    snprintf(text,sizeof text,"%u:%02u",m->hours,m->minutes);
    label(239-6*(int)strlen(text),81,text,1,PAPER);
    label(115,94,"CAUGHT",1,SILVER);
    snprintf(text,sizeof text,"%u",m->dex);
    label(239-6*(int)strlen(text),94,text,1,PAPER);
    label(115,107,"BADGES",1,SILVER);
    card_badges(208,107,m->badges);
    box(115,120,124,1,CARD_TEAL);
    for (int i=0;i<6;i++) {
        int x=114+43*(i%3),y=124+24*(i/3);
        bevel(x,y,40,22,4,i<m->count ? CARD_LIGHT : LAB_SLATE);
        if (m->species[i]) {
            lab_icon(x+13,y+11,m->species[i],1);
            snprintf(text,sizeof text,"%u",m->level[i]);
            int left=x+39-6*(int)strlen(text);
            bevel(left-1,y+11,x+41-left,11,2,INK);
            label(left,y+13,text,1,PAPER);
        } else if (m->eggs&(1<<i)) lab_center(x+20,y+8,"EGG",INK);
        else lab_center(x+20,y+8,"-",LAB_DIM);
    }
    snprintf(text,sizeof text,"FILE 0%d",cards.focus+1);
    card_header("TRAINER CARD",text);
    box(0,178,256,14,INK);
    lab_center(128,182,hint ? hint : c->state==CARD_HELD ? "RETRY WITH THE SAME RECEIVER" :
               cards.lift>=LIFT ? "RELEASE TO FIND A RECEIVER" : "SWIPE A CARD UP TO SEND THE WHOLE SAVE",SKY);
}

static void card_button(int x,int w,const char *key,const char *text,u32 tint)
{
    bevel(x,169,w,21,4,LAB_SLATE);
    cap(x+4,key);
    lab_center(x+w/2+9,176,text,tint);
}

/* Lift the actual selected card. Continue its motion through the bezel
 * onto the upper display, with a trail of glints and a pulsing target. */
static void card_launch(void)
{
    int x=CARD_LEFT+cards.focus*CARD_STEP, cx=x+40;
    int distance=cards.lift;
    for (int y=0;y<160;y++) {
        if (y+distance<160) {
            memcpy(&panel[y][x],&panel[y+distance][x],80*sizeof(u32));
        } else box(x,y,80,1,INK);
    }
    for (int y=150;y>0 && y+distance>=160;y-=16)
        card_arrow(cx,y,distance>=LIFT ? SKY : CARD_TEAL);
    for (unsigned i=0;i<12;i++) {
        int y=155-(cards.clock*3+i*19)%130;
        if (y+distance<160) continue;
        int px=cx-34+(i*29)%68;
        box(px-1,y,3,1,PAPER);
        box(px,y-1,1,3,SKY);
    }
    if (cards.screen==CARDS_FLY) {
        panel=lab_upper;
        card_back();
        for (int y=0;y<192;y+=12) {
            int d=abs(y-85)/5;
            box(86-d,y,2,6,CARD_TEAL);
            box(168+d,y,2,6,CARD_TEAL);
        }
        int cy=cards.fly<12 ? 163-6*cards.fly : 91;
        lab_ball(128,cy,26,LAB_CORAL,SKY,PAPER);
        if (chosen()->meta.species[0]) lab_icon(128,cy,chosen()->meta.species[0],1);
        card_header("SAVE TRADE","LOCAL");
        panel=lower_panel;
    }
}

/* The top screen follows the direction of the move. Keep the sender's
 * identity visible until delivery, then show the received party instead. */
static void card_link_top(void)
{
    const TradeView *v=trade_view();
    bool done=v->state==TRADE_DONE;
    if (!cards.receive && !done) {
        card_details(v->state==TRADE_ERROR ? "CHECK YOUR CARDS BEFORE RETRYING" :
                     "THIS SAVE WILL LEAVE YOUR SYSTEM");
        return;
    }
    if (cards.receive && done && chosen()->state==CARD_READY && cards.target) {
        card_details("SAVE RECEIVED");
        return;
    }
    card_back();
    char text[32];
    if (cards.target) snprintf(text,sizeof text,"FILE 0%d",cards.target);
    else strcpy(text,"VERIFY");
    card_header("SAVE TRADE",text);
    /* Animated downlink, in the same palette as the selected card. */
    int phase=(cards.clock/3)%15;
    for (int i=0;i<3;i++) {
        int cy=32+15*i+phase;
        for (int j=-10;j<=10;j++)
            box(128+j,cy-abs(j)/2,1,3,i==2 ? SKY : CARD_TEAL);
    }
    lab_ball(128,109,30,done ? SKY : LAB_CORAL,INK,PAPER);
    for (int i=0;i<5;i++) {
        int x=46+i*11, y=79+(cards.clock+13*i)%56;
        box(x-2,y,5,1,SKY); box(x,y-2,1,5,PAPER);
        box(254-x,y,5,1,SKY); box(256-x,y-2,1,5,PAPER);
    }
    if (done) strcpy(text,cards.receive ? "DELIVERY CONFIRMED" : "SAVE MOVED");
    else if (!cards.target) strcpy(text,"CHECK LAST DELIVERY");
    else snprintf(text,sizeof text,"RECEIVE INTO FILE 0%d",cards.target);
    label(128-6*(int)strlen(text),149,text,2,PAPER);
    lab_center(128,173,done ? "THE RECEIVER NOW HAS THE SAVE" :
               "LOCAL WIRELESS",SKY);
}

static void card_link_draw(void)
{
    const TradeView *v=trade_view();
    bool confirm=v->state==TRADE_CONFIRM, done=v->state>=TRADE_DONE;
    bool show_code=confirm || v->state==TRADE_WAIT;
    char text[32];
    card_back();
    card_header("SAVE TRADE",cards.receive ? "RECEIVER" : "SENDER");
    int pulse=cards.clock/6%10;
    lab_ball(128,78,40+pulse,CARD_GREY,LAB_DIM,LAB_SLATE);
    lab_ball(128,78,36,confirm ? SKY : v->state==TRADE_ERROR ? LAB_CORAL : SILVER,INK,PAPER);
    if (show_code) {
        snprintf(text,sizeof text,"%04u",v->code);
        bevel(96,65,64,26,5,INK);
        label(105,71,text,2,SKY);
    }
    if (v->state==TRADE_DATA || v->state==TRADE_COMMIT) {
        box(25,119,206,6,CARD_GREY);
        box(26,120,204*v->percent/100,4,SKY);
        snprintf(text,sizeof text,"%u%%",v->percent);
        lab_center(128,91,text,INK);
    }
    lab_center(128,132,v->message,PAPER);
    const char *hint=confirm ? "ONLY ACCEPT IF BOTH CODES MATCH" :
        v->state==TRADE_SCAN ? (cards.receive ?
            (cards.target ? "SWIPE UP ON THE OTHER CONSOLE" : "FULL. RETRY A DELIVERY ONLY") :
             "CHOOSE RECEIVE ON THE OTHER CONSOLE") :
        done ? "RETURN TO YOUR SAVE CARDS" : "KEEP BOTH SYSTEMS OPEN";
    lab_center(128,150,hint,SKY);
    if (confirm || done)
        card_button(3,96,"A",done ? "BACK" : cards.receive ? "RECEIVE" : "MOVE SAVE",SKY);
    if (!done && v->state!=TRADE_COMMIT) card_button(197,58,"B","STOP",PAPER);
}

static void cards_render(void)
{
    if (!cards.dirty) return;
    cards.dirty=false;
    panel=lab_upper;
    if (cards.screen==CARDS_LINK) card_link_top();
    else card_details(NULL);
    panel=lower_panel;
    card_back();
    const Card *c=chosen();
    if (cards.screen==CARDS_LINK) {
        card_link_draw();
    } else if (cards.screen==CARDS_DELETE || cards.screen==CARDS_NOTICE) {
        bool del=cards.screen==CARDS_DELETE;
        card_header(del ? "DELETE SAVE" : "SAVE CARDS","UNOVA");
        lab_ball(128,67,30,del ? LAB_CORAL : SKY,LAB_DIM,PAPER);
        if (del) {
            char text[40];
            snprintf(text,sizeof text,"DELETE FILE 0%d  %.7s?",cards.focus+1,c->meta.trainer);
            lab_center(128,107,text,PAPER);
            lab_center(128,121,"ALL PROGRESS IN THIS FILE WILL BE LOST",LAB_CORAL);
            lab_center(128,138,"HOLD A FOR ONE SECOND TO DELETE",PAPER);
            box(36,151,184,6,CARD_GREY);
            box(37,152,182*cards.hold/HOLD_FRAMES,4,CARD_RED);
            card_button(2,97,"A","HOLD",LAB_CORAL);
            card_button(196,59,"B","BACK",PAPER);
        } else {
            lab_center(128,118,cards.notice,PAPER);
            card_button(2,97,"A","OK",SKY);
        }
    } else {
        card_header("SAVE CARDS","UNOVA");
        for (int i=0;i<CARD_COUNT;i++) card_front(i);
        if (cards.lift) card_launch();
        bool full=true;
        for (int i=0;i<CARD_COUNT;i++) if (cards.list[i].state==CARD_FREE) full=false;
        card_button(1,70,"A",c->state==CARD_FREE ? "NEW" : c->state==CARD_READY ? "PLAY" :
                    c->state==CARD_HELD ? "RETRY" : "INFO",SKY);
        card_button(73,68,"Y",full ? "VERIFY" : "RECEIVE",PAPER);
        card_button(143,54,"X","DEL",c->state==CARD_READY || c->state==CARD_DAMAGED ? LAB_CORAL : LAB_DIM);
        card_button(199,56,"B","BACK",PAPER);
    }
}
