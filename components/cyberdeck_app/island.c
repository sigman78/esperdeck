/*
 * island.c - the status island policy. See island.h.
 */

#include "island.h"

#include <string.h>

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
    s->show = false;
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

void island_step(island_t *s, const island_in_t *in)
{
    if (!wanted(s, in)) {
        s->show = false;
        return;
    }
    int target = in->full_w, cap = in->cols / 2;
    if (target > cap) target = cap;
    if (!s->show) {
        s->w = target;                  /* it appears whole */
    } else if (s->w != target) {
        int step = (target - s->w) / 3;
        if (step == 0) step = target > s->w ? 1 : -1;
        s->w += step;
    }

    if (covers(in, s->slot, s->w)) {
        int slot = centre_held(s, in) ? ISLAND_RIGHT : ISLAND_CENTRE;
        while (slot < ISLAND_SLOTS && (slot == s->slot || covers(in, slot, s->w)))
            slot++;
        if (slot == ISLAND_SLOTS) {     /* nowhere free: step aside fully */
            s->show = false;
            return;
        }
        s->slot = (uint8_t)slot;
        s->slot_at = in->now;
    } else if (s->slot != ISLAND_CENTRE && !centre_held(s, in)
               && !covers(in, ISLAND_CENTRE, s->w)) {
        s->slot = ISLAND_CENTRE;
        s->slot_at = in->now;
    }
    s->x = slot_x(s->slot, s->w, in->cols);
    s->show = true;
}

const char *island_slot_name(int slot)
{
    static const char *const NAME[] = { "centre", "right", "left" };
    return slot >= 0 && slot < ISLAND_SLOTS ? NAME[slot] : "?";
}
