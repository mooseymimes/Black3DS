/* Limits and touch math for the summary editor. No game calls, so the
 * host test can cover it directly. */
#ifndef CTR_SUMMARY_RULES_H
#define CTR_SUMMARY_RULES_H

enum { SUM_STATS=6, SUM_EV=0, SUM_IV=1, SUM_EV_MAX=255, SUM_EV_TOTAL=510,
       SUM_IV_MAX=31, SUM_NATURES=25, SUM_ABILITIES=4 };
enum { SUM_TRACK_X=118, SUM_TRACK_W=112 };

typedef struct SumEdit {
    /* HP, Attack, Defense, Sp. Atk, Sp. Def, Speed: screen order. */
    unsigned char value[2][SUM_STATS];
    unsigned char nature, ability, abilities;
    unsigned char hidden[SUM_ABILITIES];
    unsigned short id[SUM_ABILITIES];
} SumEdit;

static inline int sum_max(int mode) { return mode==SUM_IV ? SUM_IV_MAX : SUM_EV_MAX; }

static inline int sum_total(const SumEdit *e)
{
    int total=0;
    for (int i=0;i<SUM_STATS;++i) total+=e->value[SUM_EV][i];
    return total;
}

/* Returns 1 when the stored value changed. */
static inline int sum_set(SumEdit *e, int mode, int stat, int value)
{
    int old=e->value[mode][stat], max=sum_max(mode);
    if (mode==SUM_EV) {
        int room=SUM_EV_TOTAL-(sum_total(e)-old);
        if (room<0) room=0;
        if (max>room) max=room;
    }
    if (value>max) value=max;
    if (value<0) value=0;
    e->value[mode][stat]=(unsigned char)value;
    return value!=old;
}

static inline int sum_track_value(int mode, int x)
{
    int max=sum_max(mode), at=x-SUM_TRACK_X;
    if (at<=0) return 0;
    if (at>=SUM_TRACK_W) return max;
    return (at*max+SUM_TRACK_W/2)/SUM_TRACK_W;
}

static inline int sum_track_pos(int mode, int value)
{
    int max=sum_max(mode);
    return SUM_TRACK_X+(value*SUM_TRACK_W+max/2)/max;
}

static inline void sum_add_ability(SumEdit *e, unsigned id, int hidden)
{
    if (!id || e->abilities>=SUM_ABILITIES) return;
    for (int i=0;i<e->abilities;++i)
        if (e->id[i]==id) return;
    e->id[e->abilities]=(unsigned short)id;
    e->hidden[e->abilities++]=(unsigned char)hidden;
}

/* The current ability comes first only when the species does not list it,
 * so an unusual Pokemon can always be put back. */
static inline void sum_abilities(SumEdit *e, unsigned now, int hidden,
                                 unsigned first, unsigned second, unsigned third)
{
    e->abilities=e->ability=0;
    if (now!=first && now!=second && now!=third) sum_add_ability(e,now,hidden);
    sum_add_ability(e,first,0);
    sum_add_ability(e,second,0);
    sum_add_ability(e,third,1);
    for (int i=0;i<e->abilities;++i)
        if (e->id[i]==now) { e->ability=(unsigned char)i; e->hidden[i]=(unsigned char)hidden; }
}

static inline int sum_step(int value, int count, int direction)
{
    return count ? (value+count+direction)%count : 0;
}

static inline int sum_changed(const SumEdit *a, const SumEdit *b, int mode)
{
    for (int i=0;i<SUM_STATS;++i)
        if (a->value[mode][i]!=b->value[mode][i]) return 1;
    return 0;
}

static inline int sum_dirty(const SumEdit *a, const SumEdit *b)
{
    return a->nature!=b->nature || a->ability!=b->ability ||
           sum_changed(a,b,SUM_EV) || sum_changed(a,b,SUM_IV);
}
#endif
