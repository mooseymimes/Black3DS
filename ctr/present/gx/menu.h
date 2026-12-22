#pragma once
/* No libctru types cross the engine/library ABI boundary. Texture pointers
 * stay valid until LCD shutdown. Each engine owns one independent set. */
typedef struct {
    unsigned *base[2], *sprites;
    unsigned char *mask;
    unsigned bands, obj_bands, scroll_x, scroll_y;
    unsigned dual, rolling, mask_dirty, objects, gx, uploads, fill;
    unsigned tiles[24], obj_tiles[24];
    unsigned master, flushed_tiles, flush_calls, sprite_only;
} MenuLayers;
/* Textures use row-major 8x8 tiles with Morton order inside a tile.
 * Skip empty leading/trailing columns. Split at most once, and only
 * when that saves more than one full row of cache maintenance. */
typedef struct { unsigned first,end; } MenuSpan;
static inline unsigned menu_spans(const unsigned *columns,unsigned rows,MenuSpan spans[2])
{
    unsigned first=0,end=0,cut=0,resume=0,gap=32;
    for (;rows;rows&=rows-1) {
        unsigned row=__builtin_ctz(rows), bits=columns[row];
        if (!bits) continue;
        unsigned start=row*32+__builtin_ctz(bits);
        if (!end) first=start;
        else if (start-end>gap) {
            cut=end;
            resume=start;
            gap=start-end;
        }
        end=(row+1)*32-__builtin_clz(bits);
    }
    if (!end) return 0;
    spans[0]=(MenuSpan){first,cut ? cut : end};
    if (!cut) return 1;
    spans[1]=(MenuSpan){resume,end};
    return 2;
}

int ctr_menu_allowed(void);
int ctr_menu_submit(MenuLayers *layers, unsigned upper, unsigned vertices);
int gx_menu_buffers(MenuLayers *layers,unsigned dual,unsigned sprites);
int gx_menu_draw(MenuLayers *layers,unsigned upper,unsigned vertices,void *top,void *bottom);
int ctr_menu_scene(unsigned *vertices);
