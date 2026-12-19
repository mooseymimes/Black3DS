/* MTX_LookAt normalizes two vectors. Each normalization completely
 * replaces the arguments and outputs of the divider and square root.
 * Save the SDK's actual matrix and final values, including zero-length
 * and rounded inputs. No pointer into the game survives the call. */
int ctr_cell_camera(const void *position,const void *up,const void *target,void *matrix,int store)
{
    u8 *live,*sync;
    if (!CTR_TEMPO_ACTIVE || !g_hw.ready || g_hw.in_list || g_tr.on || g_snap_on ||
        !ctr_cell_ortho_window(access_hook,&live,&sync)) return -1;
    typedef struct {
        u32 position[3],up[3],target[3],matrix[12];
        u32 args[4],division[4],root[3];
        u16 divcnt,sqrtcnt;
    } Camera;
    static Camera entries[2];
    static unsigned used,next;
#define CAMERA_AT(base,reg) ((base)+(BW_REG_##reg-BW_DS_IO_BASE))
    if (store) {
        Camera *e=entries+next;
        next^=1;
        if (used<2) ++used;
        memcpy(e->position,position,sizeof e->position);
        memcpy(e->up,up,sizeof e->up);
        memcpy(e->target,target,sizeof e->target);
        memcpy(e->matrix,matrix,sizeof e->matrix);
        memcpy(e->args,CAMERA_AT(live,DIV_NUMER),sizeof e->args);
        memcpy(e->division,CAMERA_AT(live,DIV_RESULT),sizeof e->division);
        memcpy(e->root,CAMERA_AT(live,SQRT_RESULT),sizeof e->root);
        memcpy(&e->divcnt,CAMERA_AT(live,DIVCNT),sizeof e->divcnt);
        memcpy(&e->sqrtcnt,CAMERA_AT(live,SQRTCNT),sizeof e->sqrtcnt);
        return 0;
    }
    for (unsigned i=0;i<used;++i) {
        const Camera *e=entries+i;
        if (memcmp(e->position,position,sizeof e->position) ||
            memcmp(e->up,up,sizeof e->up) || memcmp(e->target,target,sizeof e->target)) continue;
        memcpy(matrix,e->matrix,sizeof e->matrix);
        /* Raw SDK stores leave the synced arguments and SQRTCNT alone.
         * The CP hook publishes results and DIVCNT to both copies. */
        memcpy(CAMERA_AT(live,DIV_NUMER),e->args,sizeof e->args);
        memcpy(CAMERA_AT(live,DIV_RESULT),e->division,sizeof e->division);
        memcpy(CAMERA_AT(sync,DIV_RESULT),e->division,sizeof e->division);
        memcpy(CAMERA_AT(live,SQRT_RESULT),e->root,sizeof e->root);
        memcpy(CAMERA_AT(sync,SQRT_RESULT),e->root,sizeof(u32));
        memcpy(CAMERA_AT(live,DIVCNT),&e->divcnt,sizeof e->divcnt);
        memcpy(CAMERA_AT(sync,DIVCNT),&e->divcnt,sizeof e->divcnt);
        memcpy(CAMERA_AT(live,SQRTCNT),&e->sqrtcnt,sizeof e->sqrtcnt);
        return 1;
    }
#undef CAMERA_AT
    return 0;
}
