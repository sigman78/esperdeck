/*
 * app_progress.c - the progress bar along the top edge: program status
 * from the terminal, through the pbar policy, to the display. Design:
 * docs/program-status.md.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "cyberdeck_ui.h"
#include "display.h"
#include "pbar.h"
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
                                   .result = APP_SHOW_BRIEF };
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
}

void progress_key(uint64_t now)
{
    if (nav_current() == SCR_SESSION) vterm_status_seen(now);
}

#ifdef BUILD_SIMULATOR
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
