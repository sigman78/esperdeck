/*
 * app_shortcut.c -- the deck's own shortcuts: a table of named actions,
 * each bound to key chords from settings.ini [keys]. Every key edge
 * passes here first. A bound press runs its action and the remote never
 * sees that key, its repeats or its release. Releases and lone modifiers
 * stop here in any case: no screen and no remote wants them yet.
 * docs/keyboard.md, "Deck shortcuts".
 */

#include "app_internal.h"
#include "app_screens.h"
#include "app_menu_defs.h"
#include "keys.h"
#include "keystore.h"
#include "ssh_session.h"
#include "storage_kv.h"
#include "vterm.h"

#include "esp_log.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

_Static_assert(CYBERDECK_KEY_PRESS == KEYS_PRESS &&
               CYBERDECK_KEY_REPEAT == KEYS_REPEAT &&
               CYBERDECK_KEY_RELEASE == KEYS_RELEASE, "key actions differ");

static const char *TAG = "shortcut";

typedef enum {
    SC_MENU, SC_PAGE_UP, SC_PAGE_DOWN, SC_LINE_UP, SC_LINE_DOWN, SC_LIVE,
    SC_STATUS, SC_NOTES, SC_RESET, SC_LOCK, SC_DISCONNECT, SC_BAR,
    SC_COUNT
} sc_action_t;

#define SC_CHORDS    2       /* chords per action */
#define SC_TEXT_MAX  40
#define F12_TWICE_MS 500     /* a second press in this time sends F12 */

typedef struct { char v[SC_COUNT][SC_TEXT_MAX]; } sc_cfg_t;

#define SC_FIELD(name, a) \
    { name, (uint16_t)offsetof(sc_cfg_t, v[a]), STORAGE_KV_STR, SC_TEXT_MAX, 0, 0 }

static const storage_kv_field_t s_fields[] = {
    SC_FIELD("menu", SC_MENU),         SC_FIELD("page_up", SC_PAGE_UP),
    SC_FIELD("page_down", SC_PAGE_DOWN), SC_FIELD("line_up", SC_LINE_UP),
    SC_FIELD("line_down", SC_LINE_DOWN), SC_FIELD("live", SC_LIVE),
    SC_FIELD("status", SC_STATUS),     SC_FIELD("notes", SC_NOTES),
    SC_FIELD("reset", SC_RESET),       SC_FIELD("lock", SC_LOCK),
    SC_FIELD("disconnect", SC_DISCONNECT), SC_FIELD("bar", SC_BAR),
    { NULL, 0, 0, 0, 0, 0 },
};

static const char *const DEFAULTS[SC_COUNT] = {
    [SC_MENU] = "F12",
    [SC_PAGE_UP] = "Shift+PgUp", [SC_PAGE_DOWN] = "Shift+PgDn",
    [SC_LINE_UP] = "Super+Up",   [SC_LINE_DOWN] = "Super+Down",
    [SC_LIVE] = "Super+End",
    [SC_STATUS] = "Super+S", [SC_NOTES] = "Super+N",
    [SC_RESET] = "Super+R", [SC_LOCK] = "Super+L",
    [SC_DISCONNECT] = "", [SC_BAR] = "",
};

static struct {
    keys_chord_t chord[SC_COUNT][SC_CHORDS];
    keys_held_t  held;
    uint8_t      rep_usage;      /* the taken key whose repeats re-run   */
    sc_action_t  rep_action;
    uint64_t     f12_at;         /* first menu press waiting; 0 = none   */
    uint8_t      f12_usage;
} s_sc;

void shortcut_load(void)
{
    sc_cfg_t c;
    for (int a = 0; a < SC_COUNT; a++)
        snprintf(c.v[a], sizeof c.v[a], "%s", DEFAULTS[a]);
    storage_kv_load(cyberdeck_settings_ini, app_keys_section, s_fields, &c);

    memset(s_sc.chord, 0, sizeof s_sc.chord);
    for (int a = 0; a < SC_COUNT; a++) {
        if (keys_chord_list(c.v[a], s_sc.chord[a], SC_CHORDS) >= 0) continue;
        ESP_LOGW(TAG, "[keys] %s = \"%s\" does not parse, using \"%s\"",
                 s_fields[a].key, c.v[a], DEFAULTS[a]);
        memset(s_sc.chord[a], 0, sizeof s_sc.chord[a]);
        keys_chord_list(DEFAULTS[a], s_sc.chord[a], SC_CHORDS);
    }
}

static int action_of(const cyberdeck_input_t *ev)
{
    for (int a = 0; a < SC_COUNT; a++)
        for (int i = 0; i < SC_CHORDS; i++)
            if (keys_chord_match(&s_sc.chord[a][i], ev->key, ev->mods))
                return a;
    return -1;
}

static void menu_now(uint64_t now)
{
    s_sc.f12_at = 0;
    if (nav_current() == SCR_SESSION) menu_open(now);
}

void shortcut_tick(uint64_t now)
{
    if (s_sc.f12_at && now - s_sc.f12_at >= F12_TWICE_MS) menu_now(now);
}

static void session_reset(uint64_t now)
{
    vterm_reset();
    const int rc = ssh_session_request_redraw();
    toast(now, rc == 0 ? "terminal reset - remote asked to redraw"
                       : "terminal reset - remote NOT nudged");
}

static bool scroll(int rows, bool page, uint64_t now)
{
    /* No history to page, or a full-screen program: the remote's key. */
    if (page && (vterm_scroll_len() <= 0 || vterm_alt_screen())) return false;
    if (page) vterm_scroll_page(rows);
    else      vterm_scroll(rows);
    session_scroll_seen(now);
    return true;
}

typedef enum { RUN_PASS, RUN_TAKEN, RUN_MENU_KEY } run_t;

/* The session is in front: its actions run, and the remote loses the key. */
static run_t run_in_session(sc_action_t a, const cyberdeck_input_t *ev,
                            uint64_t now)
{
    switch (a) {
    case SC_MENU:
        if (s_sc.f12_at && ev->key == s_sc.f12_usage) {
            s_sc.f12_at = 0;
            return RUN_PASS;             /* the second press is the remote's */
        } else {
            s_sc.f12_at = now ? now : 1;
            s_sc.f12_usage = ev->key;
        }
        return RUN_TAKEN;
    case SC_PAGE_UP:   return scroll(+1, true, now)  ? RUN_TAKEN : RUN_PASS;
    case SC_PAGE_DOWN: return scroll(-1, true, now)  ? RUN_TAKEN : RUN_PASS;
    case SC_LINE_UP:   scroll(+1, false, now); return RUN_TAKEN;
    case SC_LINE_DOWN: scroll(-1, false, now); return RUN_TAKEN;
    case SC_LIVE:
        vterm_scroll_reset();
        session_scroll_seen(now);
        return RUN_TAKEN;
    case SC_STATUS:     status_open(now);         return RUN_TAKEN;
    case SC_NOTES:      notes_open(now);          return RUN_TAKEN;
    case SC_RESET:      session_reset(now);       return RUN_TAKEN;
    case SC_DISCONNECT: menu_act_disconnect(now); return RUN_TAKEN;
    case SC_BAR:
        app_settings_bar_toggle();
        toast(now, app_settings_bar_on() ? "progress bar on" : "progress bar off");
        return RUN_TAKEN;
    case SC_LOCK:
        /* The gate replaces the whole stack; a live link must end first. */
        toast(now, "disconnect first to lock");
        return RUN_TAKEN;
    default:
        return RUN_PASS;
    }
}

static run_t run_elsewhere(sc_action_t a, uint64_t now)
{
    if (a == SC_MENU) return RUN_MENU_KEY;
    if (a == SC_LOCK && nav_current() != SCR_UNLOCK &&
        !nav_on_stack(SCR_SESSION) && keystore_state() == KEYSTORE_UNLOCKED) {
        keystore_lock();
        app_creds_wipe();
        unlock_open_gate(now);
        return RUN_TAKEN;
    }
    return RUN_PASS;
}

static bool repeats(sc_action_t a)
{
    return a == SC_PAGE_UP || a == SC_PAGE_DOWN ||
           a == SC_LINE_UP || a == SC_LINE_DOWN;
}

bool shortcut_route(const cyberdeck_input_t *ev, uint64_t now, ui_key_t *k)
{
    const bool hid = ev->type == CYBERDECK_INPUT_HIDKEY;

    /* Another key's press, or touch, opens the menu first; that input
     * then lands on the menu. Releases and modifier edges do not. */
    if (s_sc.f12_at && (!hid || (ev->act == CYBERDECK_KEY_PRESS &&
                                 ev->key != s_sc.f12_usage &&
                                 !keys_is_modifier(ev->key))))
        menu_now(now);
    if (!hid) return false;

    if (ev->act != CYBERDECK_KEY_PRESS) {
        if (keys_held_feed(&s_sc.held, ev->key, ev->act)) {
            if (ev->act == CYBERDECK_KEY_REPEAT && ev->key == s_sc.rep_usage &&
                nav_current() == SCR_SESSION)
                run_in_session(s_sc.rep_action, ev, now);
            return true;
        }
        /* A release reaches only the session: its remote may want it. */
        if (ev->act == CYBERDECK_KEY_RELEASE) return nav_current() != SCR_SESSION;
    } else {
        keys_held_feed(&s_sc.held, ev->key, CYBERDECK_KEY_PRESS);
    }
    if (keys_is_modifier(ev->key)) return nav_current() != SCR_SESSION;
    if (ev->act != CYBERDECK_KEY_PRESS) return false;

    const int a = action_of(ev);
    if (a < 0) return false;
    const run_t r = nav_current() == SCR_SESSION
                  ? run_in_session((sc_action_t)a, ev, now)
                  : run_elsewhere((sc_action_t)a, now);
    if (r == RUN_PASS) return false;

    keys_held_take(&s_sc.held, ev->key);
    s_sc.rep_usage = repeats((sc_action_t)a) ? ev->key : 0;
    s_sc.rep_action = (sc_action_t)a;
    if (r == RUN_MENU_KEY) {
        *k = K_MENU;
        return false;
    }
    return true;
}
