/* The source uses GX vertex colors. Only opt known field materials in,
 * even if another model is drawn while the field state is still live. */
#include "pica/bump_materials.inc"
#include "pica/field_materials.inc"
extern unsigned ctr_water,ctr_water_tick;

static int ctr_bump_match(const G3dTexture *tex, u64 hash)
{
    static struct { u64 hash; unsigned dimensions; int eligible; } slots[256];
    unsigned i=(hash^(hash>>32))&255;
    unsigned tag=tex->width|(tex->height<<12)|(tex->format<<24);
    if (slots[i].dimensions!=tag || slots[i].hash!=hash) {
        slots[i].hash=hash;
        slots[i].dimensions=tag;
        unsigned signature=ctr_fx_signature(tex);
        slots[i].eligible=(ctr_bump_material(signature)<<4)|ctr_field_material(signature);
    }
    return slots[i].eligible;
}

/* Express the scene key in the surface's U,V basis. Account for mirrored
 * UVs and the camera's perspective scales. The Z term is a fill light:
 * a flat map passes the existing vertex lighting through at unit gain.
 * Quantization lets adjacent faces share a single draw. */
static unsigned ctr_bump_face(const CtrSun *sun,const G3dGeom *g,const G3dPoly *p)
{
    const u32 *ix=g->idx+p->first;
    const G3dVertex *a=g->verts+ix[0], *b=g->verts+ix[1], *c=g->verts+ix[2];
    float du=(float)b->s-a->s,dv=(float)b->t-a->t;
    float eu=(float)c->s-a->s,ev=(float)c->t-a->t;
    float det=du*ev-dv*eu;
    if (det==0) return 0;
    if (ctr_bump_mode==1) return 1;
    float sy=sun->x/sun->y, sz=sun->x/sun->z;
    float x=(float)b->x-a->x,y=((float)b->y-a->y)*sy,z=((float)a->w-b->w)*sz;
    float i=(float)c->x-a->x,j=((float)c->y-a->y)*sy,k=((float)a->w-c->w)*sz;
    float tx=x*ev-i*dv, ty=y*ev-j*dv, tz=z*ev-k*dv;
    float bx=i*du-x*eu, by=j*du-y*eu, bz=k*du-z*eu;
    float t2=tx*tx+ty*ty+tz*tz, b2=bx*bx+by*by+bz*bz;
    if (!(t2>0 && b2>0)) return 0;
    float sign=det<0 ? -1.f : 1.f;
    float u=sign*(tx*sun->key_x+ty*sun->key_y+tz*sun->key_z)/__builtin_sqrtf(t2);
    float v=sign*(bx*sun->key_x+by*sun->key_y+bz*sun->key_z)/__builtin_sqrtf(b2);
    unsigned red=(unsigned)(32.5f+13*u)*4,green=(unsigned)(32.5f+13*v)*4;
    return 0xffbf0000u|(green<<8)|red;
}
