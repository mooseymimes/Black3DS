#pragma once
/* No libctru types cross the engine/library ABI boundary. Texture pointers
 * stay valid until LCD shutdown. Each engine owns one independent set. */
typedef struct {
    unsigned *base[2], *sprites;
    unsigned char *mask;
    unsigned bands, obj_bands, scroll_x, scroll_y;
    unsigned dual, rolling, mask_dirty, objects, gx, uploads, fill;
} MenuLayers;
int ctr_menu_allowed(void);
int ctr_menu_submit(MenuLayers *layers, unsigned upper, unsigned vertices);
int gx_menu_buffers(MenuLayers *layers,unsigned dual,unsigned sprites);
int gx_menu_draw(MenuLayers *layers,unsigned upper,unsigned vertices,void *top,void *bottom);
int ctr_menu_scene(unsigned *vertices);
