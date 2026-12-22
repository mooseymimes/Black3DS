/* The two binaries receive the same deterministic VRAM, register and OAM
 * writes. Only the reference executes Eidos' software compositor. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hwcompose.c"

static G2dHwState fixture;
static u8 regs[0x1070], palettes[2048], attrs[2048], bgdata[2][131072], objdata[2][131072];
static u8 model[4*SCREEN_PX], expected_lcd[2][4*SCREEN_PX];

void g2d_par_run(unsigned n,void (*fn)(void *,unsigned),void *ctx)
{
    for (unsigned i=0;i<n;++i) fn(ctx,i);
}
unsigned long long eidos_prof_begin(void) { return 0; }
void eidos_prof_end(int phase,unsigned long long t0) { (void)phase; (void)t0; }

enum { REQUIRED, OPTIONAL, REJECT, NO_BUFFERS, NO_SCENE, NO_DISPLAY, NO_SUBMIT };
#ifdef NATIVE_TEST
static void read_fixture(G2dHwState *out) { *out=fixture; }
static unsigned built[8];
#define MENU_BUILD(what) (++built[what])
#define g2d_hw_state_from_dsmem read_fixture
#include "system/lcdfast/native.inc"
#undef g2d_hw_state_from_dsmem

/* Keep an independent texture shadow. A missed flush must fail, even if
 * the producer's CPU buffer already contains the correct pixel. */
typedef struct {
    unsigned base[2][65536], sprites[65536];
    u8 mask[65536];
} TestTextures;
static TestTextures source[2], visible[2];
static u8 lcd[2][4*SCREEN_PX];
static unsigned policy, omit_optional, submitted, dual, mask_uploads, bands, objects;
static unsigned matched, rejected, failed, no_upload, partial, selectors;

int ctr_weather_active(void) { return 0; }
int ctr_menu_allowed(void) { return policy!=NO_DISPLAY; }
int ctr_menu_scene(unsigned *used)
{
    *used=6;
    return policy!=NO_SCENE;
}

int gx_menu_buffers(MenuLayers *p,unsigned masks,unsigned sprites)
{
    static unsigned allocated_masks;
    if (policy==NO_BUFFERS) return 0;
    allocated_masks|=masks;
    for (unsigned i=0;i<2;++i) {
        p[i].base[0]=source[i].base[0];
        if ((allocated_masks>>i)&1) {
            p[i].base[1]=source[i].base[1];
            p[i].mask=source[i].mask;
        }
        if (((sprites>>i)&1) && (p[i].gx || !omit_optional)) p[i].sprites=source[i].sprites;
    }
    return 1;
}

static unsigned swizzle(unsigned x,unsigned y)
{
    unsigned offset=64*((y>>3)*32+(x>>3));
    for (unsigned i=0;i<3;++i)
        offset|=((x>>i)&1)<<(2*i) | ((y>>i)&1)<<(2*i+1);
    return offset;
}

static unsigned uploaded_tiles,previous_tiles,sprite_frames;
static unsigned fade_limit[2],max_fade_error;
static void upload(unsigned *out,const unsigned *src,const unsigned *columns,unsigned bits)
{
    assert(!(bits>>24));
    if (!bits) return;
    MenuSpan ranges[2];
    unsigned n=menu_spans(columns,bits,ranges);
    assert(n && n<=2 && src);
    previous_tiles+=32*(32-__builtin_clz(bits)-__builtin_ctz(bits));
    for (unsigned i=0;i<n;i++) {
        unsigned first=ranges[i].first,end=ranges[i].end;
        assert(first<end && end<=768 && (!i || first>ranges[i-1].end));
        memcpy(out+first*64,src+first*64,(end-first)*256);
        uploaded_tiles+=end-first;
    }
}

int ctr_menu_submit(MenuLayers *p,unsigned upper,unsigned vertices)
{
    if (policy==NO_SUBMIT) return 0;
    assert(!submitted++ && upper<2 && vertices==6*p[0].gx && !p[1].gx);
    for (unsigned i=0;i<2;++i) {
        TestTextures *t=visible+i;
        const MenuLayers *v=p+i;
        u8 *dst=lcd[i^upper];
        fade_limit[i^upper]=v->master && (v->master&31)<16 && !v->fill;
        bands|=v->bands|v->obj_bands;
        dual|=v->dual<<i;
        mask_uploads|=v->mask_dirty<<i;
        objects|=v->objects<<i;
        if (v->fill) {
            for (unsigned k=0;k<SCREEN_PX;++k) {
                memset(dst+k*4,v->fill==0xffffffffu ? 255 : 0,3);
                dst[k*4+3]=255;
            }
            continue;
        }
        if (v->rolling && v->mask_dirty) memcpy(t->base[1],v->base[1],sizeof t->base[1]);
        sprite_frames+=v->sprite_only;
        upload(t->base[0],v->base[0],v->tiles,v->bands);
        if (v->dual) {
            upload(t->base[1],v->base[1],v->tiles,v->bands);
            if (v->mask_dirty) memcpy(t->mask,v->mask,65536);
        }
        upload(t->sprites,v->sprites,v->obj_tiles,v->obj_bands);
        for (unsigned y=0;y<192;++y) for (unsigned x=0;x<256;++x) {
            unsigned at=4*(256*y+x),addr=swizzle(x,y);
            unsigned a=v->dual ? t->mask[swizzle((x+v->scroll_x)&255,(y+v->scroll_y)&255)] : 0;
            assert(a==0 || a==255);
            unsigned color=t->base[a==255][addr];
            if (v->rolling && !(color&255))
                color=t->base[1][swizzle((x+v->scroll_x)&255,(y+v->scroll_y)&255)];
            if (v->objects && (t->sprites[addr]&255)) color=t->sprites[addr];
            else if (v->gx && model[at+3]) {
                memcpy(dst+at,model+at,4);
                continue;
            }
            for (unsigned k=0;k<4;++k) dst[at+k]=(u8)(color>>(24-8*k));
        }
        if (v->master) {
            unsigned k=(255u*(v->master&31)+8)/16, color=v->master>>14==1 ? 255 : 0;
            for (unsigned j=0;j<4*SCREEN_PX;j++) if ((j&3)!=3)
                dst[j]=(dst[j]*(255-k)+color*k+127)/255;
        }
    }
    return 1;
}
#endif

static void check(const char *name,unsigned frame,unsigned mode,unsigned clean_pair)
{
#ifdef NATIVE_TEST
    assert(fread(expected_lcd,1,sizeof expected_lcd,stdin)==sizeof expected_lcd);
    policy=mode;
    submitted=dual=bands=mask_uploads=objects=0;
    int ok=ctr_native_menu();
    if ((mode==REQUIRED && !ok) || (mode>=REJECT && ok) || ok!=(int)submitted) {
        fprintf(stderr,"%s frame %u eligibility %d submitted %u policy %u\n",name,frame,ok,submitted,mode);
        ++failed;
        return;
    }
    if (!ok) { ++rejected; return; }
    if (clean_pair && (dual!=3 || bands || mask_uploads)) {
        fprintf(stderr,"%s frame %u scroll-only update uploaded data (dual=%u bands=%06x mask=%u)\n",
                name,frame,dual,bands,mask_uploads);
        ++failed;
    }
    selectors+=dual==3;
    no_upload+=!bands && !mask_uploads;
    partial+=bands && bands!=0xffffff;
    for (unsigned i=0;i<2;++i) {
        if (!memcmp(lcd[i],expected_lcd[i],sizeof lcd[i])) continue;
        if (fade_limit[i]) {
            /* PICA interpolates 8-bit channels. Eidos first converts
             * through the DS 6-bit brightness unit. Bound only those
             * intermediate fade frames. All endpoints must be exact. */
            unsigned worst=0;
            for (unsigned j=0;j<sizeof lcd[i];j++) {
                int d=(int)lcd[i][j]-(int)expected_lcd[i][j];
                if (d<0) d=-d;
                if ((j&3)==3) assert(!d);
                if ((unsigned)d>worst) worst=d;
            }
            if (worst>max_fade_error) max_fade_error=worst;
            if (worst<=8) continue;
        }
        unsigned pos=0;
        while (lcd[i][pos]==expected_lcd[i][pos]) ++pos;
        if (failed<24)
            fprintf(stderr,"%s frame %u LCD %u at %u,%u channel %u expected %u got %u "
                    "dual=%u bands=%06x mask=%u objects=%u\n",name,frame,i,(pos/4)%256,pos/1024,
                    pos%4,expected_lcd[i][pos],lcd[i][pos],dual,bands,mask_uploads,objects);
        ++failed;
        return;
    }
    ++matched;
#else
    u32 flags[2];
    assert(!g2d_hw_render(&fixture,model,expected_lcd[0],expected_lcd[1],flags));
    assert(fwrite(expected_lcd,1,sizeof expected_lcd,stdout)==sizeof expected_lcd);
#endif
}

static u32 random_state=0xda079d51;
static u8 next_byte(void)
{
    random_state=random_state*1664525u+1013904223u;
    return (u8)(random_state>>24);
}

static void set_reg(unsigned pos,u32 value) { memcpy(regs+pos,&value,4); }
static void put16(u8 *buf,unsigned off,u16 value) { memcpy(buf+off,&value,2); }

static void setup(unsigned summary)
{
    memset(regs,0,sizeof regs);
    memset(attrs,0,sizeof attrs);
    memset(model,0,sizeof model);
    fixture.io=regs;
    fixture.oam=attrs;
    fixture.pal=palettes;
    for (unsigned i=0;i<sizeof palettes;++i) palettes[i]=next_byte();
    set_reg(REG_POWCNT1,0x820f);
    set_reg(0,summary ? 0x00211f18 : 0x00211f10);
    set_reg(8,summary ? 0x0c090f18 : 0x4a090f18);
    set_reg(12,summary ? 0x0e130d12 : 0x0e034c12);
    set_reg(0x50,summary ? 0x100d1e44 : 0x0a100854);
    set_reg(0x1000,0x00211f10);
    set_reg(0x1008,0x0d110c00);
    set_reg(0x100c,0x0f0b0e0a);
    set_reg(0x1050,0x100d0844);
    for (unsigned en=0;en<2;++en) {
        for (unsigned page=0;page<8;++page) {
            fixture.bg_page[en][page]=bgdata[en]+page*16384;
            fixture.obj_page[en][page]=objdata[en]+page*16384;
        }
        for (unsigned off=0;off<sizeof bgdata[en];++off) {
            bgdata[en][off]=(next_byte()&3) ? next_byte() : 0;
            objdata[en][off]=next_byte();
        }
        /* Foreground maps reference sparse characters. BG3 uses two
         * nonzero indices, flipped tiles and an entire 256-row period. */
        for (unsigned layer=0;layer<4;++layer) {
            unsigned cnt=bw_rd16(regs+en*4096+8+layer*2);
            u8 *map=bgdata[en]+((cnt>>8)&31)*2048;
            u8 *chars=bgdata[en]+((cnt>>2)&15)*16384;
            unsigned rear=layer==3 && (summary || en);
            if (rear) {
                for (unsigned j=0;j<32;++j) chars[32+j]=(j%5) ? 0x12 : 0x21;
            } else memset(chars,0,32);
            for (unsigned j=0;j<1024;++j) {
                unsigned entry=rear ? 0x4001u : (next_byte()&1) ? 2u+next_byte() : 0;
                put16(map,j*2,entry|((next_byte()&3)<<10));
            }
        }
        for (unsigned i=0;i<128;++i) {
            u8 *a=attrs+en*1024+8*i;
            a[0]=i*9;
            a[1]=i<20 ? ((i&3)==2 ? 4 : 0) : 2;
            a[2]=23*i;
            a[3]=0x40;
            a[4]=i;
            a[5]=(i&3)*4;
        }
    }
}

static void draw_model(unsigned i)
{
    memset(model,0,sizeof model);
    for (unsigned row=0;row<60;++row) {
        u8 *out=model+4*(256*row+(i*3)%180);
        for (unsigned col=0;col<64;++col) {
            if ((col+row)%7) {
                out[4*col]=(u8)(col*4);
                out[4*col+1]=(u8)(row*3);
                out[4*col+2]=(u8)(i*7);
                out[4*col+3]=255;
            }
        }
    }
}

static void scroll_tests(void)
{
    setup(1);
    for (unsigned i=0;i<108;++i) {
        draw_model(i);
        set_reg(REG_POWCNT1,i&1 ? 0x820f : 0x020f);
        unsigned d=i<36 ? 248+i : i<56 ? 293-i : 511-i/2;
        set_reg(0x1c,d|((511-d)<<16));
        set_reg(0x101c,(511-d)|(d<<16));
        if (i>=20) {
            if (i%6==0) attrs[2]=attrs[1026]=9*i;
            if (i%9==0) attrs[5]^=12;
            if (i%4==0) palettes[2*65]^=0x54;
            if (i%5==0) palettes[1024+2*66]^=0x19;
            if (i%12==0) palettes[512+2*8]^=0x71;
            if (i%7==0) bgdata[0][0x6000+64*(i%24)]^=0x15;
            if (i%11==0) bgdata[1][0x8000+32*12]^=0xb4;
            if (i%8==0) objdata[1][i]^=0xcc;
            if (i==42 || i==47) bgdata[0][0x10000+32]^=0x08; /* third colour */
            if (i==53 || i==59) bgdata[1][0x7800+64*31]^=0x08; /* below visible area */
            if (i==68 || i==74) bgdata[0][0x7000+1]^=4;
        }
        check("Summary",i,REQUIRED,i>0 && i<20);
    }
}

static void standard_tests(void)
{
    setup(0);
    for (unsigned i=0;i<96;++i) {
        unsigned opaque=i>=48;
        if (opaque) {
            set_reg(0x50,0);
            set_reg(0x1050,0);
        }
        if (i%6==0) attrs[2]=attrs[1026]=13*i;
        if (i%7==0) attrs[1]^=4;
        if (i%3==0) palettes[1536+2*(i%15+1)]^=0x55;
        if (i%4==0) bgdata[0][0x5000+64*(i%24)]^=2;
        if (i%13==0) bgdata[1][0x10000+32*7]^=0x06;
        if (i%8==0) regs[8]^=3;
        if (i%9==0) regs[0x100a]^=1;
        if (i%11==0) set_reg(0x14,((i*5)&511)|(5<<16));
        if (i%17==0) regs[1]^=4;
        set_reg(REG_POWCNT1,i&1 ? 0x020f : 0x820f);
        check(opaque ? "opaque" : "Party",i,REQUIRED,0);
    }
    set_reg(0x1000,0x00219f10);
    set_reg(0x1050,0x0a060844);
    attrs[1025]=8; /* OBJ window */
    for (unsigned i=0;i<12;++i) {
        attrs[1026]=19*i;
        put16(regs,0x104a,i&1 ? 0x3f27 : 0x2313);
        check("Pokédex window",i,REQUIRED,0);
    }
}

static void blend_tests(void)
{
    setup(0);
    /* Alias the large main VRAM window. The high DISPCNT bits that
     * address it must not obscure a change in BG priority. */
    for (unsigned p=8;p<32;++p)
        fixture.bg_page[0][p]=fixture.bg_page[0][p&7];
    regs[3]=0x3f;
    set_reg(0x50,0);
    for (unsigned i=0;i<16;++i) {
        regs[8]=(regs[8]&~3)|(i&3);
        regs[10]=(regs[10]&~3)|(i>>2);
        check("priority change",i,REQUIRED,0);
    }
    for (unsigned i=0;i<64;++i) {
        for (unsigned en=0;en<2;++en) {
            u8 *io=regs+en*4096;
            io[1]=0x10|(next_byte()&15);
            io[0x50]=(next_byte()&63)|((i&1)*64);
            io[0x51]=next_byte()&63;
            io[0x52]=next_byte()&31;
            io[0x53]=next_byte()&31;
            for (unsigned n=0;n<4;++n)
                io[8+n*2]=(io[8+n*2]&~3)|(next_byte()&3);
            attrs[en*1024+1]=(i&2) ? 4 : 0;
            attrs[en*1024+5]=(i&3)*4;
        }
        check("blend targets",i,OPTIONAL,0);
    }
    for (unsigned p=8;p<32;++p) fixture.bg_page[0][p]=NULL;
    setup(1);
    draw_model(14);
    for (unsigned i=0;i<12;++i) {
        /* A transparent alternative must reveal the backdrop or a
         * lower-priority OBJ. Exercise one- and two-colour selectors. */
        memset(bgdata[0]+0x10000+32,(i&1) ? 0x10 : 0x11,32);
        memset(bgdata[1]+0x8000+32,(i&2) ? 0x02 : 0x22,32);
        set_reg(0x1c,i|((256-i)<<16));
        set_reg(0x101c,(256-i)|(i<<16));
        check("transparent selector",i,REQUIRED,0);
    }
}

/* Main BG3 uses a native scrolling texture. Sub uses exact alpha
 * over a many-colour rear map and an object-window visibility mask. */
static void dex_tests(void)
{
    setup(0);
    set_reg(0,0x00211f10);
    set_reg(8,0x1e091f00);
    set_reg(12,0x1c1b1d12);
    set_reg(0x50,0);
    set_reg(0x1000,0x00219f10);
    set_reg(0x1008,0x1e191f00);
    set_reg(0x100c,0x1c1b1d12);
    set_reg(0x1050,0x0a060844);
    set_reg(0x104a,0x133f);
    attrs[1025]=8;
    for (unsigned i=0;i<45;++i) {
        set_reg(0x1c,240+i);
        set_reg(0x101c,255-i*3);
        if (i%3==0) attrs[1026]+=7;
        if (i%7==0) palettes[2*i]^=3;
        if (i%9==0) palettes[1024+i]^=15;
        if (i%11==0) bgdata[0][0xe000+i]^=3;
        if (i%17==0) set_reg(0x104a,i==17 ? 0x3f00 : 0x133f);
        check("dex scroll",i,REQUIRED,0);
    }
    set_reg(0x101c,0x010001);
    check("dex vertical",45,REQUIRED,0);
    set_reg(0x101c,0x0000ff);
    check("dex resume",46,REQUIRED,0);
}

static void mosaic_tests(void)
{
    setup(1);
    draw_model(5);
    for (unsigned i=0;i<42;++i) {
        unsigned m=i%7, grid=m==6 ? 0xff : m*0x21;
        regs[12]=(regs[12]&~64)|((i%9) ? 64 : 0);
        regs[0x100a]|=64;
        regs[0x100c]|=64;
        regs[REG_MOSAIC]=grid;
        regs[REG_SUB_BASE+REG_MOSAIC]=grid;
        if (i%7==1) {
            set_reg(0x18,(i&511)|((511-i)<<16));
            set_reg(0x1014,(i<<16)|213);
            bgdata[1][0x6800+2*i]^=3;
        }
        if (i%5==1) attrs[2]=7*i;
        check("Summary mosaic",i,REQUIRED,0);
        if (m==3) check("Summary mosaic held",i,REQUIRED,1);
    }
    regs[REG_MOSAIC]=regs[REG_SUB_BASE+REG_MOSAIC]=0;
    check("Summary mosaic exit",42,REQUIRED,0);
}

static void cursor_tests(void)
{
    setup(1);
    draw_model(2);
    for (unsigned i=0;i<256;i++) attrs[8*i+1]=2;
    attrs[1]=0;
    attrs[0]=88;
    attrs[2]=12;
    attrs[3]=0;
    attrs[5]=0;
    check("cursor start",0,REQUIRED,0);
#ifdef NATIVE_TEST
    unsigned original=sprite_frames;
#endif
    for (unsigned i=0;i<32;i++) {
        attrs[2]=(i*7+13)&255;
        if (i&1) palettes[514]^=0x3c;
        check("cursor step",i,REQUIRED,0);
    }
#ifdef NATIVE_TEST
    assert(sprite_frames-original==32);
#endif
    for (unsigned i=0;i<12;i++) {
        attrs[5]=(i%3)*4;
        attrs[1]=(i&2) ? 2 : 0;
        check("cursor priority",i,REQUIRED,0);
    }
    attrs[1]=2;
    check("fade baseline",0,REQUIRED,0);
    for (unsigned i=1;i<=15;++i) {
        set_reg(0x6c,0x4000|i);
        set_reg(0x106c,0x8000|i);
        check("GPU master",i,REQUIRED,1);
    }
    set_reg(0x6c,0); set_reg(0x106c,0);
    check("fade end",16,REQUIRED,1);
}

static void split_tests(void)
{
    /* Exercise a low-linear-memory path, followed by a later allocation
     * without a change to the game's input state. */
    setup(1);
    draw_model(4);
    for (unsigned i=0;i<40;i++) {
#ifdef NATIVE_TEST
        omit_optional=(i/5)&1;
#endif
        if (i%5) attrs[1026]+=11;
        check("optional sprites",i,REQUIRED,0);
    }
#ifdef NATIVE_TEST
    omit_optional=0;
#endif
    check("optional sprites restored",40,REQUIRED,0);
}
static void guard_tests(void)
{
    setup(1);
    draw_model(0);
    check("baseline",0,REQUIRED,0);
    set_reg(0x6c,0x8010); set_reg(0x106c,0x4010);
    check("full master fade",0,REQUIRED,0);
    set_reg(0x6c,0); set_reg(0x106c,0);
    for (unsigned n=NO_BUFFERS;n<=NO_SUBMIT;++n) {
        palettes[2*65]^=0x47;
        bgdata[1][0x7800+1]^=4;
        check("unavailable",n,n,0);
        check("retry",n,REQUIRED,0);
    }
    regs[12]^=64;
    check("identity mosaic",0,OPTIONAL,0);
    regs[12]^=64;
    regs[REG_MOSAIC]=0x22;
    const unsigned reject[][2]={
        {0,128},{0,1},{0x1001,32},{8,1},{16,1},{14,64},{0x1008,128},{0x1050,128}
    };
    for (unsigned i=0;i<sizeof reject/sizeof *reject;++i) {
        regs[reject[i][0]]^=reject[i][1]&255;
        regs[reject[i][0]+1]^=reject[i][1]>>8;
        check("unsupported",i,REJECT,0);
        regs[reject[i][0]]^=reject[i][1]&255;
        regs[reject[i][0]+1]^=reject[i][1]>>8;
    }
    regs[REG_MOSAIC]=0;
    attrs[1]=4; /* semi-transparent priority-zero OBJ above the GX draw */
    check("front semi",0,OPTIONAL,0);
    attrs[1]=0;
    check("recovered",0,REQUIRED,0);
    regs[1]^=1;
    check("hidden GX",0,OPTIONAL,0);
    regs[1]^=1;
    set_reg(0x50,0x100d1e54);
    check("OBJ first target",0,OPTIONAL,0);
    set_reg(0x50,0x100d1e44);
    check("recovered",1,REQUIRED,0);
}

static void call_tests(void)
{
    setup(1);
    static u8 extra[131072],ext[2][8192];
    for (unsigned i=8;i<16;i++) fixture.bg_page[0][i]=extra+(i-8)*16384;
    for (unsigned k=0;k<2;k++) {
        fixture.bg_extpal[0][2+k]=ext[k];
        for (unsigned i=0;i<8192;i++) ext[k][i]=next_byte();
    }
    for (unsigned i=0;i<sizeof extra;++i) extra[i]=next_byte()&3 ? 0 : next_byte();
    set_reg(0,0x40211f15);
    set_reg(8,0x0c030f08);
    set_reg(12,0x4e2a6d11);
    set_reg(0x20,256); set_reg(0x24,256u<<16);
    set_reg(0x30,256); set_reg(0x34,256u<<16);
    set_reg(0x50,0x04101e41);
    set_reg(0x1000,0x00011810);
    set_reg(0x100c,0x0f030000);
    set_reg(0x1050,0);
    for (unsigned i=0;i<768;i++) {
        put16(bgdata[0],0x6800+2*i,i|((i%4)<<10)|((i%16)<<12));
        put16(bgdata[0],0x7000+2*i,1023-i|((i%3)<<10)|((i%15)<<12));
    }
    for (unsigned i=0;i<48;i++) {
        set_reg(0x14,next_byte()|(next_byte()<<16));
        if (i==4) attrs[1]=4;
        if (i==6) set_reg(0xc,0x4e296d12);
        if (i==8) ext[0][0x1ca1]^=173;
        if (i==10) bgdata[0][0x10000+64*460]^=31;
        if (i==12) bgdata[0][0x6803]^=24;
        if (i==14) set_reg(0x10,0x10007);
        if (i==16) palettes[14]^=31;
        if (i==18) set_reg(0xc,0x4e2b4d1e);
        if (i==20) attrs[2]+=32;
        if (i==22) set_reg(0x6c,0x4003);
        if (i==24) set_reg(0x6c,0);
        if (i==28) set_reg(0x304,0);
        if (i==30) set_reg(0x304,0x8000);
#ifdef NATIVE_TEST
        omit_optional=(i>=32 && i<42);
#endif
        check("call",i,i==43 ? NO_SUBMIT : REQUIRED,0);
    }
    check("call still",0,REQUIRED,0);
#ifdef NATIVE_TEST
    assert(!bands && !mask_uploads);
#endif
    set_reg(0x20,255); check("affine fallback",0,REJECT,0);
    set_reg(0x20,256);
    fixture.bg_extpal[0][3]=NULL; check("missing slot",0,REJECT,0);
    fixture.bg_extpal[0][3]=ext[1]; check("slot restored",0,REQUIRED,0);
    setup(1); check("back to summary",0,REQUIRED,0);
}

/* Change one kind of input at a time, and now and then several. Skipped
 * layers or sprites must still give the reference picture, also when a page
 * is unmapped in the very frame a new sprite replaces the input plan. */
static void selective_tests(void)
{
    static u8 *pages[2][8];
    for (unsigned layout=0;layout<4;++layout) {
        setup(layout==0 || layout==3);
        draw_model(layout);
        if (layout==1) { set_reg(0x50,0); set_reg(0x1050,0); }
        if (layout==2) {
            set_reg(0,0x00211f10);
            set_reg(8,0x1e091f00);
            set_reg(12,0x1c1b1d12);
            set_reg(0x50,0);
            set_reg(0x1000,0x00219f10);
            set_reg(0x1008,0x1e191f00);
            set_reg(0x100c,0x1c1b1d12);
            set_reg(0x1050,0x0a060844);
            set_reg(0x104a,0x133f);
            attrs[1025]=8;
        }
        for (unsigned en=0;en<2;++en) for (unsigned k=0;k<8;++k) pages[en][k]=(u8 *)fixture.bg_page[en][k];
        check("selective start",layout,layout==3 ? OPTIONAL : REQUIRED,0);
        for (unsigned i=0;i<150;++i) {
            unsigned edits=(next_byte()%5) ? 1 : 1+next_byte()%4;
            while (edits--) {
                unsigned en=next_byte()&1, at=next_byte()|next_byte()<<8;
                u8 *obj=attrs+en*1024+8*(next_byte()%20);
                switch (next_byte()%10) {
                case 0: case 1: case 2: palettes[en*1024+(at&511)]^=next_byte(); break;
                case 3: palettes[en*1024+512+(at&511)]^=next_byte(); break;
                case 4: obj[2]+=next_byte()&15; obj[0]+=next_byte()&7; break;
                case 5: obj[4]=next_byte(); break;
                case 6: objdata[en][at&8191]^=next_byte(); break;
                case 7: {
                    unsigned cnt=bw_rd16(regs+en*4096+8+2*(next_byte()&3));
                    bgdata[en][((cnt>>8)&31)*2048+(at&2047)]^=next_byte()&3;
                    break;
                }
                case 8: {
                    unsigned cnt=bw_rd16(regs+en*4096+8+2*(1+(next_byte()&1)));
                    bgdata[en][((cnt>>2)&15)*16384+32+(at&8191)]^=next_byte()&15;
                    break;
                }
                default: {
                    /* The layers' pages come and go, with or without a sprite. */
                    unsigned page=(bw_rd16(regs+en*4096+10)>>2)&7;
                    fixture.bg_page[en][page]=fixture.bg_page[en][page] ? NULL : pages[en][page];
                    if (at&1) obj[4]=next_byte();
                    break;
                }
                }
            }
            check("selective",layout*1000+i,OPTIONAL,0);
        }
    }
}

int main(void)
{
    scroll_tests();
    standard_tests();
    blend_tests();
    dex_tests();
    mosaic_tests();
    cursor_tests();
    split_tests();
    guard_tests();
    call_tests();
    selective_tests();
#ifdef NATIVE_TEST
    assert(getchar()==EOF);
    printf("%u native LCD pairs matched Eidos, %u fallbacks, %u failures. "
           "%u dual selectors, %u unchanged, %u partial uploads.\n",
           matched,rejected,failed,selectors,no_upload,partial);
    printf("%u foreground-only draws, %u tiles flushed versus %u for whole bands.\n",
           sprite_frames,uploaded_tiles,previous_tiles);
    printf("Rebuilt: unchanged %u, colours only %u, sprites %u, layers %u, both %u.\n",built[0],
           built[MENU_COLORS],built[MENU_OBJS]+built[MENU_OBJS|MENU_COLORS],
           built[MENU_BGS]+built[MENU_BGS|MENU_COLORS],built[MENU_BGS|MENU_OBJS]+built[MENU_REDO]);
    assert(built[MENU_COLORS]>100 && built[MENU_OBJS]>50 && built[MENU_BGS]>50);
    printf("Intermediate master fade peak difference %u/255.\n",max_fade_error);
    assert(selectors && no_upload && partial && uploaded_tiles<previous_tiles);
    return failed!=0;
#else
    return 0;
#endif
}
