/* Run with tests/run.sh. Exercises GX submission, the real rasterizer,
 * G2D composition and the public presentation API without a game image. */
#include "wide_internal.h"
#include "measure.h"
#include "dsmem.h"
#include "g2d.h"
#include "hw3d.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "effects.inc"

static u8 top[256*192*4], lower[256*192*4];
extern unsigned ctr_stereo_style;

/* Emulate the battle overlays without a game image. */
static unsigned battle, field;
int bw_overlay_is_loaded(u32 id)
{
    return (id==21 && field) || (id==93 && (battle&1)) || (id==94 && (battle&2));
}
void bw_game_globals_register(void) {}

static void cmd(u32 op, u32 value)
{
    g3d_hw_port_write(0x04000400u + op*4u, value);
}

static void quad(s16 left, s16 bottom, s16 right, s16 top_y, s16 z, u16 rgb)
{
    cmd(0x29, 0x001f00c0); /* opaque, both faces */
    cmd(0x20, rgb);
    cmd(0x40, 1);
    for (int k = 0; k < 4; ++k) {
        u32 x = (u16)(k == 1 || k == 2 ? right : left);
        u32 y = (u16)(k < 2 ? bottom : top_y);
        cmd(0x23, x | (y << 16));
        cmd(0x23, (u16)z);
    }
    cmd(0x41, 0);
}

static void draw(int perspective)
{
    G3dMtx m;
    g3d_mtx_identity(&m);
    cmd(0x10, 0);
    if (perspective) {
        /* w = z and z' = z - 1. */
        m.m[11] = 4096;
        m.m[14] = -4096;
        m.m[15] = 0;
        for (int i = 0; i < 16; ++i) cmd(0x16, m.m[i]);
        int edge = perspective == 3 ? 8000 : 12000;
        quad(-edge, -9000, edge, 9000, 8192, 31 << 10);
        if (perspective != 2) quad(-1200, -1200, 1200, 1200, 4096, 31);
        quad(-900, -900, 900, 900, 8192, 31 << 10);
    }
    cmd(0x15, 0); /* 2D in GX, should align and stop at DS boundaries */
    quad(-8000, -3000, 8000, -2500, -2048, 31 << 5);
    cmd(0x50, 0);
    g3d_hw_flush();
    u32 unsupported[2];
    assert(g2d_hw_render_dsmem(g3d_hw_frame(), top, lower, unsupported) == 0);
}

static const u8 *pixel(int right, int x, int y)
{
    const u8 *p = eidos3ds_screen(right);
    assert(p);
    return p + (320*y+x)*4;
}

static int edge(int eye)
{
    for (int x = 0; x < 320; ++x)
        if (pixel(eye,x,96)[0] > 200) return x;
    return -1;
}

/* Mirror the two clip-space terms uploaded to both vertex programs. */
static float shader_shift(float plane,float gain,float low,float high,float pivot,int w)
{
    float first=plane*4096-w;
    float second=(plane+pivot)*4096-(pivot ? 2.f : 1.f)*w;
    float dx=fminf(first,second)*gain;
    return fminf(high*w,fmaxf(low*w,dx));
}

static void check_styles(void)
{
    /* With this depth range, taking either extreme as the convergence
     * plane would pin the three midrange objects to the same limit. */
    G3dVertex v[] = {
        {.x=-32000, .w=24576, .ctr_perspective=1},
        {.x= 32000, .w=24576, .ctr_perspective=1},
        {.x=-1000, .w=1536, .ctr_perspective=1},
        {.x=0, .w=6144, .ctr_perspective=1},
        {.x=-3000, .w=5632, .ctr_perspective=1},
        {.x= 3000, .w=6656, .ctr_perspective=1},
        {.x=500, .w=1024},                       /* HUD */
        {.x=500, .w=-1024, .ctr_perspective=1}, /* behind the eye */
        {.w=16384, .z=17000, .ctr_perspective=1} /* outside depth range */
    };
    G3dGeom g = {.verts=v, .n_verts=9, .n_polys=1};
    s32 x[9][2];
    float plane, gain, low, high, pivot;
    const int planes[] = {6144,8192,4915,6144};
    const int scale[] = {1200,450,750,0};
    ctr_reset_view();
    /* No reset between styles. Check the very first frame for each. */
    for (int percent=100; percent>=0; percent-=25) {
      for (unsigned mode=0; mode<=3; ++mode) {
        eidos3ds_depth = percent;
        ctr_stereo_style = mode;
        assert(ctr_begin_view(&g,1) == (percent && mode!=3 ? 2 : 1));
        ctr_projection_params(&plane,&gain);
        ctr_projection_bounds(&low,&high,&pivot);
        assert(pivot==0);
        assert(plane*4096 == planes[mode]);
        assert(gain*65536 == (65536LL*percent*scale[mode]) / 1600000);
        float bound = 3.f/160 * (mode ? percent/100.f : 1.f);
        if (mode!=3) {
            assert(fabsf(low - (mode==1 ? 0.f : -bound)) < 1e-7f);
            assert(fabsf(high - (mode==2 ? 0.f : bound)) < 1e-7f);
        }
        ctr_project_pair(&g,x);
        float shift[6];
        for (int i=0; i<6; ++i) {
            int d = x[i][0]-x[i][1];
            assert(x[i][0]+x[i][1] == 2*(v[i].x*4/5));
            assert(abs(d)*160 <= 6*v[i].w);
            if (!percent || mode==3) assert(!d);
            if (mode==1) assert(d>=0);
            if (mode==2) assert(d<=0);

            /* Compare against the intended per-eye displacement in LCD
             * source pixels, independently of the fitted plane and gain. */
            float px = 12.f*(6144.f/v[i].w-1.f);
            if (!mode) px *= percent/100.f;
            if (px>3) px=3;
            if (px< -3) px= -3;
            if (mode==1 || mode==2) px = (px+(mode==1 ? 3 : -3))*percent/200;
            if (mode==3) px=0;
            shift[i] = 80.f*d/v[i].w;
            assert(fabsf(shift[i]-px) <= 160.f/v[i].w + 0.01f);

            /* Compare the software path to the shader's signed shift,
             * allowing fixed-point truncation of one unit per eye. */
            float dx=shader_shift(plane,gain,low,high,pivot,v[i].w);
            assert(fabsf(d/2-dx) <= 1.01f);
        }
        if (percent && mode!=3) {
            assert(shift[2]>shift[4] && shift[4]>shift[3]);
            assert(shift[3]>shift[5] && shift[5]>shift[0]);
        }
        assert(x[6][0]==x[6][1] && x[7][0]==x[7][1]);
      }
    }

    /* All styles use one filtered center, even across mode changes. */
    eidos3ds_depth=100;
    v[3].w+=160;
    int center=6144;
    for (unsigned i=1; i<=3; ++i) {
        ctr_stereo_style = i%3;
        center += (v[3].w-center)/16;
        ctr_begin_view(&g,1);
        ctr_projection_params(&plane,&gain);
        assert(plane*4096 == (i==1 ? center*4/3 : i==2 ? center*4/5 : center));
    }
    assert(!ctr_begin_view(&g,0));
    ctr_reset_view();
}

static void check_battle(void)
{
    /* Sample camera zooms on both sides of convergence, the change in
     * slope and the far limit. Include a fixed HUD and a moving effect. */
    static const int distance[]={5,10,11,12,13,14,15,16,17,20,28,32,33,256};
    enum { HUD=sizeof(distance)/sizeof(*distance), FX, COUNT };
    G3dVertex v[COUNT]={{0}};
    for (unsigned i=0;i<HUD;++i)
        v[i]=(G3dVertex){.w=distance[i]*4096, .ctr_perspective=1};
    v[0].x=-7*4096;
    v[1].x=14*4096;
    v[HUD]=(G3dVertex){.x=100, .w=28*4096};
    v[FX]=(G3dVertex){.w=24*4096, .ctr_perspective=1};
    G3dGeom g = {.verts=v, .n_verts=COUNT, .n_polys=1};
    s32 x[COUNT][2];
    float plane,gain,low,high,pivot;
    ctr_reset_view();
    battle=3;
    for (unsigned mode=0;mode<=3;++mode) {
        ctr_stereo_style=mode;
        float previous[HUD]={0};
        for (unsigned depth=0;depth<=101;++depth) {
            eidos3ds_depth=depth;
            unsigned strength=mode==3 ? 0 : depth>100 ? 100 : depth;
            int stereo=strength!=0;
            assert(ctr_begin_view(&g,1)==1+stereo);
            ctr_projection_params(&plane,&gain);
            ctr_projection_bounds(&low,&high,&pivot);
            ctr_project_pair(&g,x);
            assert(plane==10 && pivot==16 && high==0);
            assert(fabsf(low+3.f*strength/16000.f)<1.e-7f);
            int original_gain=(strength*5*65536)/(200*160);
            assert(gain*65536==original_gain);
            assert(x[HUD][0]==x[HUD][1]);
            float last=0;
            for (unsigned i=0;i<HUD;++i) {
                int w=distance[i];
                int d=x[i][1]-x[i][0];
                float pixels=160.f*d/v[i].w;
                assert(d>=0 && pixels<=0.06f*strength+0.001f);
                if (!stereo || w<=10) assert(d==0);
                /* The original near projection must match bit for bit. */
                if (w<=16) {
                    int old=w<=10 ? 0 : (w-10)*4096*original_gain/65536;
                    assert(d==2*old);
                }
                float expected=fmaxf(5.f-50.f/w,10.f-130.f/w);
                expected=fminf(6.f,fmaxf(0,expected));
                assert(fabsf(pixels-expected*strength/100.f)<0.012f);
                if (strength==100 && w>10 && w<=33) assert(pixels>last);
                assert(pixels>=previous[i]);
                if (depth==101) assert(pixels==previous[i]);
                previous[i]=pixels;
                float dx=shader_shift(plane,gain,low,high,pivot,v[i].w);
                assert(fabsf(dx+d/2)<=1.01f);
                last=pixels;
            }
            s32 prev[COUNT][2];
            memcpy(prev,x,sizeof x);
            v[FX].w=v[FX].w==4096 ? 300*4096 : 4096;
            assert(ctr_begin_view(&g,1)==1+stereo);
            ctr_project_pair(&g,x);
            assert(!memcmp(prev,x,FX*sizeof(*x)));
        }
    }
    /* Neither of the overlays on its own is enough to lock projection. */
    ctr_stereo_style=1;
    for (battle=1;battle<=2;++battle) {
        assert(ctr_begin_view(&g,1)==2);
        ctr_projection_bounds(&low,&high,&pivot);
        assert(!low && high>0 && !pivot);
    }
    battle=ctr_stereo_style=0;
    ctr_reset_view();
    puts("Battle stereo checked across 408 style/depth combinations and changing effects");
}

static void check_sunlight(void)
{
    /* Screen-space corners and relative W of a sloping light shaft.
     * The higher corner starts well inside the widescreen left edge. */
    G3dVertex v[4], ref[4];
    const int x[4]={-7,131,146,43}, y[4]={103,108,-73,-75};
    const int scale[4]={148,146,198,200};
    for (int i=0;i<4;++i)
        v[i]=(G3dVertex){.x=(x[i]-160)*3*scale[i],.y=(96-y[i])*4*scale[i],
            .w=384*scale[i],.z=192*scale[i],.s=i==1 || i==2 ? 1024 : 0,
            .t=i<2 ? 1024 : -1024,.ctr_perspective=1};
    memcpy(ref,v,sizeof v);
    u32 indices[4]={0,1,2,3};
    G3dPoly p={.count=4,.teximage=0x19ba1234,.attr=0x021f8081};
    G3dGeom g={.verts=v,.n_verts=4,.polys=&p,.n_polys=1,.idx=indices,.n_idx=4};
    p.teximage^=0x10000;
    ctr_extend_sunlight(&g);
    assert(!memcmp(v,ref,sizeof v));
    p.teximage^=0x10000;
    indices[3]=2;
    ctr_extend_sunlight(&g);
    assert(!memcmp(v,ref,sizeof v));
    indices[3]=3;
    p.attr=0x02078081; /* animated alpha */
    ctr_extend_sunlight(&g);
    for (int i=0;i<2;++i) {
        G3dVertex *a=v+3*i,*b=v+1+i;
        assert(!memcmp(b,ref+1+i,sizeof *b));
        assert(128LL*a->x < -164LL*a->w && a->s==-512);
        /* s=0 still intersects the original left edge, including depth. */
        assert(2*a->x+b->x==3*ref[3*i].x && 2*a->y+b->y==3*ref[3*i].y);
        assert(2*a->w+b->w==3*ref[3*i].w && 2*a->z+b->z==3*ref[3*i].z);
    }
    memcpy(ref,v,sizeof v);
    ctr_extend_sunlight(&g);
    assert(!memcmp(v,ref,sizeof v));
    puts("Sunlight reaches the stereo margin and preserves the original flare");
}

static void check_effects(void)
{
    G3dVertex v[4];
    for (int i=0;i<4;++i) {
        int x=i<2 ? -128 : 128;
        v[i]=(G3dVertex){.x=x*32,.w=4096,.ctr_perspective=1,
            .s=80+16*x,.t=900-8*x+(i==1 || i==2 ? 256 : 0)};
    }
    ctr_extend_sheet(v);
    for (int i=0;i<4;++i) {
        int x=i<2 ? -164 : 164;
        assert(v[i].w==4096 && v[i].x==x*32 && v[i].s==80+16*x);
        assert(v[i].t==900-8*x+(i==1 || i==2 ? 256 : 0));
    }
    v[0].ctr_perspective=v[1].ctr_perspective=0;
    G3dGeom g={.verts=v,.n_verts=4,.n_polys=1};
    ctr_tag_particles(&g,1);
    assert(!v[0].ctr_perspective && v[1].ctr_perspective==2 && v[2].ctr_perspective==1);
    /* A particle in the left margin cannot qualify a one-sided scene. */
    assert(!ctr_begin_view(&g,1));
    v[2].x=-6000;
    v[3].w=5000;
    v[3].x=6000;
    eidos3ds_depth=100;
    assert(ctr_begin_view(&g,1)==2);
    s32 x[4][2];
    ctr_project_pair(&g,x);
    assert(x[1][0]==x[1][1] && x[1][0]==v[1].x*4/5);
}

static void check_pica(void)
{
    G3dVertex vertices[] = {
        {.x=-12000, .w=8192, .ctr_perspective=1},
        {.x= 12000, .w=8192, .ctr_perspective=1},
        {.x=-110, .w=4096, .ctr_perspective=1},
        {.x=500, .w=4096}
    }, copy[4];
    G3dGeom geom = {.verts=vertices, .n_verts=4, .n_polys=1};
    s32 x[4][2];
    memcpy(copy, vertices, sizeof(copy));
    for (int stereo=0; stereo<=1; ++stereo) {
        memcpy(vertices, copy, sizeof(copy));
        eidos3ds_depth = stereo*100;
        assert(ctr_begin_view(&geom, 1) == 1+stereo);
        ctr_project_pair(&geom, x);
        assert(!memcmp(copy, vertices, sizeof(copy)));
        if (stereo) ctr_project_eye(&geom, 1);
        for (int i=0; i<4; ++i)
            assert(x[i][1] == (stereo ? vertices[i].x : vertices[i].x*4/5));
        ctr_project_eye(&geom, 0);
        for (int i=0; i<4; ++i) assert(x[i][0] == vertices[i].x);
    }

    static u8 abgr[320*192*4], rgba[320*192*4], expected[320*192*4];
    G3dTarget target = {.width=320, .height=192, .rgba=lower};
    G2dLayer3d layer = {.width=320, .height=192, .enabled=1, .rgba=rgba};
    G2dColor color = {19, 37, 92};
    G2dPalette palette = {&color, 1};
    G2dBlend blend = {0};
    G2dFrameDesc d = {.g3d=&layer, .backdrop_pal=&palette, .blend=&blend};
    for (int i=0; i<320*192; ++i) {
        u8 *p = rgba+i*4;
        p[0] = i; p[1] = i>>7; p[2] = i*103; p[3] = i%3 ? i : 255;
        for (int j=0; j<4; ++j) abgr[i*4+j] = p[3-j];
    }
    ctr_unpack_eye(&target, abgr, 1);
    ctr_unpack_eye(&target, abgr, 0);
    for (int y=0; y<192; ++y)
        assert(!memcmp(lower+y*256*4, rgba+(y*320+32)*4, 256*4));
    for (int mode=0; mode<=3; ++mode) {
        blend.effect = mode;
        blend.first = 1;
        blend.second = mode == 1 ? G2D_LAYER_BD : 0;
        blend.evy = 5;
        layer.rgba = rgba;
        layer.width = 320;
        g2d_frame_compose_desc(&d, 320, 192, expected);
        layer.rgba = lower;
        layer.width = 256;
        ctr_compose_eye(&d, top, 0);
        g2d_frame_compose_desc(&d, 256, 192, top);
        ctr_present_eye(top);
        for (int eye=0; eye<2; ++eye)
            assert(!memcmp(expected, eidos3ds_screen(eye), sizeof(expected)));
    }
    extern void ctr_weather_tiles(const void *,unsigned,unsigned);
    field=1;
    layer.priority=3;
    blend=(G2dBlend){0};
    ctr_weather_tiles(&layer,64,512);
    G2dColor colors[32]={0};
    colors[17]=(G2dColor){255,0,0};
    G2dPalette drops={colors,32};
    u8 cell[]={1,1,1,1};
    ctr_weather_begin();
    ctr_weather_canvas(cell,4,1,20,510,0x1001,&drops);
    ctr_weather_canvas(cell,4,1,20,255,0x1001,&drops);
    ctr_weather_canvas(cell,4,1,20,284,0x1001,&drops);
    ctr_weather_canvas(cell,4,1,20,480,0x1001,&drops);
    ctr_compose_eye(&d,top,0);
    g2d_frame_compose_desc(&d,256,192,top);
    ctr_present_eye(top);
    for (int eye=0;eye<2;++eye) {
        const u8 *row=eidos3ds_screen(eye)+20*320*4;
        assert(!memcmp(row+32*4,top+20*256*4,256*4));
        for (unsigned i=0;i<320;++i) {
            if (i<4 || (i>=30 && i<=31) || (i>=288 && i<291) || i>=316)
                assert(row[4*i]==255 && !row[4*i+1] && !row[4*i+2]);
        }
    }
    ctr_weather_begin();
    ctr_weather_tiles(&layer,0,0);
    field=0;
}

/* One open side is enough in the field engine, and only there. */
static void room_views(void)
{
    extern int ctr_rooms;
    const unsigned was_field=field,was_battle=battle;
    assert(ctr_rooms);
    for (unsigned i=0;i<64;++i) {
        const int left=i&1,right=(i>>1)&1,deep=(i>>2)&1;
        field=(i>>3)&1; battle=(i>>4)&1 ? 3 : 0; ctr_rooms=(i>>5)&1;
        CtrViewStats s={.sum=8*40960,.n=8,.closest=40960,.farthest=deep ? 81920 : 40961,
                        .left=left,.right=right};
        const int expected=deep && ((left && right) ||
            ((left || right) && field && !battle && ctr_rooms));
        assert(ctr_view_accepts(&s)==expected);
        assert(!!ctr_view_finish(&s)==expected);
        s.n=0;
        assert(!ctr_view_finish(&s));
    }
    ctr_rooms=1; field=was_field; battle=was_battle;
}

/* A move may hide the whole stage. Keep the margins of a battle that
 * already opened them, but only while its text layers are off or a move
 * picture is loaded, and never past the end of the battle. */
static void effect_views(void)
{
    extern int ctr_effects;
    extern void ctr_bgfx_load(unsigned),ctr_bgfx_clear(void);
    const unsigned was_field=field,was_battle=battle;
    CtrViewStats open={.sum=8*40960,.n=8,.closest=40960,.farthest=81920,.left=1,.right=1};
    CtrViewStats side=open,none={0},flat=open;
    side.right=0;
    flat.farthest=40961;
    const CtrViewStats *hidden[]={&side,&none,&flat};
    field=0;
    for (unsigned i=0;i<16;++i) {
        const int on=i&1,seen=(i>>1)&1,text=(i>>2)&1,picture=(i>>3)&1;
        battle=0;
        assert(!ctr_view_accepts(&none));
        battle=3;
        ctr_effects=on;
        bw_io_write32(0x04000000u,text ? 0x00111f18u : 0x00111118u);
        if (picture) ctr_bgfx_load(3); else ctr_bgfx_clear();
        if (seen) assert(ctr_view_accepts(&open));
        for (unsigned k=0;k<3;++k) {
            assert(!!ctr_view_accepts(hidden[k])==(on && seen && (!text || picture)));
            assert(!!ctr_view_finish(hidden[k])==(on && seen && (!text || picture)));
        }
        battle=0;
        assert(!ctr_view_accepts(&none));
        battle=3;
        assert(!ctr_view_accepts(&none));
    }
    ctr_bgfx_clear();
    bw_io_write32(0x04000000u,0);
    ctr_effects=1; field=was_field; battle=was_battle;
}

int main(void)
{
    bw_ds_reset();
    g3d_hw_reset();
    bw_io_write16(G3D_HW_DISP3DCNT, 8);
    bw_io_write16(G3D_HW_CLEAR_DEPTH, 0x7fff);
    bw_io_write32(0x04000000, 0x10108);
    bw_io_write16(0x04000304, 0x8000);
    eidos3ds_depth = 100;
    draw(1);
    assert(eidos3ds_screen(0) != eidos3ds_screen(1));
    int left = edge(0), right = edge(1);
    printf("near edge, left %d right %d\n", left, right);
    assert(right > 100 && left > right && left - right <= 6);
    for (int e = 0; e < 2; ++e) {
        assert(pixel(e,0,96)[2] == 255 && pixel(e,319,96)[2] == 255);
        assert(pixel(e,160,96)[0] == 255);
        assert(pixel(e,31,160)[2] == 255 && pixel(e,32,160)[1] == 255);
        assert(pixel(e,287,160)[1] == 255 && pixel(e,288,160)[2] == 255);
    }
    for (int y = 0; y < 192; ++y) {
        assert(!memcmp(pixel(0,32,y), top + y*256*4, 256*4));
    }
    ctr_stereo_style=1;
    draw(1);
    assert(edge(0)>edge(1) && edge(0)-edge(1)<=6);
    ctr_stereo_style=2;
    draw(1);
    assert(eidos3ds_screen(0)!=eidos3ds_screen(1) && edge(0)==edge(1));
    ctr_stereo_style=3;
    draw(1);
    assert(eidos3ds_screen(0) && eidos3ds_screen(0)==eidos3ds_screen(1));
    ctr_stereo_style=0;
    eidos3ds_depth = 0;
    draw(1);
    assert(eidos3ds_screen(0) && eidos3ds_screen(0) == eidos3ds_screen(1));
    assert(edge(0) > right && edge(0) < left);
    bw_io_write16(0x0400006c, 0x8010);
    draw(1);
    for (int x = 0; x < 320; ++x) {
        const u8 *p = pixel(0,x,96);
        assert(!p[0] && !p[1] && !p[2]);
    }
    bw_io_write16(0x0400006c, 0);
    draw(0);
    assert(!eidos3ds_screen(0));
    draw(2); /* All billboards at one depth, like a flat introduction. */
    assert(!eidos3ds_screen(0));
    draw(3); /* Real depth, no geometry beyond the original edges. */
    assert(!eidos3ds_screen(0));
    bw_io_write16(0x04000304, 0);
    draw(1);
    assert(!eidos3ds_screen(0));
    bw_io_write16(0x04000304, 0x8000);
    bw_io_write16(0x04000010, 1);
    draw(1);
    assert(!eidos3ds_screen(0));
    bw_io_write16(0x04000010, 0);
    eidos3ds_wide = 0;
    draw(1);
    assert(!eidos3ds_screen(0));
    eidos3ds_wide = 1;
    check_styles();
    check_battle();
    check_effects();
    check_sunlight();
    check_pica();
    room_views();
    effect_views();
    puts("3DS widescreen and stereo GX smoke test passed");
    return 0;
}
