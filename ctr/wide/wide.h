#ifndef BLACK3DS_WIDE_H
#define BLACK3DS_WIDE_H

/* Set before submitting a frame. Depth is the slider in percent. */
extern unsigned eidos3ds_depth;
extern int eidos3ds_wide;

/* Top-down RGBA8, 320x192. NULL selects the regular 256x192 DS output.
 * In mono both calls return the same pointer. */
const unsigned char *eidos3ds_screen(int right);

#endif
