/* Called on the cooperative game thread between updates. Keep every
 * logical NitroFS window, including its position, alive across APT.
 * Only the read-only archive pool is eligible. Neither saves nor the
 * independent worker streams are in this pool. */
static u8 ctr_home_owner[SLOT_BLOCKS * SLOT_BLOCK];
_Static_assert(OPEN_MAX_IDLE < 256, "one-based archive owner must fit");

unsigned ctr_home_park(unsigned *idle, unsigned *other)
{
    FILE *closing[OPEN_MAX_IDLE];
    unsigned count = 0;
    *idle = *other = 0;
    bw_shared_lock();
    for (u32 i=0; i<OPEN_MAX_IDLE; ++i) {
        if (g_open[i].fp && !g_open[i].busy) ++*idle;
    }
    bw_shared_unlock();
    ctr_release_idle_archives();

    bw_shared_lock();
    for (u32 i=0; i<OPEN_MAX_IDLE; ++i) {
        OpenFile *o = &g_open[i];
        if (!o->fp || !o->path || !o->busy) continue;
        /* A temporary borrower may have no slot yet. Never take away
         * a stream unless every reference can be put back. */
        int found = 0;
        for (u32 j=0; j<g_nslots; ++j) {
            BwFsSlot *s = slot_at(j);
            if (s->used && s->fp == o->fp) ++found;
        }
        if (found != o->busy) continue;
        for (u32 j=0; j<g_nslots; ++j) {
            BwFsSlot *s = slot_at(j);
            if (s->used && s->fp == o->fp) {
                ctr_home_owner[j] = (u8)(i+1);
                s->fp = NULL;
                s->at_ok = 0;
            }
        }
        closing[count++] = o->fp;
        o->fp = NULL;
    }
    for (u32 j=0; j<g_nslots; ++j) {
        BwFsSlot *s = slot_at(j);
        if (s->used && s->fp) ++*other;
    }
    bw_shared_unlock();
    for (unsigned i=0; i<count; ++i) fclose(closing[i]);
    return count;
}

/* Called after APT has restored the app, before any game code runs.
 * A failed reopen stays parked. Retrying never disturbs a restored file. */
unsigned ctr_home_reopen(void)
{
    unsigned missing = 0;
    for (u32 i=0; i<OPEN_MAX_IDLE; ++i) {
        OpenFile *o = &g_open[i];
        if (o->fp || !o->busy || !o->path) continue;
        FILE *fp = fopen(o->path, "rb");
        if (!fp || fseek(fp, 0, SEEK_END) || ftell(fp) != (long)o->end) {
            if (fp) fclose(fp);
            ++missing;
            continue;
        }
        bw_shared_lock();
        o->fp = fp;
        for (u32 j=0; j<g_nslots; ++j) {
            if (ctr_home_owner[j] != i+1) continue;
            slot_at(j)->fp = fp;
            ctr_home_owner[j] = 0;
        }
        bw_shared_unlock();
    }
    return missing;
}
