/*
 * island.c - the status island policy and its spring. See island.h.
 */

#include "island.h"

#include <math.h>
#include <string.h>

/* The spring: about 0.3 s to settle, a cell or so of overshoot on a wide
 * island. Shutting is stiffer and does not overshoot. */
#define OPEN_OMEGA   22.0f
#define OPEN_ZETA    0.72f
#define SHUT_OMEGA   30.0f
#define SHUT_ZETA    1.0f
#define STEP_S       0.004f      /* integration step */
#define MAX_DT_S     0.1f        /* a stalled tick does not jump */
#define REST_CELLS   0.06f
#define REST_SPEED   1.5f

/* FNV-1a over a string, then a separator, onto @p h. */
static uint32_t fnv(uint32_t h, const char *s)
{
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (h ^ 0xFFu) * 16777619u;
}

/* Never 0: 0 marks a free dismissal slot. */
static uint32_t id_hash(const pstatus_record_t *r)
{
    return fnv(2166136261u, r->id) | 1u;
}

/* The state, kind and text: a change to any of them shows the island
 * again. The percent is no part of it. */
static uint32_t content_hash(const pstatus_record_t *r)
{
    uint32_t h = id_hash(r);
    h = (h ^ r->state) * 16777619u;
    h = (h ^ r->kind) * 16777619u;
    h = fnv(h, r->app);
    h = fnv(h, r->title);
    return fnv(h, r->msg);
}

void island_init(island_t *s)
{
    memset(s, 0, sizeof *s);
}

static int gone_find(const island_t *s, uint32_t id)
{
    for (int i = 0; i < ISLAND_GONE_N; i++)
        if (s->gone[i].id == id) return i;
    return -1;
}

void island_dismiss(island_t *s, const pstatus_record_t *r)
{
    const uint32_t id = id_hash(r);
    int i = gone_find(s, id);
    if (i < 0) {
        i = s->gone_next;
        s->gone_next = (uint8_t)((i + 1) % ISLAND_GONE_N);
    }
    s->gone[i].id = id;
    s->gone[i].key = content_hash(r);
    s->want = false;
}

static int slot_x(int slot, int w, int cols)
{
    if (slot == ISLAND_RIGHT) return cols - 1 - w;
    if (slot == ISLAND_LEFT) return 0;
    return (cols - w) / 2;
}

static bool covers(const island_in_t *in, int slot, int w)
{
    if (!in->cursor || in->cur_y != 0) return false;
    const int x = slot_x(slot, w, in->cols);
    return in->cur_x >= x && in->cur_x < x + w;
}

/* Aside less than ISLAND_ASIDE_MS: top centre is not a choice yet. */
static bool centre_held(const island_t *s, const island_in_t *in)
{
    return s->slot != ISLAND_CENTRE && in->now - s->slot_at < ISLAND_ASIDE_MS;
}

/* Hidden by the mode, a dismissal or the toast. */
static bool wanted(island_t *s, const island_in_t *in)
{
    const pstatus_record_t *r = in->top;
    if (!r || in->mode == ISLAND_OFF || in->toast) return false;
    if (in->mode == ISLAND_WORKING && r->state == PSTATUS_IDLE) return false;
    const int g = gone_find(s, id_hash(r));
    if (g >= 0) {
        if (content_hash(r) == s->gone[g].key) return false;
        s->gone[g].id = 0;
    }
    return true;
}

void island_key(island_t *s)
{
    s->unfolded = false;
}

/* News (a new record, or a new state, kind or text) unfolds the island.
 * It folds after ISLAND_WIDE_MS, or at a key press when it holds. */
static void fold_rule(island_t *s, const island_in_t *in)
{
    const uint32_t news = content_hash(in->top);
    if (news != s->news) {
        s->news = news;
        s->unfolded = true;
        s->fold_at = in->now + ISLAND_WIDE_MS;
    }
    if (s->unfolded && !in->hold && in->now >= s->fold_at)
        s->unfolded = false;
}

/* The target: shown or not, its slot and width. Unfolded it takes the
 * full line. A cursor on the top row keeps it compact, so it can step
 * aside. False: no free slot. */
static bool target(island_t *s, const island_in_t *in)
{
    fold_rule(s, in);
    const bool row0 = in->cursor && in->cur_y == 0;
    s->wide = s->unfolded && !row0;
    const int w = s->wide ? in->wide_w : in->compact_w;
    const int cap = s->wide ? in->cols - 2 : in->cols / 2;
    s->tw = w > cap ? cap : w;
    if (covers(in, s->slot, s->tw)) {
        int slot = centre_held(s, in) ? ISLAND_RIGHT : ISLAND_CENTRE;
        while (slot < ISLAND_SLOTS && (slot == s->slot || covers(in, slot, s->tw)))
            slot++;
        if (slot == ISLAND_SLOTS) return false;
        s->slot = (uint8_t)slot;
        s->slot_at = in->now;
    } else if (s->slot != ISLAND_CENTRE && !centre_held(s, in)
               && !covers(in, ISLAND_CENTRE, s->tw)) {
        s->slot = ISLAND_CENTRE;
        s->slot_at = in->now;
    }
    return true;
}

static void spring(float *x, float *v, float to, float omega, float zeta, float h)
{
    *v += (omega * omega * (to - *x) - 2.0f * zeta * omega * *v) * h;
    *x += *v * h;
}

static bool at_rest(float x, float v, float to)
{
    return fabsf(to - x) < REST_CELLS && fabsf(v) < REST_SPEED;
}

void island_step(island_t *s, const island_in_t *in)
{
    s->want = wanted(s, in) && target(s, in);
    const float tc = (float)slot_x(s->slot, s->tw, in->cols) + s->tw * 0.5f;
    float dt = s->last ? (float)(in->now - s->last) / 1000.0f : 0.0f;
    s->last = in->now;
    if (dt > MAX_DT_S) dt = MAX_DT_S;

    if (s->want && !s->show) {              /* seed a small pill */
        s->w = s->tw < ISLAND_SEED_W ? (float)s->tw : (float)ISLAND_SEED_W;
        s->c = tc;
        s->vw = s->vc = 0.0f;
        s->show = true;
        dt = 0.0f;
    }
    if (!s->show) {
        s->moving = s->content = false;
        return;
    }

    const float tw = s->want ? (float)s->tw : 0.0f;
    const float om = s->want ? OPEN_OMEGA : SHUT_OMEGA;
    const float ze = s->want ? OPEN_ZETA : SHUT_ZETA;
    for (; dt > 0.0f; dt -= STEP_S) {
        const float h = dt < STEP_S ? dt : STEP_S;
        spring(&s->w, &s->vw, tw, om, ze, h);
        spring(&s->c, &s->vc, tc, OPEN_OMEGA, OPEN_ZETA, h);
    }
    if (at_rest(s->w, s->vw, tw)) { s->w = tw; s->vw = 0.0f; }
    if (at_rest(s->c, s->vc, tc)) { s->c = tc; s->vc = 0.0f; }

    if (!s->want && s->w < 0.5f) {          /* shut */
        s->show = s->moving = s->content = false;
        return;
    }
    s->moving = s->w != tw || s->c != tc;
    s->content = s->want && s->w > (float)s->tw - 0.5f;
    s->w8 = (int)lroundf(s->w * 8.0f);
    s->x8 = (int)lroundf(s->c * 8.0f) - s->w8 / 2;
    /* With its text up it moves in whole cells. It never draws narrower
     * than the text, so no cell flickers in and out. */
    if (s->content) {
        if (s->w8 < s->tw * 8) s->w8 = s->tw * 8;
        s->x8 = (s->x8 + 4) & ~7;
    }
    if (s->x8 < 0) s->x8 = 0;
    if (s->x8 + s->w8 > in->cols * 8) s->x8 = in->cols * 8 - s->w8;
}

bool island_cells(const island_t *s, int *x, int *w)
{
    if (!s->show || !s->want) return false;
    *x = s->x8 / 8;
    *w = (s->x8 + s->w8 + 7) / 8 - *x;
    return true;
}

const char *island_slot_name(int slot)
{
    static const char *const NAME[] = { "centre", "right", "left" };
    return slot >= 0 && slot < ISLAND_SLOTS ? NAME[slot] : "?";
}
