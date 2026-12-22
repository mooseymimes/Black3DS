/* The sound driver requests some SWAR wave banks in 0x1300-byte pieces,
 * then asks for the entire bank when the field resumes. Keep one bank and
 * combine only its consecutive reads. A separate, small set of exact
 * sound-effect requests cannot displace the field music. */
enum { BROOK_PIECE=0x1300, BROOK_BANK=224*1024, BROOK_SFX=64*1024, BROOK_SOUNDS=96 };
typedef struct {
    char path[96];
    u32 size, start, filled, length;
    u32 first, count, used, next;
    struct { u32 pos; u16 len, offset; } cue[BROOK_SOUNDS];
    u8 bank[BROOK_BANK], bytes[BROOK_SFX];
} BrookSound;
static BrookSound *brook_sound;
static unsigned brook_sound_hits, brook_sound_bytes, brook_sound_ahead;

void ctr_brook_sound_stats(unsigned *hits, unsigned *bytes, unsigned *ahead)
{
    *hits=brook_sound_hits;
    *bytes=brook_sound_bytes;
    *ahead=brook_sound_ahead;
    brook_sound_hits=brook_sound_bytes=brook_sound_ahead=0;
}

/* Only tracked, immutable host files qualify. Never inspect a VFS image,
 * a user save, a caller's memory file or a stale FILE pointer. */
static BrookSound *brook_audio_file(const BwFsSlot *s, u32 pos, u32 len)
{
    static int unavailable;
    if (!CTR_BROOK_ACTIVE || unavailable || len>BROOK_BANK) return NULL;
    const OpenFile *o=NULL;
    for (u32 i=0;i<OPEN_MAX_IDLE;++i)
        if (g_open[i].busy && g_open[i].fp==s->fp) { o=&g_open[i]; break; }
    if (!o || pos>o->end || len>o->end-pos) return NULL;
    const char *name=strrchr(o->path,'/');
    if (!name || strcmp(name+1,"wb_sound_data.sdat")) return NULL;
    BrookSound *c=brook_sound;
    if (strlen(o->path)>=sizeof c->path) return NULL;
    if (!c) {
        int saved=errno;
        c=malloc(sizeof *c);
        errno=saved;
        if (!c) { unavailable=1; return NULL; }
        c->size=0;
        brook_sound=c;
    }
    if (c->size!=o->end || strcmp(c->path,o->path)) {
        strcpy(c->path,o->path);
        c->size=o->end;
        c->start=c->filled=c->length=c->first=c->count=c->used=c->next=0;
    }
    return c;
}

static int brook_audio_read(BwFsSlot *s, u32 pos, u8 *dst, u32 len, u32 remaining,
                            BrookSound **keep)
{
    BrookSound *c=brook_audio_file(s,pos,len);
    if (!c || !dst) return 0;
    if (pos>=c->start && pos-c->start<=c->filled && len<=c->filled-(pos-c->start)) {
        memcpy(dst,c->bank+(pos-c->start),len);
    } else if (pos==c->start+c->filled && len==BROOK_PIECE &&
               c->length-c->filled>len && remaining>len) {
        /* Only extend at the current frontier of the validated bank.
         * A failed speculative read leaves the committed prefix intact.
         * Invalidate s->at so the ordinary reader seeks and retries. */
        u32 n=c->length-c->filled;
        if (n>remaining) n=remaining;
        if (n>10*BROOK_PIECE) n=10*BROOK_PIECE;
        int saved=errno;
        ++brook_sound_ahead;
        if (((!s->at_ok || s->at!=pos) && fseek(s->fp,(long)pos,SEEK_SET)) ||
            fread(c->bank+c->filled,1,n,s->fp)!=n) {
            clearerr(s->fp);
            s->at_ok=0;
            errno=saved;
            return 0;
        }
        s->at=pos+n;
        s->at_ok=1;
        memcpy(dst,c->bank+c->filled,len);
        c->filled+=n;
        return 1;
    } else {
        if (len>9216) {
            /* Some maps request a complete bank before the piecewise
             * reads. Don't evict a resident field bank for a battle. */
            if (!c->length || c->start==pos || ctr_field_reads.active) *keep=c;
            return 0;
        }
        u32 i=c->first,j=0;
        for (;j<c->count;++j) {
            if (pos>=c->cue[i].pos && len<=c->cue[i].len &&
                pos-c->cue[i].pos<=c->cue[i].len-len) break;
            if (++i==BROOK_SOUNDS) i=0;
        }
        if (j==c->count) { *keep=c; return 0; }
        u32 at=(c->cue[i].offset+(pos-c->cue[i].pos))%BROOK_SFX;
        u32 head=BROOK_SFX-at;
        if (head>len) head=len;
        memcpy(dst,c->bytes+at,head);
        if (head<len) memcpy(dst+head,c->bytes,len-head);
    }
    ++brook_sound_hits;
    brook_sound_bytes+=len;
    return 1;
}

static void brook_audio_keep(BrookSound *c, u32 pos, const u8 *src, u32 len, u32 remaining)
{
    if ((len==BROOK_PIECE || len>9216) && !memcmp(src,"SWAR",4) && bw_rd16(src+12)==16) {
        u32 size=bw_rd32(src+8);
        if ((size==len || (len==BROOK_PIECE && size>len)) &&
            size<=BROOK_BANK && size<=remaining && size<=c->size-pos) {
            c->start=pos;
            c->length=size;
            c->filled=len;
            memcpy(c->bank,src,len);
            return;
        }
    }
    if (len>9216) return;
    /* Reclaim only the oldest cues needed for this sound. A wrapped
     * cue remains a single exact SDAT interval for later subreads. */
    while (c->count==BROOK_SOUNDS || len>BROOK_SFX-c->used) {
        c->used-=c->cue[c->first].len;
        if (++c->first==BROOK_SOUNDS) c->first=0;
        --c->count;
    }
    u32 i=c->first+c->count++;
    if (i>=BROOK_SOUNDS) i-=BROOK_SOUNDS;
    c->cue[i].pos=pos;
    c->cue[i].offset=(u16)c->next;
    c->cue[i].len=(u16)len;
    u32 head=BROOK_SFX-c->next;
    if (head>len) head=len;
    memcpy(c->bytes+c->next,src,head);
    if (head<len) memcpy(c->bytes,src+head,len-head);
    c->next=(c->next+len)%BROOK_SFX;
    c->used+=len;
}
