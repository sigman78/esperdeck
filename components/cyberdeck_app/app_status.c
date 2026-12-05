/*
 * app_status.c - the program status page (SCR_STATUS): the record tree,
 * paged, and one row of controls under it; Setup's Status page holds the
 * rest. The session sheet and a swipe down from the top edge open it.
 * Design: docs/program-status.md.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "app_settings.h"
#include "app_widgets.h"
#include "esp_heap_caps.h"
#include "pbar.h"
#include "ssh_session.h"
#include "vterm.h"

#include <stdio.h>

_Static_assert((int)PBAR_MARK_RUN == (int)UI_MARK_RUN
               && (int)PBAR_MARK_IDLE == (int)UI_MARK_IDLE,
               "pbar_mark_t follows ui_mark_t");

enum { ID_CLEAR = 1, ID_PREV, ID_NEXT, ID_BAR, ID_PEEK, ID_SETTINGS };

/* Rows the page can hold at the smallest font, and the age clock step. */
#define STATUS_ROWS_MAX  32
#define STATUS_AGE_MS    10000

static struct {
    pstatus_record_t *rows;            /* PSRAM: one page of records    */
    int               page;
    uint32_t          gen;
    bool              spin;            /* a spinner is on the page      */
} s_st;

void status_open(uint64_t now)
{
    nav_push(SCR_STATUS, 0, now);
}

static void spage_resume(intptr_t arg, uint64_t now)
{
    (void)arg;
    (void)now;
    if (!s_st.rows)
        s_st.rows = heap_caps_malloc(STATUS_ROWS_MAX * sizeof *s_st.rows,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_st.gen = vterm_status_gen();
}

static void spage_enter(intptr_t arg, uint64_t now)
{
    s_st.page = 0;
    spage_resume(arg, now);
    ui_focus_set(ID_BAR);              /* not Clear finished, drawn first */
}

static void spage_exit(uint64_t now)
{
    (void)now;
    heap_caps_free(s_st.rows);
    s_st.rows = NULL;
}

static void spage_tick(uint64_t now)
{
    if (!ssh_session_is_connected()) {
        session_dropped(now);
        return;
    }
    const uint32_t gen = vterm_status_gen();
    if (gen != s_st.gen) {
        s_st.gen = gen;
        nav_invalidate();
    }
    /* The spinner turns; the ages step. */
    if (now >= app.next_anim) {
        app.next_anim = now + (s_st.spin ? ANIM_PERIOD_MS : 1000);
        nav_invalidate();
    }
}

/* One row at every font: two switches, and Settings at the right end. */
static void spage_controls(ui_rect_t ctl)
{
    static const char *const CAP[] = { "Bar", "Peek" };
    const bool on[] = { app_settings_bar_on(), app_settings_peek_on() };
    int x = ctl.x;
    for (int i = 0; i < 2; i++) {
        const int w = ui_caption_w(CAP[i]);
        ui_caption(ui_rect(x, ctl.y, w, 3), CAP[i]);
        ui_switch(ui_rect(x + w, ctl.y, UI_SWITCH_W, 3),
                  (ui_id_t)(ID_BAR + i), on[i], 0);
        x += w + UI_SWITCH_W;
    }
    const int w = ui_act_w("Settings", UI_S_CHEVRON);
    ui_part(ui_rect(ctl.x + ctl.w - w, ctl.y, w, 3), ID_SETTINGS,
            &(ui_part_t){ .title = "Settings", .right = UI_S_CHEVRON,
                          .tone = UI_TONE_CARD, .flags = UI_PART_ROOMY }, NULL);
}

static void spage_render(uint64_t now)
{
    ui_slate_t pg = ui_slate_page();
    pg.body.h += 1;                     /* no status row: the body takes it */
    const ui_rect_t ctl = ui_cut_bottom(&pg.body, 3);
    ui_cut_bottom(&pg.body, 1);
    const ui_rect_t rail = ui_cut_right(&pg.body, 1);
    ui_cut_right(&pg.body, 1);
    int per = pg.body.h > 1 ? pg.body.h : 1;
    if (per > STATUS_ROWS_MAX) per = STATUS_ROWS_MAX;

    int total = 0, blocked = 0, results = 0;
    vterm_status_counts(&total, &blocked, &results);
    const int pages = total > per ? (total + per - 1) / per : 1;
    if (s_st.page > pages - 1) s_st.page = pages - 1;
    int got = s_st.rows ? vterm_status_list(s_st.page * per, s_st.rows, per,
                                            NULL) : 0;

    ui_rect_t head = ui_pages(pg.header, ID_PREV, ID_NEXT, s_st.page, pages);
    if (results) ui_pill(&head, ID_CLEAR, "Clear finished", UI_TONE_CARD, 0, 0);
    ui_focus_default(ID_BAR);
    char note[24] = "";
    if (total && pages == 1)
        snprintf(note, sizeof note, "%d record%s", total, total > 1 ? "s" : "");
    ui_title(head, "Session", "Status", note, true);
    ui_rail(rail, s_st.page, pages);

    const char *empty = !s_st.rows ? "No memory for the status list."
                      : !total ? "No program has reported a status." : NULL;
    if (empty) {
        ui_pen(OVERLAY_COL_DEFAULT);
        ui_text(ui_rect(pg.body.x + 1, pg.body.y, pg.body.w - 2, 1), empty,
                UI_MUTED, UI_LEFT);
        got = 0;
    }
    const uint64_t clock = now - now % STATUS_AGE_MS;
    s_st.spin = false;
    for (int i = 0; i < got; i++) {
        const pstatus_record_t *r = &s_st.rows[i];
        const pbar_mark_t mark = pbar_mark(r);
        char span[16];
        app_fmt_span(span, sizeof span,
                     r->since && clock > r->since ? (clock - r->since) / 1000 : 0);
        ui_prog_row(ui_rect(pg.body.x, pg.body.y + i, pg.body.w, 1),
                    &(ui_prog_t){ .mark = (uint8_t)mark,
                                  .depth = (uint8_t)pstatus_depth(r->id),
                                  .progress = r->progress, .app = r->app,
                                  .title = r->title, .msg = r->msg,
                                  .right = span },
                    app.anim_frame);
        if (mark == PBAR_MARK_SPIN) s_st.spin = true;
    }
    spage_controls(ctl);
}

static void spage_flip(int dir)
{
    s_st.page += dir;
    if (s_st.page < 0) s_st.page = 0;   /* render clamps the top end */
    nav_invalidate();
}

static void spage_input(const cyberdeck_input_t *ev, ui_key_t k, char ch,
                         uint64_t now)
{
    (void)ch;
    if (k == K_ESC) {
        nav_pop(now);
        return;
    }
    if (k == K_SCROLL_UP || k == K_SCROLL_DOWN) {
        spage_flip(k == K_SCROLL_UP ? -1 : 1);
        return;
    }
    const ui_act_t a = app_hot_input(ev, k);
    if (a.kind == UI_ACT_NONE) return;
    nav_invalidate();
    if (a.kind != UI_ACT_PRESS) return;
    if (a.id == UI_ID_BACK) {
        nav_pop(now);
    } else if (a.id == ID_PREV || a.id == ID_NEXT) {
        spage_flip(a.id == ID_NEXT ? 1 : -1);
    } else if (a.id == ID_CLEAR) {
        vterm_status_clear_results();
        ui_focus_set(ID_BAR);
    } else if (a.id == ID_BAR) {
        app_settings_bar_toggle();
    } else if (a.id == ID_PEEK) {
        app_settings_peek_toggle();
    } else if (a.id == ID_SETTINGS) {
        menu_open_status(now);
    }
}

const nav_screen_t status_screen = {
    .name = "status", .enter = spage_enter, .resume = spage_resume,
    .exit = spage_exit, .tick = spage_tick, .input = spage_input,
    .render = spage_render, .chrome = NAV_CHROME_NONE,
};
