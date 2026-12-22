/* Camera-space sunlight. Keep the game's GX colours, texture alpha and
 * baked occlusion, modulating only the PICA vertex copy used by both eyes.
 * The source display list, RAM capture and DS readback logic stay intact. */
#include "pica/field_sun.h"
extern unsigned ctr_light_level, ctr_sunlight, ctr_haze, ctr_bump_mode;

static CtrFieldSun ctr_day;
static unsigned ctr_dawn, ctr_dusk, ctr_field_ready;

const CtrFieldSun *ctr_field_sun(void) { return ctr_field_ready ? &ctr_day : NULL; }
void ctr_field_end(void) { ctr_field_ready=0; }
void ctr_field_location(int outside) { ctr_day.outdoor=outside==1; }

void ctr_field_seconds(unsigned seconds)
{
    if (seconds>=86400u || ctr_dusk<=ctr_dawn) return;
    ctr_day.seconds=seconds;
    /* Use the season's times from the game's own time-zone table.
     * The dawn and dusk transitions each take one game hour. */
    int elapsed=(int)seconds-(int)ctr_dawn, left=(int)ctr_dusk-(int)seconds;
    int low=elapsed<left ? elapsed : left;
    ctr_day.night=low<=-1800 ? 256 : low>=1800 ? 0 : (1800-low)*256/3600;
    ctr_day.east=elapsed<=0 ? -4096 : left<=0 ? 4096 :
                 elapsed*8192/(int)(ctr_dusk-ctr_dawn)-4096;
    /* At night the moon retraces the arc without a midnight jump. */
    if (low<0) {
        int t=left<0 ? -left : 86400-(int)ctr_dusk+(int)seconds;
        ctr_day.east=4096-t*8192/(int)(86400+ctr_dawn-ctr_dusk);
    }
}

void ctr_field_clock(unsigned seconds, unsigned season, unsigned dawn, unsigned dusk)
{
    ctr_field_end();
    ctr_day.season=season;
    ctr_dawn=dawn<24 ? dawn*3600 : 0;
    ctr_dusk=dusk<24 ? dusk*3600 : 0;
    ctr_field_seconds(seconds);
}

void ctr_field_lights(unsigned color,unsigned fog,int x,int y,int z)
{
    ctr_day.color=color;
    ctr_day.fog=fog;
    ctr_day.dx=x; ctr_day.dy=y; ctr_day.dz=z;
    ctr_day.distance=0;
    ctr_field_ready=ctr_dusk>ctr_dawn;
}

void ctr_field_camera(int x,int y,int z)
{
    if (ctr_haze && ctr_field_ready && ctr_day.outdoor)
        ctr_day.distance=__builtin_sqrtf((float)x*x+(float)y*y+(float)z*z);
}

typedef struct CtrSun {
    float x, y, z;
    int level;
    float key_x,key_y,key_z;
    int red,green,blue;
    float haze_scale;
    fx32 haze_near,haze_far; /* W where the ramp starts and ends */
    int diorama,night;
} CtrSun;

static CtrSun ctr_sun_begin(int views, const fx32 *m)
{
    unsigned level=ctr_light_level;
    const CtrFieldSun *field=ctr_field_sun();
    int outdoor=field && field->outdoor;
    int dynamic=outdoor && ctr_sunlight;
    int diorama=outdoor && level==3;
    if (level==3 && !diorama) level=0;
    /* Full perspective viewport only. A restored ortho projection or an
     * asymmetric frustum is not sufficient to recover camera coordinates. */
    if ((!level && !dynamic && !(outdoor && (ctr_haze || ctr_bump_mode))) || level>3 || !views ||
        m[0]<=0 || m[5]<=0 || m[11]>=0 || m[15] ||
        m[1] || m[2] || m[3] || m[4] || m[6] || m[7] ||
        m[8] || m[9] || m[12] || m[13]) return (CtrSun){0};
    /* Inverse transpose of the clip-to-eye transform for (X,Y,-W).
     * A common power of two drops out on normalization. Keep even large
     * fx32 cross products well within single precision when squared. */
    const float scale=0x1p-39f;
    CtrSun result={m[0]*scale, m[5]*scale, m[11]*-scale, (int)level,
                   -.56f,.64f,.52f,0,0,0,0,diorama,outdoor ? (int)field->night : 0};
    if (dynamic) {
        /* Add a moving source to the original light slot. Warm evenings,
         * blue moonlight and weather changes follow the blended game key. */
        float east=field->east*(1.f/4096), night=field->night*(1.f/256);
        float x=.91f*east-field->dx*(.23f/4096);
        float y=.40f-.29f*east*east-field->dy*(.32f/4096);
        float z=.58f+.13f*night-field->dz*(.20f/4096);
        float inv=1.f/__builtin_sqrtf(x*x+y*y+z*z);
        result.key_x=x*inv; result.key_y=y*inv; result.key_z=z*inv;
        int r=field->color&31, g=(field->color>>5)&31, b=(field->color>>10)&31;
        result.red=2*(r-b-4)-(int)(field->night>>4);
        result.green=2*(g-b-2)-(int)(field->night>>5);
        result.blue=2*(b-r+4)-(int)(field->night>>4);
        ++result.level;
    }
    if (outdoor && ctr_haze && field->distance>0) {
        /* W is measured in projected fx32. Anchor visibility to the game's
         * actual camera target, independent of stereo convergence settings. */
        result.haze_scale=4096.f*20.f/(field->distance*-(float)m[11]);
        const float end=30.f/result.haze_scale;
        if (end<0x3fffffff) {
            result.haze_near=(fx32)(19.f/result.haze_scale);
            result.haze_far=(fx32)end;
        }
        unsigned fog=field->fog;
        unsigned r=fog&31, g=(fog>>5)&31, b=(fog>>10)&31;
        pica_haze_color(0xff000000u | (r*255/31) | (g*255/31<<8) | (b*255/31<<16));
    }
    return result;
}

static inline int ctr_sun_material(const CtrSun *sun, const G3dPoly *p, int crop)
{
    /* Only ordinary, opaque, lit GX materials. Keep toon, decals, shadows,
     * particles, depth-equal effects and A3I5/A5I3 artwork unchanged.
     * Indexed cutouts on buildings still use their original alpha test. */
    unsigned fmt=(p->teximage>>26)&7;
    return (sun->level || sun->haze_scale || (ctr_bump_mode && sun->x)) && !crop && fmt>=2 && fmt<=5 &&
           (p->attr & 0x001f4030u)==0x001f0000u && G3D_ATTR_LIGHTS(p->attr);
}

/* A code of zero means leave the original vertex bytes alone. Adjacent
 * faces with the same quantized cosine can share the original GX indices. */
static int ctr_sun_face(const CtrSun *sun, const G3dGeom *g, const G3dPoly *p)
{
    const u32 *index=g->idx+p->first;
    const G3dVertex *a=g->verts+index[0], *b=g->verts+index[1], *c=g->verts+index[2];
    if (a->ctr_perspective!=1 || b->ctr_perspective!=1 || c->ctr_perspective!=1 ||
        a->w<=0 || b->w<=0 || c->w<=0 ||
        (a->w==b->w && a->w==c->w)) return 0;
    if (p->count==4) {
        const G3dVertex *d=g->verts+index[3];
        if (d->ctr_perspective!=1 || d->w<=0) return 0;
    }
    float u=(float)b->x-a->x, v=(float)b->y-a->y, w=(float)a->w-b->w;
    float r=(float)c->x-a->x, s=(float)c->y-a->y, t=(float)a->w-c->w;
    float x=(v*t-w*s)*sun->x;
    float y=(w*r-u*t)*sun->y;
    float z=(u*s-v*r)*sun->z;
    float lateral=x*x+y*y;
    /* Characters and flat effects face the camera. Allow a few degrees
     * of tolerance for quantized matrices, including tilted billboards. */
    if (!(lateral>z*z*.01f)) return 0;
    if (!sun->level) return 32;
    float length=__builtin_sqrtf(lateral+z*z);
    /* The key comes from above and to the left. The game's winding
     * selects the normal except on two-sided materials, where the side
     * towards the camera receives the light. */
    float dot=sun->key_x*x+sun->key_y*y+sun->key_z*z;
    if (G3D_ATTR_BACK(p->attr) && (!G3D_ATTR_FRONT(p->attr) ||
        (v*t-w*s)*a->x+(w*r-u*t)*a->y>(u*s-v*r)*a->w)) dot=-dot;
    int code=(int)(32.5f+32.f*dot/length);
    return code<18 ? 18 : code;
}

/* Warm, raised highlights and a cool skylight floor. Multiply the
 * original colour so existing gradients and contact shadows survive.
 * Soft is halfway between the stock vertex and the strong setting. */
static void ctr_sun_tint(PicaVertex *vertices, PicaPacked *packed,
                         unsigned first, unsigned end, int code, const CtrSun *sun)
{
    int d=code-32;
    int red=256+sun->level*(-20+(5*d)/4)+sun->red;
    int green=256+sun->level*(-15+(3*d)/4)+sun->green;
    int blue=256-sun->level*8+sun->blue;
    if (sun->diorama) {
        /* A cool ambient floor under a broad warm key. Keep the steep
         * highlight shoulder off shaded faces and fade it out at dusk. */
        int key=d<0 ? 0 : d>32 ? 32 : d;
        int sheen=key>23 ? (key-23)*(key-23)/3 : 0;
        int day=256-sun->night;
        red=156+2*key+((day*(3*key+sheen))>>8)+sun->red;
        green=182+2*key+((day*(key+sheen))>>8)+sun->green;
        blue=223+key+((day*(sheen-20))>>8)+sun->blue;
    }
    unsigned stride=packed ? sizeof(*packed) : pica_stride();
    unsigned char *v=packed ? (unsigned char *)(packed+first) :
                              (unsigned char *)pica_at(vertices,first);
    for (;first<end;first++,v+=stride) {
        unsigned char *rgb=v+stride-4;
        unsigned r=(rgb[0]*red+128)>>8, g=(rgb[1]*green+128)>>8;
        rgb[0]=r>255 ? 255 : r;
        rgb[1]=g>255 ? 255 : g;
        unsigned b=(rgb[2]*blue+128)>>8;
        rgb[2]=b>255 ? 255 : b;
    }
}

static inline unsigned ctr_transmittance(const CtrSun *sun, fx32 w)
{
    /* In units of opaque primary alpha. A clear foreground, then up to
     * 35 percent scattering behind the focal plane. Per-vertex interpolation
     * in the rasterizer keeps adjoining terrain triangles continuous. */
    float fog=w*sun->haze_scale-19.f;
    return fog<=0 ? 31 : fog>=11 ? 20 : 31-(unsigned)(fog+.5f);
}

/* Haze is flat up to W 19 and beyond 30 in the units above, but the GPU
 * blends it evenly from corner to corner. One surface can carry a whole
 * column of trees. Its far corner then hazed the nearest tree, where there
 * should be none, and washed out the middle of the trees. Cut triangles
 * where the ramp starts and ends. Both sides of a shared edge make the same
 * point, whatever their winding. Returns corners, three to a triangle.
 * S and T gain eight fraction bits, so that no texel moves. */
enum { CTR_HAZE_CUT=21, CTR_HAZE_FINE=256 };
static void ctr_haze_point(G3dVertex *o,const G3dVertex *a,const G3dVertex *b,fx32 w)
{
    if (a->w>b->w) { const G3dVertex *c=a; a=b; b=c; }
    const float t=(float)(w-a->w)/(float)(b->w-a->w);
    *o=*a;
#define CTR_HAZE_MIX(field) o->field=a->field+(s32)__builtin_floorf(((float)b->field-(float)a->field)*t+.5f)
    CTR_HAZE_MIX(x); CTR_HAZE_MIX(y); CTR_HAZE_MIX(z);
    CTR_HAZE_MIX(s); CTR_HAZE_MIX(t);
    CTR_HAZE_MIX(r); CTR_HAZE_MIX(g); CTR_HAZE_MIX(b);
#undef CTR_HAZE_MIX
    o->w=w;
}

static unsigned ctr_haze_cut(const CtrSun *sun,const G3dVertex *const v[3],G3dVertex *out)
{
    const fx32 edge[4]={INT32_MIN,sun->haze_near,sun->haze_far,INT32_MAX};
    unsigned n=0;
    for (unsigned band=0;band<3;++band) {
        const fx32 near_w=edge[band],far_w=edge[band+1];
        G3dVertex ring[6];
        unsigned m=0;
        for (unsigned k=0;k<3;++k) {
            const G3dVertex *a=v[k],*b=v[(k+1)%3];
            if (a->w>=near_w && a->w<=far_w) ring[m++]=*a;
            const fx32 first=a->w<b->w ? near_w : far_w,last=a->w<b->w ? far_w : near_w;
            const fx32 low=a->w<b->w ? a->w : b->w,high=a->w<b->w ? b->w : a->w;
            if (first>low && first<high) ctr_haze_point(ring+m++,a,b,first);
            if (last>low && last<high) ctr_haze_point(ring+m++,a,b,last);
        }
        for (unsigned k=2;k<m;++k) {
            out[n++]=ring[0]; out[n++]=ring[k-1]; out[n++]=ring[k];
        }
    }
    return n;
}

/* Asked for every hazed surface. Nearly all lie within one part of the ramp. */
static inline int ctr_haze_crosses(const CtrSun *sun,const G3dGeom *g,const G3dPoly *p)
{
    const u32 *ix=g->idx+p->first,*const end=ix+p->count;
    const G3dVertex *const v=g->verts;
    const fx32 lo=sun->haze_near,hi=sun->haze_far;
    unsigned parts=0;
    for (const u32 *i=ix;i<end;++i) {
        const fx32 w=v[*i].w;
        parts|=w<=lo ? 1 : w<hi ? 2 : 4;
    }
    if (__builtin_expect(!(parts&(parts-1)),1)) return 0;
    for (;ix<end;++ix) if (v[*ix].ctr_perspective!=1 || v[*ix].w<=0) return 0;
    return hi!=0;
}

/* A quad keeps the two triangles it is drawn with. */
static unsigned ctr_haze_face(const CtrSun *sun,const G3dGeom *g,const G3dPoly *p,G3dVertex *out)
{
    const u32 *ix=g->idx+p->first;
    G3dVertex fine[4];
    for (unsigned j=0;j<p->count;++j) {
        fine[j]=g->verts[ix[j]];
        fine[j].s*=CTR_HAZE_FINE; fine[j].t*=CTR_HAZE_FINE;
    }
    unsigned n=0;
    for (unsigned j=2;j<p->count;++j) {
        const G3dVertex *v[3]={fine,fine+j-1,fine+j};
        n+=ctr_haze_cut(sun,v,out+n);
    }
    return n;
}
