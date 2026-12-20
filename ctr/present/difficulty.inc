/* Trainer difficulty is a console preference shared by all launches. Only
 * commit a choice when the player applies it from the idle field menu. */
unsigned ctr_difficulty, ctr_party_exp;
enum { DIFFICULTIES=4, DIFFICULTY_TOP=26, DIFFICULTY_STEP=21, EXP_TOP=126 };
static struct {
    bool open, failed, qol, share;
    unsigned row;
} difficulty;

static void difficulty_init(void)
{
    ctr_difficulty=ctr_party_exp=0;
    FILE *f=fopen("difficulty.cfg","rb");
    if (!f) f=fopen("difficulty.bak","rb");
    if (f) {
        u8 buf[9]; /* Keep reading the original difficulty-only preference. */
        size_t n=fread(buf,1,sizeof(buf),f);
        if (!ferror(f) && ((n==6 && !memcmp(buf,"DIF1",4)) ||
            (n==8 && !memcmp(buf,"DIF2",4) && buf[6]<=1 && (buf[6]^buf[7])==255)) &&
            buf[4]<DIFFICULTIES && (buf[4]^buf[5])==255) {
            ctr_difficulty=buf[4];
            ctr_party_exp=n==8 ? buf[6] : 0;
        }
        fclose(f);
    }
    graphics_event("difficulty active",ctr_difficulty);
}

static void difficulty_close(void)
{
    difficulty.open=false;
    graphics_event("difficulty menu",0);
}

/* Write the complete preference before replacing the previous one. Some
 * SD filesystems require the target name to be free before a rename. */
static bool difficulty_save(void)
{
    const u8 buf[]={'D','I','F','2',difficulty.row,255-difficulty.row,difficulty.share,255-difficulty.share};
    FILE *f=fopen("difficulty.tmp","wb");
    if (!f) return false;
    bool ok=fwrite(buf,1,sizeof buf,f)==sizeof buf;
    if (fclose(f)) ok=false;
    if (ok && rename("difficulty.tmp","difficulty.cfg")) {
        f=fopen("difficulty.cfg","r+b");
        ok=f && !fclose(f);
        if (ok) {
            remove("difficulty.bak");
            ok=!rename("difficulty.cfg","difficulty.bak");
            if (ok && rename("difficulty.tmp","difficulty.cfg")) {
                rename("difficulty.bak","difficulty.cfg");
                ok=false;
            }
        }
    }
    if (ok) remove("difficulty.bak");
    else remove("difficulty.tmp");
    return ok;
}

static void difficulty_apply(void)
{
    if (difficulty.row!=ctr_difficulty || difficulty.share!=ctr_party_exp || difficulty.failed) {
        bool ok=difficulty_save();
        difficulty.failed=!ok;
        graphics_event("difficulty saved",ok);
        if (!ok) return;
        ctr_difficulty=difficulty.row;
        ctr_party_exp=difficulty.share;
        graphics_event("difficulty active",ctr_difficulty);
        graphics_event("party exp",ctr_party_exp);
    }
    difficulty_close();
}

static void difficulty_poll(unsigned down, bool tap, int x, int y)
{
    if ((down&(G_B|G_X|G_R)) || (tap && y>=168 && x>=112))
        difficulty_close();
    else if ((down&G_A) || (tap && y>=168 && x>=6 && x<105))
        difficulty_apply();
    else if ((down&G_Y) || (tap && x>=6 && x<250 && y>=EXP_TOP && y<EXP_TOP+21)) {
        difficulty.qol=true;
        difficulty.share=!difficulty.share;
    } else if (tap && x>=6 && x<250 && y>=DIFFICULTY_TOP &&
             y<DIFFICULTY_TOP+DIFFICULTY_STEP*DIFFICULTIES) {
        difficulty.qol=false;
        difficulty.row=(unsigned)(y-DIFFICULTY_TOP)/DIFFICULTY_STEP;
    } else if (down&(G_LEFT|G_RIGHT)) {
        if (difficulty.qol) difficulty.share=!difficulty.share;
        else difficulty.row=(difficulty.row+((down&G_LEFT) ? DIFFICULTIES-1 : 1))%DIFFICULTIES;
    } else if (down&(G_UP|G_DOWN)) {
        if (difficulty.qol) difficulty.qol=false;
        else if (((down&G_UP) && !difficulty.row) || ((down&G_DOWN) && difficulty.row==DIFFICULTIES-1))
            difficulty.qol=true;
        else difficulty.row=(difficulty.row+((down&G_UP) ? DIFFICULTIES-1 : 1))%DIFFICULTIES;
    }
}
