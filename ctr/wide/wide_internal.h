#ifndef BLACK3DS_WIDE_INTERNAL_H
#define BLACK3DS_WIDE_INTERNAL_H

#include "wide.h"
#include "g2d.h"
#include "g3d.h"

enum { CTR_WIDTH = 320, CTR_BORDER = (CTR_WIDTH - G3D_SCREEN_W) / 2 };

int ctr_direct_view(u32 display, u32 power, u32 capture, u32 scroll);
void ctr_reset_view(void);
int ctr_begin_view(const G3dGeom *g, int direct);
void ctr_project_eye(G3dGeom *g, int right);
void ctr_project_pair(const G3dGeom *g, s32 (*x)[2]);
void ctr_projection_params(float *plane,float *strength);
void ctr_projection_bounds(float *low,float *high,float *pivot);
void ctr_keep_eye(G3dTarget *t, int right);
void ctr_unpack_eye(G3dTarget *t, const unsigned char *abgr, int right);
void ctr_compose_eye(const G2dFrameDesc *desc, const u8 *output, u32 brightness);
void ctr_present_eye(const u8 *top);
int ctr_bgfx_active(void);
int ctr_weather_active(void);
int ctr_weather_sprite(unsigned dc, unsigned attr2);
void ctr_weather_begin(void);
void ctr_weather_canvas(const u8 *pixels, unsigned w, unsigned h,
                        unsigned a, unsigned b, unsigned c, const G2dPalette *pal);

#endif
