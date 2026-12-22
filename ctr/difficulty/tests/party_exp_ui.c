/* test_party_exp.py runs this program in an empty temporary directory. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "present.h"

typedef uint8_t u8;
typedef uint32_t u32;
int eidos3ds_wide;
unsigned ctr_stereo_style;
static struct { unsigned frame, enabled, battle; } diag;
#include "graphics.inc"

static const char name[]="difficulty.cfg";
static const u8 background[sizeof lower_panel]={0};

static void write_config(const u8 *data, size_t n)
{
    FILE *f=fopen(name,"wb");
    assert(f && fwrite(data,1,n,f)==n && !fclose(f));
}

static void check_config(const u8 *expected, size_t n)
{
    u8 buf[16];
    FILE *f=fopen(name,"rb");
    assert(f && fread(buf,1,sizeof buf,f)==n && !fclose(f));
    assert(!memcmp(buf,expected,n));
}

static void valid_and_corrupt(void)
{
    assert(access(name,F_OK));
    graphics_init();
    assert(!ctr_difficulty && !ctr_party_exp);
    for (unsigned i=0; i<4; ++i) {
        u8 cfg[]={'D','I','F','1',i,255-i,1,254,0};
        write_config(cfg,6);
        ctr_party_exp=1;
        difficulty_init();
        assert(ctr_difficulty==i && !ctr_party_exp);
        cfg[3]='2';
        write_config(cfg,8);
        difficulty_init();
        assert(ctr_difficulty==i && ctr_party_exp==1);
    }
    u8 cfg[]={'D','I','F','2',3,252,1,254,0};
    for (size_t n=0; n<=9; ++n) {
        if (n==8) continue;
        write_config(cfg,n);
        ctr_party_exp=ctr_difficulty=1;
        difficulty_init();
        assert(!ctr_party_exp && !ctr_difficulty);
    }
    for (unsigned i=0; i<10; ++i) {
        u8 bad[8];
        memcpy(bad,cfg,sizeof bad);
        if (i<8) bad[i]^=1;
        if (i==8) { bad[4]=4; bad[5]=251; }
        if (i==9) { bad[6]=2; bad[7]=253; }
        write_config(bad,sizeof bad);
        difficulty_init();
        assert(!ctr_party_exp && !ctr_difficulty);
    }
}

static void press(unsigned key, int x, int y)
{
    CtrInput fresh={.buttons=key & ~G_TOUCH, .touch=!!(key&G_TOUCH), .touch_x=x, .touch_y=y};
    CtrInput held=fresh, release={0};
    graphics_poll(&fresh);
    assert(!fresh.buttons && !fresh.touch);
    bool share=difficulty.share, open=difficulty.open, more=difficulty.more;
    unsigned row=difficulty.row, flags=difficulty.flags, option=difficulty.option;
    graphics_poll(&held);
    assert(!held.buttons && !held.touch && difficulty.share==share &&
           difficulty.open==open && difficulty.row==row && difficulty.more==more &&
           difficulty.flags==flags && difficulty.option==option);
    graphics_poll(&release);
}

static void key(unsigned k) { press(k,0,0); }
static void tap(int x,int y) { press(G_TOUCH,x,y); }

static void preferences(void)
{
    const u8 old[]={'D','I','F','1',2,253};
    const u8 on[]={'D','I','F','2',2,253,1,254};
    const u8 off[]={'D','I','F','2',3,252,0,255};
    write_config(old,sizeof old);
    graphics_init();
    assert(ctr_difficulty==2 && !ctr_party_exp);
    assert(graphics_lower(background)==background);
    ctr_field_menu(1);
    diag.battle=1;
    CtrInput blocked={.buttons=G_R}, release={0};
    graphics_poll(&blocked);
    graphics_poll(&release);
    assert(!difficulty.open);
    diag.battle=0;
    key(G_R);
    key(G_A);
    check_config(old,sizeof old);
    for (int i=0; i<5; ++i) {
        key(G_R);
        assert(difficulty.open && !difficulty.share && !difficulty.qol && difficulty.row==2);
        key(G_DOWN);
        key(G_Y);
        assert(difficulty.qol && difficulty.share && difficulty.row==3);
        assert(ctr_difficulty==2 && !ctr_party_exp);
        if (i<3) key((unsigned[]){G_B,G_X,G_R}[i]);
        else if (i==3) tap(112,168);
        else { ctr_field_menu(0); ctr_field_menu(1); }
        assert(!difficulty.open && !ctr_party_exp && ctr_difficulty==2);
        check_config(old,sizeof old);
    }

    tap(150,180);
    assert(difficulty.open && !difficulty.share && !difficulty.qol);
    tap(5,EXP_TOP);
    tap(250,EXP_TOP);
    tap(6,EXP_TOP-1);
    tap(6,EXP_TOP+21);
    assert(!difficulty.share && !difficulty.qol);
    tap(6,EXP_TOP);
    assert(difficulty.share && difficulty.qol);
    key(G_LEFT);
    assert(!difficulty.share && difficulty.row==2);
    key(G_RIGHT);
    assert(difficulty.share && difficulty.row==2);
    FILE *capture=fopen("party-exp.rgba","wb");
    assert(capture && fwrite(graphics_lower(background),1,sizeof lower_panel,capture)==sizeof lower_panel);
    assert(!fclose(capture));
    tap(6,168);
    assert(!difficulty.open && ctr_party_exp && ctr_difficulty==2);
    check_config(on,sizeof on);
    ctr_party_exp=ctr_difficulty=0;
    graphics_init();
    assert(ctr_party_exp && ctr_difficulty==2);

    key(G_R);
    key(G_DOWN);
    key(G_DOWN);
    assert(difficulty.qol && difficulty.share && difficulty.row==3);
    key(G_UP);
    assert(!difficulty.qol && difficulty.row==3);
    tap(249,EXP_TOP+20);
    assert(!difficulty.share && difficulty.qol);
    assert(!remove(name) && !mkdir(name,0700));
    key(G_A);
    assert(difficulty.failed && difficulty.open && ctr_party_exp && ctr_difficulty==2);
    assert(!rmdir(name));
    key(G_A);
    assert(!difficulty.failed && !difficulty.open && !ctr_party_exp && ctr_difficulty==3);
    check_config(off,sizeof off);
    graphics_init();
    assert(!ctr_party_exp && ctr_difficulty==3);
    assert(access("graphics.cfg",F_OK));
}

static void quality_of_life(void)
{
    const u8 on[]={'D','I','F','3',3,252,1,254,31,224};
    assert(!ctr_qol_auto_run() && !ctr_qol_instant_text() && !ctr_qol_fast_exp() && !ctr_qol_battle() && !ctr_qol_summary());
    key(G_R);
    tap(157,117);
    assert(!difficulty.more);
    tap(158,110);
    assert(difficulty.more && difficulty.option==0);
    key(G_UP);
    assert(difficulty.option==QOL_SUMMARY);
    key(G_LEFT);
    key(G_DOWN);
    assert(difficulty.option==0 && difficulty.flags==16);
    tap(188,12);
    assert(!difficulty.more);
    key(G_L);
    assert(difficulty.more && difficulty.flags==16);
    key(G_B);
    assert(!ctr_qol_summary());
    key(G_R);
    key(G_L);
    assert(!difficulty.flags && difficulty.option==0);
    tap(5,QOL_TOP);
    tap(250,QOL_TOP);
    tap(6,QOL_TOP-1);
    tap(249,QOL_TOP+QOL_STEP*QOL_ROWS);
    assert(!difficulty.flags && !difficulty.share);
    key(G_Y);
    key(G_DOWN);
    key(G_RIGHT);
    tap(6,QOL_TOP+2*QOL_STEP);
    tap(249,QOL_TOP+4*QOL_STEP-1);
    assert(difficulty.option==QOL_TEXT);
    tap(143,QOL_TOP+4*QOL_STEP);
    tap(249,QOL_TOP+6*QOL_STEP-1);
    assert(difficulty.option==QOL_SUMMARY);
    assert(difficulty.flags==31 && difficulty.share && !qol_flags && !ctr_party_exp);
    key(G_UP);
    FILE *capture=fopen("qol.rgba","wb");
    assert(capture && fwrite(graphics_lower(background),1,sizeof lower_panel,capture)==sizeof lower_panel);
    assert(!fclose(capture));
    key(G_A);
    check_config(on,sizeof on);
    assert(ctr_qol_auto_run() && ctr_qol_instant_text() && ctr_qol_fast_exp() && ctr_qol_battle() && ctr_qol_summary());
    qol_flags=0;
    difficulty_init();
    assert(qol_flags==31 && ctr_difficulty==3 && ctr_party_exp);
    key(G_R);
    key(G_Y);
    key(G_A);
    difficulty_init();
    assert(!ctr_qol_fast_exp() && !ctr_party_exp && qol_flags==31);
    assert(!rename(name,"difficulty.bak"));
    difficulty_init();
    assert(qol_flags==31);
    assert(!rename("difficulty.bak",name));
    for (unsigned i=0;i<=sizeof on;++i) {
        u8 bad[sizeof on+1]={0};
        memcpy(bad,on,sizeof on);
        bad[i]^=1;
        write_config(bad,sizeof on+(i==sizeof on));
        difficulty_init();
        assert(!ctr_difficulty && !ctr_party_exp && !qol_flags);
    }
    for (unsigned mask=0;mask<=QOL_FLAGS;++mask) {
        u8 buf[]={'D','I','F','3',1,254,1,254,mask,255-mask};
        write_config(buf,sizeof buf);
        difficulty_init();
        assert(ctr_qol_fast_exp()==!!(mask&1) && ctr_qol_auto_run()==!!(mask&2));
        assert(ctr_qol_instant_text()==!!(mask&4) && ctr_qol_battle()==!!(mask&8));
        assert(ctr_qol_summary()==!!(mask&16));
    }
}

static void render_all(void)
{
    static u8 cached[sizeof lower_panel];
    difficulty.open=true;
    for (unsigned mask=0; mask<128+QOL_ROWS*64; ++mask) {
        difficulty.more=mask>=128;
        difficulty.option=difficulty.more ? (mask-128)/64 : 0;
        difficulty.flags=difficulty.more ? (mask&31) : 0;
        difficulty.row=mask&3;
        ctr_difficulty=(mask>>2)&3;
        difficulty.failed=!!(mask&16);
        difficulty.qol=!!(mask&32);
        difficulty.share=!!(mask&(difficulty.more ? 32 : 64));
        memcpy(cached,graphics_lower(background),sizeof cached);
        memset(panel,0,sizeof lower_panel);
        difficulty_page();
        assert(!memcmp(cached,panel,sizeof cached));
        for (unsigned p=3; p<sizeof cached; p+=4) assert(cached[p]==255);
    }
}

static void popup_bands(void)
{
    static u8 source[sizeof lower_panel], reference[sizeof lower_panel];
    unsigned revision[24]={0},native[24];
    page.idle=true;
    page.open=difficulty.open=false;
    for (unsigned i=0;i<96;++i) {
        unsigned band=i%24;
        source[band*8192+i]^=123;
        ++revision[band];
        ctr_difficulty=(i/15)%4;
        page.failed=(i/23)%2;
        panel_source_bands=revision;
        graphics_lower(source);
        assert(panel_display_bands==panel_revisions);
        memcpy(native,panel_revisions,sizeof native);
        memcpy(reference,graphics_lower(source),sizeof reference);
        assert(!memcmp(native,panel_revisions,sizeof native));
        if (i%8==7) {
            panel_source_bands=NULL;
            assert(!memcmp(reference,graphics_lower(source),sizeof reference));
            assert(!panel_display_bands);
        }
        if (i%13==6) {
            difficulty.open=true;
            graphics_lower(source);
            difficulty.open=false;
            assert(!memcmp(reference,graphics_lower(source),sizeof reference));
        }
    }
}

int main(void)
{
    valid_and_corrupt();
    preferences();
    quality_of_life();
    render_all();
    popup_bands();
    puts("QoL and Party EXP preferences, legacy files, cancel, retry, touch bounds and 448 menu states passed.");
}
