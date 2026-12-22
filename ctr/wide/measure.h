#pragma once

/* All input vertices, including offscreen scenery, affect the decision
 * to expose the margins and the stereo focal plane. Integer reductions
 * can be combined in any order without changing the original result. */
typedef struct {
    s64 sum,center_sum;
    u32 n,center_n;
    s32 closest,farthest;
    int left,right;
} CtrViewStats;

/* A GX coordinate can be INT32_MIN. Its magnitude and twice any
 * positive W both fit in an unsigned word, even at the clip limits. */
static inline u32 ctr_view_magnitude(s32 x)
{
    return x<0 ? 0u-(u32)x : (u32)x;
}

static inline CtrViewStats ctr_view_measure(const G3dVertex *v,u32 count)
{
    CtrViewStats s={.closest=0x7fffffff};
    u32 sides=0;
    for (;count;--count,++v) {
        if (v->ctr_perspective!=1 || v->w<16) continue;
        const u32 w=(u32)v->w;
        if ((u32)v->z+w > 2*w) continue;
        const u32 y=ctr_view_magnitude(v->y);
        /* Test |Y| > 3W without forming a potentially overflowing 3W. */
        if (y>w && y-w>2*w) continue;
        const u32 x=ctr_view_magnitude(v->x);
        /* For integer coordinates 32|X| > 33W iff |X| > floor(33W/32).
         * Vertices past the focal range can still expose either margin. */
        if (x>w+(w>>5)) sides|=v->x<0 ? 2u : 1u;
        const u32 radius=x>y ? x : y;
        if (radius>2*w) continue;
        if (v->w<s.closest) s.closest=v->w;
        if (v->w>s.farthest) s.farthest=v->w;
        s.sum+=w;
        s.n++;
        if (radius<w/3u) {
            s.center_sum+=w;
            s.center_n++;
        }
    }
    s.left=sides>>1;
    s.right=sides&1;
    return s;
}

static inline void ctr_view_add(CtrViewStats *s,const CtrViewStats *part)
{
    s->left|=part->left;
    s->right|=part->right;
    s->sum+=part->sum;
    s->n+=part->n;
    s->center_sum+=part->center_sum;
    s->center_n+=part->center_n;
    if (part->closest<s->closest) s->closest=part->closest;
    if (part->farthest>s->farthest) s->farthest=part->farthest;
}

/* Whether these statistics expose the margins. See wide.c. */
int ctr_view_accepts(const CtrViewStats *s);
int ctr_view_finish(const CtrViewStats *s);
int ctr_view_mono_field(void);
