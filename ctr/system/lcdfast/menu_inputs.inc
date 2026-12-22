/* Exact content checks before rebuilding a native menu. Keep a small plan
 * of disjoint 128-byte ranges, split at hardware page boundaries. Updates
 * to maps or OAM rebuild the plan before any formerly hidden bytes can be
 * used. Missing pages have gather()'s value of zero. No live pointers or
 * checksums stand in for the bytes. Each engine owns its own snapshot. */
#include "system/words.h"
enum { MI_PAGE=G2D_HW_PAGE_SIZE, MI_UNIT=128, MI_BG=32, MI_OBJ=16,
       MI_BITS=MI_PAGE/MI_UNIT, MI_RUNS=640, MI_BYTES=160*1024 };
typedef struct {
    u32 valid, regs[10], avatar, card, count;
    u8 pal[1024], oam[1024], maps[4][8192];
    struct { u16 first, length; } runs[MI_RUNS];
    u8 bytes[MI_BYTES];
} MenuInputs;
_Static_assert(sizeof(MenuInputs)*2+2048<400*1024,"native menu snapshot budget");
static MenuInputs *menu_inputs[2];

static int menu_input_copy(u8 *old,const u8 *src,unsigned n,int force)
{
    if (!force && ((((uintptr_t)old|(uintptr_t)src)&3) ? !memcmp(old,src,n) :
                   ctr_words_equal((const u32 *)old,(const u32 *)src,n/4))) return 0;
    memcpy(old,src,n);
    return 1;
}

static int menu_input_plan(MenuInputs *s,unsigned sub)
{
    u32 used[(MI_BG+MI_OBJ)*MI_BITS/32]={0};
    u32 dc=s->regs[0];
    unsigned bg_mask=(sub ? 8 : MI_BG)*MI_BITS-1;
    unsigned obj_mask=(sub ? 8 : MI_OBJ)*MI_BITS-1;
    for (unsigned n=0;n<4;++n) {
        if (!(dc&(0x100u<<n)) || (!n && (dc&8))) continue;
        unsigned cnt=(s->regs[1+n/2]>>((n&1)*16))&65535;
        unsigned size=1024u<<(((cnt>>14)&1)+(cnt>>15));
        unsigned first=((cnt>>2)&15)*MI_BITS;
        if (!sub) first+=((dc>>24)&7)*(65536/MI_UNIT);
        for (unsigned j=0;j<size;++j) {
            unsigned tile=bw_rd16(s->maps[n]+2*j)&1023;
            unsigned k=(first+tile/(MI_UNIT/32))&bg_mask;
            used[k>>5]|=1u<<(k&31);
        }
    }
    /* Only 1D tiled OBJs pass the native display gate. The tile step
     * affects the start, while shape and colour depth set the byte count. */
    if (dc&0x1000u) for (unsigned j=0;j<128;++j) {
        const u8 *a=s->oam+8*j;
        unsigned a0=bw_rd16(a),shape=a0>>14;
        if ((a0&0x300u)==0x200u || shape==3) continue;
        if ((a0&0xc00u)==0xc00u) return 0;
        unsigned size=bw_rd16(a+2)>>14;
        unsigned bytes=g2d_obj_width(shape,size)*g2d_obj_height(shape,size);
        if (!(a0&0x2000u)) bytes/=2;
        unsigned start=(bw_rd16(a+4)&1023)*(32u<<((dc>>20)&3));
        for (unsigned q=start/MI_UNIT;q<=(start+bytes-1)/MI_UNIT;++q) {
            unsigned k=MI_BG*MI_BITS+(q&obj_mask);
            used[k>>5]|=1u<<(k&31);
        }
    }
    unsigned total=0;
    s->count=0;
    for (unsigned w=0;w<sizeof used/sizeof *used;++w) {
        u32 mask=used[w];
        while (mask) {
            unsigned lo=__builtin_ctz(mask);
            u32 inverse=~mask&(~0u<<lo);
            unsigned hi=inverse ? __builtin_ctz(inverse) : 32;
            unsigned first=32*w+lo,n=hi-lo;
            mask=hi<32 ? mask&(~0u<<hi) : 0;
            total+=n*MI_UNIT;
            if (total>MI_BYTES) return 0;
            unsigned r=s->count;
            if (r && (first%MI_BITS) && s->runs[r-1].first+s->runs[r-1].length==first)
                s->runs[r-1].length+=n;
            else {
                if (r==MI_RUNS) return 0;
                s->runs[r].first=first;
                s->runs[r].length=n;
                ++s->count;
            }
        }
    }
    return 1;
}

static unsigned menu_changes(const G2dHwState *hw,unsigned i,unsigned rear)
{
    static unsigned unavailable[2];
    if (unavailable[i]) return MENU_REDO;
    MenuInputs *s=menu_inputs[i];
    if (!s) {
        s=malloc(sizeof *s);
        if (!s) { unavailable[i]=1; return MENU_REDO; }
        s->valid=0;
        menu_inputs[i]=s;
    }
    const u8 *io=hw->io+(i ? REG_SUB_BASE : 0);
    const u32 dc=bw_rd32(io);
    if ((dc&0xc0000017u)!=16) { s->valid=0; return MENU_REDO; }
    /* DISPSTAT/VCOUNT change independently of the image. The viewport
     * and GX draw are submitted afresh even on an unchanged text stack. */
    u32 regs[]={dc,bw_rd32(io+8),bw_rd32(io+12),bw_rd32(io+16),
                bw_rd32(io+20),bw_rd32(io+24),bw_rd32(io+28),
                bw_rd16(io+REG_WINOUT)|(u32)bw_rd16(io+REG_MOSAIC)<<16,
                bw_rd32(io+REG_BLDCNT),bw_rd16(io+REG_BLDY)};
    if (rear==2 || rear==3) s->regs[3+rear]=regs[3+rear];
    const int reset=!s->valid || memcmp(s->regs,regs,3*sizeof(u32));
    int plan=reset;
    unsigned what=reset || memcmp(s->regs+3,regs+3,sizeof regs-3*sizeof(u32)) ? MENU_REDO : 0;
    memcpy(s->regs,regs,sizeof regs);
    /* Moving, flipping and animating priority or palette do not change
     * the texel addresses. Rebuild the plan only for addressing edits. */
    const u8 *oam=hw->oam+i*1024;
    if (plan || memcmp(s->oam,oam,1024)) {
        if (!plan) for (unsigned j=0;j<1024;j+=8) {
            if (((s->oam[j+1]^oam[j+1])&0xef) || ((s->oam[j+3]^oam[j+3])&0xc0) ||
                ((bw_rd16(s->oam+j+4)^bw_rd16(oam+j+4))&1023)) { plan=1; break; }
        }
        memcpy(s->oam,oam,1024);
        what|=MENU_OBJS;
    }
    if (menu_input_copy(s->pal,hw->pal+i*1024,1024,!s->valid)) what|=MENU_COLORS;
    u32 avatar=avatar_version ? avatar_version() : 0;
    u32 card=avatar_card_generation ? avatar_card_generation() : 0;
    if (!s->valid || s->avatar!=avatar || s->card!=card) what=MENU_REDO;
    s->avatar=avatar;
    s->card=card;
    int maps=0;
    for (unsigned n=0;n<4;++n) {
        if (!(dc&(0x100u<<n)) || (!n && (dc&8))) continue;
        unsigned cnt=bw_rd16(io+8+2*n);
        if (cnt&128) { s->valid=0; return MENU_REDO; }
        unsigned start=(cnt>>8)&31;
        if (!i) start+=((dc>>27)&7)*32;
        unsigned blocks=1u<<(((cnt>>14)&1)+(cnt>>15));
        for (unsigned j=0;j<blocks;++j) {
            unsigned b=start+j;
            const u8 *p=hw->bg_page[i][(b>>3)&(i ? 7 : 31)];
            static const u8 empty[2048] __attribute__((aligned(4)));
            maps|=menu_input_copy(s->maps[n]+2048*j,p ? p+2048*(b&7) : empty,2048,reset);
        }
    }
    if (maps) { plan=1; what|=MENU_BGS; }
    /* Sprites come after the last page of the layers, so a new sprite
     * leaves the layers' ranges and saved bytes where they were. Only the
     * marks of unmapped ranges are lost with the old plan. */
    int keep=plan && !reset && !maps;
    if (keep) for (unsigned j=0;j<s->count && s->runs[j].first<MI_BG*MI_BITS;++j)
        if (s->runs[j].length>>15) { keep=0; break; }
    if (plan && !menu_input_plan(s,i)) { s->valid=0; return MENU_REDO; }
    u8 *old=s->bytes;
    for (unsigned j=0;j<s->count;++j) {
        unsigned start=s->runs[j].first*MI_UNIT,page=start/MI_PAGE;
        unsigned bytes=(s->runs[j].length&32767u)*MI_UNIT;
        const u8 *p=page<MI_BG ? hw->bg_page[i][page] : hw->obj_page[i][page-MI_BG];
        /* High bit marks an unmapped run. Avoid reading or filling a
         * shadow for zero pages. Any remap forces a fresh byte copy. */
        int missing=s->runs[j].length>>15, edited;
        if (p) {
            edited=menu_input_copy(old,p+start%MI_PAGE,bytes,missing || (plan && !(keep && page<MI_BG)));
            s->runs[j].length&=32767;
        } else {
            edited=!missing;
            s->runs[j].length|=32768;
        }
        if (edited) what|=page<MI_BG ? MENU_BGS : MENU_OBJS;
        old+=bytes;
    }
    s->valid=1;
    return what;
}
