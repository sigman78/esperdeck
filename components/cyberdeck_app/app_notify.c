/*
 * app_notify.c - notifications from the remote: the path from the
 * terminal to the policy (notif.c), how long the history lives, and what
 * the screens read from it. Design: docs/host-messages.md.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "keystore.h"
#include "notif.h"
#include "vterm.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

#include <stdio.h>

static const char *TAG = "app_notify";

/* One block in external RAM. */
typedef struct {
    notif_t       n;
    notif_entry_t card;        /* the card last up, kept for its way out */
    int           card_extra;
} notify_store_t;

static struct {
    notif_t *n;          /* in external RAM; NULL turns the feature off */
    notify_store_t *st;
    app_notify_cfg_t cfg;
    uint32_t seq;        /* vterm_note_seq() at the last poll           */
    bool     home;       /* HOME was on the stack at the last tick      */
    bool     locked;     /* the keystore had a lock at the last tick    */
} s_nt;

static void cfg_apply(void)
{
    if (s_nt.n)
        notif_config(s_nt.n, (notif_mode_t)s_nt.cfg.mode,
                     s_nt.cfg.popup_s * 1000u);
}

void notify_cfg_get(app_notify_cfg_t *c) { *c = s_nt.cfg; }

void notify_cfg_set(const app_notify_cfg_t *c)
{
    s_nt.cfg = *c;
    cfg_apply();
}

void notify_init(uint64_t now)
{
    s_nt.cfg = (app_notify_cfg_t){ .mode = APP_NOTIFY_DEFAULT_MODE,
                                   .popup_s = APP_NOTIFY_DEFAULT_POPUP_S };
    storage_kv_load(cyberdeck_settings_ini, app_notify_section,
                    app_notify_fields, &s_nt.cfg);
    s_nt.st = heap_caps_calloc(1, sizeof *s_nt.st,
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_nt.st) {
        ESP_LOGW(TAG, "no memory: notifications are off");
        return;
    }
    s_nt.n = &s_nt.st->n;
    notif_init(s_nt.n, now);
    cfg_apply();
}

/* Runs on every shell tick, whatever screen is on top: the terminal holds
 * four pending notifications only. */
void notify_tick(uint64_t now)
{
    notif_t *n = s_nt.n;
    if (!n) return;

    /* The history belongs to one session. A connect takes the whole nav
     * stack, so HOME on the stack means the session ended. A reconnect
     * keeps the history. A lock drops it. */
    const bool home   = nav_on_stack(SCR_HOME);
    const bool locked = keystore_state() == KEYSTORE_LOCKED;
    if ((home && !s_nt.home) || (locked && !s_nt.locked)) notif_clear(n);
    s_nt.home   = home;
    s_nt.locked = locked;

    const bool front = nav_current() == SCR_SESSION;
    const uint32_t seq = vterm_note_seq();
    if (seq != s_nt.seq) {
        s_nt.seq = seq;
        vterm_note_t note;
        uint32_t lost = 0;
        while (vterm_note_take(&note, &lost)) {
            if (home) continue;              /* no session to keep it for */
            notif_lost(n, lost);
            notif_post(n, note.title, note.body, front, now);
        }
    }
    notif_tick(n, front, now);
}

const notif_entry_t *notify_card(int *extra)
{
    const notif_entry_t *e = s_nt.n ? notif_popup(s_nt.n) : NULL;
    const int x = e ? notif_popup_extra(s_nt.n) : 0;
    if (e) {
        /* The policy may reuse the entry's slot once the card is down. */
        s_nt.st->card = *e;
        s_nt.st->card_extra = x;
    }
    if (extra) *extra = x;
    return e;
}

const notif_entry_t *notify_card_last(int *extra)
{
    if (!s_nt.st) return NULL;
    if (extra) *extra = s_nt.st->card_extra;
    return &s_nt.st->card;
}

void notify_dismiss(bool seen)
{
    if (s_nt.n) notif_dismiss(s_nt.n, seen);
}

int notify_take_away(void)
{
    return s_nt.n ? notif_take_away(s_nt.n) : 0;
}

bool notify_stats(int *count, int *unread, uint32_t *missed)
{
    const notif_t *n = s_nt.n;
    if (count)  *count  = n ? notif_count(n) : 0;
    if (unread) *unread = n ? notif_unread(n) : 0;
    if (missed) *missed = n ? notif_missed(n) : 0;
    return s_nt.cfg.mode != NOTIF_OFF;
}

const notif_entry_t *notify_at(int i)
{
    return s_nt.n ? notif_at(s_nt.n, i) : NULL;
}

void notify_mark_read(void)
{
    if (!s_nt.n) return;
    notif_mark_read(s_nt.n);
    (void)notif_take_away(s_nt.n);
}

void notify_clear(void)
{
    if (s_nt.n) notif_clear(s_nt.n);
}

#ifdef BUILD_SIMULATOR
void cyberdeck_app_debug_notes(char *buf, size_t sz)
{
    const notif_t *n = s_nt.n;
    snprintf(buf, sz, "%d,%d,%u", n ? notif_count(n) : -1,
             n ? notif_unread(n) : -1, n ? (unsigned)notif_missed(n) : 0);
}
#endif
