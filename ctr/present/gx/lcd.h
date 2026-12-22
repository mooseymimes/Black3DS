#pragma once

/* Pass the actual 400x240 RGBA8 backbuffer(s) after the pending swap
 * wait and gfxSet3D. A NULL right source requests mono. A zero return
 * requests the existing CPU fallback for the whole top screen. */
int gx_lcd_top(const unsigned char *src, const unsigned char *right, unsigned width,
               void *dst_l, void *dst_r);

/* Split variant. After a successful submit, do the CPU lower-screen work,
 * then finish before the next swap or use of any other GPU resources. */
int gx_lcd_submit(const unsigned char *src, const unsigned char *right, unsigned width,
                  void *dst_l, void *dst_r);
void gx_lcd_finish(void);
/* Instead of finishing: swap both LCDs when the queue ends. Zero if the
 * caller has to finish and swap itself. */
int gx_lcd_present(int stereo);
void gx_lcd_settle(void);
unsigned long long gx_lcd_flipped(void);
/* Two full 256x192 DS screens, one upload and two LCD transfers. */
int gx_lcd_menu(const unsigned char *top,const unsigned char *bottom,
                void *upper,void *lower);

#ifdef __3DS__
#include <citro3d.h>
/* Top-left origin in texture storage. Endpoints are (x,y) and (x+w,y+h).
 * Negative extents flip the image. Call once per destination eye.
 * A successful submit_texture also requires gx_lcd_finish(). */
int gx_lcd_texture(C3D_Tex *tex, int x, int y, int w, int h, int wide, void *dst);
int gx_lcd_submit_texture(C3D_Tex *tex, int x, int y, int w, int h, int wide, void *dst);
int gx_lcd_submit_pair(C3D_Tex *tex, unsigned width, unsigned height, void *left, void *right);
/* Opportunistic direct view from the 512² field target. NULL right means
 * mono. If busy, no transfer starts and the normal submission can retry. */
int gx_lcd_try_view(C3D_Tex *tex, unsigned width, unsigned height, void *left, void *right);
#endif
