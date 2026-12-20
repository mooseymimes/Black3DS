/* Observations live only for this battle. The index is the battle identity,
 * never a party position, so a reveal survives a switch or position swap. */
typedef struct {
    u16 moves[4], ability, item;
    u8 next;
} Revelation;
static Revelation revealed[24];

void ctr_ai_reveal(unsigned id, unsigned event, unsigned value)
{
    if (id >= 24 || !value) return;
    Revelation *r = &revealed[id];
    if (event == 1) r->ability = value;
    if (event == 2) r->item = value;
    if (event || value >= (unsigned)g_host_move_count) return;
    for (int i=0; i<4; ++i) if (r->moves[i] == value) return;
    r->moves[r->next++ & 3] = value;
}

typedef struct {
    u8 base[6], type[2];
    u16 first_form, forms, weight;
    u16 attacks[14];
} PublicSpecies;
#include "expectations.inc"

static void estimate_foe(AiMon *m, unsigned species, unsigned form, int disguise)
{
    if (!m->present) return;
    const unsigned count = sizeof public_species / sizeof *public_species;
    const Revelation unknown = {0};
    const Revelation *r = m->poke_id < 24 ? &revealed[m->poke_id] : &unknown;
    const PublicSpecies *s = &public_species[species < count ? species : 0];
    m->species = species;
    if (form && form < s->forms && s->first_form && s->first_form+form <= count)
        s = &public_species[s->first_form+form-1];
    if (disguise) {
        m->types[0] = s->type[0];
        m->types[1] = s->type[1];
        m->weight = s->weight;
    }
    /* Use a 48-step visible HP bar and neutral, untrained estimates. Setting
     * active to zero prevents even hypothetical scores calling the real
     * damage simulator with the opponent's private stats or equipment. */
    m->active = 0;
    unsigned bar = m->maxhp ? (48u*m->hp + m->maxhp/2)/m->maxhp : 0;
    if (m->hp && !bar) bar = 1;
    if (m->hp < m->maxhp && bar == 48) bar = 47;
    m->maxhp = s->base[0] == 1 ? 1 : (2*s->base[0]+16)*m->level/100+m->level+10;
    m->hp = (bar*m->maxhp+47)/48;
    for (int i=0; i<STAT_COUNT; ++i) m->stat[i] = (2*s->base[i+1]+16)*m->level/100+5;
    m->ability = r->ability == m->ability ? r->ability : 0;
    m->item = r->item == m->item ? r->item : 0;
    m->hidden_power = m->hidden_type = m->friendship = 0;
    m->vflags &= ~V_CHOICE_LOCKED;
    if (!(m->vflags & V_ENCORE)) m->locked_move = 0;
    if (m->ability != ABILITY_FLASH_FIRE) m->vflags &= ~V_FLASH_FIRE;
    if (m->ability != ABILITY_UNBURDEN || !r->item) m->vflags &= ~V_UNBURDEN;
    int n=0, last_seen=0;
    for (int i=0; i<4; ++i) {
        m->moves[i] = r->moves[i];
        m->pp[i] = r->moves[i] ? 5 : 0;
        if (r->moves[i]) ++n;
        if (r->moves[i] == m->last_move) last_seen=1;
    }
    if (!last_seen) m->last_move = 0;
    /* Priors are temporary. They never enter revealed[] or replace any
     * observed move, even if it is a status move. */
    unsigned band = (m->level>=10)+(m->level>=20)+(m->level>=35)+
                    (m->level>=50)+(m->level>=75)+(m->level>=100);
    for (int k=0; k<2 && n<4; ++k) {
        u16 guess = s->attacks[2*band+k];
        if (!guess) continue;
        int has_type=0;
        for (int i=0; i<n; ++i)
            if (ai_is_damaging(m->moves[i]) && ai_move(m->moves[i])->type == ai_move(guess)->type)
                has_type=1;
        if (!has_type) { m->moves[n]=guess; m->pp[n++]=5; }
    }
}

/* Persist just ten aggregate counts, separately for the Lab and each
 * adventure. Decay them at the next battle so recent play matters most. */
static const char *const profiles[] = {
    "ai-lab.dat", "ai-card1.dat", "ai-card2.dat", "ai-card3.dat"
};
static int profile = -1;
static u32 owner;
static u8 checksum(const u8 *b)
{
    u8 sum = 0x5b;
    for (int i=0; i<18; ++i) sum = sum*31u+b[i];
    return sum;
}

#define COUNTERS(H) &(H)->threat_n, &(H)->threat_sw, &(H)->calm_n, &(H)->calm_sw, \
    &(H)->act_n, &(H)->status_n, &(H)->repeat_n, &(H)->greedy_n, &(H)->bait_n, &(H)->bait_hit
static void load_profile(int slot, u32 trainer)
{
    if (profile >= 0 || slot < 0 || slot > 3) return;
    profile = slot;
    owner = trainer;
    FILE *f=fopen(profiles[slot],"rb");
    if (!f) return;
    u8 b[20];
    int valid=fread(b,1,sizeof b,f)==19 && !ferror(f);
    fclose(f);
    if (!valid || memcmp(b,"HAB1",4) || memcmp(b+4,&owner,4) || b[18]!=checksum(b)) return;
    u8 *fields[]={COUNTERS(&s_hab)};
    for (int i=0; i<10; ++i) *fields[i]=(3u*b[8+i]+1)/4;
}

void ctr_ai_finish(void)
{
    if (profile < 0) return;
    int slot=profile;
    profile=-1;
    if (s_hab.turn == 0 || !s_hab.seen_n) return;
    u8 b[19]={'H','A','B','1'};
    memcpy(b+4,&owner,4);
    u8 *fields[]={COUNTERS(&s_hab)};
    for (int i=0; i<10; ++i) b[8+i]=*fields[i];
    b[18]=checksum(b);
    FILE *f=fopen(profiles[slot],"wb");
    if (f) {
        int ok=fwrite(b,1,sizeof b,f)==sizeof b;
        if (fclose(f) || !ok) ctr_event("AI history write failed",slot,0);
    }
}
#undef COUNTERS
