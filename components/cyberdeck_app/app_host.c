/*
 * app_host.c — the host page (SCR_HOST): what a hold on a HOME tile or a
 * tap on a Setup > Hosts row opens.
 * Facts of one profile, then Connect, Edit, Delete and the two moves.
 * Delete asks first through the question page (app_ask.c).
 */

#include "app_internal.h"
#include "app_screens.h"
#include "app_widgets.h"
#include "keystore.h"

#include "esp_log.h"

#include <stdio.h>
#include <string.h>

enum { ID_CONNECT = 1, ID_EDIT, ID_DELETE, ID_EARLIER, ID_LATER };

static const char *TAG = "app_host";

static struct {
    int     idx;            /* profile shown; follows it through a move */
    ui_id_t saved_focus;    /* focus saved when another screen opens      */
} s_host;

static bool host_valid(void)
{
    return s_host.idx >= 0 && s_host.idx < app.profile_count;
}

/* "SHA256:abcd..wxyz" from the stored hex digest. */
static void short_print(const char *hex, char *out, size_t sz)
{
    const size_t n = strlen(hex);
    if (n > 8) snprintf(out, sz, "SHA256:%.4s..%.4s", hex, hex + n - 4);
    else       snprintf(out, sz, "SHA256:%.8s", hex);
}

static void render_host(uint64_t now)
{
    (void)now;
    const int faults = ui_faults();
    ui_slate_t pg = ui_slate_page();
    if (!host_valid()) return;
    const conn_profile_t *p = &app.profiles[s_host.idx];
    const bool stored = s_host.idx < app.stored_count;

    char addr[96], sign[64], pin[32];
    storage_host_pin_t hk;
    snprintf(addr, sizeof addr, "%s  port %u", p->host, (unsigned)p->port);
    if (p->auth == STORAGE_AUTH_KEY)
        snprintf(sign, sizeof sign, "key %s", p->key_id);
    else
        /* A locked store holds the password; the list has no copy of it. */
        snprintf(sign, sizeof sign, "%s",
                 p->password[0] ? "password, stored"
                 : keystore_state() == KEYSTORE_LOCKED ? "password, locked"
                 : "password, none");
    const bool pinned = storage_known_host_get(p->host, p->port, &hk) == ESP_OK;
    if (pinned) short_print(hk.fp, pin, sizeof pin);

    const ui_info_row_t rows[4] = {
        { .label = "Address", .value = addr },
        { .label = "User", .value = p->user },
        { .label = "Sign-in", .value = sign },
        pinned ? (ui_info_row_t){ .label = "Host key", .value = pin,
                                  .tail = UI_S_CHECK " pinned",
                                  .tail_pen = OVERLAY_COL_GREEN }
               : (ui_info_row_t){ .label = "Host key",
                                  .value = "not pinned yet" },
    };

    ui_focus_default(ID_CONNECT);
    ui_title(pg.header, "Hosts", p->name, NULL, true);
    ui_info(ui_cut_top(&pg.body, 6), rows, 4, prof_accent(p->name));
    /* One row for what you do with the host, one for its place in the list. */
    ui_flow_t f = ui_flow(pg.body, pg.m.gutter, 3);
    const uint8_t off = stored ? 0 : UI_PART_OFF;
#define BTN(id, label, tone, accent, flags) \
    ui_push(ui_flow_next(&f, ui_push_w(label)), id, label, tone, accent, flags)
    BTN(ID_CONNECT, "Connect", UI_TONE_SOLID, OVERLAY_COL_GREEN, 0);
    BTN(ID_EDIT, "Edit", UI_TONE_CARD, 0, off);
    BTN(ID_DELETE, "Delete", UI_TONE_TINT, OVERLAY_COL_RED, off);
    ui_flow_break(&f);
    BTN(ID_EARLIER, UI_S_UP " Move earlier", UI_TONE_CARD, 0,
        off | (s_host.idx <= 0 ? UI_PART_OFF : 0));
    BTN(ID_LATER, UI_S_DOWN " Move later", UI_TONE_CARD, 0,
        off | (s_host.idx >= app.stored_count - 1 ? UI_PART_OFF : 0));
#undef BTN

    if (ui_faults() != faults)
        ESP_LOGW(TAG, "layout faults +%d", ui_faults() - faults);
}

static void host_enter(intptr_t arg, uint64_t now)
{
    s_host.idx = (int)arg;
    s_host.saved_focus = 0;
    (void)now;
}

/* Back from the editor or the question: keep the focus where it was. */
static void host_resume(intptr_t arg, uint64_t now)
{
    (void)arg; (void)now;
    if (s_host.saved_focus) ui_focus_set(s_host.saved_focus);
}

static void host_exit(uint64_t now)
{
    (void)now;
    s_host.saved_focus = ui_focus_get();
}

static void host_tick(uint64_t now)
{
    if (!host_valid()) enter_home(now);     /* the entry is gone */
}

/* Swap the profile with its neighbour in storage; the page follows it. */
static void host_move(int dir, uint64_t now)
{
    const int a = s_host.idx, b = a + dir;
    if (a < 0 || b < 0 || a >= app.stored_count || b >= app.stored_count)
        return;
    /* A locked store wiped the passwords from the list. Do not save it. */
    if (keystore_state() == KEYSTORE_LOCKED) {
        toast(now, "unlock the deck first");
        nav_invalidate();
        return;
    }
    const conn_profile_t t = app.profiles[a];
    app.profiles[a] = app.profiles[b];
    app.profiles[b] = t;
    if (storage_save_profiles(app.profiles, app.stored_count) == ESP_OK) {
        s_host.idx = b;
    } else {
        toast(now, "save failed");
    }
    load_profiles();
    /* A button that went off cannot keep the focus: point at its twin. */
    if (s_host.idx == 0 && dir < 0) ui_focus_set(ID_LATER);
    if (s_host.idx == app.stored_count - 1 && dir > 0)
        ui_focus_set(ID_EARLIER);
    nav_invalidate();
}

bool profile_key_unshared(int idx)
{
    if (idx < 0 || idx >= app.stored_count) return false;
    const conn_profile_t *p = &app.profiles[idx];
    if (p->auth != STORAGE_AUTH_KEY || !p->key_id[0]) return false;
    for (int i = 0; i < app.stored_count; i++)
        if (i != idx && app.profiles[i].auth == STORAGE_AUTH_KEY &&
            strcmp(app.profiles[i].key_id, p->key_id) == 0) return false;
    return true;
}

/* Delete the stored profile at @p idx, plus its key files and TOFU
 * host pin. It deletes them only if no other profile still references
 * them. This never touches a live session, which runs on the connect
 * module's snapshot instead. */
esp_err_t profile_delete_at(int idx)
{
    if (idx < 0 || idx >= app.stored_count) return ESP_ERR_INVALID_ARG;
    conn_profile_t doomed = app.profiles[idx];
    const bool key_goes = profile_key_unshared(idx);

    /* Saved in place: the stored rows close up over @p idx, and a failed
     * save puts the row back. load_profiles() rebuilds the list anyway. */
    const int n = app.stored_count - 1;
    conn_profile_t *set = app.profiles;
    memmove(&set[idx], &set[idx + 1], (size_t)(n - idx) * sizeof(*set));
    /* The old profiles.ini still points at the key and the pin: keep them. */
    const esp_err_t e = storage_save_profiles(set, n);
    if (e != ESP_OK) {
        memmove(&set[idx + 1], &set[idx], (size_t)(n - idx) * sizeof(*set));
        set[idx] = doomed;
        keystore_wipe(&doomed, sizeof doomed);
        return e;
    }

    keystore_wipe(&set[n], sizeof set[n]);   /* the vacated tail row */
    if (key_goes) storage_delete_key(doomed.key_id);

    /* The save above pruned the pin unless another profile targets the
     * host. It skips an empty set, so the last profile's pin goes here. */
    if (n == 0) storage_known_host_delete(doomed.host, doomed.port);

    keystore_wipe(&doomed, sizeof doomed);
    load_profiles();
    return ESP_OK;
}

static void host_delete_yes(intptr_t arg, uint64_t now)
{
    /* The question popped itself: a failure leaves the host page up. */
    if (profile_delete_at((int)arg) != ESP_OK) {
        toast(now, "delete failed");
        nav_invalidate();
        return;
    }
    toast(now, "profile deleted");
    /* Opened from Setup > Hosts: go back there. Else HOME. */
    if (nav_on_stack(SCR_MENU)) nav_pop(now);
    else enter_home(now);
}

static void host_ask_delete(uint64_t now)
{
    /* A locked store wiped the passwords from the list. Do not save it. */
    if (keystore_state() == KEYSTORE_LOCKED) {
        toast(now, "unlock the deck first");
        nav_invalidate();
        return;
    }
    const conn_profile_t *p = &app.profiles[s_host.idx];
    char title[64];
    snprintf(title, sizeof title, "Delete %s?", p->name);
    bool host_shared = false;
    for (int i = 0; i < app.stored_count && !host_shared; i++)
        host_shared = i != s_host.idx && app.profiles[i].port == p->port &&
                      strcmp(app.profiles[i].host, p->host) == 0;
    const char *what =
        profile_key_unshared(s_host.idx) ? "The entry and its SSH key files go."
      : p->auth == STORAGE_AUTH_KEY      ? "The entry goes. Its key stays in use."
                                         : "The entry and its stored password go.";
    ask_open(&(ask_t){
        .title = title,
        .line1 = what,
        .line2 = host_shared ? "Another entry keeps its host key."
                             : "Its pinned host key goes too.",
        .verb = "Delete", .accent = OVERLAY_COL_RED,
        .yes = host_delete_yes, .arg = s_host.idx,
    }, now);
}

static void host_input(const cyberdeck_input_t *ev, ui_key_t k, char ch,
                       uint64_t now)
{
    (void)ch;
    if (k == K_ESC) {
        nav_pop(now);
        return;
    }
    const ui_act_t a = app_hot_input(ev, k);
    if (a.kind == UI_ACT_NONE) return;
    nav_invalidate();
    if (a.kind != UI_ACT_PRESS) return;
    switch (a.id) {
    case UI_ID_BACK:  nav_pop(now);                       break;
    case ID_CONNECT:  connect_checked(s_host.idx, now);   break;
    case ID_EDIT:     enter_profile(now, s_host.idx);     break;
    case ID_DELETE:   host_ask_delete(now);               break;
    case ID_EARLIER:  host_move(-1, now);                 break;
    case ID_LATER:    host_move(1, now);                  break;
    default:          break;
    }
}

void enter_host(uint64_t now, int idx)
{
    nav_push(SCR_HOST, idx, now);
}

const nav_screen_t host_screen = {
    .name = "host", .enter = host_enter, .resume = host_resume,
    .exit = host_exit, .tick = host_tick, .input = host_input,
    .render = render_host, .chrome = NAV_CHROME_FULL,
};
