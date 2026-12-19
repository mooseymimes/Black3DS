/* Estimate height from the original texels once on upload. Stop the
 * derivative at a cutout or atlas edge instead of sampling black borders.
 * Both modes share the same signed, bounded central differences. */
static inline int relief_height(const unsigned char *c)
{
    return (c[0]+2*c[1]+c[2]+2)>>2;
}

static inline int relief_edge(const unsigned char *c,int bias)
{
    return c[bias+3] ? relief_height(c+bias) : relief_height(c);
}

static inline int relief_limit(int slope)
{
    return slope < -40 ? -40 : slope > 40 ? 40 : slope;
}

static inline unsigned relief_tint(unsigned c,int gain)
{
    unsigned result=(c*gain+128)>>8;
    return result>255 ? 255 : result;
}

static unsigned relief_pixel(const unsigned char *c,unsigned x,unsigned y,
                             unsigned w,unsigned h,unsigned variant)
{
    if (!c[3]) return variant==2 ? 0x8080ffffu : 0;
    int stride=4*(int)w;
    int u=relief_limit(relief_edge(c,x ? -4 : 0)-relief_edge(c,x+1<w ? 4 : 0));
    int v=relief_limit(relief_edge(c,y ? -stride : 0)-relief_edge(c,y+1<h ? stride : 0));
    if (variant==1) {
        /* Fixed upper-left key, combined into albedo for one texture fetch. */
        int gain=256-(3*u+4*v)/7;
        return (relief_tint(c[0],gain)<<24)|(relief_tint(c[1],gain)<<16)|
               (relief_tint(c[2],gain)<<8)|c[3];
    }
    /* Encode a unit tangent-space normal centred on +Z. */
    float scale=127.5f/__builtin_sqrtf(128.f*128+u*u+v*v);
    unsigned r=(unsigned)(128.f+u*scale),g=(unsigned)(128.f+v*scale);
    unsigned b=(unsigned)(128.f+128*scale);
    return (r<<24)|(g<<16)|(b<<8)|255u;
}

static inline unsigned field_saturate(int c)
{
    return c<0 ? 0 : c>255 ? 255 : (unsigned)c;
}

/* Tile-periodic wave trains. Phase is part of the PICA cache key. Spatial
 * drift comes from the original scrolling UVs, shared by both eyes.
 * Preserve the shore mask, the original transparency and white foam. */
static unsigned water_pixel(const unsigned char *c,unsigned x,unsigned y,
                            unsigned w,unsigned h,unsigned phase,unsigned night)
{
    static const signed char wave[32]={0,6,12,18,23,27,30,31,32,31,30,27,23,18,12,6,
                                    0,-6,-12,-18,-23,-27,-30,-31,-32,-31,-30,-27,-23,-18,-12,-6};
    unsigned u=x*32/w,v=y*32/h;
    int ripple=wave[(u+3*v+phase)&31]+wave[(2*u-5*v+phase*2)&31];
    int swell=wave[(u-v+phase)&31];
    int glint=ripple+swell/2-42;
    glint=glint>0 ? (glint*glint*(6-(int)night))>>6 : 0;
    int brightness=(ripple+2*swell)/6;
    int r=c[0]+brightness/2+glint;
    int g=c[1]+brightness+glint+((255-c[1])>>3);
    int b=c[2]+brightness+glint+((255-c[2])>>3);
    return (field_saturate(r)<<24)|(field_saturate(g)<<16)|(field_saturate(b)<<8)|c[3];
}

static unsigned field_pixel(const unsigned char *c,unsigned x,unsigned y,
                            unsigned w,unsigned h,unsigned variant)
{
    unsigned style=variant>>2, material=style&7, night=style>>8;
    if (!style) return relief_pixel(c,x,y,w,h,variant);
    if (material==4) return water_pixel(c,x,y,w,h,(style>>3)&31,night);
    unsigned base=(variant&1) ? relief_pixel(c,x,y,w,h,1) :
                  ((unsigned)c[0]<<24)|((unsigned)c[1]<<16)|(c[2]<<8)|c[3];
    if (!c[3]) return base;
    int r=base>>24,g=(base>>16)&255,b=(base>>8)&255;
    int lum=(r+2*g+b)>>2;
    int day=4-(int)night;
    int shine=lum>154 ? (lum-154)*(lum-154)/300 : 0;
    /* Shape the diffuse response in texture space. Existing occlusion
     * and normal lighting are multiplied into this by the GPU afterwards. */
    int cr=r+(r-lum)/3+(lum-110)/9+shine;
    int cg=g+(g-lum)/3+(lum-110)/10+shine;
    int cb=b+(b-lum)/3+(lum-110)/10+shine/2;
    if (material==1) {
        cr-=lum/6;
        cg+=lum/14;
        cb-=lum/4;
    } else if (material==2) {
        cr+=lum/10;
        cg-=lum/18;
        cb-=lum/3;
    } else if (material==3) {
        int leaf=g>b/2 && g>r;
        if (leaf) {
            int sheen=g>100 ? (g-100)*(g-100)/270 : 0;
            cr+=sheen;
            cg+=lum/8+sheen;
            cb-=lum/4-sheen;
        }
    }
    return (field_saturate(r+(cr-r)*day/4)<<24)|(field_saturate(g+(cg-g)*day/4)<<16)|
           (field_saturate(b+(cb-b)*day/4)<<8)|c[3];
}
