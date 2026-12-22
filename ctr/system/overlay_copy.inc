/* Called before the overlay's BSS, host registrations and relocation.
 * The loader owns the RAM window until this succeeds. A short read must
 * restart at the original offset, never publish a partial image. */
#include "system/brook.h"
extern unsigned ctr_release_decoded_textures(void);
extern void ctr_release_idle_archives(void);
extern void ctr_event(const char *,unsigned,unsigned);

static unsigned ctr_brook_hits, ctr_brook_bytes;

void ctr_brook_overlay_stats(unsigned *hits, unsigned *bytes)
{
    *hits=ctr_brook_hits;
    *bytes=ctr_brook_bytes;
    ctr_brook_hits=ctr_brook_bytes=0;
}

/* Field, party, Summary, Trainer Card and Xtransceiver. Keep immutable
 * file bytes only, before relocation and BSS, for up to 553376 bytes.
 * The existing OvlFile owns them, so forget/override also frees them. */
static const struct { u32 id, size; } ctr_field_images[] = {
    {18,36160}, {20,17312}, {21,354304}, {230,6816},
    {91,35648}, {131,34336}, {111,20928}, {110,42784}, {174,5088}
};

/* Only the game thread resolves overlay locations or updates OvlFile.
 * A pending image is NULL until the background archive reader has a
 * complete, unrelocated copy. A demand load or override permanently
 * closes this slot, even if a slow SD read is still in progress. */
static struct {
    u32 id, size;
    char path[128];
    u8 *pending;
} ctr_menu_images[] = {
    {.id=91,.size=35648}, {.id=131,.size=34336},
    {.id=111,.size=20928}, {.id=110,.size=42784}, {.id=174,.size=5088}
};
static u8 ctr_menu_closed;

static int ctr_menu_image_planned(u32 id)
{
    for (unsigned i=0;i<sizeof ctr_menu_images/sizeof *ctr_menu_images;++i)
        if (ctr_menu_images[i].id==id && ctr_menu_images[i].path[0]) return 1;
    return 0;
}

static u8 *ctr_menu_image_take(u32 id,const char *path)
{
    for (unsigned i=0;i<sizeof ctr_menu_images/sizeof *ctr_menu_images;++i) {
        if (ctr_menu_images[i].id!=id || !ctr_menu_images[i].path[0]) continue;
        u8 *src=__atomic_exchange_n(&ctr_menu_images[i].pending,&ctr_menu_closed,__ATOMIC_ACQ_REL);
        if (src && src!=&ctr_menu_closed) {
            if (path && !strcmp(path,ctr_menu_images[i].path)) return src;
            free(src);
        }
        break;
    }
    return NULL;
}

void ctr_menu_image_release(void)
{
    for (unsigned i=0;i<sizeof ctr_menu_images/sizeof *ctr_menu_images;++i)
        ctr_menu_image_take(ctr_menu_images[i].id,NULL);
}

void ctr_menu_image_plan(void)
{
    if (!CTR_BROOK_ACTIVE || bw_lang_active()) return;
    for (unsigned i=0;i<sizeof ctr_menu_images/sizeof *ctr_menu_images;++i) {
        u32 id=ctr_menu_images[i].id;
        const BwOverlayDesc *d=bw_overlay_desc(id);
        if (!d || d->ram_size!=ctr_menu_images[i].size || g_files[id].tried || g_files[id].bytes)
            continue;
        char rel[64];
        snprintf(rel,sizeof rel,"%s/y9_%04lu.bin",
                 (d->compressed&0x01000000u) ? "overlays_dec" : "overlays",(unsigned long)id);
        if (extract_path(ctr_menu_images[i].path,sizeof ctr_menu_images[i].path,rel))
            ctr_menu_images[i].path[0]=0;
    }
}

void ctr_menu_image_fill(void)
{
    for (unsigned i=0;i<sizeof ctr_menu_images/sizeof *ctr_menu_images;++i) {
        if (!ctr_menu_images[i].path[0] ||
            __atomic_load_n(&ctr_menu_images[i].pending,__ATOMIC_ACQUIRE)) continue;
        const u32 size=ctr_menu_images[i].size;
        u8 *bytes=malloc(size);
        if (!bytes) continue;
        FILE *fp=fopen(ctr_menu_images[i].path,"rb");
        u32 offset=0;
        while (fp && offset<size) {
            u32 length=size-offset;
            if (length>32768) length=32768;
            if (fread(bytes+offset,1,length,fp)!=length) break;
            offset+=length;
        }
        int ok=offset==size && fgetc(fp)==EOF && !ferror(fp);
        if (fp) fclose(fp);
        u8 *expected=NULL;
        if (!ok || !__atomic_compare_exchange_n(&ctr_menu_images[i].pending,&expected,bytes,0,
                                                 __ATOMIC_RELEASE,__ATOMIC_RELAXED))
            free(bytes);
    }
}

static void ctr_release_field_images(void)
{
    for (unsigned i=0;i<sizeof ctr_field_images/sizeof ctr_field_images[0];++i) {
        OvlFile *f=&g_files[ctr_field_images[i].id];
        if (f->ctr_hold==CTR_HOLD_FIELD) ctr_drop_overlay(f);
    }
}

static int ctr_field_image(u32 id, const BwOverlayDesc *d)
{
    static char root[80];
    if (!CTR_BROOK_ACTIVE) return 0;
    for (unsigned i=0;i<sizeof ctr_field_images/sizeof ctr_field_images[0];++i) {
        if (ctr_field_images[i].id!=id) continue;
        const char *path=bw_data_root();
        if (!path || strcmp(root,path)) {
            ctr_release_field_images();
            if (!path || strlen(path)>=sizeof root) return 0;
            strcpy(root,path);
        }
        if (d && d->ram_size==ctr_field_images[i].size) return 1;
        if (g_files[id].ctr_hold==CTR_HOLD_FIELD) ctr_drop_overlay(&g_files[id]);
        break;
    }
    return 0;
}

/* Copies that only save reading time. Game thread only. */
void ctr_free_idle_caches(void)
{
    ctr_release_idle_archives();
    ctr_menu_image_release();
    if (CTR_BROOK_ACTIVE) ctr_release_field_images();
}

static void ctr_prepare_retry(unsigned error)
{
    if (error == ENOMEM) {
        ctr_free_idle_caches();
        ctr_release_decoded_textures();
    } else ctr_release_idle_archives();
}

int ctr_copy_overlay(u32 id, u32 offset, u32 size, u8 *dst)
{
    if (!dst || id >= OVL_MAX) return 0;
    const BwOverlayDesc *d = bw_lang_active() ? NULL : bw_overlay_desc(id);
    OvlFile *f=&g_files[id];
    const int field=ctr_field_image(id,d);
    const int keep=field && !offset && size==d->ram_size && !f->tried && !f->bytes;
    /* Complete reads of small planned images (Trainer Card and
     * Xtransceiver) can also claim the worker's copy. */
    if (!d || (d->ram_size < 32768u && !(keep && ctr_menu_image_planned(id))) ||
        f->tried || f->bytes) {
        /* Keep translated images, injected data, small files and the four
         * warm battle images on the existing byte provider. */
        const void *src = bw_ovl_file_bytes(id, offset, size);
        if (!src) return 0;
        memcpy(dst, src, size);
        if (field && f->ctr_hold==CTR_HOLD_FIELD && size) {
            ++ctr_brook_hits;
            ctr_brook_bytes+=size;
        } else if (keep && f->size==size) {
            /* Small field overlays already have an owned source buffer. */
            f->ctr_hold=CTR_HOLD_FIELD;
        }
        return 1;
    }
    if (offset > d->ram_size || size > d->ram_size - offset) return 0;
    if (!size) return 1;

    /* Overlay 21 alone requires 354304 contiguous bytes. Its final flat
     * destination already exists, so read directly into it first. */
    char rel[64], path[1100];
    snprintf(rel, sizeof(rel), "%s/y9_%04lu.bin",
             (d->compressed & 0x01000000u) ? "overlays_dec" : "overlays",
             (unsigned long)id);
    if (extract_path(path, sizeof(path), rel)) return 0;
    if (keep) {
        u8 *copy=ctr_menu_image_take(id,path);
        if (copy) {
            memcpy(dst,copy,size);
            f->bytes=copy;
            f->size=size;
            f->tried=1;
            f->ctr_hold=CTR_HOLD_FIELD;
            ++ctr_brook_hits;
            ctr_brook_bytes+=size;
            return 1;
        }
    }
    unsigned error = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        errno = 0;
        FILE *fp = fopen(path, "rb");
        int ok = fp && (!offset || fseek(fp, (long)offset, SEEK_SET) == 0)
                    && fread(dst, 1, size, fp) == size;
        unsigned reason = errno ? (unsigned)errno : EIO;
        if (fp) fclose(fp);
        if (ok) {
            if (pass) ctr_event("overlay recovered", id, error);
            /* Copy original bytes before relocation or BSS initialization.
             * The current load succeeds even when caching is impossible. */
            if (keep) {
                u8 *copy=malloc(size);
                if (copy) {
                    memcpy(copy,dst,size);
                    f->bytes=copy;
                    f->size=size;
                    f->tried=1;
                    f->ctr_hold=CTR_HOLD_FIELD;
                }
            }
            return 1;
        }
        if (!pass) {
            error = reason;
            ctr_prepare_retry(error);
        }
    }
    ctr_event("overlay read failed", id, error);
    return 0;
}
