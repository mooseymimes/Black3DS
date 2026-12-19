/* One foreground writer, before leaving the title menu. Eidos and this
 * code use the same three files. Never compact a gap or open a held card.
 * A commit marker makes publication replayable across a reset, including
 * the interval between the final rename and the durable receipt. */
#include "store.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __3DS__
#include <3ds.h>
#endif

extern int bw_save_write_atomic(const char *, const void *, unsigned);
extern void bw_plat_repair(const char *);
#define BOX "saves/trades/"
#define TOKEN BOX "receiver"
#define STAGE BOX "incoming.part"
#define COMMIT BOX "publish"
static const char *const files[] = {
    NULL, "saves/pokeblack.sav", "saves/slots/save2.sav", "saves/slots/save3.sav"
};
static const char *const locks[] = {NULL, BOX "1.lock", BOX "2.lock", BOX "3.lock"};
static const char *const held[] = {NULL, BOX "1.held", BOX "2.held", BOX "3.held"};

static int valid(int n) { return n>=1 && n<=CARD_COUNT; }

/* Missing is different from unreadable. Don't turn an I/O error into a
 * blank card. Eidos can repair an interrupted save from .eidos-old. */
static int exists(const char *path)
{
    struct stat st;
    if (!stat(path,&st)) return 1;
    return errno==ENOENT ? 0 : -1;
}

static int clear_file(const char *path)
{
    return exists(path)==0 || !remove(path);
}

static int empty(int n)
{
    if (!valid(n)) return 0;
    bw_plat_repair(files[n]);
    return exists(files[n])==0 && exists(held[n])==0 && exists(locks[n])==0;
}

static int read_exact(const char *path, void *buf, unsigned size)
{
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    int ok=fread(buf,1,size,f)==size && fgetc(f)==EOF && !ferror(f);
    return !fclose(f) && ok;
}

/* Fixed-width on disk. Include the slot and checksum the journal itself. */
typedef struct {
    uint64_t sender, receiver;
    uint32_t crc, slot, magic, check;
} Record;
_Static_assert(sizeof(Record)==32 && offsetof(Record,check)==28,"journal format");

static int load_id(const char *path, TradeId *id)
{
    Record r;
    if (!read_exact(path,&r,sizeof r) || r.magic!=0x31444342 || !r.sender ||
        !r.receiver || !valid(r.slot) || r.check!=trade_crc(&r,offsetof(Record,check)))
        return 0;
    *id=(TradeId){r.sender,r.receiver,r.crc};
    return r.slot;
}

static int same(const TradeId *a, const TradeId *b)
{
    return a->sender==b->sender && a->receiver==b->receiver && a->crc==b->crc;
}

static int write_id(const char *path, int n, const TradeId *id)
{
    Record r={id->sender,id->receiver,id->crc,n,0x31444342,0};
    r.check=trade_crc(&r,offsetof(Record,check));
    TradeId check;
    return exists(path)==0 && !bw_save_write_atomic(path,&r,sizeof r) &&
           load_id(path,&check)==n && same(id,&check);
}

#ifdef __3DS__
uint64_t card_nonce(void)
{
    uint64_t value=0;
    if (R_SUCCEEDED(psInit())) {
        if (R_FAILED(PS_GenerateRandomBytes(&value,sizeof value))) value=0;
        psExit();
    }
    /* Session disambiguation, including on emulators without PS. */
    return value ? value : ((svcGetSystemTick() ^ (osGetTime()<<23)) | 1);
}
#endif

uint64_t slot_trade_token(void)
{
    uint64_t token;
    if (exists(TOKEN)==0) {
        token=card_nonce();
        if (!token || bw_save_write_atomic(TOKEN,&token,sizeof token)) return 0;
    }
    return read_exact(TOKEN,&token,sizeof token) ? token : 0;
}

static void receipt(char path[80], const TradeId *id)
{
    snprintf(path,80,BOX "%08lx%08lx-%08lx.ack",(unsigned long)(id->sender>>32),
             (unsigned long)(uint32_t)id->sender,(unsigned long)id->crc);
}

int slot_trade_received(const TradeId *id)
{
    char path[80];
    receipt(path,id);
    if (exists(path)==0) return 0;
    TradeId check;
    return load_id(path,&check) && same(&check,id) ? 1 : -1;
}

Card card_read(int n, uint8_t *raw)
{
    Card c={.state=CARD_ERROR};
    if (!valid(n) || !raw || exists(COMMIT)!=0) return c;
    if (empty(n)) { c.state=CARD_FREE; return c; }
    int locked=exists(held[n]);
    if (locked<0 || (locked && (exists(files[n])!=0 || load_id(locks[n],&c.id)!=n)) ||
        (!locked && exists(locks[n])!=0)) return c;
    if (!read_exact(locked ? held[n] : files[n],raw,CARD_BYTES)) return c;
    c.crc=trade_crc(raw,CARD_BYTES);
    int good=slot_metadata(raw,CARD_BYTES,&c.meta)==SLOT_VALID;
    if (locked) c.state=good && c.id.crc==c.crc ? CARD_HELD : CARD_ERROR;
    else c.state=good ? CARD_READY : CARD_DAMAGED;
    return c;
}

/* A leftover recovery name must never resurrect a deleted or sent save.
 * Refuse to move it if an interrupted replacement is still ambiguous. */
static int clean_sidecars(int n)
{
    char path[64];
    snprintf(path,sizeof path,"%s.eidos-old",files[n]);
    if (exists(path)!=0) return 0;
    snprintf(path,sizeof path,"%s.tmp",files[n]);
    return exists(path)==0;
}

int card_erase(int n, const Card *shown, uint8_t *raw)
{
    Card now=card_read(n,raw);
    return (now.state==CARD_READY || now.state==CARD_DAMAGED) &&
           now.state==shown->state && now.crc==shown->crc &&
           clean_sidecars(n) && !remove(files[n]);
}

static int verified(const char *path, const TradeId *id)
{
    uint8_t *image=malloc(CARD_BYTES);
    int ok=image && read_exact(path,image,CARD_BYTES) &&
           trade_crc(image,CARD_BYTES)==id->crc &&
           slot_metadata(image,CARD_BYTES,NULL)==SLOT_VALID;
    free(image);
    return ok;
}

int slot_trade_lock(int n, const TradeId *id)
{
    if (!valid(n) || exists(COMMIT)!=0 || exists(held[n])!=0 ||
        !clean_sidecars(n) || !verified(files[n],id) || !write_id(locks[n],n,id))
        return 0;
    /* Until the rename the card is still ours. After it, only a receipt
     * from this destination can release the space. */
    return !rename(files[n],held[n]) && verified(held[n],id);
}

int slot_trade_finish(int n, const TradeId *id)
{
    TradeId check;
    return valid(n) && load_id(locks[n],&check)==n && same(&check,id) &&
           exists(files[n])==0 && verified(held[n],id) &&
           !remove(held[n]) && !remove(locks[n]);
}

int slot_trade_stage(int n, const TradeId *id, const uint8_t *raw)
{
    return exists(COMMIT)==0 && empty(n) && clean_sidecars(n) &&
           slot_trade_token()==id->receiver && slot_trade_received(id)==0 &&
           clear_file(STAGE) && !bw_save_write_atomic(STAGE,raw,CARD_BYTES) &&
           verified(STAGE,id);
}

static int complete_publish(void)
{
    TradeId id;
    int n=load_id(COMMIT,&id);
    if (!n || slot_trade_token()!=id.receiver || exists(locks[n])!=0 ||
        exists(held[n])!=0) return 0;
    if (exists(STAGE)!=0 && (!empty(n) || !verified(STAGE,&id) ||
                              rename(STAGE,files[n]))) return 0;
    if (!verified(files[n],&id)) return 0;
    char path[80];
    receipt(path,&id);
    if (slot_trade_received(&id)!=1 && !write_id(path,n,&id)) return 0;
    return !remove(COMMIT);
}

int slot_trade_publish(int n, const TradeId *id)
{
    return empty(n) && clean_sidecars(n) && slot_trade_token()==id->receiver &&
           slot_trade_received(id)==0 && verified(STAGE,id) &&
           write_id(COMMIT,n,id) && complete_publish();
}

int cards_recover(void)
{
    if ((mkdir("saves/slots",0777) && errno!=EEXIST) ||
        (mkdir("saves/trades",0777) && errno!=EEXIST)) return 0;
    if (exists(COMMIT)!=0 && !complete_publish()) return 0;
    if (!clear_file(STAGE)) return 0;
    for (int n=1;n<=CARD_COUNT;n++) {
        if (exists(held[n])==0) {
            /* Pre-rename interruption or cleanup after a durable ACK. */
            if (!clear_file(locks[n])) return 0;
            bw_plat_repair(files[n]);
        } else if (exists(files[n])!=0) return 0;
    }
    return 1;
}
