#include "system/prism.h"
#include "system/tempo.h"
#include "system/lcdfast/vs.inc"

/* Main and sub have different writers. Sample only after engine_task
 * completes, just like the LCD presentation counters. */
static unsigned prism_movies,prism_titles,prism_menus;

void ctr_prism_lcd_stats(unsigned *movie,unsigned *title,unsigned *menu)
{
    *movie=prism_movies; *title=prism_titles; *menu=prism_menus;
    prism_movies=prism_titles=prism_menus=0;
}

/* The movie flips priorities on a pair of 256x256 direct-colour BGs.
 * With identity transforms a screen is six consecutive 16 KiB pages.
 * Test coverage before selecting each pixel. A clear front does not
 * necessarily mean black (including a partially populated last frame). */
static int tempo_continue(const Engine *e,u8 *out);

static int prism_movie(const Engine *e,u8 *out)
{
    if (CTR_TEMPO_ACTIVE && e->dispcnt==0x00211f10)
        return tempo_continue(e,out);
    if (e->dispcnt!=0x40010c05 || reg16(e,REG_BLDCNT)) return 0;
    unsigned bg2=reg16(e,12),bg3=reg16(e,14);
    if ((bg2&~3u)!=0x4084 || (bg3&~3u)!=0x4884) return 0;
    for (unsigned r=0x20;r<=0x30;r+=16)
        if (reg32(e,r)!=0x100 || reg32(e,r+4)!=0x01000000 ||
            reg32(e,r+8) || reg32(e,r+12)) return 0;
    /* BG2 wins a tie. Missing pages are fully transparent. */
    unsigned front=(bg2&3)<=(bg3&3) ? 0 : 8;
    unsigned backdrop=bw_rd16(e->hw->pal);
    u32 rg[1024],ba[64];
    for (unsigned i=0;i<32;++i) {
        u32 v=i*255/31;
        ba[i]=ba[32+i]=0xff000000u|(v<<16);
        for (unsigned j=0;j<32;++j) rg[32*i+j]=(v<<8)|(j*255/31);
    }
    for (unsigned page=0;page<6;++page) {
        const u8 *a=e->hw->bg_page[0][front+page];
        const u8 *b=e->hw->bg_page[0][(front^8)+page];
        if (!a) { a=b; b=NULL; }
        for (unsigned i=0;i<8192;++i) {
            unsigned c=a ? bw_rd16(a+2*i) : 0;
            if (!(c&0x8000)) {
                c=b ? bw_rd16(b+2*i) : 0;
                if (!(c&0x8000)) c=backdrop;
            }
            u32 px=rg[c&1023]|ba[c>>10];
            memcpy(out,&px,4);
            out+=4;
        }
    }
    ++prism_movies;
    return 1;
}

/* BG0/1/2/3 have priorities 0/1/2/3. Only BG2 can blend and only
 * against BG3. Keep both the colour and the first visible BG for OBJ
 * occlusion. Snapshot the six reachable character/map pages, including
 * the zeroes that alloc_engine gathered for any unmapped pages. */
typedef struct {
    u8 bytes[6*16384],pal[512];
    u16 top[SCREEN_PX];
    u32 color[SCREEN_PX];
    int valid;
} PrismMenu;
static PrismMenu *prism_cache;

static PrismMenu *prism_buffer(void)
{
    if (!prism_cache) prism_cache=calloc(1,sizeof *prism_cache);
    return prism_cache;
}

static u32 prism_alpha(u32 first,u32 second)
{
    u32 result=0xff000000u;
    g2d_blend_alpha((const u8 *)&first,(const u8 *)&second,16,3,(u8 *)&result);
    return result;
}

static void prism_background(PrismMenu *s,const Engine *e,const u32 *colors)
{
    if (s->valid==1 && !memcmp(s->pal,e->bg_pal_raw,sizeof s->pal) &&
        !memcmp(s->bytes,e->bgv,sizeof s->bytes)) return;
    memcpy(s->bytes,e->bgv,sizeof s->bytes);
    memcpy(s->pal,e->bg_pal_raw,sizeof s->pal);
    for (unsigned y=0;y<SCREEN_H;++y) {
        u16 rows[4][SCREEN_W];
        for (unsigned i=0;i<4;++i)
            if (!g2d_bg_row(e->bgs+i,y,SCREEN_W,rows[i]))
                memset(rows[i],0,sizeof rows[i]);
        for (unsigned x=0;x<SCREEN_W;++x) {
            unsigned at=SCREEN_W*y+x;
            unsigned p=rows[0][x] ? 0 : rows[1][x] ? 1 : rows[2][x] ? 2 : rows[3][x] ? 3 : 4;
            unsigned idx=p==4 ? 0 : rows[p][x]-1;
            s->top[at]=(p<<8)|idx;
            u32 px=colors[idx];
            if (p==2 && rows[3][x]) px=prism_alpha(px,colors[rows[3][x]-1]);
            s->color[at]=px;
        }
    }
    s->valid=1;
}

static int prism_continue(const Engine *e,u8 *out)
{
    if (e->dispcnt!=0x00211f10 || reg32(e,8)!=0xda111f00 || reg32(e,12)!=0x1e0bd60a ||
        reg32(e,REG_BLDCNT)!=0x03100844 || reg32(e,16) || reg32(e,20) ||
        reg32(e,24) || reg32(e,28) || e->obj_rgb || e->unsup) return 0;
    PrismMenu *saved=prism_buffer();
    if (!saved) return 0;
    u32 colors[512];
    for (unsigned i=0;i<256;++i) {
        put_rgb((u8 *)(colors+i),e->bg_colors[i]);
        put_rgb((u8 *)(colors+256+i),e->obj_colors[i]);
    }
    prism_background(saved,e,colors);
    memcpy(out,saved->color,sizeof saved->color);
    for (unsigned i=0;i<SCREEN_PX;i+=8) {
        if (objs_none8(e,i)) continue;
        for (unsigned at=i;at<i+8;++at) {
            unsigned obj=e->obj_index[at];
            if (!obj) continue;
            unsigned p=e->obj_prio[at],top=saved->top[at],bg=top>>8;
            u32 px;
            if (p<=bg) {
                px=colors[256+obj];
                if (e->obj_semi[at] && bg==3) px=prism_alpha(px,saved->color[at]);
            } else if (bg==2) {
                /* A priority-3 OBJ replaces BG3 as the second colour
                 * under BG2, so the stored BG2/BG3 blend no longer applies. */
                px=colors[top&255];
            } else continue;
            memcpy(out+4*at,&px,4);
        }
    }
    ++prism_menus;
    return 1;
}

static int prism_main(const Engine *e,const u8 *out6)
{
    return CTR_PRISM_ACTIVE && e->main && e->scale==1 && !e->need6 && !out6 &&
        e->exp_slot<0 && !g_gpu_export && !g_shared_main && !g_zero_out &&
        !g_bg_only && !g_hide_main_bgs && !g_shift_x && !g_shift_y && !g_obj_dx && !g_obj_dy;
}
