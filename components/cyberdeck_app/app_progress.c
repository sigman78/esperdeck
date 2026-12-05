/*
 * app_progress.c - program status over the terminal: the progress bar
 * along the top edge (pbar policy) and the island (island policy).
 * Design: docs/program-status.md.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "cyberdeck_ui.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "island.h"
#include "pbar.h"
#include "ui_part.h"
#include "vterm.h"

#include <stdio.h>
#include <string.h>

/* While records exist the store still changes with time: results age
 * out and mapped OSC 9;4 records expire. */
#define POLL_MS 500u

static struct {
    app_status_cfg_t cfg;
    uint32_t         gen;        /* vterm_status_gen() at the last poll */
    uint64_t         next_poll;
    int              count;      /* records at the last poll */
    bool             have;
    pstatus_record_t top;        /* most urgent record worth showing */
    pbar_view_t      view;       /* what the bar shows now */
    display_bar_t    shown;      /* what the display was last given */
    island_t         isl;
    pstatus_record_t isl_rec;    /* what the island draws, kept as it shuts */
    int              isl_more;
    /* The peek's rows, copied when the tree changes and while the peek
     * is open or waiting. PSRAM, taken on first use. */
    pstatus_record_t *peek;
    int              peek_n, peek_total, peek_w;
    int              peek_first; /* the window, picked on a tree change */
    uint32_t         peek_tree, peek_gen, peek_sig;
    bool             peek_stale; /* rows not copied since the last change */
    bool             peek_spin;  /* a row turns the spinner */
} s_pg;

void progress_cfg_get(app_status_cfg_t *c) { *c = s_pg.cfg; }
void progress_cfg_set(const app_status_cfg_t *c)
{
    s_pg.cfg = *c;
    s_pg.next_poll = 0;     /* a new hold applies at the next tick */
    s_pg.gen = vterm_status_gen() - 1;
}

void progress_init(void)
{
    s_pg.cfg = (app_status_cfg_t){ .bar = true, .wait = APP_SHOW_STAY,
                                   .result = APP_SHOW_BRIEF,
                                   .line = ISLAND_WORKING, .peek = true };
    island_init(&s_pg.isl);
    storage_kv_load(cyberdeck_settings_ini, app_status_section,
                    app_status_fields, &s_pg.cfg);
}

/* The kit keeps its tones soft for text cells. A 3 px line needs more. */
static color_t boost(color_t c)
{
    int r = ((c >> 11) & 0x1F) * 13 / 10, g = ((c >> 5) & 0x3F) * 13 / 10,
        b = (c & 0x1F) * 13 / 10;
    if (r > 0x1F) r = 0x1F;
    if (g > 0x3F) g = 0x3F;
    if (b > 0x1F) b = 0x1F;
    return (color_t)((r << 11) | (g << 5) | b);
}

static void tones(int tone, color_t *from, color_t *to)
{
    static const uint8_t ACCENT[] = {
        [PBAR_RUN] = OVERLAY_COL_CYAN, [PBAR_PAUSE] = OVERLAY_COL_CYAN,
        [PBAR_WAIT] = OVERLAY_COL_AMBER, [PBAR_FAIL] = OVERLAY_COL_RED,
        [PBAR_DONE] = OVERLAY_COL_GREEN,
    };
    ui_accent_tones(ACCENT[tone], from, to);
    *from = boost(*from);
    *to   = boost(*to);
    if (tone == PBAR_PAUSE) {            /* dimmed: half of each channel */
        *to   = *from;
        *from = (color_t)((*from >> 1) & 0x7BEF);
    }
}

static uint32_t hold_ms(uint8_t show, uint32_t brief)
{
    return show == APP_SHOW_STAY ? PSTATUS_HOLD_STAY
         : show == APP_SHOW_BRIEF ? brief : 0;
}

static display_bar_t bar_of(const pbar_view_t *v)
{
    display_bar_t b = { 0 };
    if (!v->show) return b;
    b.show   = true;
    b.moving = v->moving;
    b.hot    = v->hot;
    b.glint  = v->glint;
    b.solid  = v->solid;
    b.finish = v->finish;
    b.width  = (uint16_t)((uint32_t)v->permille * DISPLAY_WIDTH / 1000u);
    tones(v->tone, &b.from, &b.to);
    return b;
}

/* @p wide: the unfolded island, with the title or the message. */
static ui_island_t island_of(const pstatus_record_t *r, int more, bool wide)
{
    return (ui_island_t){ .mark = (uint8_t)pbar_mark(r),
                          .progress = r->progress, .app = r->app,
                          .text = !wide ? NULL : r->title[0] ? r->title : r->msg,
                          .more = more };
}

static ui_prog_t prog_of(const pstatus_record_t *r)
{
    return (ui_prog_t){ .mark = (uint8_t)pbar_mark(r),
                        .depth = (uint8_t)pstatus_depth(r->id),
                        .progress = r->progress, .app = r->app,
                        .title = r->title, .msg = r->msg };
}

static uint32_t fnv_str(uint32_t h, const char *s)
{
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (h ^ 0xFFu) * 16777619u;
}

/* Copy the peek's rows when the remote's tree changes; that also picks
 * the window. While the peek is open or waiting, a store change copies
 * the same window again, so the rows hold still. */
static void peek_refresh(void)
{
    const uint32_t tree = vterm_status_tree_gen(), gen = vterm_status_gen();
    if (!s_pg.cfg.peek) {
        s_pg.peek_tree = tree;
        s_pg.peek_total = 0;
        s_pg.peek_stale = true;
        return;
    }
    const bool open = s_pg.isl.peek || s_pg.isl.peek_due;
    const bool moved = tree != s_pg.peek_tree || s_pg.peek_stale;
    if (!moved && (!open || gen == s_pg.peek_gen)) return;
    s_pg.peek_stale = false;
    s_pg.peek_tree = tree;
    s_pg.peek_gen = gen;
    if (!s_pg.peek)
        s_pg.peek = heap_caps_malloc(ISLAND_PEEK_ROWS * sizeof *s_pg.peek,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_pg.peek_n = s_pg.peek_total = s_pg.peek_w = 0;
    s_pg.peek_spin = false;
    if (!s_pg.peek) return;
    s_pg.peek_n = moved
        ? vterm_status_peek(s_pg.peek, ISLAND_PEEK_ROWS, &s_pg.peek_total,
                            &s_pg.peek_first)
        : vterm_status_list(s_pg.peek_first, s_pg.peek, ISLAND_PEEK_ROWS,
                            &s_pg.peek_total);
    uint32_t h = 2166136261u;
    for (int i = 0; i < s_pg.peek_n; i++) {
        const pstatus_record_t *r = &s_pg.peek[i];
        const ui_prog_t p = prog_of(r);
        const int w = ui_prog_w(&p);
        if (w > s_pg.peek_w) s_pg.peek_w = w;
        if (p.mark == UI_MARK_SPIN) s_pg.peek_spin = true;
        h = (h ^ ((uint32_t)p.mark << 8 | (uint8_t)r->progress)) * 16777619u;
        h = fnv_str(fnv_str(fnv_str(fnv_str(h, r->id), r->app), r->title), r->msg);
    }
    s_pg.peek_sig = h;
}

/* A step every tick: the spring runs on the clock. Off the session the
 * island drops at once and springs open again on return. */
static void island_tick(uint64_t now, bool front)
{
    if (!front) {
        island_hide(&s_pg.isl, vterm_status_tree_gen());
        s_pg.peek_tree = s_pg.isl.tree;
        s_pg.peek_stale = true;
        return;
    }
    peek_refresh();
    int extra = 0;
    if (s_pg.have) {
        s_pg.isl_rec = s_pg.top;
        s_pg.isl_more = s_pg.count - 1;
    }
    const ui_island_t wide = island_of(&s_pg.isl_rec, s_pg.isl_more, true);
    const ui_island_t compact = island_of(&s_pg.isl_rec, s_pg.isl_more, false);
    const uint8_t st = s_pg.isl_rec.state;
    int cx = 0, cy = 0, cw = 1;
    const bool cur = display_cursor_at(&cx, &cy, &cw);
    const island_in_t in = {
        .top = s_pg.have ? &s_pg.top : NULL,
        .wide_w = ui_island_w(&wide), .compact_w = ui_island_w(&compact),
        .hold = st == PSTATUS_BLOCKED || st == PSTATUS_ERROR,
        .mode = s_pg.cfg.line,
        .toast = now < app.toast_until && app.toast[0],
        .cols = ui_cols(), .cursor = cur, .cur_x = cx, .cur_y = cy, .cur_cells = cw,
        .peek_on = s_pg.cfg.peek, .card = notify_card(&extra) != NULL,
        .tree = s_pg.peek_tree, .peek_n = s_pg.peek_total,
        .peek_w = s_pg.peek_w, .now = now,
    };
    island_step(&s_pg.isl, &in);
}

bool progress_island_on(void) { return s_pg.isl.show; }
bool progress_island_moving(void) { return s_pg.isl.show && s_pg.isl.moving; }

/* A hash of what the island and the peek draw: an identical report
 * redraws nothing. */
uint32_t progress_island_sig(void)
{
    if (!s_pg.isl.show) return 0;
    const pstatus_record_t *r = &s_pg.isl_rec;
    uint32_t h = 2166136261u;
    const uint32_t v[] = { (uint32_t)s_pg.isl.x8, (uint32_t)s_pg.isl.w8,
                           s_pg.isl.content, s_pg.isl.wide, pbar_mark(r),
                           (uint32_t)r->progress,
                           (uint32_t)s_pg.isl_more,
                           pbar_mark(r) == PBAR_MARK_SPIN ? app.anim_frame : 0,
                           (uint32_t)s_pg.isl.h2, s_pg.isl.peek_content,
                           s_pg.isl.peek_content ? s_pg.peek_sig : 0,
                           s_pg.isl.peek_content && s_pg.peek_spin
                               ? app.anim_frame : 0 };
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
        h = (h ^ v[i]) * 16777619u;
    h = fnv_str(h, r->app);
    h = fnv_str(h, r->title[0] ? r->title : r->msg);
    return h | 1u;
}

void progress_island_draw(void)
{
    if (!s_pg.isl.show) return;
    const ui_island_t u = island_of(&s_pg.isl_rec, s_pg.isl_more, s_pg.isl.wide);
    ui_island_at(s_pg.isl.x8, 0, s_pg.isl.w8, &u, app.anim_frame,
                 s_pg.isl.content);
    if (s_pg.isl.h2 <= 0) return;
    ui_prog_t rows[ISLAND_PEEK_ROWS];
    const int n = s_pg.peek ? s_pg.peek_n : 0;
    for (int i = 0; i < n; i++) rows[i] = prog_of(&s_pg.peek[i]);
    ui_peek_at(s_pg.isl.x8, 1, s_pg.isl.w8, s_pg.isl.h2, rows, n,
               app.anim_frame, s_pg.isl.peek_content);
}

bool progress_peek_hit(int col, int row)
{
    int x = 0, w = 0, h = 0;
    return island_peek_cells(&s_pg.isl, &x, &w, &h) && row >= 1 && row <= h
        && col >= x && col < x + w;
}

/* A finger is wider than a cell. The island takes taps this many cells
 * to each side. It takes the row below too, while nothing is there. */
#define HIT_SLOP 2

bool progress_island_hit(int col, int row)
{
    int x = 0, w = 0, h = 0, extra = 0;
    if (!island_cells(&s_pg.isl, &x, &w)) return false;
    const bool below = !island_peek_cells(&s_pg.isl, &x, &w, &h)
                    && !notify_card(&extra);
    return (row == 0 || (row == 1 && below)) && col >= x - HIT_SLOP
        && col < x + w + HIT_SLOP;
}

/* A tap on the folded island unfolds it, with the peek when there is a
 * tree to show. On the unfolded island a tap drops a result from the
 * store; the island then shows the next record, or shuts. A tap on any
 * other record dismisses it. */
void progress_island_tap(uint64_t now)
{
    if (!s_pg.isl.want || !s_pg.have) return;
    if (!s_pg.isl.unfolded && !s_pg.isl.peek) {     /* folded, not dodging */
        island_unfold(&s_pg.isl, now, s_pg.cfg.peek && s_pg.peek_total >= 2);
        return;
    }
    const pstatus_record_t *r = &s_pg.top;
    if (r->state == PSTATUS_DONE || r->state == PSTATUS_ERROR)
        vterm_status_drop(r->id);
    else
        island_dismiss(&s_pg.isl, r);
}

void progress_tick(uint64_t now)
{
    const uint32_t gen = vterm_status_gen();
    if (gen != s_pg.gen || (s_pg.count > 0 && now >= s_pg.next_poll)) {
        s_pg.gen = gen;
        const pstatus_hold_t hold = {
            .result_ms = hold_ms(s_pg.cfg.result, PBAR_RESULT_MS),
            .wait_ms   = hold_ms(s_pg.cfg.wait, PBAR_WAIT_MS),
        };
        s_pg.count = vterm_status_poll(now, hold, &s_pg.top, &s_pg.have);
        s_pg.next_poll = now + POLL_MS;
    }

    /* The bar belongs to the terminal: any page on top of it hides it. */
    const bool front = s_pg.cfg.bar && nav_current() == SCR_SESSION;
    s_pg.view = pbar_view(front && s_pg.have ? &s_pg.top : NULL);
    const display_bar_t b = bar_of(&s_pg.view);
    if (memcmp(&b, &s_pg.shown, sizeof b) != 0) {
        s_pg.shown = b;
        display_bar_set(&b);
    }
    island_tick(now, nav_current() == SCR_SESSION);
}

void progress_key(uint64_t now)
{
    if (nav_current() != SCR_SESSION) return;
    vterm_status_seen(now);
    island_key(&s_pg.isl);
}

#ifdef BUILD_SIMULATOR
void cyberdeck_app_debug_island(char *buf, size_t sz)
{
    if (!s_pg.isl.want) snprintf(buf, sz, "off");
    else snprintf(buf, sz, "%s,%d,%s", island_slot_name(s_pg.isl.slot),
                  s_pg.isl.tw, s_pg.isl.wide ? "wide" : "compact");
}

void cyberdeck_app_debug_peek(char *buf, size_t sz)
{
    if (!s_pg.isl.want || !s_pg.isl.rows) snprintf(buf, sz, "off");
    else snprintf(buf, sz, "%d", s_pg.isl.rows);
}

void cyberdeck_app_debug_bar(char *buf, size_t sz)
{
    const pbar_view_t *v = &s_pg.view;
    if (!v->show)
        snprintf(buf, sz, "off");
    else if (v->moving)
        snprintf(buf, sz, "%s,moving", pbar_tone_name(v->tone));
    else
        snprintf(buf, sz, "%s,%u", pbar_tone_name(v->tone), v->permille);
}
#endif
