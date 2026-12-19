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

/* Only the four field images with a single full copy range qualify.
 * Limit the total to 414592 bytes, separate from battle and small files.
 * The existing OvlFile owns them, so forget/override also frees them. */
static const struct { u32 id, size; } ctr_field_images[] = {
    {18,36160}, {20,17312}, {21,354304}, {230,6816}
};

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

static void ctr_prepare_retry(unsigned error)
{
    ctr_release_idle_archives();
    if (error == ENOMEM) {
        if (CTR_BROOK_ACTIVE) ctr_release_field_images();
        ctr_release_decoded_textures();
    }
}

int ctr_copy_overlay(u32 id, u32 offset, u32 size, u8 *dst)
{
    if (!dst || id >= OVL_MAX) return 0;
    const BwOverlayDesc *d = bw_lang_active() ? NULL : bw_overlay_desc(id);
    OvlFile *f=&g_files[id];
    const int field=ctr_field_image(id,d);
    const int keep=field && !offset && size==d->ram_size && !f->tried && !f->bytes;
    if (!d || d->ram_size < 32768u || f->tried || f->bytes) {
        /* Keep translated images, injected data, small files and the four
         * warm battle images on the existing byte provider. */
        const void *src = bw_ovl_file_bytes(id, offset, size);
        if (!src) return 0;
        memcpy(dst, src, size);
        if (field && f->ctr_hold==CTR_HOLD_FIELD && size) {
            ++ctr_brook_hits;
            ctr_brook_bytes+=size;
        } else if (keep && f->size==size) {
            /* 20 and 230 already have an owned source buffer. */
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
