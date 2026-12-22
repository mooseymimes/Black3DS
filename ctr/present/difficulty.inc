/* Trainer difficulty is a console preference shared by all launches. Only
 * commit a choice when the player applies it from the idle field menu. */
unsigned ctr_difficulty, ctr_party_exp;
enum { DIFFICULTIES=4, DIFFICULTY_TOP=26, DIFFICULTY_STEP=21, EXP_TOP=126 };
enum { QOL_SHARE, QOL_QUICK_EXP, QOL_RUN, QOL_TEXT, QOL_BATTLE, QOL_SUMMARY, QOL_ROWS };
enum { QOL_TOP=28, QOL_STEP=20, QOL_FLAGS=(1u<<(QOL_ROWS-1))-1u };
static unsigned qol_flags;
static struct {
    bool open, failed, qol, share, more;
    unsigned row, option, flags;
} difficulty;

/* Bit zero belongs to the first new switch. Party EXP keeps the byte
 * used by DIF2. Only the applied preferences are visible to the game. */
static unsigned qol_bit(unsigned row) { return (1u<<row)>>1; }
int ctr_qol_auto_run(void) { return !!(qol_flags&qol_bit(QOL_RUN)); }
int ctr_qol_instant_text(void) { return !!(qol_flags&qol_bit(QOL_TEXT)); }
int ctr_qol_fast_exp(void) { return ctr_party_exp==1 && (qol_flags&qol_bit(QOL_QUICK_EXP)); }
int ctr_qol_battle(void) { return !!(qol_flags&qol_bit(QOL_BATTLE)); }
int ctr_qol_summary(void) { return !!(qol_flags&qol_bit(QOL_SUMMARY)); }

static void difficulty_init(void)
{
    ctr_difficulty=ctr_party_exp=qol_flags=0;
    FILE *f=fopen("difficulty.cfg","rb");
    if (!f) f=fopen("difficulty.bak","rb");
    if (f) {
        u8 buf[11]; /* Read one extra byte to detect trailing data. */
        size_t n=fread(buf,1,sizeof(buf),f);
        bool version=(n==6 && !memcmp(buf,"DIF1",4)) ||
                     (n==8 && !memcmp(buf,"DIF2",4)) ||
                     (n==10 && !memcmp(buf,"DIF3",4) && buf[8]<=QOL_FLAGS &&
                      (buf[8]^buf[9])==255);
        if (!ferror(f) && version && buf[4]<DIFFICULTIES && (buf[4]^buf[5])==255 &&
            (n==6 || (buf[6]<=1 && (buf[6]^buf[7])==255))) {
            ctr_difficulty=buf[4];
            ctr_party_exp=n>=8 ? buf[6] : 0;
            qol_flags=n==10 ? buf[8] : 0;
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
    const u8 buf[]={'D','I','F',difficulty.flags ? '3' : '2',difficulty.row,255-difficulty.row,
                    difficulty.share,255-difficulty.share,difficulty.flags,255-difficulty.flags};
    const size_t bytes=difficulty.flags ? sizeof buf : 8;
    FILE *f=fopen("difficulty.tmp","wb");
    if (!f) return false;
    bool ok=fwrite(buf,1,bytes,f)==bytes;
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
    if (difficulty.row!=ctr_difficulty || difficulty.share!=ctr_party_exp ||
        difficulty.flags!=qol_flags || difficulty.failed) {
        bool ok=difficulty_save();
        difficulty.failed=!ok;
        graphics_event("difficulty saved",ok);
        if (!ok) return;
        ctr_difficulty=difficulty.row;
        ctr_party_exp=difficulty.share;
        qol_flags=difficulty.flags;
        graphics_event("difficulty active",ctr_difficulty);
        graphics_event("party exp",ctr_party_exp);
        graphics_event("qol options",qol_flags);
    }
    difficulty_close();
}

static void qol_poll(unsigned down,bool tap,int x,int y)
{
    if (down&G_L || (tap && x>=188 && x<250 && y>=0 && y<23)) {
        difficulty.more=false;
        return;
    }
    if (down&(G_UP|G_DOWN)) {
        difficulty.option=(difficulty.option+(down&G_UP ? QOL_ROWS-1 : 1))%QOL_ROWS;
        return;
    }
    if (tap && x>=6 && x<250 && y>=QOL_TOP && y<QOL_TOP+QOL_ROWS*QOL_STEP)
        difficulty.option=(unsigned)(y-QOL_TOP)/QOL_STEP;
    else if (!(down&(G_LEFT|G_RIGHT|G_Y))) return;
    if (difficulty.option==QOL_SHARE) difficulty.share=!difficulty.share;
    else difficulty.flags^=qol_bit(difficulty.option);
}

static void difficulty_poll(unsigned down, bool tap, int x, int y)
{
    if ((down&(G_B|G_X|G_R)) || (tap && y>=168 && x>=112))
        difficulty_close();
    else if ((down&G_A) || (tap && y>=168 && x>=6 && x<105))
        difficulty_apply();
    else if (difficulty.more) qol_poll(down,tap,x,y);
    else if ((down&G_L) || (tap && x>=158 && x<250 && y>=110 && y<EXP_TOP))
        difficulty.more=true;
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
