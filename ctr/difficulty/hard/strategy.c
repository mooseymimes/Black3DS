/* Mixed strategy + per-battle player model for trainer singles and doubles; see strategy.h */
#include "strategy.h"

#define NEVER (-1000)

/* debug: the last mixed choices (read in-emulator by symbol) */
AiMixInfo g_ai_mix;
AiMixDbl g_ai_mixd;

static u32 mix_rng(u32 *s)
{
    *s = *s * 1103515245u + 24691u;
    return *s >> 16;
}

static void inc(u8 *c)
{
    if (*c < 255) (*c)++;
}

static int clamp(int x, int lo, int hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

static int has_type(const AiMon *m, u8 t)
{
    return m->types[0] == t || m->types[1] == t;
}

static int up(const AiMon *m)
{
    return m->present && m->hp;
}

static int is_move(u16 m, const u16 *list, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (list[i] == m) return 1;
    return 0;
}

#define IN(m, arr) is_move((m), (arr), (int)(sizeof(arr) / sizeof((arr)[0])))

/* only useful if the foe attacks this turn */
static const u16 s_reactive[] = {MOVE_COUNTER, MOVE_MIRROR_COAT, MOVE_METAL_BURST, MOVE_BIDE, MOVE_SUCKER_PUNCH};
/* defensive moves that do nothing if the foe does not attack */
static const u16 s_wasted[] = {MOVE_PROTECT, MOVE_DETECT, MOVE_ENDURE, MOVE_DESTINY_BOND, MOVE_QUICK_GUARD,
                               MOVE_WIDE_GUARD};
static const u16 s_phaze[] = {MOVE_ROAR, MOVE_WHIRLWIND, MOVE_DRAGON_TAIL, MOVE_CIRCLE_THROW};

/* same set decide.c scores as damaging */
int ai_is_damaging(u16 mv)
{
    if (!mv) return 0;
    return ai_move(mv)->power || mv == MOVE_SEISMIC_TOSS || mv == MOVE_NIGHT_SHADE || mv == MOVE_SUPER_FANG ||
           mv == MOVE_ENDEAVOR || mv == MOVE_DRAGON_RAGE || mv == MOVE_SONICBOOM;
}

/* expected damage (average roll x hit chance) as % of the defender's current hp, capped at 100 */
static int hit_pct(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *side, u16 mv)
{
    u16 lo, hi;
    int pct;
    if (!def->hp) return 0;
    ai_damage_range(v, atk, def, side, mv, 0, &lo, &hi);
    pct = (lo + hi) / 2 * ai_acc_pct(v, atk, def, mv) / 100 * 100 / def->hp;
    return pct > 100 ? 100 : pct;
}

/* f's strongest attack against us (max roll); *ko = it knocks us out */
static u16 foe_best(const AiView *v, const AiMon *f, int *ko)
{
    int i, best = 0;
    u16 bm = 0;
    for (i = 0; i < 4; i++) {
        u16 lo, hi;
        if (!f->moves[i] || !f->pp[i] || !ai_is_damaging(f->moves[i])) continue;
        ai_damage_range(v, f, &v->self, &v->self_side, f->moves[i], 0, &lo, &hi);
        if (hi > best) { best = hi; bm = f->moves[i]; }
    }
    if (ko) *ko = best >= v->self.hp;
    return bm;
}

/* atk has a big (>= 50%) or super-effective hit on the foe def */
static int threatens(const AiView *v, const AiMon *atk, const AiMon *def)
{
    int i;
    for (i = 0; i < 4; i++) {
        u16 mv = atk->moves[i];
        if (!mv || !atk->pp[i] || !ai_is_damaging(mv)) continue;
        if (hit_pct(v, atk, def, &v->foe_side, mv) >= 50) return 1;
        if (ai_move(mv)->power >= 50 && !ai_is_immune(v, atk, def, mv) &&
            ai_type_mult16(ai_move_type(v, atk, mv), def) >= 32)
            return 1;
    }
    return 0;
}

int ai_threatened(const AiView *v)
{
    return threatens(v, &v->self, &v->foe);
}

/* doubles: the foe f is threatened by us or by our partner */
static int threatened_by_us(const AiView *v, const AiMon *f)
{
    return threatens(v, &v->self, f) || (up(&v->ally) && threatens(v, &v->ally, f));
}

/* s keeps f from switching out */
static int traps(const AiMon *s, const AiMon *f)
{
    if (s->ability == ABILITY_SHADOW_TAG && f->ability != ABILITY_SHADOW_TAG) return 1;
    if (s->ability == ABILITY_ARENA_TRAP && !has_type(f, TYPE_FLYING) && f->ability != ABILITY_LEVITATE) return 1;
    if (s->ability == ABILITY_MAGNET_PULL && has_type(f, TYPE_STEEL)) return 1;
    return 0;
}

int ai_foe_can_switch(const AiView *v)
{
    const AiMon *f = &v->foe;
    if (v->foe_remaining < 2) return 0;
    if (f->item == ITEM_SHED_SHELL) return 1;
    if (f->vflags & (V_TRAPPED | V_CHARGING)) return 0;
    if (traps(&v->self, f) || (up(&v->ally) && traps(&v->ally, f))) return 0;
    return 1;
}

/* prior counts as AI_PRIOR_WEIGHT observations */
static int blend(int prior, int hits, int n)
{
    return (prior * AI_PRIOR_WEIGHT + 100 * hits) / (AI_PRIOR_WEIGHT + n);
}

void ai_foe_model(const AiView *v, const AiHabits *h, int threatened, int *p_switch, int *p_status)
{
    const AiMon *f = &v->foe;
    int p = 0, q = 0, i, statusers = 0;
    if (ai_foe_can_switch(v)) {
        int n = h ? (threatened ? h->threat_n : h->calm_n) : 0;
        int k = h ? (threatened ? h->threat_sw : h->calm_sw) : 0;
        int ko = 0;
        p = threatened ? clamp(blend(AI_SW_PRIOR_THREAT, k, n), 5, 60) : clamp(blend(AI_SW_PRIOR_CALM, k, n), 2, 30);
        foe_best(v, f, &ko);
        if (ko && ai_effective_speed(v, f, &v->foe_side) > ai_effective_speed(v, &v->self, &v->self_side) &&
            !v->trick_room)
            p /= 2;   /* a foe that knocks us out first rarely leaves */
    }
    for (i = 0; i < 4; i++)
        if (f->moves[i] && f->pp[i] && !ai_is_damaging(f->moves[i])) statusers++;
    if (statusers) {
        int n = h ? h->act_n : 0;
        q = blend(5 + 5 * statusers, h ? h->status_n : 0, n);
        /* a player who repeats moves will probably repeat the last one */
        if (n >= 2 && f->last_move && !(f->vflags & V_FIRST_TURN)) {
            int r = blend(25, h->repeat_n, n);
            q = (r * (ai_is_damaging(f->last_move) ? 0 : 100) + (100 - r) * q) / 100;
        }
        q = clamp(q, 0, 60);
    }
    if (p + q > 90) q = 90 - p;
    *p_switch = p;
    *p_status = q;
}

/* the seen mon the player would bring in against our expected move, -1 if we can't tell */
static int predict_switch_in(const AiView *v, const AiHabits *h, u16 expected)
{
    int i, best = -1, best_pct = 1000, alive = 0;
    if (!h || !expected) return -1;
    for (i = 0; i < h->seen_n; i++) {
        const AiMon *c = &h->seen[i];
        int pct;
        if (c->poke_id == v->foe.poke_id || !c->hp) continue;
        if (up(&v->foe2) && c->poke_id == v->foe2.poke_id) continue;   /* already out next to it */
        alive++;
        pct = hit_pct(v, &v->self, c, &v->foe_side, expected);
        if (pct < best_pct) { best_pct = pct; best = i; }
    }
    /* nothing seen resists it, but an unseen mon might */
    if (best >= 0 && best_pct >= 50 && v->foe_remaining - 1 > alive) return -1;
    return best;
}

/* value of move mv (stay = its score if the foe stays and attacks) if the foe switches out (*cs)
 * or stays without attacking (*cn); share = foes on the field, so one foe holding back is 1/share
 * of an undisturbed turn */
static void columns(const AiView *v, const AiHabits *h, u16 mv, int stay, int pred, int share, int *cs, int *cn)
{
    const AiMon *s = &v->self;
    const AiMoveData *md;
    *cs = *cn = stay;
    if (stay <= NEVER / 2 || !mv) return;
    md = ai_move(mv);
    if (IN(mv, s_reactive)) {
        *cs = *cn = stay < 0 ? stay : 0;
        return;
    }
    if (ai_is_damaging(mv)) {
        int pct = -1;
        if (mv == MOVE_PURSUIT)   /* doubled against a mon that is switching out */
            pct = clamp(2 * hit_pct(v, s, &v->foe, &v->foe_side, mv), 0, 100);
        else if (pred >= 0)
            pct = hit_pct(v, s, &h->seen[pred], &v->foe_side, mv);
        *cs = pct < 0 ? stay / 2 : pct >= 100 ? 140 : pct;
        if (mv == MOVE_FOCUS_PUNCH) *cn = stay + 40 / share;   /* not hit, so it works */
        return;
    }
    if (IN(mv, s_wasted)) {
        *cs = *cn = stay > 0 ? stay - (stay - stay / 3) / share : stay;
        return;
    }
    /* self, own side, whole field or the foe's side: an undisturbed turn helps */
    if (md->target == 1 || md->target == 7 || md->target == 10 || md->target == 11 || md->target == 12) {
        if (mv == MOVE_HAZE) {   /* the boosts leave with the foe anyway */
            if (stay > 0) *cs = stay - stay / share;
            return;
        }
        if (stay > 0) {   /* a pointless move (decide.c's catch-all 3) gains next to nothing */
            *cs = stay + (stay < AI_FREE_TURN ? stay : AI_FREE_TURN) / share;
            *cn = stay + (stay < AI_FREE_TURN / 2 ? stay : AI_FREE_TURN / 2) / share;
        }
        return;
    }
    /* aimed at the foe: lands on whatever comes in, which may be immune */
    if (stay <= 0) return;
    if (mv == MOVE_ENCORE) *cs = 0;   /* fails on a fresh switch-in */
    else if (IN(mv, s_phaze)) *cs = stay / 2;
    else *cs = stay * 3 / 4;
    if (mv == MOVE_TAUNT) *cn = stay + 10;
}

/* Rank n options by expected value over the replies and pick one. col[c][i] = option i's value
 * under reply c, prob[c] that reply's chance (%); the rest of the time every foe attacks (stay).
 * Options within a margin of the best that no other option matches or beats against every
 * possible reply are picked at random in proportion to how close they are. */
static int mix_pick(int n, const s16 *stay, int ncol, const int *prob, const s16 *const *col, s16 *ev, u32 *seed,
                    u8 *gated)
{
    int i, j, c, top = -1, total = 0, react = 0, margin, w[AI_MIX_MAX];
    for (c = 0; c < ncol; c++) react += prob[c];
    *gated = 1;
    for (i = 0; i < n; i++) {
        int e;
        if (stay[i] <= NEVER / 2) {
            ev[i] = stay[i];
            continue;
        }
        e = (100 - react) * stay[i];
        for (c = 0; c < ncol; c++) e += prob[c] * col[c][i];
        ev[i] = (s16)(e / 100);
        if (top < 0 || ev[i] > ev[top]) top = i;
    }
    if (top < 0) return -1;
    /* how close counts as a close call: nothing to mix if the foes can hardly react, and less
     * when every option is weak */
    margin = AI_MIX_MARGIN * (react < AI_MIX_FULL_REACT ? react : AI_MIX_FULL_REACT) / AI_MIX_FULL_REACT;
    if (margin > ev[top] / 4) margin = ev[top] / 4 > 3 ? ev[top] / 4 : 3;
    if (margin < 1) return top;
    /* an option that another matches or beats against every possible reply never helps the
     * mix: only options that are each best against some reply are mixed (with a single
     * possible reply that leaves only the top one) */
    for (i = 0; i < n; i++) {
        w[i] = stay[i] <= NEVER / 2 ? 0 : ev[i] - (ev[top] - margin);
        if (w[i] < 0) w[i] = 0;
        for (j = 0; j < n && w[i] && i != top; j++) {
            int ge = 1, gt;
            if (j == i || stay[j] <= NEVER / 2 || stay[j] < stay[i]) continue;
            gt = stay[j] > stay[i];
            for (c = 0; c < ncol; c++) {
                if (!prob[c]) continue;
                if (col[c][j] < col[c][i]) ge = 0;
                if (col[c][j] > col[c][i]) gt = 1;
            }
            if (ge && (gt || j < i)) w[i] = 0;
        }
        total += w[i];
    }
    if (w[top] * 100 >= AI_MIX_GATE_PCT * total) return top;
    *gated = 0;
    {
        int r = (int)(mix_rng(seed) % (u32)total);
        for (i = 0; i < n; i++) {
            if (r < w[i]) return i;
            r -= w[i];
        }
    }
    return top;
}

#define SW AI_ROW_SWITCH

int ai_bait_rate(const AiHabits *h)
{
    return h ? clamp(blend(0, h->bait_hit, h->bait_n), 0, AI_BAIT_CAP) : 0;
}

/* switching out, on the move scale: a switch-in with matchup score X is worth X - AI_SW_COST, the
 * old fixed rule's margin (switch when the best switch score beats our best move by 25). Foe
 * attacks: the switch score already has it hit the switch-in with its best move against it. Foe
 * switches too: the switch-in meets the expected foe switch-in instead (unknown: half, as for
 * moves). Foe stays passive: unchanged, the hit it no longer takes coming in pays for the free
 * turn the foe gets (attacks are unchanged there too). */
static void switch_row(const AiView *v, const AiHabits *h, const AiSwitchOpt *sw, int pred, int *ca, int *cs,
                       int *cn)
{
    int a = sw->score - AI_SW_COST;
    *ca = *cn = a;
    *cs = pred >= 0 ? ai_switch_score(v, &v->party[sw->slot], &h->seen[pred], 0, 0) - AI_SW_COST : a / 2;
}

int ai_mix_choose(const AiView *v, const AiHabits *h, const s16 stay[4], u32 *seed, AiMixInfo *info)
{
    return ai_mix_choose_sw(v, h, stay, 0, seed, info);
}

int ai_mix_choose_sw(const AiView *v, const AiHabits *h, const s16 stay[4], const AiSwitchOpt *sw, u32 *seed,
                     AiMixInfo *info)
{
    AiMixInfo tmp;
    int i, p, q, b = 0, exp_slot = -1, pred = -1, prob[3], pick, a, d, n;
    s16 st[5], cs[5], cn[5], cb[5], ev[5];
    const s16 *col[3];
    if (!info) info = &tmp;
    if (sw && sw->slot < 0) sw = 0;
    info->threatened = (u8)ai_threatened(v);
    ai_foe_model(v, h, info->threatened, &p, &q);
    /* part of its attacks: aimed at our expected switch-in (only when that is a different move) */
    if (sw && sw->bait) b = (100 - p - q) * ai_bait_rate(h) / 100;
    info->p_switch = (u8)p;
    info->p_status = (u8)q;
    info->p_bait = (u8)b;
    info->sw_slot = sw ? sw->slot : -1;
    info->ev[SW] = info->col_switch[SW] = info->col_status[SW] = NEVER;
    /* the attack the player expects from us: the damaging move decide.c likes most */
    for (i = 0; i < 4; i++)
        if (stay[i] > NEVER / 2 && ai_is_damaging(v->self.moves[i]) && (exp_slot < 0 || stay[i] > stay[exp_slot]))
            exp_slot = i;
    if (p && exp_slot >= 0) pred = predict_switch_in(v, h, v->self.moves[exp_slot]);
    info->predicted = (s8)pred;
    for (i = 0; i < 4; i++) {
        columns(v, h, v->self.moves[i], stay[i], pred, 1, &d, &n);
        info->col_switch[i] = (s16)d;
        info->col_status[i] = (s16)n;
    }
    prob[0] = p;
    prob[1] = q;
    if (!sw) {
        col[0] = info->col_switch;
        col[1] = info->col_status;
        return mix_pick(4, stay, 2, prob, col, info->ev, seed, &info->gated);
    }
    /* the switch row goes first: mix_pick keeps the earlier of two equal options, and the old
     * rule switched on a tie. A third column: the foe attacks the switch-in, so each move is
     * worth its score at that attack's threat (the switch row: unchanged) */
    switch_row(v, h, sw, pred, &a, &d, &n);
    st[0] = cb[0] = (s16)a;
    cs[0] = (s16)d;
    cn[0] = (s16)n;
    for (i = 0; i < 4; i++) {
        st[i + 1] = stay[i];
        cs[i + 1] = info->col_switch[i];
        cn[i + 1] = info->col_status[i];
        cb[i + 1] = stay[i] <= NEVER / 2 ? stay[i] : (s16)(stay[i] + sw->relief[i]);
    }
    prob[2] = b;
    col[0] = cs;
    col[1] = cn;
    col[2] = cb;
    pick = mix_pick(5, st, 3, prob, col, ev, seed, &info->gated);
    for (i = 0; i < 4; i++) info->ev[i] = ev[i + 1];
    info->ev[SW] = ev[0];
    info->col_switch[SW] = cs[0];
    info->col_status[SW] = cn[0];
    return pick < 0 ? -1 : pick == 0 ? SW : pick - 1;
}

/* ----------------------------------------------------------------- doubles --- */
static AiView s_fv;   /* the view from one foe's side */

/* alive mons behind foe f: the adapter's per-foe count with two foes out, else the whole
 * remaining party but the one on the field */
static int bench_of(const AiView *v, const AiMon *f)
{
    if (up(&v->foe) && up(&v->foe2)) return f == &v->foe2 ? v->foe2_bench : v->foe_bench;
    return v->foe_remaining > 0 ? v->foe_remaining - 1 : 0;
}

/* foe k (0 = foe, 1 = foe2) as `foe`, the other as `foe2`, its own bench as foe_remaining - 1,
 * so the singles foe model and switch-in prediction apply to it unchanged */
static const AiView *from_foe(const AiView *v, int k)
{
    s_fv = *v;
    if (k) {
        s_fv.foe = v->foe2;
        s_fv.foe_pos = v->foe2_pos;
        s_fv.foe2 = v->foe;
        s_fv.foe2_pos = v->foe_pos;
    }
    s_fv.foe_remaining = (u8)(bench_of(v, k ? &v->foe2 : &v->foe) + 1);
    return &s_fv;
}

int ai_mix_choose_dbl(const AiView *v, const AiHabits *h, const AiMixCand *c, int n, u32 *seed, AiMixDbl *info)
{
    int i, k, nf, prob[4];
    const s16 *col[4];
    if (n > AI_MIX_MAX) n = AI_MIX_MAX;
    nf = up(&v->foe) + up(&v->foe2);
    info->n = (u8)n;
    for (i = 0; i < n; i++) {
        info->stay[i] = c[i].stay;
        info->slot[i] = c[i].slot;
        info->aim[i] = c[i].aim;
    }
    for (k = 0; k < 2; k++) {
        const AiView *w;
        int p = 0, q = 0, pred = -1, exp = -1;
        for (i = 0; i < n; i++) info->col[2 * k][i] = info->col[2 * k + 1][i] = c[i].stay;
        info->thr[k] = 0;
        info->pred[k] = -1;
        if (!up(k ? &v->foe2 : &v->foe)) {
            prob[2 * k] = prob[2 * k + 1] = 0;
            info->p[k] = info->q[k] = 0;
            continue;
        }
        w = from_foe(v, k);
        info->thr[k] = (u8)threatened_by_us(w, &w->foe);
        ai_foe_model(w, h, info->thr[k], &p, &q);
        /* the attack the player expects at it: our best-liked damaging option that hits it */
        for (i = 0; i < n; i++)
            if (c[i].stay > NEVER / 2 && (c[i].aim == k || c[i].aim == AIM_FOES) &&
                ai_is_damaging(v->self.moves[c[i].slot]) && (exp < 0 || c[i].stay > c[exp].stay))
                exp = i;
        if (p && exp >= 0) pred = predict_switch_in(w, h, v->self.moves[c[exp].slot]);
        info->pred[k] = (s8)pred;
        for (i = 0; i < n; i++) {
            u16 mv = v->self.moves[c[i].slot];
            int cs, cn, keep;
            if (c[i].stay <= NEVER / 2) continue;
            if (c[i].aim == k) {
                columns(w, h, mv, c[i].stay, pred, nf, &cs, &cn);
                keep = 0;
            } else if (c[i].aim == AIM_FOES) {   /* only its share of a spread move changes */
                columns(w, h, mv, c[i].part[k], pred, nf, &cs, &cn);
                keep = c[i].stay - c[i].part[k];
            } else if (c[i].aim == AIM_NONE) {
                columns(w, h, mv, c[i].stay - c[i].fixed, -1, nf, &cs, &cn);
                keep = c[i].fixed;
            } else {
                continue;   /* aimed at the other foe: whatever this one does */
            }
            info->col[2 * k][i] = (s16)(keep + cs);
            info->col[2 * k + 1][i] = (s16)(keep + cn);
        }
        prob[2 * k] = p;
        prob[2 * k + 1] = q;
        info->p[k] = (u8)p;
        info->q[k] = (u8)q;
    }
    for (k = 0; k < 4; k++) col[k] = info->col[k];
    info->pick = (s8)mix_pick(n, info->stay, 4, prob, col, info->ev, seed, &info->gated);
    return info->pick;
}

/* ------------------------------------------------------------------ habits --- */
void ai_habits_reset(AiHabits *h)
{
    u32 k;
    u8 *raw = (u8 *)h;
    for (k = 0; k < sizeof(AiHabits); k++) raw[k] = 0;
}

static int seen_index(const AiHabits *h, u8 id)
{
    int i;
    for (i = 0; i < h->seen_n; i++)
        if (h->seen[i].poke_id == id) return i;
    return -1;
}

static void remember(AiHabits *h, const AiMon *f)
{
    int i = seen_index(h, f->poke_id);
    if (i < 0) {
        if (h->seen_n >= AI_MAX_PARTY) return;
        i = h->seen_n++;
    }
    h->seen[i] = *f;
    h->seen[i].active = 0;   /* off the field later: the engine simulator must not be asked */
}

/* the foe now at snapshot index k (position >> 1), 0 if that position is empty */
static const AiMon *foe_at(const AiView *v, int k)
{
    if (v->foe.present && (v->foe_pos >> 1) == k) return &v->foe;
    if (v->foe2.present && (v->foe2_pos >> 1) == k) return &v->foe2;
    return 0;
}

void ai_habits_observe(AiHabits *h, const AiView *v)
{
    int k;
    u32 me = 1u << (v->self.poke_id & 31);
    /* a new battle without an overlay reload: the turn counter went back, or one of our mons
     * decides a second time in the same turn (a battle that ended on the turn the next starts on) */
    if (h->seen_n && (v->turn < h->turn || (v->turn == h->turn && (h->decided & me)))) ai_habits_reset(h);
    for (k = 0; k < 2; k++) {
        AiHabSnap *s = &h->snap[k];
        const AiMon *f = foe_at(v, k);
        int changed, fainted;
        /* each snapshot is consumed once, so a second call in the same turn (our partner deciding
         * after us, or a think-again call) counts nothing */
        if (!s->valid || v->turn == s->turn) continue;
        s->valid = 0;
        changed = !f || f->poke_id != s->foe_id;
        /* a position left empty, or a mon sent in from a bench that shrank, is a faint */
        fainted = !f || bench_of(v, f) < s->bench;
        if (fainted) {
            int i = seen_index(h, s->foe_id);
            if (changed && i >= 0) h->seen[i].hp = 0;
        } else if (!s->we_phazed) {
            /* it chose freely: count whether it left */
            if (s->threatened) {
                inc(&h->threat_n);
                if (changed) inc(&h->threat_sw);
            } else {
                inc(&h->calm_n);
                if (changed) inc(&h->calm_sw);
            }
        }
        /* same mon, able to act: its last move is what it chose */
        if (!changed && f->last_move && s->foe_status != ST_SLEEP && s->foe_status != ST_FREEZE) {
            inc(&h->act_n);
            if (!ai_is_damaging(f->last_move)) inc(&h->status_n);
            if (f->last_move == s->foe_last && !s->foe_locked) inc(&h->repeat_n);
            if (f->last_move == s->foe_best) inc(&h->greedy_n);
            /* we were weighing a switch: did it aim at the switch-in instead of at us? */
            if (s->foe_bait && !s->foe_locked) {
                inc(&h->bait_n);
                if (f->last_move == s->foe_bait) inc(&h->bait_hit);
            }
        }
    }
    if (v->turn != h->turn) h->decided = 0;
    h->turn = v->turn;
    if (v->foe.present) remember(h, &v->foe);
    if (v->foe2.present) remember(h, &v->foe2);
}

void ai_habits_note(AiHabits *h, const AiView *v, const AiDecision *d)
{
    int k, two = v->foe.present && v->foe2.present;
    u16 mv = d->kind == AI_ACT_MOVE ? v->self.moves[d->move_slot] : 0;
    if (v->turn != h->turn) h->decided = 0;
    h->turn = v->turn;
    h->decided |= 1u << (v->self.poke_id & 31);
    for (k = 0; k < 2; k++) {
        const AiMon *f = k ? &v->foe2 : &v->foe;
        u8 pos = k ? v->foe2_pos : v->foe_pos;
        AiHabSnap *s = &h->snap[pos >> 1];
        int thr, phazed;
        if (!f->present) continue;
        thr = threatened_by_us(v, f);
        phazed = mv && IN(mv, s_phaze) && (!two || d->target_pos == pos);
        if (s->valid && s->turn == v->turn && s->foe_id == f->poke_id) {
            /* our partner already noted it this turn: the player faces both of us */
            s->threatened |= (u8)thr;
            s->we_phazed |= (u8)phazed;
            continue;
        }
        s->valid = 1;
        s->turn = v->turn;
        s->foe_id = f->poke_id;
        s->foe_status = f->status;
        s->foe_locked = (f->vflags & (V_CHOICE_LOCKED | V_ENCORE)) != 0;
        s->foe_last = f->last_move;
        s->foe_best = foe_best(v, f, 0);
        s->foe_bait = d->sw_bait;   /* singles only (0 in doubles) */
        s->threatened = (u8)thr;
        s->we_phazed = (u8)phazed;
        s->bench = (u8)bench_of(v, f);
    }
}
