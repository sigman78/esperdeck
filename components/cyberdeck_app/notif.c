/*
 * notif.c — policy for notifications from the remote. See notif.h.
 */

#include "notif.h"

#include <string.h>

#define CP_DROP 0xFFFFFFFFu

/* Next code point of @p s, which moves past it. 0 at the end. CP_DROP for
 * bytes that are not one whole character of the Basic Multilingual Plane. */
static uint32_t next_cp(const unsigned char **s)
{
    const unsigned char *p = *s;
    const unsigned char b = *p;
    if (b == 0) return 0;
    if (b < 0x80) { *s = p + 1; return b; }

    int more;
    uint32_t cp, min;
    if (b >= 0xC2 && b <= 0xDF)      { more = 1; cp = b & 0x1Fu; min = 0x80; }
    else if (b >= 0xE0 && b <= 0xEF) { more = 2; cp = b & 0x0Fu; min = 0x800; }
    else if (b >= 0xF0 && b <= 0xF4) { more = 3; cp = b & 0x07u; min = 0x10000; }
    else { *s = p + 1; return CP_DROP; }

    p++;
    for (int i = 0; i < more; i++, p++) {
        if ((*p & 0xC0u) != 0x80u) { *s = p; return CP_DROP; }
        cp = (cp << 6) | (*p & 0x3Fu);
    }
    *s = p;
    if (cp < min || cp > 0xFFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
        return CP_DROP;
    return cp;
}

static bool is_space(uint32_t cp)
{
    return (cp >= 0x09 && cp <= 0x0D) || cp == 0x20 || cp == 0x85 ||
           cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
           cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
           cp == 0x3000;
}

/* Characters that draw nothing or change how their neighbours draw. A
 * remote could use them to hide text or to reverse it. U+FFFD goes too:
 * it stands for an emoji, and the deck shows text only. */
static bool is_hidden(uint32_t cp)
{
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0xAD ||
           cp == 0x061C || cp == 0x180E ||
           (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2060 && cp <= 0x206F) || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           cp == 0xFEFF || (cp >= 0xFFF9 && cp <= 0xFFFF);
}

size_t notif_clean(char *dst, size_t cap, const char *src)
{
    if (cap == 0) return 0;
    const unsigned char *s = (const unsigned char *)src;
    size_t n = 0;
    bool gap = false;            /* a space waits for the next character */
    uint32_t cp;
    while ((cp = next_cp(&s)) != 0) {
        if (cp == CP_DROP) continue;
        if (is_space(cp)) { gap = n > 0; continue; }
        if (is_hidden(cp)) continue;
        const size_t len = cp < 0x80 ? 1 : cp < 0x800 ? 2 : 3;
        if (n + (gap ? 1 : 0) + len > cap - 1) break;
        if (gap) dst[n++] = ' ';
        gap = false;
        if (len == 1) {
            dst[n++] = (char)cp;
        } else if (len == 2) {
            dst[n++] = (char)(0xC0u | (cp >> 6));
            dst[n++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            dst[n++] = (char)(0xE0u | (cp >> 12));
            dst[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[n++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    dst[n] = '\0';
    return n;
}

/* Token bucket: @p cap at once, then one token per @p period ms. */
static bool bucket_take(notif_bucket_t *b, uint8_t cap, uint32_t period,
                        uint64_t now)
{
    if (b->tokens < cap && now > b->at) {
        const uint64_t add = (now - b->at) / period;
        if (b->tokens + add >= cap) {
            b->tokens = cap;
        } else {
            b->tokens = (uint8_t)(b->tokens + add);
            b->at += add * period;
        }
    }
    if (b->tokens == 0) return false;
    if (b->tokens == cap) b->at = now;       /* the refill clock starts */
    b->tokens--;
    return true;
}

static int slot_of(const notif_t *n, int i)     /* i: 0 = newest */
{
    return (n->head + n->count - 1 - i) % NOTIF_HISTORY;
}

static void card_down(notif_t *n)
{
    n->popup_on = false;
    n->popup_extra = 0;
}

/* The away count is of entries, not arrivals: a repeat of an unread
 * entry adds nothing. */
static void away_add(notif_t *n)
{
    if (n->away < UINT16_MAX) n->away++;
}

static void extra_add(notif_t *n)
{
    if (n->popup_extra < UINT16_MAX) n->popup_extra++;
}

void notif_init(notif_t *n, uint64_t now)
{
    memset(n, 0, sizeof *n);
    n->mode = NOTIF_POPUP;
    n->popup_ms = 8000;
    n->popup_rate = (notif_bucket_t){ NOTIF_POPUP_BURST, now };
    n->keep_rate  = (notif_bucket_t){ NOTIF_KEEP_BURST, now };
}

void notif_config(notif_t *n, notif_mode_t mode, uint32_t popup_ms)
{
    n->mode = (uint8_t)mode;
    n->popup_ms = popup_ms;
    if (mode != NOTIF_POPUP) {
        card_down(n);
        n->away = 0;
    }
    n->gen++;
}

/* The oldest entry makes room. A card that shows it has lost its text. */
static void evict_oldest(notif_t *n)
{
    if (n->ring[n->head].unread) n->unread--;
    if (n->popup_on && n->popup_slot == n->head) card_down(n);
    n->head = (uint8_t)((n->head + 1) % NOTIF_HISTORY);
    n->count--;
}

bool notif_post(notif_t *n, const char *title, const char *body, bool front,
                uint64_t now)
{
    if (n->mode == NOTIF_OFF) return false;

    char t[NOTIF_TITLE_MAX], b[NOTIF_BODY_MAX];
    notif_clean(t, sizeof t, title);
    notif_clean(b, sizeof b, body);
    if (!t[0] && !b[0]) return false;

    const bool hidden = n->mode == NOTIF_POPUP && !front;

    /* A repeat joins the newest entry. It never raises or extends a card,
     * so a loop that prints one line cannot pin the card up. */
    if (n->count > 0) {
        notif_entry_t *e = &n->ring[slot_of(n, 0)];
        if (now - e->at <= NOTIF_MERGE_MS && !strcmp(e->title, t) &&
            !strcmp(e->body, b)) {
            if (e->repeats < UINT16_MAX) e->repeats++;
            e->at = now;
            if (!e->unread) {
                e->unread = true;
                n->unread++;
                if (hidden) away_add(n);     /* read before: new again */
            }
            n->gen++;
            return true;
        }
    }

    n->gen++;
    if (!bucket_take(&n->keep_rate, NOTIF_KEEP_BURST, NOTIF_KEEP_REFILL_MS,
                     now)) {
        n->missed++;
        return false;
    }

    if (n->count == NOTIF_HISTORY) evict_oldest(n);
    const uint8_t slot = (uint8_t)((n->head + n->count) % NOTIF_HISTORY);
    notif_entry_t *e = &n->ring[slot];
    memcpy(e->title, t, sizeof t);
    memcpy(e->body, b, sizeof b);
    e->at = now;
    e->repeats = 1;
    e->unread = true;
    n->count++;
    n->unread++;

    if (n->mode != NOTIF_POPUP) return true;
    if (hidden) {
        away_add(n);
        return true;
    }
    if (bucket_take(&n->popup_rate, NOTIF_POPUP_BURST, NOTIF_POPUP_REFILL_MS,
                    now)) {
        if (n->popup_on) extra_add(n);
        else n->popup_extra = 0;
        n->popup_on = true;
        n->popup_slot = slot;
        n->popup_until = n->popup_ms ? now + n->popup_ms : UINT64_MAX;
    } else if (n->popup_on) {
        extra_add(n);
    }
    return true;
}

void notif_lost(notif_t *n, uint32_t count)
{
    if (!count) return;
    n->missed += count;
    n->gen++;
}

bool notif_tick(notif_t *n, bool front, uint64_t now)
{
    if (!n->popup_on) return false;
    if (front && now < n->popup_until) return false;
    card_down(n);
    n->gen++;
    return true;
}

const notif_entry_t *notif_popup(const notif_t *n)
{
    return n->popup_on ? &n->ring[n->popup_slot] : NULL;
}

int notif_popup_extra(const notif_t *n)
{
    return n->popup_on ? n->popup_extra : 0;
}

void notif_dismiss(notif_t *n, bool seen)
{
    if (!n->popup_on) return;
    notif_entry_t *e = &n->ring[n->popup_slot];
    if (seen && e->unread) {
        e->unread = false;
        n->unread--;
    }
    card_down(n);
    n->gen++;
}

int notif_take_away(notif_t *n)
{
    const int a = n->away;
    n->away = 0;
    return a;
}

int notif_count(const notif_t *n) { return n->count; }

const notif_entry_t *notif_at(const notif_t *n, int i)
{
    if (i < 0 || i >= n->count) return NULL;
    return &n->ring[slot_of(n, i)];
}

int      notif_unread(const notif_t *n) { return n->unread; }
uint32_t notif_missed(const notif_t *n) { return n->missed; }

void notif_mark_read(notif_t *n)
{
    if (!n->unread) return;
    for (int i = 0; i < n->count; i++)
        n->ring[slot_of(n, i)].unread = false;
    n->unread = 0;
    n->gen++;
}

void notif_clear(notif_t *n)
{
    n->head = 0;
    n->count = 0;
    n->unread = 0;
    n->away = 0;
    n->missed = 0;
    card_down(n);
    n->gen++;
}
