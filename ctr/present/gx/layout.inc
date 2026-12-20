/* A 320x192 image fits in a single 256x256 texture. Its rightmost 64
 * columns occupy four 64x48 strips in rows 192..239. GX tiles the packed
 * rows, so the CPU only needs to copy contiguous ranges. */
static unsigned lcd_pack(u8 *dst, const u8 *src, unsigned width)
{
    if (width == 256) {
        memcpy(dst, src, 256 * 192 * 4);
        return 192;
    }
    for (unsigned i = 0; i < 4; ++i) {
        u8 *tail = dst + 4*(192*256 + i*64);
        for (unsigned j = 0; j < 48; ++j) {
            memcpy(dst + 4*256*(i*48+j), src, 4*256);
            memcpy(tail + 4*256*j, src + 4*256, 4*64);
            src += 4*320;
        }
    }
    return 240;
}

/* Left-to-right LCD columns correspond to successive rows of the
 * sideways framebuffer. Top-to-bottom LCD pixels run right-to-left.
 * A small texel bias breaks exact 4:5 ties at the duplicated pixel in
 * the same direction as the CPU blit, even at PICA float precision. */
static void lcd_quad(PicaVertex *v, float left, float top, float right, float bottom,
                     int x, int y, int w, int h, int tw, int th)
{
    const float u0 = (x + (w > 0 ? 1.f : -1.f)/64.f) / tw;
    const float v0 = 1.f - (y + (h > 0 ? 1.f : -1.f)/64.f) / th;
    const float u1 = u0 + (float)w/tw;
    const float v1 = v0 - (float)h/th;
    float x0 = 1.f - 2.f*top, x1 = 1.f - 2.f*bottom;
    float y0 = 1.f - 2.f*left, y1 = 1.f - 2.f*right;
    v[0] = (PicaVertex){x0,y0,-.5f,1,u0,v0,x0,255,255,255,31};
    v[1] = (PicaVertex){x1,y0,-.5f,1,u0,v1,x1,255,255,255,31};
    v[2] = (PicaVertex){x0,y1,-.5f,1,u1,v0,x0,255,255,255,31};
    v[3] = v[2];
    v[4] = v[1];
    v[5] = (PicaVertex){x1,y1,-.5f,1,u1,v1,x1,255,255,255,31};
}

/* The same upper image occupies half of the double-height texture. */
static void lcd_half_height(PicaVertex *v,unsigned count)
{
    for (unsigned i=0;i<count;++i) v[i].v=.5f+.5f*v[i].v;
}

static unsigned lcd_packed_quads(PicaVertex *v, unsigned width)
{
    lcd_quad(v,0,0,256.f/width,1,0,0,256,192,256,256);
    if (width == 256) return 6;
    for (int i = 0; i < 4; ++i)
        lcd_quad(v + (i+1)*6,.8f,i*.25f,1,(i+1)*.25f,64*i,192,64,48,256,256);
    return 30;
}
