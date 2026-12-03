/*
 * app_progress.c - program status over the terminal: the progress bar
 * along the top edge (pbar policy) and the island (island policy).
 * Design: docs/program-status.md.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "cyberdeck_ui.h"
#include "display.h"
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
                                   .line = ISLAND_WORKING };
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

/* A step every tick: the spring runs on the clock. Off the session the
 * island drops at once and springs open again on return. */
static void island_tick(uint64_t now, bool front)
{
    if (!front) {
        s_pg.isl.show = s_pg.isl.want = s_pg.isl.moving = false;
        s_pg.isl.last = 0;
        return;
    }
    if (s_pg.have) {
        s_pg.isl_rec = s_pg.top;
        s_pg.isl_more = s_pg.count - 1;
    }
    const ui_island_t wide = island_of(&s_pg.isl_rec, s_pg.isl_more, true);
    const ui_island_t compact = island_of(&s_pg.isl_rec, s_pg.isl_more, false);
    const uint8_t st = s_pg.isl_rec.state;
    int cx = 0, cy = 0;
    const bool cur = display_cursor_at(&cx, &cy);
    const island_in_t in = {
        .top = s_pg.have ? &s_pg.top : NULL,
        .wide_w = ui_island_w(&wide), .compact_w = ui_island_w(&compact),
        .hold = st == PSTATUS_BLOCKED || st == PSTATUS_ERROR,
        .mode = s_pg.cfg.line,
        .toast = now < app.toast_until && app.toast[0],
        .cols = ui_cols(), .cursor = cur, .cur_x = cx, .cur_y = cy, .now = now,
    };
    island_step(&s_pg.isl, &in);
}

bool progress_island_on(void) { return s_pg.isl.show; }
bool progress_island_moving(void) { return s_pg.isl.show && s_pg.isl.moving; }

static uint32_t fnv_str(uint32_t h, const char *s)
{
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (h ^ 0xFFu) * 16777619u;
}

/* A hash of what the island draws: an identical report redraws nothing. */
uint32_t progress_island_sig(void)
{
    if (!s_pg.isl.show) return 0;
    const pstatus_record_t *r = &s_pg.isl_rec;
    uint32_t h = 2166136261u;
    const uint32_t v[] = { (uint32_t)s_pg.isl.x8, (uint32_t)s_pg.isl.w8,
                           s_pg.isl.content, s_pg.isl.wide, pbar_mark(r),
                           (uint32_t)r->progress,
                           (uint32_t)s_pg.isl_more,
                           pbar_mark(r) == PBAR_MARK_SPIN ? app.anim_frame : 0 };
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
}

bool progress_island_hit(int col, int row)
{
    int x = 0, w = 0;
    return row == 0 && island_cells(&s_pg.isl, &x, &w) && col >= x &&
           col < x + w;
}

/* A tap drops a result from the store; the island then shows the next
 * record, or shuts. A tap on any other record dismisses it. */
void progress_island_tap(void)
{
    if (!s_pg.isl.want || !s_pg.have) return;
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
