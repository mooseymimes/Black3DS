/* Trainer difficulty is a console preference shared by all launches. Only
 * commit a choice when the player applies it from the idle field menu. */
unsigned ctr_difficulty;
enum { DIFFICULTIES=4, DIFFICULTY_TOP=30, DIFFICULTY_STEP=27 };
static struct {
    bool open, failed;
    unsigned row;
} difficulty;

static void difficulty_init(void)
{
    ctr_difficulty=0;
    FILE *f=fopen("difficulty.cfg","rb");
    if (f) {
        u8 buf[7]; /* Reject short files and unexpected trailing data. */
        if (fread(buf,1,sizeof(buf),f)==6 && !ferror(f) && !memcmp(buf,"DIF1",4) &&
            buf[4]<DIFFICULTIES && (buf[4]^buf[5])==255)
            ctr_difficulty=buf[4];
        fclose(f);
    }
    graphics_event("difficulty active",ctr_difficulty);
}

static void difficulty_close(void)
{
    difficulty.open=false;
    graphics_event("difficulty menu",0);
}

static void difficulty_apply(void)
{
    if (difficulty.row!=ctr_difficulty || difficulty.failed) {
        u8 buf[]={'D','I','F','1',difficulty.row,255-difficulty.row};
        FILE *f=fopen("difficulty.cfg","wb");
        bool ok=f && fwrite(buf,1,sizeof(buf),f)==sizeof(buf);
        if (f && fclose(f)) ok=false;
        difficulty.failed=!ok;
        graphics_event("difficulty saved",ok);
        if (!ok) return;
        ctr_difficulty=difficulty.row;
        graphics_event("difficulty active",ctr_difficulty);
    }
    difficulty_close();
}

static void difficulty_poll(unsigned down, bool tap, int x, int y)
{
    if ((down&(G_B|G_X|G_R)) || (tap && y>=168 && x>=112))
        difficulty_close();
    else if ((down&G_A) || (tap && y>=168 && x>=6 && x<105))
        difficulty_apply();
    else if (tap && x>=6 && x<250 && y>=DIFFICULTY_TOP &&
             y<DIFFICULTY_TOP+DIFFICULTY_STEP*DIFFICULTIES)
        difficulty.row=(unsigned)(y-DIFFICULTY_TOP)/DIFFICULTY_STEP;
    else if (down&(G_UP|G_LEFT))
        difficulty.row=(difficulty.row+DIFFICULTIES-1)%DIFFICULTIES;
    else if (down&(G_DOWN|G_RIGHT))
        difficulty.row=(difficulty.row+1)%DIFFICULTIES;
}
