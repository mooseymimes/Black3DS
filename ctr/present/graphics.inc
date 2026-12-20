/* The field overlay owns the pause state. Only the 3DS presentation layer
 * sees this page. No new DS menu index, script, VRAM use or save data. */
extern int eidos3ds_wide;
extern unsigned ctr_stereo_style;
unsigned ctr_light_level;
unsigned ctr_native_res, ctr_sunlight, ctr_haze, ctr_night_glow, ctr_shadows;
unsigned ctr_bump_mode, ctr_water;

/* Preserve row numbers for old files and diagnostic replays. GFX1 contains
 * the first four choices, GFX2 the first nine. */
enum { SCREEN, STYLE, DEPTH, LIGHT, RESOLUTION, SUNLIGHT, HAZE, NIGHT_GLOW, SHADOWS, BUMP, WATER, ROWS };
enum { G_A=1, G_B=2, G_RIGHT=16, G_LEFT=32, G_UP=64, G_DOWN=128,
       G_R=256, G_L=512, G_X=1024, G_Y=2048, G_TOUCH=4096 };
static const u8 choices[ROWS] = {2,4,4,4,2,2,2,2,2,3,2};
static const u8 graphics_defaults[ROWS] = {1,0,3,0,0,0,0,0,0,0,0};
static struct {
    bool idle, open, dirty, failed;
    unsigned last, held, row;
    u8 value[ROWS];
} page;

static unsigned graphics_first(void) { return page.row < RESOLUTION ? SCREEN : RESOLUTION; }
static unsigned graphics_count(void) { return page.row < RESOLUTION ? RESOLUTION : ROWS-RESOLUTION; }
enum { GRAPHICS_TOP=30 };
static int graphics_spacing(void) { return page.row < RESOLUTION ? 28 : 17; }

static void graphics_event(const char *name, unsigned value)
{
#ifdef __3DS__
    if (diag.measure) ctr_event(name,value,diag.frame);
#else
    (void)name; (void)value;
#endif
}

#include "difficulty.inc"

static void graphics_set(void)
{
    eidos3ds_wide = page.value[SCREEN];
    ctr_stereo_style = page.value[STYLE];
    ctr_light_level = page.value[LIGHT];
    ctr_native_res = page.value[RESOLUTION];
    ctr_sunlight = page.value[SUNLIGHT];
    ctr_haze = page.value[HAZE];
    ctr_night_glow = page.value[NIGHT_GLOW];
    ctr_shadows = page.value[SHADOWS];
    ctr_bump_mode = page.value[BUMP];
    ctr_water = page.value[WATER];
}

/* Store a tiny, versioned preference record with redundant bytes. An
 * incomplete record is ignored as a whole on the next launch. */
static void graphics_init(void)
{
    difficulty_init();
    memcpy(page.value,graphics_defaults,ROWS);
    FILE *f = fopen("graphics.cfg","rb");
    if (f) {
        u8 buf[4 + 2*ROWS + 1]; /* Probe one extra byte to reject trailing data. */
        size_t size=fread(buf,1,sizeof(buf),f);
        unsigned count=0;
        if (!ferror(f)) {
            if (size==4+2*RESOLUTION && !memcmp(buf,"GFX1",4)) count=RESOLUTION;
            if (size==4+2*BUMP && !memcmp(buf,"GFX2",4)) count=BUMP;
            if (size==4+2*ROWS && !memcmp(buf,"GFX3",4)) count=ROWS;
        }
        fclose(f);
        bool valid=count!=0;
        for (unsigned i=0; valid && i<count; ++i) {
            /* GFX1 and GFX2 only defined Original, Soft and Strong. */
            unsigned limit=count<ROWS && i==LIGHT ? 3 : choices[i];
            valid = buf[4+i]<limit && (buf[4+i]^buf[4+count+i])==255;
        }
        if (valid) memcpy(page.value,buf+4,count);
    }
    graphics_set();
}

static void graphics_save(void)
{
    u8 buf[4 + 2*ROWS] = {'G','F','X','3'};
    for (int i=0; i<ROWS; ++i) {
        buf[4+i] = page.value[i];
        buf[4+ROWS+i] = 255-page.value[i];
    }
    FILE *f = fopen("graphics.cfg","wb");
    bool ok = f && fwrite(buf,1,sizeof(buf),f)==sizeof(buf);
    if (f && fclose(f)) ok=false;
    page.failed = !ok;
    graphics_event("graphics saved",ok);
}

static void graphics_close(void)
{
    page.open = false;
    if (page.dirty) graphics_save();
    page.dirty = false;
    graphics_event("graphics menu",0);
}

/* Called after the game's own field menu state machine and on deletion. */
void ctr_field_menu(int idle)
{
    if (page.idle == !!idle) return;
    page.idle = !!idle;
    if (!idle && page.open) graphics_close();
    if (!idle && difficulty.open) difficulty_close();
    graphics_event("pause menu",page.idle);
}

/* A diagnostic replay can supply one-tick native controls before the DS
 * input queue. No file is touched on a netlaunch or a normal playthrough. */
static void graphics_replay(CtrInput *in)
{
    static struct { unsigned frame, keys; int x,y; } step[64];
    static unsigned count,pos;
    if (diag.frame == 1) {
        FILE *f=fopen("graphics-test.txt","r");
        if (f) {
            while (count<64 && fscanf(f,"%u %u %d %d",&step[count].frame,
                  &step[count].keys,&step[count].x,&step[count].y)==4) ++count;
            fclose(f);
        }
    }
    if (pos<count && diag.frame==step[pos].frame) {
        in->buttons=step[pos].keys&4095;
        in->touch=!!(step[pos].keys&G_TOUCH);
        in->touch_x=step[pos].x;
        in->touch_y=step[pos].y;
        ++pos;
    }
}

#ifdef CTR_LAB
static bool lab_poll(unsigned raw,unsigned down,int x,int y);
#endif
#ifdef CTR_CARDS
static bool cards_poll(unsigned raw,unsigned down,int x,int y);
#endif

static void graphics_poll(CtrInput *in)
{
    if (diag.enabled) graphics_replay(in);
    unsigned raw = in->buttons | (in->touch ? G_TOUCH : 0);
    unsigned down = raw & ~page.last;
    page.last = raw;
    page.held &= raw;
    int x=in->touch_x, y=in->touch_y;
    bool tap = (down&G_TOUCH)!=0;
    if (in->toggle_wide) {
        /* Keep the shortcut usable in play. Its change is session-only
         * unless the user edits preferences from the page as well. */
        page.value[SCREEN] ^= 1;
        if (page.open) page.dirty=true;
    }
#ifdef CTR_CARDS
    if (cards_poll(raw,down,x,y)) {
        page.held=raw;
    } else
#endif
#ifdef CTR_LAB
    if (lab_poll(raw,down,x,y)) {
        page.held=raw;
    } else
#endif
    if (difficulty.open) {
        page.held=raw;
        difficulty_poll(down,tap,x,y);
    } else if (page.open) {
        page.held = raw;
        unsigned first=graphics_first(), count=graphics_count();
        int spacing=graphics_spacing();
        bool footer=tap && y>=168;
        if ((down&(G_B|G_X|G_Y)) || (footer && (x>=220 || (x>=76 && x<=129)))) {
            graphics_close();
        } else if ((down&(G_L|G_R)) || (footer && x>=138 && x<=216)) {
            page.row=first==SCREEN ? RESOLUTION : SCREEN;
            graphics_event("graphics page",page.row==RESOLUTION);
        } else if (tap && y<24 && x>=141) {
            unsigned target=x<190 ? SCREEN : RESOLUTION;
            if (target!=first) {
                page.row=target;
                graphics_event("graphics page",page.row==RESOLUTION);
            }
        } else {
            int delta=0;
            if (tap && x>=6 && x<250 && y>=GRAPHICS_TOP && y<GRAPHICS_TOP+(int)count*spacing) {
                page.row = first+(unsigned)((y-GRAPHICS_TOP)/spacing);
                if (x>=108) delta = x<146 ? -1 : 1;
            } else if (down&G_UP) page.row=(page.row+ROWS-1)%ROWS;
            else if (down&G_DOWN) page.row=(page.row+1)%ROWS;
            else if (down&G_LEFT) delta=-1;
            else if ((down&(G_RIGHT|G_A)) || (footer && x>=6 && x<72)) delta=1;
            if (delta) {
                unsigned r=page.row, n=choices[r];
                page.value[r]=(page.value[r]+n+delta)%n;
                page.dirty=true;
                graphics_event("graphics change",r*10+page.value[r]);
            }
            if (graphics_first()!=first) graphics_event("graphics page",page.row>=RESOLUTION);
        }
    } else if (page.idle && ((down&G_Y) ||
               (tap && x>=8 && x<=104 && y>=168 && y<=190))) {
        page.open = true;
        page.held = raw;
        page.row = 0;
        graphics_event("graphics menu",1);
    } else if (page.idle && !diag.battle && ((down&G_R) ||
               (tap && x>=109 && x<=215 && y>=168 && y<=190))) {
        page.held=raw;
        difficulty.open=true;
        difficulty.failed=false;
        difficulty.row=ctr_difficulty;
        difficulty.share=ctr_party_exp;
        difficulty.more=false;
        difficulty.option=QOL_SHARE;
        difficulty.flags=qol_flags;
        difficulty.qol=false;
        graphics_event("difficulty menu",1);
    }
    /* Never pass the closing B/X or a held touch to the game. A different
     * new press on the following tick should work immediately. */
    in->buttons &= ~page.held;
    if (page.held&G_TOUCH) in->touch=in->touch_x=in->touch_y=0;
    graphics_set();
    in->toggle_wide=0;
    if (ctr_stereo_style==3 || !eidos3ds_wide) in->depth=0;
    else in->depth=(in->depth*(1+page.value[DEPTH])+2)/4;
}

#include "graphics_draw.inc"
