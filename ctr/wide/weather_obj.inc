/* Reuse the normal OBJ decoder's final, flipped or transformed canvas.
 * The field's particle surface shares one priority, palette and blend
 * mode. Keep lower OAM indices on ties just like the central picture. */
static u8 weather_index[H*SIDES];
static G2dPose weather_pose={.width=SIDES,.height=H,.indices=weather_index};
static G2dObjEntry weather_obj;
static int weather_pixels;

void ctr_weather_begin(void)
{
    if (weather_pixels) memset(weather_index,0,sizeof weather_index);
    weather_pixels=0;
}

void ctr_weather_canvas(const u8 *pixels, unsigned w, unsigned h,
                        unsigned a, unsigned b, unsigned c, const G2dPalette *pal)
{
    unsigned priority=c>>10&3, semi=a>>10&1;
    if (weather_pixels && (weather_obj.priority!=priority || weather_obj.semi!=(int)semi)) return;
    for (unsigned y=0;y<h;++y) {
        unsigned sy=(a+y)&255;
        if (sy>=H) continue;
        for (unsigned x=0;x<w;++x) {
            /* X wraps at 512. Right-edge particles can start at 256. */
            unsigned sx=(b+x)&511;
            if (sx>=512-B) sx-=512-B;
            else if (sx>=W && sx<W+B) sx=sx-W+B;
            else continue;
            unsigned offset=sy*SIDES+sx;
            u8 color=pixels[y*w+x];
            if (!color || weather_index[offset]) continue;
            if (!weather_pixels) {
                weather_obj=(G2dObjEntry){.pose=&weather_pose,.pal=pal,
                    .priority=priority,.semi=semi};
                weather_pixels=1;
            }
            weather_index[offset]=(a&0x2000u) ? color : (c>>12)*16+color;
        }
    }
}
