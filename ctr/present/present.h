#ifndef BLACK3DS_PRESENT_H
#define BLACK3DS_PRESENT_H

/* Keep libctru's u32 (unsigned long on devkitARM) out of Eidos headers. */
typedef struct {
    unsigned buttons;
    int touch, touch_x, touch_y;
    unsigned depth;
    int toggle_wide;
    int skip;
} CtrInput;

void ctr_present_home_init(void);
int ctr_present_poll(CtrInput *input);
int ctr_present_audio(void (*mix)(short *, unsigned), unsigned rate);
void ctr_present_draw(const unsigned char *top, const unsigned char *bottom,
                      const unsigned char *left, const unsigned char *right);

#endif
