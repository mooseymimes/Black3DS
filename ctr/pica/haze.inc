/* Corners of one surface cut at the ends of the haze ramp. Few surfaces
 * need it, so it stays out of the staging loop. Adjoining surfaces do not
 * share these corners. */
static __attribute__((noinline)) unsigned ctr_haze_stage(const CtrSun *sun,const G3dGeom *g,
    const G3dPoly *p,PicaVertex *buffer,PicaPacked *packed,CtrPackRange *range,unsigned used,
    float du,float dv,int stereo,int second,const u8 *table)
{
    static G3dVertex cut[2*CTR_HAZE_CUT];
    const unsigned n=ctr_haze_face(sun,g,p,cut);
    const float fine=1.f/CTR_HAZE_FINE;
    for (unsigned j=0;j<n;++j) {
        G3dVertex *v=cut+j;
        const u8 plain[3]={v->r,v->g,v->b},*rgb=table ? table+(v->r>>3)*3 : plain;
        const unsigned opacity=ctr_transmittance(sun,v->w);
        if (packed) {
            v->s=(v->s+CTR_HAZE_FINE/2)>>8; v->t=(v->t+CTR_HAZE_FINE/2)>>8;
            ctr_pack_point(packed+used+j,v,rgb[0]|(rgb[1]<<8)|(rgb[2]<<16)|(opacity<<24),stereo,range);
            if (second) packed[used+j].t-=64*16;
            continue;
        }
        const float w=v->w*(1.f/4096);
        pica_store(buffer,used+j,(PicaVertex){
            v->x*(1.f/4096),v->y*(1.f/4096),((float)v->z-(float)v->w)*(1.f/8192),w,
            v->s*fine*du,1.f-(v->t*fine-(second ? 64*16 : 0))*dv,stereo,rgb[0],rgb[1],rgb[2],opacity});
    }
    return n;
}
