static unsigned tempo_vs_frames;

unsigned ctr_tempo_vs_count(void)
{
    unsigned count=tempo_vs_frames;
    tempo_vs_frames=0;
    return count;
}

/* Trainer VS uses a priority-zero GX image on a priority-one 256x256
 * direct bitmap. Only the bitmap is a second target. A priority-one
 * sprite in between therefore prevents a translucent GX pixel blending
 * with the bitmap, and a priority-zero sprite wins even over opaque GX.
 * Keep the ordinary OBJ rasterizer for affine, avatar and bitmap sprites. */
static int tempo_vs(Engine *e,const u8 *world,u8 *out)
{
    if (!world || reg16(e,8)!=4 || reg16(e,12)!=0x4085 || reg16(e,16) ||
        reg32(e,REG_BLDCNT)!=0x00000440 || reg32(e,0x20)!=0x100 ||
        reg32(e,0x24)!=0x01000000 || reg32(e,0x28) || reg32(e,0x2c)) return 0;
#ifdef __3DS__
    extern int ctr_tempo_has_eye(const u8 *);
    if (ctr_tempo_has_eye(world)) return 0;
#endif
    /* BG0 has no VRAM. Read BG2 directly, avoiding the full main
     * engine gather, redundant affine raster and full-screen poses. */
    e->dispcnt&=~0x400u;
    int rc=alloc_engine(e);
    e->dispcnt|=0x400u;
    if (rc || build_objs(e)) return -1;
    u32 backdrop,objects[256],rg[1024],ba[64];
    put_rgb((u8 *)&backdrop,e->bg_colors[0]);
    for (unsigned i=0;i<256;++i) put_rgb((u8 *)(objects+i),e->obj_colors[i]);
    for (unsigned i=0;i<32;++i) {
        u32 v=i*255/31;
        ba[i]=ba[i+32]=0xff000000u|(v<<16);
        for (unsigned j=0;j<32;++j) rg[32*i+j]=(v<<8)|(j*255/31);
    }
    for (unsigned page=0;page<6;++page) {
        const u8 *bank=e->hw->bg_page[0][page];
        for (unsigned j=0;j<8192;++j) {
            unsigned i=page*8192+j,index=e->obj_index[i];
            unsigned prio=index ? e->obj_prio[i] : 4;
            u32 gx,px;
            memcpy(&gx,world+i*4,4);
            if ((gx>>24) && prio) {
                px=gx|0xff000000u;
                if ((gx>>24)!=255 && prio!=1 && bank) {
                    unsigned bg=bw_rd16(bank+2*j);
                    if (bg&0x8000) px=ctr_plane_blend(gx,rg[bg&1023]|ba[bg>>10]);
                }
            } else {
                unsigned bg=bank ? bw_rd16(bank+2*j) : 0;
                if (index && (prio<=1 || !(bg&0x8000))) {
                    px=objects[index];
                    if (e->obj_src[i]==OBJ_SRC_DIRECT)
                        memcpy(&px,e->obj_rgb+i*3,3);
                    /* EVA=EVB=0, only if BG2 is directly below. */
                    if (e->obj_semi[i] && !(gx>>24) && (bg&0x8000))
                        px=0xff000000u;
                } else px=(bg&0x8000) ? rg[bg&1023]|ba[bg>>10] : backdrop;
            }
            memcpy(out+i*4,&px,4);
        }
    }
    ++tempo_vs_frames;
    return 1;
}
