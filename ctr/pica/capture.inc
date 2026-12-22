#ifdef __3DS__
#include "pica/pica.h"
#include "telemetry.h"
#include "system/lcdfast/pixels.inc"

extern int ctr_scene_feedback(const PicaTileLayer *, unsigned, unsigned, u8 *);
extern int ctr_scene_wide(void);
extern int ctr_scene_direct(unsigned,const PicaTileLayer *,const PicaTileLayer *,unsigned,int,const PicaBattle *,unsigned);
extern void ctr_mark_gpu_view(int views,u8 *top);

static int ctr_field_layer(const G2dHwState *hw,PicaTileLayer *p,u16 cnt)
{
    unsigned sb=(cnt>>8)&31,cb=(cnt>>2)&15;
    const u8 *page=hw->bg_page[0][sb/8];
    if (!page) return 0;
    p->map=page+(sb%8)*2048;
    p->chars[0]=hw->bg_page[0][cb];
    p->chars[1]=hw->bg_page[0][cb+1];
    p->palette=hw->pal;
    return 1;
}

#include "pica/battle_obj.inc"
#include "pica/empty_obj.inc"

/* When BG0 is 3D, only its priority and mosaic bit affect this layer.
 * The battle inherits unused character and map bits from the field. */
static u32 ctr_3d_controls(const u8 *io)
{
    return bw_rd32(io+8)&0xffff0043u;
}

/* The sprite renderer already resolves overlaps between sprites. Keep
 * its winning priority per pixel when a throw spans both sides of BG1. */
static int ctr_obj_plane(const G2dHwState *hw,u32 dc,PicaBattle *out)
{
    static u8 objects[SCREEN_PX], behind[SCREEN_PX/8];
    if (ctr_battle_obj_hit(hw,dc)) {
        if (ctr_battle_obj.priority>=0) {
            out->obj=objects;
            out->palette=hw->pal+0x200;
            if (ctr_battle_obj.priority==2 && !out->enabled) return 0;
            out->behind=ctr_battle_obj.priority==2 ? behind : NULL;
            out->priority=ctr_battle_obj.priority==1;
        }
        return 1;
    }
    ctr_battle_obj.valid=0;
    if (ctr_sprint_objects(hw,dc,out)) return 1;
    Engine *e=calloc(1,sizeof(*e));
    if (!e) return 0;
    e->main=1; e->scale=1; e->hw=hw; e->io=hw->io; e->exp_slot=-1;
    e->dispcnt=dc&~0xf00u;
    int ok=alloc_engine(e)==0 && build_objs(e)==0 && !e->obj_rgb;
    int priority=-1;
    if (ok) for (unsigned i=0;i<SCREEN_PX;) {
        if (!(i&7) && objs_none8(e,i)) { i+=8; continue; }
        if (e->obj_index[i]) {
            int p=e->obj_prio[i];
            if (p>1 || e->obj_src[i] || e->obj_semi[i] ||
                (!out->enabled && priority>=0 && priority!=p)) {
                ok=0;
                break;
            }
            priority=priority>=0 && priority!=p ? 2 : p;
        }
        ++i;
    }
    if (ok && priority>=0) {
        memcpy(objects,e->obj_index,SCREEN_PX);
        out->obj=objects;
        out->palette=hw->pal+0x200;
        if (priority==2) {
            memset(behind,0,sizeof behind);
            for (unsigned i=0;i<SCREEN_PX;++i)
                if (objects[i] && e->obj_prio[i]==1) behind[i>>3]|=1u<<(i&7);
        }
        out->behind=priority==2 ? behind : NULL;
        out->priority=priority==1;
    }
    if (ok) ctr_battle_obj_save(e,priority);
    engine_free(e);
    free(e);
    return ok;
}

static int ctr_battle_planes(const G2dHwState *hw,u32 dc,PicaBattle *out)
{
    static u8 maps[3][32*24*2];
    if (ctr_3d_controls(hw->io)!=0x09100001u || bw_rd32(hw->io+12)!=0xcc084a08u ||
        bw_rd16(hw->io+0x50)!=0x3d42u) return 0;
    out->enabled=(dc>>9)&7;
    out->alpha=bw_rd16(hw->io+0x52);
    for (unsigned i=0;i<3;++i) {
        if (!(out->enabled&(1u<<i))) continue;
        PicaTileLayer *b=&out->bg[i];
        unsigned control=bw_rd16(hw->io+10+2*i);
        unsigned scroll=bw_rd32(hw->io+0x14+4*i);
        if ((scroll&0x00070007u) || !ctr_field_layer(hw,b,control)) return 0;
        /* The battle changes panels by scrolling BG3 into the lower
         * half of its 512x512 map. Keep all three layers on the GPU.
         * The validated controls above select blocks 9, 10-11 and 12-15,
         * entirely inside one mapped 16 KiB page. */
        unsigned wide=(control>>14)&1u, tall=control>>15;
        unsigned dx=(scroll>>3)&(wide ? 63u : 31u);
        unsigned dy=(scroll>>19)&(tall ? 63u : 31u);
        const u8 *base=b->map;
        if (!(dx&31) && (dy&31)<=8) {
            b->map=base+(((dy>>5)<<wide)+(dx>>5))*2048+(dy&31)*64;
            continue;
        }
        for (unsigned y=0;y<24;++y) {
            unsigned x=dx&31, n=32-x;
            unsigned row=(y+dy)&(tall ? 63u : 31u);
            const u8 *src=base+((row>>5)<<wide)*2048+64*(row&31);
            u8 *dst=maps[i]+64*y;
            memcpy(dst,src+(dx>>5)*2048+x*2,n*2);
            if (x) memcpy(dst+n*2,src+((dx>>5)^wide)*2048,x*2);
        }
        b->map=maps[i];
    }
    return ctr_obj_plane(hw,dc,out);
}

/* The full-screen picture of a move. The effect script puts it on BG3 at
 * the camera's own priority, so BG0 wins the tie and the picture shows
 * only where the 3D view is empty or translucent. BG3 is not a first
 * blend target, so its own pixels stay opaque. */
static int ctr_backdrop(const G2dHwState *hw,PicaBackdrop *out)
{
    if (bw_rd32(hw->io+12)!=0xcc094a08u || !ctr_field_layer(hw,&out->tiles,0xcc09u)) return 0;
    const u32 scroll=bw_rd32(hw->io+0x1c);
    out->hofs=scroll&511u;
    out->vofs=(scroll>>16)&511u;
    return 1;
}

/* BG2 must not obscure BG0 under an alpha-blended place name. In a
 * 4bpp text layer a tile is transparent iff all its nibbles are zero. */
static int ctr_clear_tiles(const PicaTileLayer *p)
{
    static const u8 blank[32];
    unsigned last=1024;
    for (unsigned i=0;i<32*24;++i) {
        unsigned tile=bw_rd16(p->map+2*i)&1023;
        if (tile==last) continue;
        const u8 *page=p->chars[tile>>9];
        if (page && memcmp(page+32*(tile&511),blank,32)) return 0;
        last=tile;
    }
    return 1;
}

static int ctr_field_screen(u8 *top,u8 *bottom)
{
    if (!ctr_scene_wide() || (ctr_bgfx_active() && !ctr_effects) || ctr_weather_active() ||
        g_gpu_export || g_bg_only || g_shift_x ||
        g_shift_y || g_obj_dx || g_obj_dy || g_hide_main_bgs || g_zero_out) return 0;
    G2dHwState hw;
    g2d_hw_state_from_dsmem(&hw);
    if (!hw.io || !hw.pal || !hw.oam || !top || !bottom) return 0;
    const u32 dc=bw_rd32(hw.io);
    if (!ctr_direct_view(dc,bw_rd16(hw.io+REG_POWCNT1),0,bw_rd16(hw.io+REG_BG0HOFS))) return 0;
    unsigned master=ctr_lcd_brightness(bw_rd16(hw.io+REG_MASTER_BRIGHT));
    PicaTileLayer fg,box,*hud=NULL,*text=NULL;
    unsigned alpha=0x0010;
    int shade=0, field_obj=0, field_banner=0;
    PicaBattle planes={0}, *battle=NULL;
    PicaBackdrop picture;
    /* Direct graphics without scroll, mosaic, window masks, or captures.
     * Preserve both priority levels for the message box and its glyphs. */
    const u32 controls=ctr_3d_controls(hw.io);
    if ((master&31)==16) {
        /* The LCD is solid white or black independently of all layers.
         * Still run the lower engine and keep the DS geometry pending. */
    } else if ((dc==0x00111718u || dc==0x00111f18u) && controls==0x00100003u) {
        if (bw_rd16(hw.io+12)!=0x1f12u ||
            bw_rd32(hw.io+0x14) || bw_rd32(hw.io+0x18) ||
            !ctr_field_layer(&hw,&fg,0x10) || !ctr_field_layer(&hw,&box,0x1f12)) return 0;
        u32 blend=bw_rd32(hw.io+0x50);
        if ((blend&65535)==0xc1 || (blend&65535)==0x81) {
            /* Pause can begin before the location banner is dismissed.
             * Only BG0 is shaded. BG3 at priority one remains in front
             * of the box (BG2), below both OBJ priorities and BG1. */
            if (dc&0x800u) {
                if (bw_rd16(hw.io+14)!=0x0205 || bw_rd32(hw.io+0x1c) ||
                    !ctr_field_layer(&hw,&planes.bg[2],0x0205)) return 0;
                field_banner=1;
            }
            int amount=bw_rd16(hw.io+REG_BLDY)&31;
            if (amount>16) amount=16;
            shade=(blend&0x40) ? -amount : amount;
            field_obj=1;
        } else if (dc&0x800u) {
            /* The place-name banner on BG3 sits below BG1 and blends
             * with BG0. Keep the CPU path for overlapping message art. */
            unsigned banner=bw_rd16(hw.io+14);
            if ((blend&65535)!=0x1148 || (banner&~1u)!=0x0204 ||
                bw_rd32(hw.io+0x1c) || !ctr_clear_tiles(&box) ||
                !ctr_field_layer(&hw,&box,banner)) return 0;
            alpha=blend>>16;
            field_obj=banner==0x0204 ? 2 : 1;
        } else if (blend==0x04101b44u) {
            alpha=0x0410; /* dialogue box over the 3D scene */
            field_obj=1;
        } else if ((blend&65535)!=0x1148) return 0;
        else if (master) field_obj=1; /* encounter sprites on the white flash */
        /* With BG3 off, the banner's retained 0x1148 has no enabled
         * first target. Draw the visible BG2 pixels opaque. */
        hud=&fg; text=&box;
    } else if (dc==0x00210318u) {
        if (controls!=0x07000001u || bw_rd32(hw.io+0x14) ||
            bw_rd32(hw.io+0x50)!=0x00100142u || !ctr_field_layer(&hw,&fg,0x700)) return 0;
        hud=&fg;
    } else if (dc==0x00111f18u || dc==0x00111d18u) {
        if (ctr_bgfx_active()) return 0;
        battle=&planes;
    } else if (dc==0x00111118u || (dc==0x00111918u && ctr_bgfx_active())) {
        /* Battle camera with the message layers off. Only BG1 is an
         * alpha source here and it is disabled. Opaque priority 0/1
         * sprites are in front of the priority 1 camera. */
        if ((controls&0xffff)!=1 || bw_rd16(hw.io+0x50)!=0x3d42u) return 0;
        if (dc&0x800u) {
            if (!ctr_backdrop(&hw,&picture)) return 0;
            planes.art=&picture;
        }
        field_obj=1;
    } else if (dc!=0x00210118u || bw_rd16(hw.io+0x50)) return 0;
    g2d_tables_init();
    if (battle) {
        if (!ctr_battle_planes(&hw,dc,battle)) return 0;
    } else if (field_obj) {
        /* Opaque sprites at priority 0 or 1 go above the rear plane.
         * Priority zero also wins a tie with the front plane. */
        if (!ctr_obj_plane(&hw,dc,&planes)) return 0;
        /* At priority zero BG3 would blend *over* a priority 1 sprite.
         * The direct overlay draw orders sprites above the banner. */
        if (field_obj==2 && planes.obj && planes.priority) return 0;
        /* Keep the stricter field OBJ validation above. Only then
         * enable the third texture, which has its own upload surface. */
        if (field_banner) planes.enabled=4;
        if (planes.obj || field_banner || planes.art) battle=&planes;
    } else if (!ctr_empty_obj(&hw,dc)) return 0;
    G2dColor c=bgr555(bw_rd16(hw.pal));
    u32 color=0xff000000u|c.r|((u32)c.g<<8)|((u32)c.b<<16);
    unsigned long long start=CTR_START();
    int views=ctr_scene_direct(color,hud,text,alpha,shade,battle,master);
    if (!views) return 0;
    CTR_END(METRIC_DRAW,start);
    /* The direct draw has already consumed the main engine's sprites.
     * Work on the independent touch screen while the GPU draws the scene. */
    EngineJobs sub={0};
    sub.hw=&hw; sub.sub_scale=1; sub.sub_out=bottom;
    /* These two native pages replace every lower pixel. The DS still
     * runs, and ctr_sub_lcd compares its state again on the first return.
     * Do not skip either engine when producing feedback or captures. */
#ifdef __3DS__
    extern int ctr_lower_covered(void);
    if (!ctr_lower_covered())
#endif
        ctr_sub_lcd(&sub);
    if (sub.sub_rc) {
        extern void pica_cancel_direct(void);
        pica_cancel_direct();
        return 0;
    }
    unsigned long long lcd_start=CTR_START();
    ctr_mark_gpu_view(views,top);
    extern void ctr_present_queue_view(int views);
    ctr_present_queue_view(views);
    CTR_END(METRIC_QUEUE,lcd_start);
    if (ctr_collect) {
        ++ctr_gpu_direct;
        ctr_gpu_effects+=planes.art!=NULL;
    }
    static int first_field=1;
    if (first_field) { first_field=0; ctr_event("field displayed",views,dc); }
    return 1;
}

/* Fades between maps hold a solid upper screen while the next map loads,
 * often with no scene submitted yet. No layer can show through it. The
 * touch screen keeps its own cached renderer. */
unsigned ctr_solid_frames;
static int ctr_solid_screen(u8 *top,u8 *bottom)
{
    extern int ctr_rooms;
    if (!ctr_rooms || !top || !bottom || g_gpu_export || g_bg_only || g_shift_x || g_shift_y ||
        g_obj_dx || g_obj_dy || g_hide_main_bgs || g_zero_out) return 0;
    G2dHwState hw;
    g2d_hw_state_from_dsmem(&hw);
    if (!hw.io || !hw.pal || !hw.oam || !(bw_rd16(hw.io+REG_POWCNT1)&0x8000u) ||
        (bw_rd32(hw.io)&0x30080u)!=0x10000u) return 0;
    const unsigned master=ctr_lcd_brightness(bw_rd16(hw.io+REG_MASTER_BRIGHT));
    if ((master&31)!=16) return 0;
    g2d_tables_init();
    EngineJobs sub={0};
    sub.hw=&hw; sub.sub_scale=1; sub.sub_out=bottom;
    ctr_sub_lcd(&sub);
    if (sub.sub_rc) return 0;
    const u32 color=(master>>14)==1 ? 0xffffffffu : 0xff000000u;
    for (u32 *p=(u32 *)top,*end=p+SCREEN_PX;p<end;++p) *p=color;
    ++ctr_solid_frames;
    return 1;
}

/* The upper display can sample the previous GPU texture directly.
 * Keep the old DS bank intact until we know that submission succeeded. */
static u8 *ctr_history_lcd;
extern void pica_feedback_sync(void), pica_feedback_title(int,int);
extern int pica_feedback_shown(void), pica_feedback_ready(void);
int ctr_title_fast=1;
unsigned ctr_trail_skips;
static unsigned ctr_trail_missed;
static int ctr_logo_ready, ctr_pending_same;
static u8 *ctr_logo_lcd[2];
#include "system/lcdfast/logo.inc"
static int ctr_capture_screens(const G2dHwState *hw, u8 *top, u8 *bottom)
{
    const int upper = (bw_rd16(hw->io + REG_POWCNT1) & 0x8000u) != 0;
    g2d_tables_init();
    pica_feedback_sync();
    EngineJobs sub = {0};
    sub.hw = hw;
    sub.sub_scale = 1;
    sub.sub_out = upper ? bottom : top;
    if (upper) ctr_sub_lcd(&sub);
    else ctr_sub_frame(&sub);
    if (sub.sub_rc) return 0;
    u16 bright=bw_rd16(hw->io + REG_MASTER_BRIGHT);
    if (upper && !bright)
        ctr_history_lcd=top;
    else
        ctr_lcd_bank(hw->lcdc_bank[3], bright, upper ? top : bottom);
    return 1;
}

static u8 *ctr_pending_bank;
static u32 ctr_pending_cap;
static int first_feedback=1;

/* The CPU has finished preparing the two screens and filling the audio
 * queue. Publish the result before the next game instruction or screenshot. */
void ctr_pica_commit(void)
{
    if (!ctr_pending_bank) return;
    if (first_feedback) ctr_event("capture commit",ctr_pending_cap,0);
    unsigned long long start=CTR_START();
    if (ctr_pending_same) {
        /* No new image: the bank keeps its contents and serial. */
        ctr_pending_same=0;
        g_cap_bank=ctr_pending_bank;
        ctr_pending_bank=NULL;
        g_cap_ofs=0; g_cap_w=SCREEN_W; g_cap_h=SCREEN_H;
        bw_io_write32(G2D_HW_DISPCAPCNT,ctr_pending_cap&0x7fffffffu);
        CTR_END(METRIC_FINISH,start);
        return;
    }
    if (ctr_logo_ready) {
        extern int gx_title_show_late(void);
        ctr_logo_ready=0;
        if (!pica_feedback_shown() && !gx_title_show_late()) {
            G2dHwState hw;
            g2d_hw_state_from_dsmem(&hw);
            ctr_capture_screens(&hw,ctr_logo_lcd[0],ctr_logo_lcd[1]);
        }
    }
    if (ctr_history_lcd) {
        extern int ctr_present_queue_history(void);
        pica_feedback_wait();
        if (!ctr_present_queue_history())
            ctr_lcd_bank(ctr_pending_bank,0,ctr_history_lcd);
        ctr_history_lcd=NULL;
    }
    pica_feedback_finish(1);
    if (first_feedback) {
        first_feedback=0;
        ctr_event("capture complete",ctr_pending_cap,0);
    }
    g_cap_bank=ctr_pending_bank;
    ctr_pending_bank=NULL;
    g_cap_ofs=0; g_cap_w=SCREEN_W; g_cap_h=SCREEN_H;
    if (++g_cap_serial==0) g_cap_serial=1;
    bw_io_write32(G2D_HW_DISPCAPCNT,ctr_pending_cap&0x7fffffffu);
    CTR_END(METRIC_FINISH,start);
}

/* A 1x LCDC bank displaying the previous frame with BG0 as 3D and an
 * optional 4-bpp 256x256 foreground. Other capture modes retain Eidos'
 * full compositor. Preserve the order: display D, blend, then replace D. */
#if defined(__arm__) && !defined(CTR_NO_MENU_LAYERS)
#include "system/lcdfast/native.inc"
#endif
int ctr_pica_capture(u8 *top, u8 *bottom, int skip)
{
    extern void pica_history_display(int enable), gx_lcd_settle(void);
    gx_lcd_settle();
    pica_history_display(0);
    const u32 cap = bw_io_read32(G2D_HW_DISPCAPCNT);
    if (!(cap&0x80000000u)) {
        extern void gx_title_close(void);
        pica_feedback_sync();
        ctr_trail_missed=0;
        if (!skip) gx_title_close();
        if (skip) return 0;
        if (ctr_field_screen(top,bottom)) return 1;
#if defined(__arm__) && !defined(CTR_NO_MENU_LAYERS)
        if (ctr_native_menu()) {
            ctr_present_eye(NULL);
            g_main_blend3d=0;
            return 1;
        }
#endif
        if (ctr_solid_screen(top,bottom)) {
            ctr_present_eye(NULL);
            g_main_blend3d=0;
            return 1;
        }
        /* One register sample per reporting interval, only for wide scenes
         * that had to be read back for software composition. */
        if (ctr_collect && ctr_scene_wide()) {
            ++ctr_wide_misses;
            static const u8 offsets[]={0,8,12,0x50,REG_MASTER_BRIGHT,0x10,0x14,0x18,0x1c};
            for (unsigned i=0;i<sizeof offsets;++i)
                ctr_wide_state[i]=bw_io_read32(BW_DS_IO_BASE+offsets[i]);
            ctr_wide_state[4]&=0xffff;
        }
        return 0;
    }
    if (cap != 0xc033040cu && cap != 0xc0330808u) goto plain;
    const u32 dc = bw_io_read32(BW_DS_IO_BASE);
    if ((dc & ~0x800u) != 0x001e0118u || g_gpu_export || g_bg_only ||
        g_shift_x || g_shift_y || g_obj_dx || g_obj_dy || g_hide_main_bgs ||
        g_zero_out || !top || !bottom) goto plain;
    G2dHwState hw;
    g2d_hw_state_from_dsmem(&hw);
    if (!hw.io || !hw.pal || !hw.oam || !hw.capture_bank[3] ||
        hw.lcdc_bank[3] != hw.capture_bank[3] || bw_rd16(hw.io+REG_BG0CNT)!=1 ||
        bw_rd16(hw.io+REG_BG0HOFS) || bw_rd16(hw.io+0x50)) goto plain;
    const u16 bd=bw_rd16(hw.pal);
    if ((bd & 0x7fff) != 0x7fff) goto plain;
    PicaTileLayer overlay, *layer=NULL;
    if (dc&0x800u) {
        if (!hw.bg_page[0][0] || bw_rd16(hw.io+0x0e)!=0x104 ||
            bw_rd32(hw.io+0x1c)) goto plain;
        overlay.map=hw.bg_page[0][0]+0x800;
        overlay.chars[0]=hw.bg_page[0][1];
        overlay.chars[1]=hw.bg_page[0][2];
        overlay.palette=hw.pal;
        layer=&overlay;
    }
    /* An update nobody sees only has to age the trail. The next capture
     * blends for both, and the game still finds its capture finished. */
    if (skip && ctr_title_fast && ctr_trail_missed<2 && pica_feedback_ready()) {
        ++ctr_trail_missed;
        ++ctr_trail_skips;
        ctr_present_eye(NULL);
        ctr_pending_bank=hw.capture_bank[3];
        ctr_pending_cap=cap;
        ctr_pending_same=1;
        return 1;
    }
    ctr_logo_ready=!skip && ctr_logo_prepare(&hw,!(bw_rd16(hw.io+REG_POWCNT1)&0x8000u));
    pica_feedback_title(ctr_logo_ready,ctr_trail_missed);
    ctr_trail_missed=0;
    unsigned long long start=CTR_START();
    static int first_attempt=1;
    if (first_attempt) { first_attempt=0; ctr_event("capture begin",cap,skip); }
    if (!ctr_scene_feedback(layer,0xffffffffu,(cap>>8)&31,hw.capture_bank[3])) { ctr_logo_ready=0; goto plain; }
    CTR_END(METRIC_DRAW,start);
    if (first_feedback) ctr_event("capture submitted",cap,skip);
    if (!skip && !ctr_logo_ready && !ctr_capture_screens(&hw,top,bottom)) {
        pica_feedback_finish(0);
        return 0;
    }
    pica_history_display(ctr_logo_ready || (!skip && (bw_rd16(hw.io+REG_POWCNT1)&0x8000u) &&
                         !bw_rd16(hw.io+REG_MASTER_BRIGHT)));
    ctr_logo_lcd[0]=top; ctr_logo_lcd[1]=bottom;
    if (ctr_collect) ++ctr_gpu_captures;
    ctr_present_eye(NULL);
    ctr_pending_bank=hw.capture_bank[3];
    ctr_pending_cap=cap;
    return 1;
plain:
    /* Anything else may read the bank as the DS left it. */
    pica_feedback_sync();
    ctr_trail_missed=0;
    return 0;
}
#endif
