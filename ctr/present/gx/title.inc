/* The title screen in one GPU frame: the dragon's trail on one LCD, the
 * logo on the other. The logo never changes while its rear pattern scrolls,
 * so both layers stay in textures and only four texture coordinates move.
 * Included by lcd.inc after menu.inc. */
static struct {
    C3D_Tex rear, front;
    int set, swapped, under;
    unsigned x, y, back;
} title;

void gx_title_close(void)
{
    if (!title.rear.data && !title.front.data) return;
    gx_lcd_finish();
    if (title.rear.data) C3D_TexDelete(&title.rear);
    if (title.front.data) C3D_TexDelete(&title.front);
    memset(&title,0,sizeof title);
}

/* 0 no room, 1 ready, 2 new and empty. */
int gx_title_open(u16 **rear,u16 **front)
{
    static int registered;
    int fresh=0;
    if (!lcd_open()) return 0;
    if (!title.front.data) {
        if (linearSpaceFree()<2*256*256*2+256*1024 ||
            !C3D_TexInit(&title.rear,256,256,GPU_RGBA5551) ||
            !C3D_TexInit(&title.front,256,256,GPU_RGBA5551)) {
            gx_title_close();
            return 0;
        }
        if (!registered) {
            if (atexit(gx_title_close)) { gx_title_close(); return 0; }
            registered=1;
        }
        C3D_TexSetFilter(&title.rear,GPU_NEAREST,GPU_NEAREST);
        C3D_TexSetFilter(&title.front,GPU_NEAREST,GPU_NEAREST);
        C3D_TexSetWrap(&title.rear,GPU_REPEAT,GPU_REPEAT);
        C3D_TexSetWrap(&title.front,GPU_CLAMP_TO_EDGE,GPU_CLAMP_TO_EDGE);
        fresh=1;
    }
    *rear=title.rear.data;
    *front=title.front.data;
    return 1+fresh;
}

/* parts: bit 0 the rear pixels changed, bit 1 the front */
void gx_title_set(unsigned parts,int swapped,int under,unsigned x,unsigned y,unsigned back)
{
    if (parts&1) GSPGPU_FlushDataCache(title.rear.data,256*256*2);
    if (parts&2) GSPGPU_FlushDataCache(title.front.data,256*256*2);
    title.swapped=swapped; title.under=under;
    title.x=x&255; title.y=y&255; title.back=back;
    title.set=1;
}

static void title_draw_logo(void)
{
    C3D_TexEnv *env=C3D_GetTexEnv(0);
    C3D_AlphaTest(false,GPU_ALWAYS,0);
    C3D_TexEnvSrc(env,C3D_Both,GPU_CONSTANT,0,0);
    C3D_TexEnvColor(env,title.back);
    C3D_DrawArrays(GPU_TRIANGLES,0,6);
    lcd_channels(false);
    C3D_AlphaTest(true,GPU_GREATER,0);
    if (title.under) menu_quad(&title.rear,6);
    menu_quad(&title.front,0);
    C3D_AlphaTest(false,GPU_ALWAYS,0);
}

/* Append to the open frame, or run one of its own. */
static int title_draw(C3D_Tex *trail,int append,void *top,void *bottom)
{
    if (!lcd_open()) return 0;
    if (append) C3D_FrameSplit(GX_CMDLIST_FLUSH);
    else if (!C3D_FrameBegin(0)) return 0;
    lcd.w=0; /* invalidate the shared LCD vertices */
    lcd_quad(lcd.quads,0,0,1,1,0,0,256,192,256,256);
    lcd_quad(lcd.quads+6,0,0,1,1,title.x,title.y,256,192,256,256);
    GSPGPU_FlushDataCache(lcd.quads,12*sizeof(PicaVertex));
    C3D_FrameBufClear(&lcd.fb,C3D_CLEAR_COLOR,0,0);
    C3D_BufInfo orig=*C3D_GetBufInfo();
    C3D_TexEnv saved_env[3];
    for (int i=0;i<3;++i) saved_env[i]=*C3D_GetTexEnv(i);
    C3D_SetBufInfo(&lcd.buffers);
    C3D_SetFrameBuf(&lcd.fb);
    C3D_SetViewport(0,40,240,320);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,240,400);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,eye_uniform,1,0,0,0);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false,GPU_ALWAYS,GPU_WRITE_COLOR);
    C3D_AlphaTest(false,GPU_ALWAYS,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,GPU_ZERO,GPU_ONE,GPU_ZERO);
    lcd_channels(false);
    if (title.swapped) title_draw_logo(); else menu_quad(trail,0);
    const int paired=lcd.second_lower.colorBuf!=NULL;
    if (!paired) {
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
        lcd_transfer(top);
    }
    C3D_SetFrameBuf(paired ? &lcd.second_lower : &lcd.lower_fb);
    C3D_SetViewport(0,0,240,320);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,240,320);
    if (title.swapped) menu_quad(trail,0); else title_draw_logo();
    lcd.pending=bottom;
    lcd.lower_pending=true;
    lcd.queued_transfer=true;
    C3D_FrameSplit(GX_CMDLIST_FLUSH);
    if (paired) {
        lcd_transfer(top);
        lcd_transfer_from(lcd.second_lower.colorBuf,bottom,320);
    } else lcd_transfer_height(bottom,320);
    if (!append) C3D_FrameEnd(GX_CMDLIST_FLUSH);
    C3D_SetBufInfo(&orig);
    for (int i=0;i<3;++i) C3D_SetTexEnv(i,&saved_env[i]);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    return 1;
}

/* The DS shows the capture of the update before. With hidden updates left
 * out that would be two behind, so show the one just drawn. */
static int title_show(C3D_Tex *trail,int append)
{
    extern int ctr_title_buffers(void **,void **,int);
    extern void ctr_title_queued(void);
    void *top,*bottom;
    if (!title.set || !trail || !C3Di_RenderQueueWaitDone ||
        !ctr_title_buffers(&top,&bottom,!append) || !title_draw(trail,append,top,bottom)) return 0;
    title.set=0;
    ctr_title_queued();
    return 1;
}

int gx_title_show_late(void) { return title_show(&fx.history[fx.current^1].tex,0); }
