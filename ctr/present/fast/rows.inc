/* WIN0 and WIN1 can select one mask for the whole scanline. Sample the
 * first pixel of each possible span using Eidos' own edge and priority
 * rules. An OBJ mask can vary per pixel, so keep the general path there. */
static int ctr_window_row(const G2dWindows *win, u32 y, u32 width, u32 *allow)
{
    if (width > G2D_SCREEN_WIDTH ||
        (win->obj_enabled && win->obj_layers != win->outside_layers))
        return 0;
    *allow = g2d_window_mask(win, 0, y);
    for (u32 i = 0; i < 2; ++i) {
        const G2dWindow *w = i ? &win->win1 : &win->win0;
        if (!w->enabled) continue;
        if (w->x1 && w->x1 < width && g2d_window_mask(win, w->x1, y) != *allow)
            return 0;
        if (w->x2 && w->x2 < width && g2d_window_mask(win, w->x2, y) != *allow)
            return 0;
    }
    return 1;
}

#if defined(__3DS__) || __has_include("system/tempo.h")
#include "system/tempo.h"
#else
#define CTR_TEMPO_ACTIVE 1
#endif

/* Count rows, since a sprite may invalidate just part of a frame and
 * the row worker can run in parallel with the main thread. */
static unsigned ctr_gift_rows;
unsigned ctr_tempo_gift_count(void)
{
    return __atomic_exchange_n(&ctr_gift_rows,0,__ATOMIC_RELAXED);
}

/* A 3D layer between two ordinary text planes is common on the gift
 * screen. Resolve its top two samples directly, instead of filling and
 * rescanning the per-pixel request, colour and attribute buffers. Both
 * text planes may be empty on this row. Keep the SDK's colour math for
 * fractional 3D alpha and blends over 3D, including their side effects. */
static int ctr_alpha_row(const ComposeCtx *c,u32 y)
{
    const G2dFrameDesc *d=c->desc;
    const G2dLayer3d *g=c->l3;
    const G2dBlend *bl=d->blend;
    if (!bl || bl->effect!=G2D_BLEND_ALPHA || bl->first!=5 || bl->second!=63 ||
        !g || !g->enabled || !g->rgba || g->hofs || y>=g->height ||
        g->width!=c->width || c->width>512 || c->np>3 || !c->np) return 0;
    const PlanStep *front=NULL,*rear=NULL,*s=c->plan;
    unsigned n=c->np;
    if (s->kind==PLAN_BG && s->bgi==2 && s->pal32) {
        front=s++;
        --n;
    }
    if (!n || s->kind!=PLAN_3D || s->bgi) return 0;
    if (--n) {
        ++s;
        if (n!=1 || s->kind!=PLAN_BG || s->bgi!=1 || !s->pal32) return 0;
        rear=s;
    }
    const u32 back=rp_pal(d->backdrop_pal,0);
    const u8 *src=g->rgba+(size_t)y*c->width*4;
    u8 *out=c->rgba+(size_t)y*c->width*4;
    u8 *six=d->out6 ? d->out6+(size_t)y*c->width*3 : NULL;
    for (u32 x=0;x<c->width;++x) {
        u32 pixel;
        memcpy(&pixel,src+4*x,4);
        const u32 a=pixel>>24;
        const u32 f=front ? front->line[x] : 0;
        int is3d=1;
        if (f || a!=255) {
            u32 r=rear && a!=255 ? rear->line[x] : 0;
            u32 under=r ? (r>256 ? 0xff00ffu : rear->pal32[r-1]) : back;
            u32 layer=r ? 2 : G2D_LAYER_BD;
            if (f) {
                u32 fg=f>256 ? 0xff00ffu : front->pal32[f-1];
                pixel=rp_effect(d,fg,4,a ? pixel : under,a ? RP_3D|1 : layer,
                                a || r,G2D_LAYER_ALL,&is3d);
            } else if (a) {
                u32 a5=(a*31+127)/255;
                pixel=(pixel&0xffffffu)|((a5 ? a5 : 1)<<24);
                pixel=rp_effect(d,pixel,RP_3D|1,under,layer,!!r,G2D_LAYER_ALL,&is3d);
            } else {
                pixel=under;
                is3d=0;
            }
        }
        pixel|=0xff000000u;
        memcpy(out+4*x,&pixel,4);
        if (six) six_of(out+4*x,is3d,six+3*x);
    }
#ifdef __3DS__
    extern int ctr_collect;
    if (ctr_collect) __atomic_fetch_add(&ctr_gift_rows,1,__ATOMIC_RELAXED);
#endif
    return 1;
}

/* Included by Eidos engine/g2d/bg.c after row_plan. Reuse the decoded
 * priority order, palettes and horizontal map lines. When nothing needs
 * the pixel underneath, paint the row directly back to front. */
static int ctr_fast_row(const ComposeCtx *c, u32 y)
{
    const G2dFrameDesc *d = c->desc;
    const G2dBlend *bl = d->blend;
    const G2dWindows *win = d->windows;
    const G2dLayer3d *g = c->l3;
    u32 width = c->width, n = c->np, mask = G2D_LAYER_BD;
    u8 *out = c->rgba + (size_t)y * width * 4;
    const u8 *base = NULL;
    int mixed3d = 0, semi = 0;

    u32 allow = G2D_LAYER_ALL;
    if (d->zero6) return 0;
    if (win && (win->win0.enabled || win->win1.enabled || win->obj_enabled)) {
        if (!ctr_window_row(win, y, width, &allow)) return 0;
        if (!(allow & G2D_LAYER_EFFECT)) bl = NULL;
    }
    if (CTR_TEMPO_ACTIVE && allow==G2D_LAYER_ALL && ctr_alpha_row(c,y)) return 1;
    for (u32 k = 0; k < n; ++k) {
        const PlanStep *st = &c->plan[k];
        if (st->kind == PLAN_OBJ) {
            if (!(allow & G2D_LAYER_OBJ)) continue;
            const G2dObjEntry *obj = &d->objs[st->idx];
            if (!st->pal32 || obj->rgb) return 0;
            mask |= G2D_LAYER_OBJ;
            semi |= obj->semi;
            continue;
        }
        if (st->bgi >= 4) return 0;
        if (!(allow & (1u << st->bgi))) continue;
        if (st->kind == PLAN_ABG || (st->kind == PLAN_BG && !st->pal32))
            return 0;
        mask |= 1u << st->bgi;
        if (st->kind != PLAN_3D) continue;
        if (!g || g->hofs || !g->rgba || g->width != width || y >= g->height || width > 512)
            return 0;
        const u8 *p = g->rgba + (size_t)y * width * 4;
        u32 x = 0;
        while (x < width && p[x*4+3] == 255) ++x;
        if (x == width) {
            /* Opaque 3D fully hides every lower layer. A normal alpha
             * blend on it still returns that same pixel. */
            if (d->out6 && k) return 0;
            base = p;
            n = k;
            break;
        }
        if (d->out6) return 0;
        mixed3d = 1;
    }
    if (bl) {
        if (bl->second & mask) {
            if (semi || mixed3d) return 0;
            if (bl->effect == G2D_BLEND_ALPHA && (bl->first & mask) && (!base || n))
                return 0;
        }
        if (bl->effect != G2D_BLEND_NONE && bl->effect != G2D_BLEND_ALPHA &&
            (bl->first & mask)) return 0;
    }
    if (base) {
        memcpy(out, base, width * 4);
    } else {
        const u32 back = rp_pal(d->backdrop_pal, 0) | 0xff000000u;
        for (u32 x = 0; x < width; ++x) memcpy(out + x*4, &back, 4);
    }
    while (n) {
        const PlanStep *st = &c->plan[--n];
        if (!(allow & (st->kind == PLAN_OBJ ? G2D_LAYER_OBJ : (1u << st->bgi))))
            continue;
        if (st->kind == PLAN_OBJ) {
            const G2dObjEntry *obj = &d->objs[st->idx];
            const u8 *p = obj->pose->indices + (size_t)((s32)y - obj->y) * obj->pose->width;
            s32 x0 = obj->x < 0 ? 0 : obj->x;
            s32 x1 = obj->x + (s32)obj->pose->width;
            if (x1 > (s32)width) x1 = (s32)width;
            for (s32 x = x0; x < x1; ++x) {
                u32 v = p[x - obj->x];
                if (v) {
                    u32 px = st->pal32[v] | 0xff000000u;
                    memcpy(out + x*4, &px, 4);
                }
            }
        } else if (st->kind == PLAN_BG) {
            for (u32 x = 0; x < width; ++x) {
                u32 v = st->line[x];
                if (v) {
                    u32 px = (v > 256 ? 0xff00ffu : st->pal32[v-1]) | 0xff000000u;
                    memcpy(out + x*4, &px, 4);
                }
            }
        } else {
            const u8 *p;
            u32 count = width;
            if (st->kind == PLAN_3D) {
                p = g->rgba + (size_t)y * width * 4;
            } else {
                const G2dLayerRaster *r = &d->rasters[st->idx];
                if (!r->rgba || y >= r->height) continue;
                p = r->rgba + (size_t)y * r->width * 4;
                if (r->width < count) count = r->width;
            }
            for (u32 x = 0; x < count; ++x) {
                if (p[x*4+3]) {
                    u32 px;
                    memcpy(&px, p + x*4, 4);
                    px |= 0xff000000u;
                    memcpy(out + x*4, &px, 4);
                }
            }
        }
    }
    if (d->out6) {
        u8 *o = d->out6 + (size_t)y * width * 3;
        for (u32 x = 0; x < width; ++x) six_of(out + x*4, base != NULL, o + x*3);
    }
    return 1;
}
