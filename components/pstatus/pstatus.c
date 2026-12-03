/*
 * pstatus -- the program status store. See pstatus.h; the grammar and
 * the lifetimes follow docs/program-status.md.
 */

#include "pstatus.h"
#include <string.h>

#define KEY_MAX        16
#define LEVELS_MAX     8
#define SEGMENT_MAX    32
#define TITLE_B64_MAX  256
#define TITLE_RAW_MAX  192
#define MSG_B64_MAX    2732
#define MSG_RAW_MAX    2048

typedef struct { const char *p; size_t n; bool set; } span_t;

/* Grammar */

static bool is_alnum(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || (c >= '0' && c <= '9');
}

static bool is_value_byte(char c)
{
    return is_alnum(c) || c == '_' || c == '.' || c == ',' || c == '+'
        || c == '/' || c == '=' || c == '-';
}

static bool is_name_byte(char c)
{
    return is_alnum(c) || c == '_' || c == '.' || c == '+' || c == '-';
}

static span_t trim(const char *p, size_t n)
{
    while (n > 0 && *p == ' ') { p++; n--; }
    while (n > 0 && p[n - 1] == ' ') n--;
    return (span_t){ p, n, true };
}

static bool span_is(span_t s, const char *lit)
{
    return s.n == strlen(lit) && memcmp(s.p, lit, s.n) == 0;
}

static bool valid_name(const char *p, size_t n)
{
    if (n < 1 || n > SEGMENT_MAX) return false;
    for (size_t i = 0; i < n; i++)
        if (!is_name_byte(p[i])) return false;
    return true;
}

static bool valid_id(span_t s)
{
    if (s.n < 1 || s.n > PSTATUS_ID_MAX - 1) return false;
    int levels = 0;
    size_t start = 0;
    for (size_t i = 0; i <= s.n; i++) {
        if (i < s.n && s.p[i] != '/') continue;
        if (!valid_name(s.p + start, i - start)) return false;
        if (++levels > LEVELS_MAX) return false;
        start = i + 1;
    }
    return true;
}

static int parse_percent(span_t s)
{
    if (s.n < 1 || s.n > 3) return -1;
    int v = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] < '0' || s.p[i] > '9') return -1;
        v = v * 10 + (s.p[i] - '0');
    }
    return v <= 100 ? v : -1;
}

/* Text: base64 of UTF-8, checked whole, kept while it fits */

typedef struct {
    char    *out;
    size_t   cap, len, raw;
    uint8_t  ch[4];
    int      ch_len, ch_need;
    bool     full, bad;
} text_sink_t;

static void char_done(text_sink_t *k)
{
    const uint8_t *c = k->ch;
    uint32_t cp, min;
    switch (k->ch_len) {
    case 1:  cp = c[0]; min = 0; break;
    case 2:  cp = (c[0] & 0x1Fu) << 6 | (c[1] & 0x3Fu); min = 0x80u; break;
    case 3:  cp = (c[0] & 0x0Fu) << 12 | (c[1] & 0x3Fu) << 6 | (c[2] & 0x3Fu);
             min = 0x800u; break;
    default: cp = (uint32_t)(c[0] & 0x07u) << 18 | (c[1] & 0x3Fu) << 12
                | (c[2] & 0x3Fu) << 6 | (c[3] & 0x3Fu);
             min = 0x10000u; break;
    }
    if (cp < min || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)
        || cp < 0x20u || (cp >= 0x7Fu && cp <= 0x9Fu)) {
        k->bad = true;
        return;
    }
    if (!k->full && k->len + (size_t)k->ch_len < k->cap) {
        memcpy(k->out + k->len, c, (size_t)k->ch_len);
        k->len += (size_t)k->ch_len;
    } else {
        k->full = true;
    }
    k->ch_len = 0;
}

static void sink_byte(text_sink_t *k, uint8_t b)
{
    if (k->bad) return;
    k->raw++;
    if (k->ch_len == 0) {
        k->ch_need = b < 0x80u ? 1 : (b & 0xE0u) == 0xC0u ? 2
                   : (b & 0xF0u) == 0xE0u ? 3 : (b & 0xF8u) == 0xF0u ? 4 : 0;
        if (k->ch_need == 0) { k->bad = true; return; }
    } else if ((b & 0xC0u) != 0x80u) {
        k->bad = true;
        return;
    }
    k->ch[k->ch_len++] = b;
    if (k->ch_len == k->ch_need) char_done(k);
}

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Decode @p s into @p out (NUL-terminated, cut between characters).
 * False on any fault the specification refuses a report for. */
static bool decode_text(span_t s, size_t b64_max, size_t raw_max,
                        char *out, size_t cap)
{
    if (s.n > b64_max) return false;
    size_t n = s.n;
    int pad = 0;
    while (n > 0 && s.p[n - 1] == '=' && pad < 2) { n--; pad++; }
    if (n % 4 == 1) return false;
    if (pad && (n + (size_t)pad) % 4 != 0) return false;

    text_sink_t k = { .out = out, .cap = cap };
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n && !k.bad; i++) {
        const int v = b64_value(s.p[i]);
        if (v < 0) return false;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            sink_byte(&k, (uint8_t)(acc >> bits));
        }
    }
    if (k.bad || k.ch_len != 0 || k.raw > raw_max) return false;
    out[k.len] = '\0';
    return true;
}

/* Store */

static void bump(pstatus_t *s) { s->gen++; }

static pstatus_record_t *lookup(pstatus_t *s, const char *id, size_t n)
{
    for (int i = 0; i < s->count; i++)
        if (strlen(s->rec[i].id) == n && memcmp(s->rec[i].id, id, n) == 0)
            return &s->rec[i];
    return NULL;
}

static void drop_at(pstatus_t *s, int i)
{
    s->rec[i] = s->rec[--s->count];
}

/* Full: evict the least recently updated record (LRU). */
static pstatus_record_t *slot_for(pstatus_t *s, const char *id, size_t n)
{
    pstatus_record_t *r = lookup(s, id, n);
    if (r) return r;
    if (s->count < PSTATUS_RECORDS) {
        r = &s->rec[s->count++];
    } else {
        r = &s->rec[0];
        for (int i = 1; i < s->count; i++)
            if (s->rec[i].order < r->order) r = &s->rec[i];
    }
    memset(r, 0, sizeof *r);
    memcpy(r->id, id, n);
    r->id[n] = '\0';
    return r;
}

static bool same_content(const pstatus_record_t *a, const pstatus_record_t *b)
{
    return a->state == b->state && a->kind == b->kind
        && a->progress == b->progress && a->paused == b->paused
        && a->legacy == b->legacy && strcmp(a->app, b->app) == 0
        && strcmp(a->title, b->title) == 0 && strcmp(a->msg, b->msg) == 0;
}

/* Write @p next into the store. The generation moves when what a reader
 * could show changes: the content, or which record is on top. */
static void put(pstatus_t *s, const pstatus_record_t *next)
{
    const pstatus_record_t *top0 = pstatus_top(s, NULL);
    char top_id[PSTATUS_ID_MAX] = "";
    if (top0) memcpy(top_id, top0->id, sizeof top_id);

    pstatus_record_t *r = lookup(s, next->id, strlen(next->id));
    const bool changed = !r || !same_content(r, next);
    if (!r) {
        r = slot_for(s, next->id, strlen(next->id));
        s->tree++;
    }
    *r = *next;
    r->order = ++s->order;
    r->since = 0;
    s->stamp = true;

    const pstatus_record_t *top1 = pstatus_top(s, NULL);
    if (changed || !top0 || strcmp(top_id, top1->id) != 0) bump(s);
}

static bool in_subtree(const char *id, const char *root, size_t n)
{
    return strncmp(id, root, n) == 0 && (id[n] == '\0' || id[n] == '/');
}

static void clear_ids(pstatus_t *s, span_t id)
{
    const int before = s->count;
    char root[PSTATUS_ID_MAX];
    memcpy(root, id.p, id.n);
    root[id.n] = '\0';
    for (int i = s->count - 1; i >= 0; i--)
        if (!id.set || in_subtree(s->rec[i].id, root, id.n)) drop_at(s, i);
    if (s->count != before) {
        bump(s);
        s->tree++;
    }
}

void pstatus_init(pstatus_t *s)
{
    const uint32_t gen = s->gen;
    memset(s, 0, sizeof *s);
    s->gen = gen + 1;
}

static const struct { const char *name; pstatus_state_t state; } STATES[] = {
    { "idle", PSTATUS_IDLE },       { "working", PSTATUS_WORKING },
    { "blocked", PSTATUS_BLOCKED }, { "done", PSTATUS_DONE },
    { "error", PSTATUS_ERROR },
};

static const struct { const char *name; pstatus_kind_t kind; } KINDS[] = {
    { "permission", PSTATUS_KIND_PERMISSION },
    { "question", PSTATUS_KIND_QUESTION },
    { "auth", PSTATUS_KIND_AUTH },
};

bool pstatus_report(pstatus_t *s, const char *text, size_t len)
{
    span_t state = { 0 }, id = { 0 }, kind = { 0 }, progress = { 0 },
           app = { 0 }, title = { 0 }, msg = { 0 };

    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i < len && text[i] != ':') continue;
        const char *pair = text + start;
        const size_t pn = i - start;
        start = i + 1;
        const char *eq = memchr(pair, '=', pn);
        if (!eq) continue;
        const span_t key = trim(pair, (size_t)(eq - pair));
        span_t val = trim(eq + 1, pn - (size_t)(eq - pair) - 1);
        if (key.n == 0 || key.n > KEY_MAX) continue;
        bool key_ok = true;
        for (size_t j = 0; j < key.n; j++)
            if (key.p[j] < 'a' || key.p[j] > 'z') key_ok = false;
        if (!key_ok) continue;
        bool val_ok = true;
        for (size_t j = 0; j < val.n; j++)
            if (!is_value_byte(val.p[j])) val_ok = false;
        /* A broken id must not fall back to the root record. */
        if (!val_ok && span_is(key, "id")) return false;
        if (!val_ok) continue;

        if      (span_is(key, "state"))    state = val;
        else if (span_is(key, "id"))       id = val;
        else if (span_is(key, "kind"))     kind = val;
        else if (span_is(key, "progress")) progress = val;
        else if (span_is(key, "app"))      app = val;
        else if (span_is(key, "title"))    title = val;
        else if (span_is(key, "msg"))      msg = val;
    }

    if (!state.set) return false;
    if (id.set && !valid_id(id)) return false;

    if (span_is(state, "clear")) {
        s->modern = true;
        clear_ids(s, id);
        return true;
    }

    pstatus_record_t next = { .progress = -1 };
    bool known = false;
    for (size_t i = 0; i < sizeof STATES / sizeof *STATES; i++)
        if (span_is(state, STATES[i].name)) {
            next.state = (uint8_t)STATES[i].state;
            known = true;
        }
    if (!known) return false;

    if (title.set && !decode_text(title, TITLE_B64_MAX, TITLE_RAW_MAX,
                                  next.title, sizeof next.title))
        return false;
    if (msg.set && !decode_text(msg, MSG_B64_MAX, MSG_RAW_MAX,
                                next.msg, sizeof next.msg))
        return false;

    if (id.set) {
        memcpy(next.id, id.p, id.n);
        next.id[id.n] = '\0';
    }
    if (app.set && valid_name(app.p, app.n)) {
        memcpy(next.app, app.p, app.n);
        next.app[app.n] = '\0';
    }
    if (next.state == PSTATUS_BLOCKED && kind.set)
        for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++)
            if (span_is(kind, KINDS[i].name)) next.kind = (uint8_t)KINDS[i].kind;
    if ((next.state == PSTATUS_WORKING || next.state == PSTATUS_BLOCKED)
        && progress.set)
        next.progress = (int8_t)parse_percent(progress);

    s->modern = true;
    put(s, &next);
    return true;
}

/* OSC 9;4 */

/* Next ';'-separated field as a number: -1 when absent or empty, -2 when
 * not digits. */
static int conemu_field(const char **p, const char *end)
{
    if (*p >= end) return -1;
    const char *f = *p;
    const char *sep = memchr(f, ';', (size_t)(end - f));
    const char *fe = sep ? sep : end;
    *p = sep ? sep + 1 : end;
    if (fe == f) return -1;
    if (fe - f > 4) return -2;
    int v = 0;
    for (const char *c = f; c < fe; c++) {
        if (*c < '0' || *c > '9') return -2;
        v = v * 10 + (*c - '0');
    }
    return v;
}

void pstatus_progress(pstatus_t *s, const char *text, size_t len)
{
    const char *p = text, *end = text + len;
    if (conemu_field(&p, end) != 4) return;
    const int st = conemu_field(&p, end);
    int pct = conemu_field(&p, end);
    if (st < 0 || pct == -2 || s->modern) return;
    if (pct > 100) pct = 100;

    pstatus_record_t *root = lookup(s, "", 0);
    const int last = root && root->legacy ? root->progress : -1;

    if (st == 0) {
        s->legacy_hit = true;
        if (root) {
            drop_at(s, (int)(root - s->rec));
            bump(s);
            s->tree++;
        }
        return;
    }
    pstatus_record_t next = { .legacy = true, .progress = -1 };
    switch (st) {
    case 1: next.state = PSTATUS_WORKING; next.progress = (int8_t)(pct < 0 ? 0 : pct); break;
    case 2: next.state = PSTATUS_ERROR;   next.progress = (int8_t)(pct < 0 ? last : pct); break;
    case 3: next.state = PSTATUS_WORKING; break;
    case 4: next.state = PSTATUS_WORKING; next.paused = true;
            next.progress = (int8_t)(pct < 0 ? last : pct); break;
    default: return;
    }
    s->legacy_hit = true;
    if (root && same_content(root, &next)) return;
    put(s, &next);
}

/* Lifetimes */

static void drop_states(pstatus_t *s, uint32_t mask, uint64_t now,
                        bool seen_only)
{
    const int before = s->count;
    for (int i = s->count - 1; i >= 0; i--) {
        const pstatus_record_t *r = &s->rec[i];
        if (!(mask & (1u << r->state))) continue;
        if (seen_only && (r->since == 0 || now - r->since < PSTATUS_SEEN_MS))
            continue;
        drop_at(s, i);
    }
    if (s->count != before) bump(s);
}

void pstatus_prompt(pstatus_t *s)
{
    const int before = s->count;
    drop_states(s, 1u << PSTATUS_WORKING | 1u << PSTATUS_BLOCKED
                   | 1u << PSTATUS_IDLE, 0, false);
    if (s->count != before) s->tree++;
}

void pstatus_seen(pstatus_t *s, uint64_t now)
{
    drop_states(s, 1u << PSTATUS_DONE | 1u << PSTATUS_ERROR, now, true);
}

void pstatus_clear_results(pstatus_t *s)
{
    drop_states(s, 1u << PSTATUS_DONE | 1u << PSTATUS_ERROR, 0, false);
}

void pstatus_drop(pstatus_t *s, const char *id)
{
    const pstatus_record_t *r = lookup(s, id, strlen(id));
    if (!r) return;
    drop_at(s, (int)(r - s->rec));
    bump(s);
}

void pstatus_tick(pstatus_t *s, uint64_t now)
{
    if (s->stamp) {
        for (int i = 0; i < s->count; i++)
            if (s->rec[i].since == 0) s->rec[i].since = now;
        s->stamp = false;
    }
    if (s->legacy_hit) {
        s->legacy_at = now;
        s->legacy_hit = false;
    }
    if (s->legacy_at && now - s->legacy_at >= PSTATUS_LEGACY_MS) {
        s->legacy_at = 0;
        const int before = s->count;
        for (int i = s->count - 1; i >= 0; i--)
            if (s->rec[i].legacy) drop_at(s, i);
        if (s->count != before) bump(s);
    }
}

/* Readers */

uint32_t pstatus_gen(const pstatus_t *s) { return s->gen; }
uint32_t pstatus_tree_gen(const pstatus_t *s) { return s->tree; }

const pstatus_record_t *pstatus_top(const pstatus_t *s, int *more)
{
    const pstatus_record_t *best = NULL;
    for (int i = 0; i < s->count; i++) {
        const pstatus_record_t *r = &s->rec[i];
        if (!best || r->state > best->state
            || (r->state == best->state && r->order > best->order))
            best = r;
    }
    if (more) *more = s->count > 0 ? s->count - 1 : 0;
    return best;
}

static bool stale(const pstatus_record_t *r, uint64_t now, pstatus_hold_t h)
{
    uint32_t ms;
    if (r->state == PSTATUS_DONE || r->state == PSTATUS_ERROR) ms = h.result_ms;
    else if (r->state == PSTATUS_BLOCKED) ms = h.wait_ms;
    else return false;
    if (ms == 0) return true;
    if (ms == PSTATUS_HOLD_STAY) return false;
    return r->since != 0 && now - r->since >= ms;
}

const pstatus_record_t *pstatus_top_fresh(const pstatus_t *s, uint64_t now,
                                          pstatus_hold_t hold)
{
    const pstatus_record_t *best = NULL;
    for (int i = 0; i < s->count; i++) {
        const pstatus_record_t *r = &s->rec[i];
        if (stale(r, now, hold)) continue;
        if (!best || r->state > best->state
            || (r->state == best->state && r->order > best->order))
            best = r;
    }
    return best;
}

int pstatus_count(const pstatus_t *s) { return s->count; }

/* Compare ids a segment at a time. '/' sorts before every name byte.
 * So "a/b" stays with "a", and "a-b" comes after the whole subtree. */
static int id_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        const int ca = *a == '/' ? 1 : (unsigned char)*a;
        const int cb = *b == '/' ? 1 : (unsigned char)*b;
        if (ca != cb || ca == 0) return ca - cb;
    }
}

int pstatus_tree(const pstatus_t *s, uint8_t *order)
{
    for (int i = 0; i < s->count; i++) {
        int j = i;
        while (j > 0 && id_cmp(s->rec[order[j - 1]].id, s->rec[i].id) > 0) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = (uint8_t)i;
    }
    return s->count;
}

int pstatus_window(const pstatus_t *s, const uint8_t *order, int n, int max)
{
    int latest = 0;
    for (int i = 1; i < n; i++)
        if (s->rec[order[i]].order > s->rec[order[latest]].order) latest = i;
    int first = latest - max / 2;
    if (first > n - max) first = n - max;
    return first < 0 ? 0 : first;
}

int pstatus_depth(const char *id)
{
    if (!id[0]) return 0;
    int n = 1;
    for (; *id; id++)
        if (*id == '/') n++;
    return n;
}

const pstatus_record_t *pstatus_at(const pstatus_t *s, int i)
{
    return i >= 0 && i < s->count ? &s->rec[i] : NULL;
}

const char *pstatus_app(const pstatus_t *s, const pstatus_record_t *r)
{
    if (r->app[0]) return r->app;
    size_t n = strlen(r->id);
    while (n > 0) {
        while (n > 0 && r->id[n - 1] != '/') n--;
        const size_t parent = n > 0 ? n - 1 : 0;
        const pstatus_record_t *up = lookup((pstatus_t *)s, r->id, parent);
        if (up && up->app[0]) return up->app;
        n = parent;
    }
    return "";
}
