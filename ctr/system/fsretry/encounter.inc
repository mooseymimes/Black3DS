/* Warm the archive used by ov094's BTLV_INPUT_LoadCommonGraphics while
 * the encounter transition is playing. The existing stream pool owns
 * the descriptor between calls. If it gets reclaimed, yield to demand
 * I/O rather than opening it again. All state lives on the game thread. */
enum { CTR_STREAM_OPEN=1, CTR_STREAM_HEADER, CTR_STREAM_DATA };

void ctr_prefetch_overlay(u32 id)
{
    if (id==21) ctr_idle_archives(14);
    else if (id==93 || id==73 || (id>=75 && id<=81)) ctr_idle_archives(4);
    if (id==21) ctr_field_reads.active=1;
    if (id==93 || id==73 || (id>=75 && id<=81)) ctr_field_reads.active=0;
    if (id == 73 || (id >= 75 && id <= 81)) {
        if (!ctr_stream.status) {
            memset(&ctr_stream, 0, sizeof ctr_stream);
            ctr_stream.phase = CTR_STREAM_OPEN;
            ctr_stream.status = "encounter no slack";
        }
    } else if (id == 93) {
        /* Don't introduce any reads into the battle itself. */
#ifdef __3DS__
        if (ctr_stream.status)
            ctr_event(ctr_stream.status, ctr_stream.steps, ctr_stream.reads);
#endif
        ctr_stream.phase = 0;
        ctr_stream.status = NULL;
    } else if (id == 92 || id == 21) {
#ifdef __3DS__
        if (ctr_stream.count)
            ctr_event("encounter pages", ctr_stream.count, ctr_stream.hits);
#endif
        memset(&ctr_stream, 0, sizeof ctr_stream);
    }
}

/* Resolve graphics, gauge palettes and buttons through the file's own
 * NARC directory. Only the original layout with all directory metadata
 * in one page qualifies. Invalid hints never change the normal reader. */
static int ctr_encounter_plan(const u8 *p)
{
    static const u8 members[3][2] = {{0x5b,0x5c}, {0xa2,0xa4}, {0x71,0x79}};
    if (memcmp(p, "NARC", 4) || bw_rd32(p+8) != ctr_stream.size ||
        bw_rd16(p+12) != 16 || memcmp(p+16, "BTAF", 4)) return 0;
    u32 fat = bw_rd32(p+20);
    if (bw_rd16(p+24) <= 0xa4 || fat < 12+8*0xa5 || fat > CTR_PAGE_SIZE-32 ||
        memcmp(p+16+fat, "BTNF", 4)) return 0;
    u32 names = bw_rd32(p+20+fat);
    if (names < 8 || names > CTR_PAGE_SIZE-24-fat ||
        memcmp(p+16+fat+names, "GMIF", 4)) return 0;
    u32 base = 24 + fat + names, total = 0;
    for (unsigned i=0; i<3; ++i) {
        u32 a = bw_rd32(p+28+members[i][0]*8);
        u32 b = bw_rd32(p+32+members[i][1]*8);
        if (a >= b || b > ctr_stream.size-base) return 0;
        u32 start = (base+a) & ~511u;
        u32 pages = (base+b-start-1) / CTR_PAGE_SIZE + 1;
        if (pages > CTR_STREAM_PAGES-total ||
            pages > (ctr_stream.size-start) / CTR_PAGE_SIZE) return 0;
        ctr_stream.spans[i] = (CtrArchiveSpan){start, base+b, total};
        total += pages;
    }
    return 1;
}

static void ctr_encounter_step(void)
{
    const int phase = ctr_stream.phase;
    ctr_stream.phase = 0; /* A failed hint ends this attempt. */
    ++ctr_stream.steps;
    u32 size = 0;
    if (phase == CTR_STREAM_OPEN) {
        ctr_stream.status = "encounter cache off";
        const char *root = bw_data_root();
        if (!root || strlen(root)+sizeof("/a/0/1/1") > sizeof ctr_stream.path) return;
        strcpy(ctr_stream.path, root);
        strcat(ctr_stream.path, "/a/0/1/1");
        if (!kept_may(ctr_stream.path)) return;
    }
    FILE *fp = open_take(ctr_stream.path, &size);
    if (!fp) {
        ctr_stream.status = "encounter evicted";
        if (phase != CTR_STREAM_OPEN) return;
        /* Never displace an active handle or open a second copy. */
        ctr_stream.status = "encounter busy";
        unsigned available = 0;
        for (unsigned i=0; i<OPEN_MAX_IDLE; ++i) {
            if (g_open[i].fp && !strcmp(g_open[i].path, ctr_stream.path)) return;
            /* The field table normally has four idle entries. As for a
             * regular open, open_add can recycle the least recent one. */
            if (i<16 && (!g_open[i].fp || !g_open[i].busy)) ++available;
        }
        ctr_stream.status = "encounter handles full";
        if (!available) return;
        ctr_stream.status = "encounter open failed";
        fp = fopen(ctr_stream.path, "rb");
        if (!fp) return;
        long end = fseek(fp, 0, SEEK_END) ? -1 : ftell(fp);
        if (end <= (long)KEEP_MAX_FILE || end > 0x7fffffffL) {
            fclose(fp);
            return;
        }
        size = (u32)end;
        open_add(ctr_stream.path, fp, size);
    }
    ctr_stream.status = "encounter bad archive";
    if (phase == CTR_STREAM_OPEN) {
        ctr_stream.size = size;
        if (size > KEEP_MAX_FILE) ctr_stream.phase = CTR_STREAM_HEADER;
    } else if (size == ctr_stream.size) {
        BwFsSlot temp = {.fp=fp};
        if (phase == CTR_STREAM_HEADER) {
            int n = ctr_read_page(&temp, 0, NULL, CTR_PAGE_SIZE);
            ctr_stream.reads += temp.at_ok;
            if (n && ctr_encounter_plan(ctr_page_data[n-1]))
                ctr_stream.phase = CTR_STREAM_DATA;
        } else {
            const CtrArchiveSpan *s = &ctr_stream.spans[ctr_stream.span];
            u32 pos = s->start + (ctr_stream.count - s->first)*CTR_PAGE_SIZE;
            int n = ctr_read_page(&temp, pos, NULL, CTR_PAGE_SIZE);
            ctr_stream.reads += temp.at_ok;
            ctr_stream.status = "encounter read failed";
            if (n) {
                ctr_stream.slots[ctr_stream.count++] = (u8)(n-1);
                if (pos + CTR_PAGE_SIZE >= s->end) ++ctr_stream.span;
                if (ctr_stream.span < 3) ctr_stream.phase = CTR_STREAM_DATA;
                else ctr_stream.status = "encounter staged";
            }
        }
    }
    if (ctr_stream.phase) ctr_stream.status = "encounter partial";
    open_give(fp);
}

/* Called before the existing frame wait only with >=4 ms available.
 * Each opportunity opens one stream or requests at most one 4 KiB page. */
void ctr_prefetch_idle(void)
{
    if (!ctr_stream.phase) return;
    int saved = errno;
    ctr_encounter_step();
    errno = saved;
}
