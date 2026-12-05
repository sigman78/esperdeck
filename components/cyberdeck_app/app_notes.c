/*
 * app_notes.c - the notification history page (SCR_NOTES): one row for
 * each entry, newest first, and Clear. The session sheet opens it.
 * Design: docs/host-messages.md.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "app_widgets.h"
#include "ssh_session.h"

#include <stdio.h>

enum { ID_CLEAR = 1 };

#define NOTES_AGE_STEP_MS 10000

void notes_open(uint64_t now)
{
    nav_push(SCR_NOTES, 0, now);
}

/* The deck's own facts about the list go on the status row. */
static void notes_enter(intptr_t arg, uint64_t now)
{
    (void)arg;
    uint32_t missed = 0;
    if (!notify_stats(NULL, NULL, &missed))
        toast_for(now, MENU_MSG_MS, "Notifications are off: Setup, System.");
    else if (missed)
        toast_for(now, MENU_MSG_MS, "%u more came too fast to keep.",
                  (unsigned)missed);
}

/* The person saw the list: nothing in it is new any more. */
static void notes_exit(uint64_t now)
{
    (void)now;
    notify_mark_read();
}

/* Back to the sheet. The page's note stays behind: it is about the list. */
static void notes_back(uint64_t now)
{
    app.toast[0] = 0;
    nav_pop(now);
}

static void notes_tick(uint64_t now)
{
    if (!ssh_session_is_connected()) {
        session_dropped(now);
        return;
    }
    /* A new entry can arrive, and the ages step. */
    if (now >= app.next_anim) {
        app.next_anim = now + ANIM_PERIOD_MS;
        nav_invalidate();
    }
}

static void render_notes(uint64_t now)
{
    ui_slate_t pg = ui_slate_page();
    int count = 0;
    notify_stats(&count, NULL, NULL);
    /* The history holds 16 and the shortest grid has 16 rows of body. */
    if (count > pg.body.h) count = pg.body.h;
    if (count > NOTIF_HISTORY) count = NOTIF_HISTORY;

    /* Enter goes back. Clear takes an arrow key first: it has no undo. */
    ui_focus_default(UI_ID_BACK);
    ui_rect_t head = pg.header;
    if (count) ui_pill(&head, ID_CLEAR, "Clear", UI_TONE_CARD, 0, 0);
    ui_title(head, "Session", "Notifications", NULL, true);
    if (!count) {
        ui_pen(OVERLAY_COL_DEFAULT);
        ui_text(ui_rect(pg.body.x + 1, pg.body.y, pg.body.w - 2, 1),
                "No notifications in this session.", UI_MUTED, UI_LEFT);
        return;
    }

    /* The ages read a clock that steps, so every row changes at once and
     * no row counts seconds. */
    const uint64_t clock = now - now % NOTES_AGE_STEP_MS;
    char right[NOTIF_HISTORY][32];
    int rw = 0;
    for (int i = 0; i < count; i++) {
        const notif_entry_t *e = notify_at(i);
        char span[16];
        app_fmt_span(span, sizeof span,
                     clock > e->at ? (clock - e->at) / 1000 : 0);
        if (e->repeats > 1)
            snprintf(right[i], sizeof right[i], UI_S_TIMES "%u  %s",
                     (unsigned)e->repeats, span);
        else
            snprintf(right[i], sizeof right[i], "%s", span);
        if (ui_len(right[i]) > rw) rw = ui_len(right[i]);
    }
    for (int i = 0; i < count; i++) {
        const notif_entry_t *e = notify_at(i);
        ui_note_row(ui_rect(pg.body.x, pg.body.y + i, pg.body.w, 1),
                    &(ui_note_t){ .title = e->title, .body = e->body,
                                  .right = right[i], .unread = e->unread },
                    rw);
    }
}

static void notes_input(const cyberdeck_input_t *ev, ui_key_t k, char ch,
                        uint64_t now)
{
    (void)ch;
    if (k == K_ESC) {
        notes_back(now);
        return;
    }
    const ui_act_t a = app_hot_input(ev, k);
    if (a.kind == UI_ACT_NONE) return;
    nav_invalidate();
    if (a.kind != UI_ACT_PRESS) return;
    if (a.id == UI_ID_BACK) {
        notes_back(now);
    } else if (a.id == ID_CLEAR) {
        notify_clear();
        toast(now, "Cleared");
    }
}

const nav_screen_t notes_screen = {
    .name = "notes", .enter = notes_enter, .exit = notes_exit,
    .tick = notes_tick, .input = notes_input, .render = render_notes,
    .chrome = NAV_CHROME_FULL,
};
