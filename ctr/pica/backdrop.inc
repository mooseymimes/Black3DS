/* A move's full-screen picture. BG3 is a 512x512 text map behind the 3D
 * view, and the world is usually hidden while it shows. A 512x256 texture
 * holds the map rows around the screen, each at its row modulo 32, so a
 * scroll only decodes the cells that come into view. */
enum { ART_COLUMNS=64, ART_ROWS=32 };
static struct {
    C3D_Tex tex;
    int valid,filled;
    unsigned idle;
    u32 cell[ART_ROWS*ART_COLUMNS]; /* map entry, map row, bit 31 once decoded */
    u8 chars[2][16384],palette[512];
    u32 loaded;                     /* 1 KiB character blocks in chars */
    u16 colors[256];
    float u,v;
} art;

static void art_release(void)
{
    if (art.valid) C3D_TexDelete(&art.tex);
    art.valid=art.filled=0;
}

static inline unsigned art_entry(const u8 *map,unsigned x,unsigned y)
{
    const u8 *p=map+((y>>5)*2+(x>>5))*2048+((y&31)*32+(x&31))*2;
    return p[0]|p[1]<<8;
}

/* Forget the cells that use a changed palette bank or character. */
static void art_expire(unsigned banks,unsigned block,u32 tiles)
{
    for (unsigned i=0;i<ART_ROWS*ART_COLUMNS;++i) {
        const u32 c=art.cell[i];
        if ((banks&(1u<<((c>>12)&15))) ||
            (tiles && ((c>>5)&31)==block && (tiles&(1u<<(c&31))))) art.cell[i]=0;
    }
}

/* A long battle can fill linear memory with textures of earlier moves.
 * Keep the current scene and the two submissions before it. */
static int art_room(void)
{
    if (C3D_TexInit(&art.tex,512,256,GPU_RGBA5551)) return 1;
    for (unsigned i=0;i<CACHE_SIZE;++i)
        if (cache[i].epoch && epoch-cache[i].epoch>2) {
            ctr_bind_discard(cache+i);
            can_reuse=0;
        }
    return C3D_TexInit(&art.tex,512,256,GPU_RGBA5551);
}

static int art_upload(const PicaBackdrop *in)
{
    if (rigid.tex_offset<0) return 0;
    if (!art.valid) {
        if (!art_room()) return 0;
        C3D_TexSetWrap(&art.tex,GPU_REPEAT,GPU_REPEAT);
        art.valid=1;
        art.filled=0;
    }
    if (!art.filled) {
        memset(art.cell,0,sizeof art.cell);
        art.loaded=0;
    }
    if (!art.filled || memcmp(art.palette,in->tiles.palette,sizeof art.palette)) {
        unsigned banks=0;
        for (unsigned i=0;i<16;++i) {
            const u8 *src=in->tiles.palette+32*i;
            if (art.filled && !memcmp(art.palette+32*i+2,src+2,30)) continue;
            banks|=1u<<i;
            art.colors[16*i]=0;
            for (unsigned j=1;j<16;++j)
                art.colors[16*i+j]=pica_5551(src[2*j]|src[2*j+1]<<8);
        }
        memcpy(art.palette,in->tiles.palette,sizeof art.palette);
        if (art.filled && banks) art_expire(banks,0,0);
    }
    /* One spare row and column on each side for the linear filter. */
    const unsigned left=(in->hofs-33)&511, top=(in->vofs-1)&511;
    const unsigned columns=((left&7)+322+7)/8, rows=((top&7)+194+7)/8;
    static const u8 empty[1024]={0};
    u32 checked=0;
    unsigned first=ART_ROWS,end=0;
    for (unsigned r=0;r<rows;++r) {
        const unsigned my=((top>>3)+r)&63, slot=my&(ART_ROWS-1);
        for (unsigned c=0;c<columns;++c) {
            const unsigned mx=((left>>3)+c)&63;
            const unsigned entry=art_entry(in->tiles.map,mx,my),block=(entry>>5)&31;
            /* The game may rewrite a character through a saved pointer.
             * Compare each block once, when the first cell needs it. */
            if (!(checked&(1u<<block))) {
                checked|=1u<<block;
                const u8 *page=in->tiles.chars[block>>4];
                const u8 *src=page ? page+(block&15)*1024 : empty;
                u8 *old=art.chars[block>>4]+(block&15)*1024;
                if (!(art.loaded&(1u<<block)) || memcmp(old,src,1024)) {
                    u32 tiles=0;
                    for (unsigned j=0;j<32;++j)
                        if (memcmp(old+32*j,src+32*j,32)) tiles|=1u<<j;
                    memcpy(old,src,1024);
                    if (art.loaded&(1u<<block)) art_expire(0,block,tiles);
                    art.loaded|=1u<<block;
                }
            }
            u32 *cell=art.cell+slot*ART_COLUMNS+mx, key=0x80000000u|(my<<16)|entry;
            if (*cell==key) continue;
            *cell=key;
            tile_decode((u16 *)art.tex.data+(slot*ART_COLUMNS+mx)*64,
                        art.chars[(entry>>9)&1]+(entry&511)*32,
                        art.colors+((entry>>8)&240),entry);
            if (slot<first) first=slot;
            if (slot>=end) end=slot+1;
        }
    }
    if (end) GSPGPU_FlushDataCache((u16 *)art.tex.data+first*ART_COLUMNS*64,
                                   (end-first)*ART_COLUMNS*64*sizeof(u16));
    art.filled=1;
    art.idle=0;
    art.u=in->hofs/512.f;
    art.v=in->vofs/-256.f;
    return 1;
}

/* The 3D picture is already in the target with its coverage in alpha.
 * Fill in behind it exactly as the plain backdrop does. Empty texels fail
 * the alpha test and leave room for the backdrop colour. Coverage only
 * grows: a filtered edge must not make an opaque world pixel translucent. */
static void art_draw(void)
{
    const GPU_TEXTURE_FILTER_PARAM filter=field.width==400 ? GPU_LINEAR : GPU_NEAREST;
    C3D_TexSetFilter(&art.tex,filter,filter);
    C3D_TexEnv *env=C3D_GetTexEnv(0);
    C3D_TexEnvSrc(env,C3D_Both,GPU_TEXTURE0,0,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE_MINUS_DST_ALPHA,
                   GPU_DST_ALPHA,GPU_ONE_MINUS_DST_ALPHA,GPU_ONE);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,rigid.tex_offset,art.u,art.v,0,0);
    C3D_TexBind(0,&art.tex);
    C3D_DrawArrays(GPU_TRIANGLES,6,6);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,rigid.tex_offset,0,0,0,0);
    env=C3D_GetTexEnv(0);
    C3D_TexEnvSrc(env,C3D_Both,GPU_CONSTANT,0,0);
}
