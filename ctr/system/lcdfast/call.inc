/* Xtransceiver has two 8-bit portraits above a rapidly scrolling signal.
 * Reuse the otherwise idle text caches for the visible map entries, the
 * exact source bytes before flipping, and both extended palettes. GPU
 * texture 1 holds the full signal period. Texture 0 has holes where it
 * shows through. The optional OBJ texture holds the dialogue so typing
 * a character need not upload either portrait again. */
static int call_layout(const u8 *io)
{
    if ((bw_rd32(io)&~0x00300000u)!=0x40011f15u ||
        bw_rd32(io+REG_BLDCNT)!=0x04101e41u ||
        (bw_rd16(io+8)&0xc3) || (bw_rd16(io+10)&0xc0c3)!=3) return 0;
    for (unsigned n=2;n<4;++n) {
        const u8 *m=io+0x20+(n-2)*16;
        if ((bw_rd16(io+8+2*n)&0xc0c0)!=0x4000 ||
            bw_rd32(m)!=256 || bw_rd32(m+4)!=(256u<<16) ||
            bw_rd32(m+8) || bw_rd32(m+12)) return 0;
    }
    unsigned a=io[12]&3,b=io[14]&3;
    return a>=1 && b>=1;
}

static int call_snapshot(const Engine *e,unsigned n,CtrTextPlane *c,
                         unsigned *dirty,int reset)
{
    unsigned cnt=reg16(e,8+2*n);
    const u8 *pal=bg_extpal(e,n),*map=e->bgv+screen_base(e,cnt);
    const u8 *chars=e->bgv+char_base(e,cnt);
    if (!pal) return 0;
    if (reset || memcmp(pal,c->tiles,8192)) {
        memcpy(c->tiles,pal,8192);
        reset=1;
    }
    /* An avatar substitution depends on more than the palette bytes. */
    if (avatar_palette_is_player && avatar_recolor_tile8) {
        for (unsigned k=0;k<256;k++)
            if (avatar_palette_is_player((const u16 *)(c->tiles+32*k))) return 0;
    }
    for (unsigned j=0;j<768;j++) {
        unsigned index=bw_rd16(map+j*2);
        const u8 *data=chars+(index&1023)*64;
        u8 *slot=c->index+64*j;
        if (!reset && c->map[j]==index && !memcmp(slot,data,64)) continue;
        c->map[j]=index;
        memcpy(slot,data,64);
        dirty[j>>5]|=1u<<(j&31);
    }
    return 1;
}

static unsigned call_color(const CtrTextPlane *c,unsigned tile,unsigned xy)
{
    unsigned entry=c->map[tile];
    unsigned flip=((entry&1024) ? 7 : 0) | ((entry&2048) ? 56 : 0);
    unsigned v=c->index[64*tile+(xy^flip)];
    return v ? (0x8000|bw_rd16(c->tiles+512*(entry>>12)+2*v)) : 0;
}

static inline u32 call_lanes(u32 v)
{
    return (v&31)|((v&992)<<5)|((v&31744)<<10);
}

/* Resolve only the first and second DS targets. BG0 and translucent
 * sprites add one quarter of the next target with 5-bit saturation.
 * Only those pixels can depend on both the scroll and the front plane. */
static int call_prepare(Engine *e,NativeMenuCache *s,MenuLayers *p)
{
    if (e->unsup || e->obj_rgb || e->obj_ext_colors || !p->mask) return 0;
    unsigned lo=reg16(e,12)&3,hi=reg16(e,14)&3;
    unsigned near=lo<=hi ? 2 : 3;
    unsigned first=lo<=hi ? lo : hi,second=lo<=hi ? hi : lo;
    unsigned order=lo+4*hi;
    unsigned reset=!s->valid || !s->call || s->split!=(p->sprites!=NULL) || s->control!=order;
    if (!s->call || reset) {
        for (unsigned i=0;i<4;i++) s->plane[i].valid=0;
        s->mask_valid=0;
    }
    s->call=1;
    s->control=order;
    s->split=p->sprites!=NULL;
    s->valid=0;
    s->mix_valid=0;
    if (!menu_selector(s,p,e->bgs+1,1,e,1)) return 0;
    p->rolling=1;
    unsigned scroll=p->scroll_x|(p->scroll_y<<8);
    int shifted=scroll!=s->alpha || p->mask_dirty;
    s->alpha=scroll;
    if (memcmp(s->colors,e->bg_pal_raw,sizeof s->colors)) {
        memcpy(s->colors,e->bg_pal_raw,sizeof s->colors);
        reset=1;
    }
    if (!call_snapshot(e,2,s->plane+2,p->tiles,reset) ||
        !call_snapshot(e,3,s->plane+3,p->tiles,reset)) return 0;
    CtrTextPlane *text=s->plane;
    const u8 *dialogue=ctr_plane_indices(text,e->bgs);
    const u8 *src[]={e->obj_index,e->obj_prio,e->obj_semi};
    u8 *dst[]={s->index,s->priority,s->semi};
    for (unsigned row=0;row<24;row++) {
        unsigned bit=1u<<row;
        for (unsigned k=0;k<3;k++) {
            unsigned pos=row*2048;
            if (!reset && !memcmp(dst[k]+pos,src[k]+pos,2048)) continue;
            for (unsigned j=0;j<2048;j+=8)
                if (memcmp(dst[k]+pos+j,src[k]+pos+j,8)) p->tiles[row]|=1u<<((j>>3)&31);
            memcpy(dst[k]+pos,src[k]+pos,2048);
        }
        unsigned body=p->tiles[row], words=(text->dirty&bit) ? text->columns[row] : 0;
        unsigned work=body|words|(shifted ? s->mixed[row] : 0);
        if (!work) continue;
        if (p->sprites) {
            p->obj_tiles[row]=work;
            p->obj_bands|=bit;
        } else body=work;
        s->mixed[row]&=~work;
        for (;work;work&=work-1) {
            unsigned col=__builtin_ctz(work),tile=row*32+col;
            unsigned mark=1u<<col;
            for (unsigned xy=0;xy<64;xy++) {
                unsigned x=8*col+(xy&7),y=8*row+(xy>>3),idx=y*256+x,off=menu_offset(x,y);
                unsigned obj=s->index[idx],pr=obj ? s->priority[idx] : 4;
                unsigned a=0,b=0,t=dialogue[idx],front=0;
                /* OBJ wins ties. A portrait at priority 3 is behind
                 * BG1, so a moving signal can expose its pixels. */
                unsigned one=call_color(s->plane+near,tile,xy);
                unsigned two=one ? 0 : call_color(s->plane+(5-near),tile,xy);
                unsigned base=one ? one : two,rank=one ? first : two ? second : 3;
                unsigned object=pr<=rank;
                if (base && rank==3) {
                    s->mixed[row]|=mark;
                    body|=mark;
                    if (p->mask[((y+p->scroll_y)&255)*256+((x+p->scroll_x)&255)]) base=0;
                }
                if (object) {
                    a=0x8000|s->colors[256+obj];
                    if (s->semi[idx] && !(t && !pr)) b=base;
                } else a=base;
                if (t && pr) {
                    front=0x8000|s->colors[t];
                    b=a;
                }
                int mix=front || (object && s->semi[idx] && !(t && !pr));
                if (mix && !b) {
                    s->mixed[row]|=mark;
                    unsigned sig=p->mask[((y+p->scroll_y)&255)*256+((x+p->scroll_x)&255)];
                    if (sig) b=0x8000|s->colors[sig];
                }
                unsigned color=front ? front : a;
                unsigned rgba=(mix && b) ? menu_mix(call_lanes(color),call_lanes(b),16,4) :
                              color ? menu_rgba(color) : 0;
                if (p->sprites) {
                    /* Keep true DS blends in the foreground pass too.
                     * Its binary coverage is composited by the GPU. */
                    p->sprites[off]=front ? rgba : 0;
                    if (object && s->semi[idx]) body|=mark;
                    if (body&mark) p->base[0][off]=front ? (a ? menu_rgba(a) : 0) : rgba;
                } else p->base[0][off]=rgba;
            }
        }
        p->tiles[row]=body;
        if (body) p->bands|=bit;
    }
    p->objects=!!p->sprites;
    text->dirty=0;
    s->valid=1;
    return 1;
}
