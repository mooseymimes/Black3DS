#include "system/lcdfast/regions.inc"

/* Text menus with ordinary palettes and no colour effects can take the
 * first visible sample directly. Sort once per frame, preserving lower
 * layer numbers on ties. The Trainer Card can also put GX at priority
 * zero. With no second target even a partial GX sample is opaque. */
static int ctr_opaque_menu(const Engine *e,u8 *out)
{
    const u8 *planes[4],*gx=e->layer3d.enabled ? e->layer3d.rgba : NULL;
    unsigned priority[4],layers=0,active=0;
    if ((e->dispcnt&0xe007u) || !(e->dispcnt&0x1000) || e->n_rasters || e->n_abgs ||
        e->unsup || e->obj_rgb || e->obj_ext_colors || (e->dispcnt&0xc0000000u))
        return 0;
    if (gx) {
        if (e->layer3d.priority || e->layer3d.hofs) return 0;
#ifdef __3DS__
        extern int ctr_tempo_has_eye(const u8 *);
        if (ctr_tempo_has_eye(gx)) return 0;
#endif
    }
    for (unsigned n=0;n<4;++n) {
        const G2dBgLayer *bg=&e->bgs[n];
        if (!bg->enabled) continue;
        if (!bg->nscr || bg->nscr->count>4096 || !bg->ncgr ||
            bg->ncgr->bytes_per_tile!=32 || bg->ncgr->tile_data_size<32768) return 0;
        active|=1u<<n;
        unsigned j=layers++;
        while (j && priority[j-1]>bg->priority) {
            priority[j]=priority[j-1];
            planes[j]=planes[j-1];
            --j;
        }
        priority[j]=bg->priority;
        planes[j]=ctr_plane_indices(ctr_planes+n,bg);
    }
    if (!layers) return 0;
    u32 colors[512];
    for (unsigned i=0;i<256;++i) {
        put_rgb((u8 *)(colors+i),e->bg_colors[i]);
        put_rgb((u8 *)(colors+256+i),e->obj_colors[i]);
    }
    CtrMenuRegions m;
    ctr_menu_begin(&m,e,out,colors,active,3,gx);
    unsigned lo,hi;
    while (ctr_menu_next(&m,&lo,&hi)) for (unsigned at=lo;at<hi;++at) {
        unsigned obj=e->obj_index[at],p=obj ? e->obj_prio[at] : 4;
        u32 pixel;
        if (gx && gx[4*at+3] && p) {
            memcpy(&pixel,gx+4*at,4);
            pixel|=0xff000000u;
        } else {
            unsigned index=obj ? 256+obj : 0;
            for (unsigned n=0;n<layers && priority[n]<p;++n) {
                unsigned v=planes[n][at];
                if (v) { index=v; break; }
            }
            pixel=colors[index];
        }
        memcpy(m.dst+4*at,&pixel,4);
    }
    ctr_menu_end(&m,out);
    return 1;
}

/* The Bag, Summary and Pokédex scroll their last text plane below the other
 * layers. Resolve those rows on the sub engine's own stack so both
 * screens can draw at once. The last two planes form the alpha pair. */
static int ctr_scroll_menu(const Engine *e,u8 *out,const u8 *out6)
{
    const int dex=e->dispcnt==0x00219f10u;
    const int summary=reg32(e,REG_BLDCNT)==0x100d0844u;
    if (summary) {
        /* Summary scrolls both BG3 layers every four VBlanks. Require
         * plain text, no window or mosaic and BG n at priority n. */
        if ((e->dispcnt&0xc000ff07u)!=0x1f00u || reg16(e,REG_MOSAIC)) return 0;
        for (unsigned n=0;n<4;++n)
            if (!e->bgs[n].enabled || e->bgs[n].priority!=n ||
                !e->bgs[n].ncgr || e->bgs[n].ncgr->bytes_per_tile!=32) return 0;
    } else if (dex) {
        if (reg32(e,8)!=0x1e191f00 || reg32(e,12)!=0x1c1b1d12 ||
            reg32(e,REG_BLDCNT)!=0x0a060844u) return 0;
    } else if (e->dispcnt!=0x00011710u || reg32(e,8)!=0x1e091f00 ||
               reg32(e,12)!=0x0a031d12 || reg32(e,REG_BLDCNT)!=0x10070442u) return 0;
    if (e->main || e->scale!=1 || e->exp_slot>=0 || e->need6 || out6 ||
        g_gpu_export || g_bg_only || g_shift_x || g_shift_y || g_obj_dx || g_obj_dy ||
        e->n_rasters || e->n_abgs || e->obj_rgb || e->obj_ext_colors || e->unsup) return 0;
    const unsigned rear=dex || summary ? 3 : 2;
    u32 colors[512];
    for (unsigned i=0;i<256;++i) {
        put_rgb((u8 *)(colors+i),e->bg_colors[i]);
        put_rgb((u8 *)(colors+256+i),e->obj_colors[i]);
    }
    unsigned masks[2]={G2D_LAYER_ALL,G2D_LAYER_ALL};
    if (dex) {
        masks[0]=reg16(e,REG_WINOUT)&63;
        masks[1]=(reg16(e,REG_WINOUT)>>8)&63;
    }
    for (unsigned y=0;y<SCREEN_H;++y) {
        u16 row[4][SCREEN_W];
        for (unsigned n=0;n<=rear;++n) {
            if (!g2d_bg_row(e->bgs+n,y,SCREEN_W,row[n])) memset(row[n],0,sizeof row[n]);
        }
        for (unsigned x=0;x<SCREEN_W;++x) {
            unsigned at=y*SCREEN_W+x,mask=masks[dex && e->objwin && e->objwin[at]];
            unsigned obj=(mask&G2D_LAYER_OBJ) ? e->obj_index[at] : 0;
            unsigned p=obj ? e->obj_prio[at] : 4;
            unsigned n=0;
            while (n<=rear && (!(mask&(1u<<n)) || !row[n][x])) ++n;
            unsigned idx=n>rear ? 0 : row[n][x]-1;
            u32 pixel=colors[p<=n && obj ? 256+obj : idx];
            if ((mask&G2D_LAYER_EFFECT) && (mask&(1u<<rear)) && row[rear][x] &&
                ((n==rear && obj && p<=n && e->obj_semi[at]) ||
                 (n==rear-1 && p>rear))) {
                u32 mixed=0xff000000u;
                g2d_blend_alpha((const u8 *)&pixel,(const u8 *)&colors[row[rear][x]-1],
                                dex ? 6 : summary ? 13 : 7,dex ? 10 : 16,(u8 *)&mixed);
                pixel=mixed;
            }
            memcpy(out+4*at,&pixel,4);
        }
    }
    return 1;
}

/* Both layouts place BG n at priority n, with OBJ winning ties. Read
 * the sprite rasterizer's winning pixel directly, before it is split
 * into full-screen poses. The cached text planes store palette indices
 * so cursor pulses and HP colours still use this frame's palette. */
static int ctr_party_screen(const Engine *e,u8 *out)
{
    if (!reg16(e,REG_BLDCNT)) return ctr_opaque_menu(e,out);
    const int summary=e->dispcnt==0x00211f18u;
    if (summary) {
        if (reg32(e,8)!=0x0c090f18u || (reg32(e,12)&~0x40u)!=0x0e130d12u ||
            reg32(e,REG_BLDCNT)!=0x100d1e44u || !e->layer3d.enabled ||
            !e->layer3d.rgba || e->layer3d.hofs) return 0;
#ifdef __3DS__
        extern int ctr_tempo_has_eye(const u8 *);
        if (ctr_tempo_has_eye(e->layer3d.rgba)) return 0;
#endif
    } else if (e->dispcnt!=0x00211f10u || reg32(e,8)!=0x4a090f18u ||
               reg32(e,12)!=0x0e034c12u || reg32(e,REG_BLDCNT)!=0x0a100854u) return 0;
    if (e->obj_rgb || e->obj_ext_colors || e->unsup || e->n_rasters || e->n_abgs)
        return 0;
    const u8 *plane[4]={NULL};
    for (unsigned n=summary;n<4;++n) {
        const G2dBgLayer *bg=&e->bgs[n];
        if (!bg->enabled || !bg->nscr || bg->nscr->count>4096 || !bg->ncgr ||
            bg->ncgr->bytes_per_tile!=32 || bg->ncgr->tile_data_size<32768) return 0;
        plane[n]=ctr_plane_indices(ctr_planes+n,bg);
    }
    u32 colors[512];
    for (unsigned i=0;i<256;++i) {
        put_rgb((u8 *)(colors+i),e->bg_colors[i]);
        put_rgb((u8 *)(colors+256+i),e->obj_colors[i]);
    }
    CtrMenuRegions m;
    ctr_menu_begin(&m,e,out,colors,summary ? 14 : 15,summary ? 4 : 5,
                   summary ? e->layer3d.rgba : NULL);
    unsigned lo,hi;
    while (ctr_menu_next(&m,&lo,&hi)) for (unsigned at=lo;at<hi;++at) {
        unsigned obj=e->obj_index[at];
        unsigned priority=obj ? e->obj_prio[at] : 5;
        unsigned bg=!summary && plane[0][at] ? 0 : plane[1][at] ? 1 :
                    plane[2][at] ? 2 : plane[3][at] ? 3 : 4;
        unsigned index=bg==4 ? 0 : plane[bg][at];
        u32 pixel=colors[index],second=0;
        if (priority<=bg) {
            /* In the summary an OBJ above BG0 cannot blend with BG0.
             * Semi-transparent sprites can still target BG1, 2 or 3. */
            if (summary ? (e->obj_semi[at] && bg<4) : bg==3)
                second=pixel;
            pixel=colors[256+obj];
        } else if (bg==2) {
            /* A priority-3 sprite replaces BG3 as the next sample.
             * Only the summary includes OBJ among the second targets. */
            if (priority==3) {
                if (summary) second=colors[256+obj];
            } else if (plane[3][at]) second=colors[plane[3][at]];
        }
        if (summary) {
            u32 gx;
            memcpy(&gx,e->layer3d.rgba+4*at,4);
            if (gx>>24) {
                second=0;
                if (priority)
                    pixel=bg<4 || obj ? ctr_plane_blend(gx,pixel) : gx|0xff000000u;
            }
        }
        if (second) {
            u32 blended=0xff000000u;
            g2d_blend_alpha((const u8 *)&pixel,(const u8 *)&second,
                            summary ? 13 : 16,summary ? 16 : 10,(u8 *)&blended);
            pixel=blended;
        }
        memcpy(m.dst+4*at,&pixel,4);
    }
    ctr_menu_end(&m,out);
    return 1;
}
