/*
 * app_connect.c — the thin connect/session screens. CONNECTING renders
 * the controller state (armed, worker, retry countdown). After a failed
 * connect it shows a page with the reason and three ways on. SESSION
 * owns the live chrome (toast box, scrollback bar) and input. Connect
 * policy lives in ssh_session.c: retry, key resolution, hostkey stops
 * (extensibility item 7).
 */

#include "app_internal.h"
#include "app_screens.h"
#include "app_widgets.h"
#include "display.h"     /* display_get_text_size — the PTY geometry */
#include "display_fx.h"
#include "font.h"        /* font_height() — drag pixels to terminal rows */
#include "keystore.h"
#include "session_guard.h"
#include "ssh_session.h"
#include "ui_pure.h"     /* line wrap, UTF-8 put */
#include "vterm.h"
#include "keys.h"        /* the session encodes key edges at send */
#include "wifi_manager.h"

#include "esp_log.h"

#include <stdio.h>
#include <string.h>

#ifdef CONFIG_DISPLAY_ISR_BENCH
#include <inttypes.h>
#endif

static uint64_t s_session_start;    /* session_enter() time, NO CARRIER */

const conn_profile_t *conn_active(void)   { return ssh_session_profile(); }
uint64_t conn_session_start(void)         { return s_session_start; }

void conn_creds_wipe(void)
{
    ssh_session_creds_wipe();
}

/* Each Wi-Fi rejoin gives a mosh session a fresh socket. The old one
 * may sit on a dead route. */
void conn_tick(uint64_t now)
{
    static bool s_joined;
    const bool joined = wifi_manager_get_state() == WIFI_MGR_CONNECTED;
    if (joined && !s_joined) ssh_session_net_changed();
    s_joined = joined;
    ssh_session_service(now);

    /* A user end that the server never acked leaves it running. */
    const char *host;
    uint32_t orphan;
    if (!ssh_session_left_behind(&host, &orphan)) return;
    if (!orphan)
        toast_for(now, ERR_TOAST_MS, "%.16s: mosh-server not reached, keeps running",
                  host);
    else if (orphan >= 3600)
        toast_for(now, ERR_TOAST_MS, "%.16s: mosh-server not reached, quits in %u h",
                  host, (unsigned)(orphan / 3600));
    else
        toast_for(now, ERR_TOAST_MS, "%.16s: mosh-server not reached, quits in %u min",
                  host, (unsigned)((orphan + 59) / 60));
}

static bool over_mosh(void)
{
    return ssh_session_profile()->transport == STORAGE_TRANSPORT_MOSH;
}

/* The controller policy is app config plus the display grid. */
static ssh_session_policy_t conn_policy(void)
{
    ssh_session_policy_t pol = {
        .retry_delay_ms = app.cfg.ssh_retry_delay_ms,
        .auto_reconnect = app.cfg.auto_reconnect,
    };
    display_get_text_size(&pol.term_cols, &pol.term_rows);
    if (pol.term_cols <= 0 || pol.term_rows <= 0) {
        pol.term_cols = display_text_cols();
        pol.term_rows = display_text_rows();
    }
    return pol;
}

enum { ID_CANCEL = 1, ID_BACK, ID_AGAIN, ID_EDIT, ID_NOTE };

static const char *TAG = "app_connect";

/* The failed view lives on this screen. It keeps its own copy of the
 * reason: the client's error buffer changes with the next attempt. */
static struct {
    bool failed;
    bool idle_cancel;     /* the idle lock cancelled the attempt */
    char reason[128];
    char name[sizeof(((conn_profile_t *)0)->name)];
} s_conn;

/* The stored host of that name, or -1. Retry and edit work on it. */
static int stored_host(const char *name)
{
    for (int i = 0; i < app.stored_count; i++)
        if (strcmp(app.profiles[i].name, name) == 0) return i;
    return -1;
}

/* "Next try in 3 s" counts up to the whole second. */
static void live_line(char *out, size_t sz, ssh_session_state_t st,
                      uint64_t now)
{
    out[0] = '\0';
    if (st == SSH_SESSION_ARMED && ssh_session_retry_at() > now) {
        snprintf(out, sz, "Next try in %u s",
                 (unsigned)((ssh_session_retry_at() - now + 999) / 1000));
    } else if (st == SSH_SESSION_CONNECTING) {
        const unsigned s = now > ssh_session_attempt_started()
            ? (unsigned)((now - ssh_session_attempt_started()) / 1000) : 0;
        if (ssh_session_attempt() > 0)
            snprintf(out, sz, "Try %d, %u s", ssh_session_attempt() + 1, s);
        else
            snprintf(out, sz, "%u s", s);
    }
}

static void render_failed(ui_slate_t *pg, const conn_profile_t *p)
{
    char head[64], addr[160], l1[128], l2[128];

    snprintf(addr, sizeof addr, "%s@%s port %u", p->user, p->host,
             (unsigned)p->port);
    snprintf(head, sizeof head, "No session on %s", s_conn.name);
    /* The value column: the panel less its margins and the label column. */
    const int nl = ui_wrap2(s_conn.reason, 46 - 4 - 3, l1, l2, sizeof l1);
    ui_info_row_t rows[5] = {
        { .label = UI_S_CROSS, .value = head, .value_pen = OVERLAY_COL_WHITE,
          .label_pen = OVERLAY_COL_RED },
        { .label = "", .value = "" },
        { .label = "", .value = l1 },
    };
    int n = 3;
    if (nl == 2) rows[n++] = (ui_info_row_t){ .label = "", .value = l2 };
    rows[n++] = (ui_info_row_t){ .label = "", .value = addr };

    ui_rect_t box = ui_center(pg->area, 46, n + 5);
    const ui_rect_t card = ui_cut_top(&box, n + 2);
    ui_info(card, rows, n, OVERLAY_COL_RED);

    const bool stored = stored_host(s_conn.name) >= 0;
    ui_focus_default(stored ? ID_AGAIN : ID_BACK);
    ui_flow_t f = ui_flow(box, pg->m.gutter, 3);
    ui_push(ui_flow_next(&f, ui_push_w("Back")), ID_BACK, "Back",
            UI_TONE_CARD, 0, 0);
    if (stored) {
        ui_push(ui_flow_next(&f, ui_push_w("Try again")), ID_AGAIN,
                "Try again", UI_TONE_CARD, 0, 0);
        ui_push(ui_flow_next(&f, ui_push_w("Edit host")), ID_EDIT,
                "Edit host", UI_TONE_SOLID, OVERLAY_COL_BLUE, 0);
    }
}

static void render_connecting(uint64_t now)
{
    const int faults = ui_faults();
    ui_slate_t pg = ui_slate_page();
    const conn_profile_t *p = ssh_session_profile();

    if (s_conn.failed) {
        render_failed(&pg, p);
    } else {
        /* The status word falls out of the controller state. */
        const ssh_session_state_t st = ssh_session_state();
        const bool cancelling = st == SSH_SESSION_CANCELLING;
        const bool retry = ssh_session_attempt() > 0 ||
            (st == SSH_SESSION_ARMED && now < ssh_session_retry_at());
        char spin[8], head[64], wifi[64], addr[160], live[40];

        ui_utf8_put(spin, spinner_glyph(app.anim_frame));
        if (cancelling) snprintf(head, sizeof head, "Cancelling");
        else snprintf(head, sizeof head, "%s %s",
                      retry ? "Retrying" : "Connecting to", p->name);
        const bool joined = wifi_manager_get_state() == WIFI_MGR_CONNECTED;
        snprintf(wifi, sizeof wifi, "Wi-Fi  %s",
                 joined ? wifi_manager_get_ssid() : wifi_status_str());
        snprintf(addr, sizeof addr, "%s@%s port %u", p->user, p->host,
                 (unsigned)p->port);
        live_line(live, sizeof live, st, now);

        const ui_info_row_t rows[5] = {
            { .label = spin, .value = head, .label_pen = OVERLAY_COL_AMBER,
              .value_pen = cancelling ? OVERLAY_COL_AMBER : OVERLAY_COL_WHITE },
            { .label = "", .value = "" },
            { .label = joined ? UI_S_CHECK : UI_S_CROSS, .value = wifi,
              .label_pen = joined ? OVERLAY_COL_GREEN : OVERLAY_COL_RED },
            { .label = "", .value = addr },
            { .label = "", .value = live },
        };
        ui_rect_t box = ui_center(pg.area, 46, 10);
        const ui_rect_t card = ui_cut_top(&box, 7);
        ui_info(card, rows, 5, prof_accent(p->name));
        ui_focus_default(ID_CANCEL);
        ui_push(ui_rect(box.x, box.y, ui_push_w("Cancel"), 3), ID_CANCEL,
                "Cancel", UI_TONE_CARD, 0, 0);
    }
    if (ui_faults() != faults)
        ESP_LOGW(TAG, "layout faults +%d", ui_faults() - faults);
}

#define SCROLLBAR_LINGER_MS  1400

static uint64_t s_scrollbar_until;   /* 0 = not showing */

/* Drag travel not yet spent (shared accumulate-then-floor converter). */
static ui_drag_t s_scroll_drag;

void session_scroll_seen(uint64_t now)
{
    s_scrollbar_until = now + SCROLLBAR_LINGER_MS;
}

/* The card's touch target as the last pass drew it; empty with no card. */
static ui_rect_t s_card_hit;

/* The card slides in from past the right edge and back out
 * (docs/host-messages.md, "Motion"). */
#define CARD_IN_MS   240
#define CARD_OUT_MS  160

static ui_slide_t s_card_slide;

/* What the last chrome pass drew while the island was alone; 0 = redraw. */
static uint32_t s_chrome_sig;

/* Another screen covered the terminal. A card that went down under it
 * shows no way out. */
static void card_slide_reset(void)
{
    s_card_slide = (ui_slide_t){ 0 };
    s_chrome_sig = 0;
}

/* Toast, island, notification card and scrollback indicator share the
 * overlay, so one clear/present pass draws them all. The toast or the
 * island keeps the top row and the card starts under it. An island
 * alone redraws only when it changes. */
static void render_session_chrome(uint64_t now)
{
    const bool toast_on = now < app.toast_until && app.toast[0];
    int extra = 0;
    const notif_entry_t *card = notify_card(&extra);
    const bool card_up = card != NULL;
    const int slide = ui_slide_step(&s_card_slide, card_up, now, CARD_IN_MS,
                                    CARD_OUT_MS);
    if (!card_up && slide > 0) card = notify_card_last(&extra);
    s_card_hit = ui_rect(0, 0, 0, 0);
    const bool bar_on   = s_scrollbar_until && now < s_scrollbar_until &&
                          vterm_scroll_len() > 0;
    if (!s_scrollbar_until || now >= s_scrollbar_until) s_scrollbar_until = 0;

    const bool island = !toast_on && progress_island_on();
    if (!toast_on && !bar_on && !card && !island) {
        if (nav_current() == SCR_SESSION) ui_hide();
        s_chrome_sig = 0;
        return;
    }
    const uint32_t sig = toast_on || bar_on || card ? 0 : progress_island_sig();
    if (sig && sig == s_chrome_sig && ui_visible()) return;
    s_chrome_sig = sig;

    ui_colors(UI_FG, UI_BG);
    ui_clear();

    if (bar_on)
        draw_scrollbar(vterm_scroll_offset(), vterm_scroll_len());

    /* The status row's note look: a plain panel-tone box. */
    if (toast_on)
        ui_toast(ui_rect(0, 0, ui_cols() - 1, 1), app.toast,
                 app.toast_ok ? UI_NOTE_GOOD : UI_NOTE_PLAIN);
    if (island) progress_island_draw();
    if (card) {
        const conn_profile_t *cp = conn_active();
        const char *host = cp && cp->name[0] ? cp->name : "Connected";
        const int top = toast_on || island ? 1 : 0;
        const ui_card_t c = { .host = host, .title = card->title,
                              .body = card->body, .extra = extra,
                              .accent = prof_accent(host) };
        ui_rect_t area = ui_rect(0, top, ui_cols() - 1, ui_rows() - top);
        /* One cell more than the card: it also clears the scrollbar column. */
        area.x += ui_slide_shift(ui_card_w(area.w, &c) + 1, slide);
        const ui_rect_t hit = ui_card(area, ID_NOTE, &c);
        /* A card on its way out takes no tap. */
        if (card_up) s_card_hit = hit;
    }
    ui_present();
}

/* Arm a connect screen-side: the controller is already armed. The
 * connect takes the whole stack, wherever it started. Every way out
 * lands on HOME. The session's F12 then finds no stale SCR_MENU. */
static void show_connecting(uint64_t now)
{
    if (nav_current() != SCR_CONNECTING) {
        nav_reset(SCR_CONNECTING, 0, now);
        return;
    }
    if (s_conn.failed) {                  /* the failed view gives way */
        s_conn.failed = false;
        ui_hot_reset();
    }
    s_conn.idle_cancel = false;
    nav_invalidate();
}

/* Arm a connect to profile @p idx, snapshotting it into the controller. */
void start_connect(int idx, uint64_t not_before, uint64_t now)
{
    const conn_profile_t *p = &app.profiles[idx];
    /* A key profile with a locked store must unlock first. On success,
     * the PIN pad re-arms this connect (the lazy on-first-key-use
     * trigger). This gate holds even when this key is still a bare
     * .pem. A present store means the store already protects the keys,
     * or unlock will adopt them. Plaintext must never silently bypass
     * the lock. An absent store turns the feature off. */
    if (p->auth == STORAGE_AUTH_KEY &&
        keystore_state() == KEYSTORE_LOCKED) {
        ssh_session_policy_t pol = conn_policy();
        ssh_session_begin(p, &pol, not_before, now);
        unlock_open(now, true);
        return;
    }
    ssh_session_policy_t pol = conn_policy();
    ssh_session_begin(p, &pol, not_before, now);
    show_connecting(now);
}

/* Re-arm a connect to the ACTIVE snapshot (unlock-screen resume). */
void connect_resume_active(uint64_t now)
{
    ssh_session_rearm(now);
    show_connecting(now);
}

/* Re-arm a connect to the active snapshot with @p fp (key @p type)
 * pre-pinned — the hostkey prompt's trust path (explicit user action, not
 * a retry). */
void connect_arm_pinned(const char *fp, const char *type, uint64_t now)
{
    ssh_session_rearm_pinned(fp, type, now);
    show_connecting(now);
}

/* The session died, and auto-reconnect is off: the classic modem death
 * rattle. It shows link time and the drop reason ("" on a clean EOF). */
void session_dropped(uint64_t now)
{
    ssh_session_service(now);          /* settle an end seen off screen */
    uint32_t dur = (uint32_t)((now - s_session_start) / 1000);
    if (over_mosh() && ssh_session_eof()) {
        /* The remote shell exited: an end, not a drop. */
        toast(now, "session ended (%02u:%02u)", dur / 60, dur % 60);
        app.toast_ok = true;
        enter_home_after_collapse(now);
        return;
    }
    const char *why = ssh_session_last_error();
    const int status = ssh_session_command_exit();
    display_bell();
    if (why[0]) display_fx_static();   /* transport error: signal-loss snow */
    if (why[0])
        toast_for(now, ERR_TOAST_MS, "NO CARRIER (%02u:%02u) - %.36s",
                  dur / 60, dur % 60, why);
    else if (status > 0)               /* the host's command failed */
        toast_for(now, ERR_TOAST_MS, "NO CARRIER (%02u:%02u) - command exit %d",
                  dur / 60, dur % 60, status);
    else
        toast(now, "NO CARRIER (%02u:%02u)", dur / 60, dur % 60);
    enter_home_after_collapse(now);    /* CRT power-off over the dead screen */
}

/* Hand the screen back to a live session (nav resume: menu/pairing pop).
 * The cursor kept its live position under the closed gate. nav opens the
 * gate, so it shows in place. */
/* Back on the terminal: one note says how many notifications arrived
 * while another screen was on top. */
static void away_note(uint64_t now)
{
    const int n = notify_take_away();
    if (n > 0)
        toast(now, "%d notification%s - F12 to read", n, n == 1 ? "" : "s");
}

static void session_resume(intptr_t arg, uint64_t now)
{
    (void)arg;
    ui_hide();
    card_slide_reset();
    away_note(now);
}

/* Keys the remote saw pressed. It gets their releases when the session
 * loses the front; kitty's flag 2 makes that visible. */
static keys_down_t s_down;
static void send_key_event(const keys_event_t *ke);

static uint32_t s_quiet_s;              /* silence on the toast, s     */
static bool     s_keys_lost, s_keys_told;
static uint32_t s_drop_seen;            /* the session's drop count, told */

/* mosh holds keys while the server is silent, up to a cap. */
static void send_bytes(const uint8_t *buf, size_t len)
{
    const int took = ssh_session_send(buf, len);
    if (over_mosh() && took < (int)len) s_keys_lost = true;
}

static void session_exit(uint64_t now)
{
    (void)now;
    keys_event_t ke;
    while (keys_down_next_release(&s_down, &ke)) send_key_event(&ke);
}

static void session_enter(intptr_t arg, uint64_t now)
{
    (void)arg;
    memset(&s_down, 0, sizeof s_down);
    /* The display now belongs to remote content: blank every sprite slot so
     * terminal text in U+E000.. (e.g. Nerd-Font icons) renders blank cells,
     * not leftover HOME marquee art (font.h: local UI namespace). */
    font_sprite_clear_all();

    s_session_start = now;
    s_quiet_s = 0;
    s_keys_lost = s_keys_told = false;
    s_drop_seen = 0;
#ifdef CONFIG_DISPLAY_ISR_BENCH
    display_render_bench_reset();
#endif
    display_fx_wipe();     /* raster-reveal the fresh session */
    ui_hide();
    card_slide_reset();
    /* ssh_client_connect() clears the terminal before the read task
     * spawns. Clearing it here would race that task inside vterm. */
    static const char *const HELLO[] = {
        "jacked in", "link up", "uplink established",
        "handshake clean", "you're in",
    };
    toast(now, "%s - F12 or long-press for menu",
          HELLO[app.anim_frame % (sizeof(HELLO) / sizeof(HELLO[0]))]);
    app.toast_ok = true;       /* the toast shows a check mark */
    away_note(now);            /* what a reconnect hid comes first */
    render_session_chrome(now);
}

/* Open the failed view. The snapshot's password goes first: the page
 * can stay open. Try again re-reads the stored host instead. The view
 * opens a fresh idle window: a failure after a quiet session stays up.
 * Once the deck idles, the page locks the store. */
static void conn_failed(const char *reason, uint64_t now)
{
    conn_creds_wipe();
    session_guard_activity(now);
    snprintf(s_conn.reason, sizeof s_conn.reason, "%s", reason);
    snprintf(s_conn.name, sizeof s_conn.name, "%s",
             ssh_session_profile()->name);
    s_conn.failed = true;
    ui_hot_reset();
    nav_invalidate();
}

/* Route a controller event to navigation and toasts. True when the
 * event navigated away (the caller stops its tick). */
static bool handle_session_event(ssh_session_event_t ev, uint64_t now)
{
    char why[128];
    const char *err = ssh_session_last_error();

    switch (ev) {
    case SSH_SESSION_EV_CONNECTED:
        nav_replace(SCR_SESSION, 0, now);
        return true;
    case SSH_SESSION_EV_NEED_UNLOCK:
        unlock_open(now, true);
        return true;
    case SSH_SESSION_EV_KEY_UNREADABLE:
        snprintf(why, sizeof why, "Key '%.31s' cannot be read",
                 ssh_session_profile()->key_id);
        conn_failed(why, now);
        return true;
    case SSH_SESSION_EV_HOSTKEY_UNKNOWN:
        hostkey_open(false, now);
        return true;
    case SSH_SESSION_EV_HOSTKEY_MISMATCH:
        hostkey_open(true, now);
        return true;
    case SSH_SESSION_EV_AUTH_FAILED:
        if (err[0]) snprintf(why, sizeof why, "Sign in refused: %.100s", err);
        else snprintf(why, sizeof why, "Sign in refused");
        conn_failed(why, now);
        return true;
    case SSH_SESSION_EV_BUSY:
        conn_failed("Another connect is still running", now);
        return true;
    case SSH_SESSION_EV_RETRYING:
        toast(now, "connect failed - retrying");
        return false;                    /* countdown renders here */
    case SSH_SESSION_EV_FAILED:
        conn_failed(err[0] ? err : "The connection failed", now);
        return true;
    case SSH_SESSION_EV_CANCELLED:
        if (s_conn.idle_cancel && session_guard_lock_gate(now)) return true;
        toast(now, "cancelled");
        enter_home(now);
        return true;
    default:
        return false;
    }
}

static void connecting_tick(uint64_t now)
{
    if (handle_session_event(ssh_session_poll(now), now))
        return;
    /* The idle lock skips this page (session_guard.c). A retry loop runs
     * forever, so an idle attempt stops first. The lock follows on
     * EV_CANCELLED. */
    if (session_guard_idle(now)) {
        if (s_conn.failed) {
            if (!session_guard_lock_gate(now)) enter_home(now);
            return;
        }
        if (!s_conn.idle_cancel && keystore_state() == KEYSTORE_UNLOCKED) {
            s_conn.idle_cancel = true;
            ssh_session_cancel(now);
        }
    }
    if (s_conn.failed) return;           /* a still page */
    if (now >= app.next_anim) {          /* keep the spinner/counters alive */
        app.next_anim = now + ANIM_PERIOD_MS;
        nav_invalidate();
    }
}

/* mosh never drops a silent link. One toast counts the silence and
 * yields to any other toast. Recovery says how long it lasted. */
#define QUIET_TOAST "no reply for"

static bool quiet_toast_ours(void)
{
    return !app.toast[0] || !strncmp(app.toast, QUIET_TOAST, strlen(QUIET_TOAST));
}

static void silent_tick(uint64_t now)
{
    const uint32_t s = ssh_session_silent_ms() / 1000;
    const uint32_t dropped = ssh_session_keys_dropped();
    if (dropped != s_drop_seen) {      /* the session's log was full */
        s_drop_seen = dropped;
        s_keys_lost = true;
    }
    if (s) {
        if ((s != s_quiet_s || !app.toast[0]) && quiet_toast_ours())
            toast(now, QUIET_TOAST " %u s - keys are kept", (unsigned)s);
    } else if (s_quiet_s && quiet_toast_ours()) {
        toast(now, "server back after %u s", (unsigned)s_quiet_s);
        app.toast_ok = true;
    }
    /* Once per silence. A loss in a gap too short to count as a silence
     * gets its toast at once. */
    if (s_keys_lost && !s_keys_told) {
        s_keys_told = true;
        toast_for(now, ERR_TOAST_MS, "typing buffer full - keys dropped");
    }
    if (!s) s_keys_lost = s_keys_told = false;
    s_quiet_s = s;
}

static void session_tick(uint64_t now)
{
    switch (ssh_session_poll(now)) {
    case SSH_SESSION_EV_DROP_RETRYING:
        display_fx_static();   /* brief signal-loss snow, then retry */
        toast(now, "session dropped - reconnecting");
        nav_replace(SCR_CONNECTING, 0, now);
        return;
    case SSH_SESSION_EV_DROPPED:
        if (ssh_session_eof()) {
            /* Remote closed the channel cleanly (exit/logout): a
             * deliberate end, not a drop — release the transport now. */
            ssh_session_end(now);
        }
        session_dropped(now);
        return;
    default:
        break;
    }

    silent_tick(now);

#ifdef CONFIG_DISPLAY_ISR_BENCH
    /* Render-ISR duty, 30 s cadence (rode the ssh read task before the
     * transport went terminal-free). */
    static uint64_t s_bench_last;
    if (!s_bench_last) s_bench_last = now;
    if (now - s_bench_last >= 30000) {
        uint32_t avg_cyc, max_cyc, chunks;
        display_render_bench_get(&avg_cyc, &max_cyc, &chunks);
        display_render_bench_reset();
        uint32_t elapsed_ms = (uint32_t)(now - s_bench_last);
        uint32_t chunks_per_sec = elapsed_ms ? (chunks * 1000u) / elapsed_ms : 0;
        /* duty = avg_cycles/chunk * chunks/s / core_hz; tenths of a percent. */
        uint32_t duty_pct_x10 = (uint32_t)(((uint64_t)avg_cyc * chunks_per_sec * 1000ULL)
                                            / 240000000ULL);
        ESP_LOGI("render_bench",
            "avg=%" PRIu32 " max=%" PRIu32 " duty=%" PRIu32 ".%" PRIu32 "%%",
            avg_cyc, max_cyc, duty_pct_x10 / 10, duty_pct_x10 % 10);
        s_bench_last = now;
    }
#endif

    render_session_chrome(now);
}

static void connecting_input(const cyberdeck_input_t *ev, ui_key_t k, char ch,
                             uint64_t now)
{
    (void)ch;
    if (k == K_ESC) {
        /* Esc is Cancel while connecting and Back on the failed view. The
         * controller acks a cancel through EV_CANCELLED on the next tick. */
        if (s_conn.failed) {
            enter_home(now);
        } else {
            ssh_session_cancel(now);
            nav_invalidate();
        }
        return;
    }
    const ui_act_t a = app_hot_input(ev, k);
    if (a.kind == UI_ACT_NONE) return;
    nav_invalidate();
    if (a.kind != UI_ACT_PRESS) return;
    const int idx = stored_host(s_conn.name);
    switch (a.id) {
    case ID_CANCEL:
        ssh_session_cancel(now);
        break;
    case ID_BACK:
        enter_home(now);
        break;
    case ID_AGAIN:
        if (idx >= 0) connect_checked(idx, now);
        break;
    case ID_EDIT:
        /* Home first: a finished edit pops back to the host list. */
        if (idx >= 0) {
            enter_home(now);
            enter_profile(now, idx);
        }
        break;
    default:
        break;
    }
}

/* Arrivals from other screens start on the connecting view. A reconnect
 * after a quiet session gets a fresh idle window. */
static void connecting_enter(intptr_t arg, uint64_t now)
{
    (void)arg;
    s_conn.failed      = false;
    s_conn.idle_cancel = false;
    session_guard_activity(now);
}

static void session_input(const cyberdeck_input_t *ev, ui_key_t k, char ch,
                          uint64_t now)
{
    (void)ch; (void)k;
    /* Every key that reaches this screen goes to SSH. app_shortcut.c
     * took the deck's own shortcuts before it. */
    const bool touch = ev->type == CYBERDECK_INPUT_TAP ||
                       ev->type == CYBERDECK_INPUT_LONG_PRESS;
    const int col = ev->x / font_width(), row = ev->y / font_height();
    if (touch && progress_peek_hit(col, row)) {     /* the tree: its page */
        status_open(now);
        return;
    }
    if (touch && progress_island_hit(col, row)) {
        if (ev->type == CYBERDECK_INPUT_LONG_PRESS) {
            status_open(now);
        } else {
            progress_island_tap(now);
            render_session_chrome(now);
        }
        return;
    }
    if (ev->type == CYBERDECK_INPUT_LONG_PRESS) {
        menu_open(now);
        return;
    }
    /* A tap on the card takes it down and marks it read. Keys never
     * reach the card: they belong to the remote. */
    if (ev->type == CYBERDECK_INPUT_TAP && !ui_rect_empty(s_card_hit)) {
        if (col >= s_card_hit.x && col < s_card_hit.x + s_card_hit.w &&
            row >= s_card_hit.y && row < s_card_hit.y + s_card_hit.h) {
            notify_dismiss(true);
            render_session_chrome(now);
        }
        return;
    }
    if (ev->type == CYBERDECK_INPUT_SWIPE) {
        status_open(now);
        return;
    }
    /* Right-edge drag, content-follows-finger: down pulls older lines in. */
    if (ev->type == CYBERDECK_INPUT_SCROLL) {
        int rows = ui_drag_rows(&s_scroll_drag, ev->dy, font_height());
        if (rows) {
            vterm_scroll(rows);
            session_scroll_seen(now);
        }
        return;
    }

    if (ev->type != CYBERDECK_INPUT_KEY &&
        ev->type != CYBERDECK_INPUT_HIDKEY) return;

    if (ev->type == CYBERDECK_INPUT_HIDKEY) {
        /* A key press snaps to live; releases and lone modifiers do not. */
        if (ev->act != CYBERDECK_KEY_RELEASE && !keys_is_modifier(ev->key))
            vterm_scroll_reset();
        session_send_key(ev);
        return;
    }

    /* Any other key snaps to live, and is still sent. */
    vterm_scroll_reset();

    send_bytes(ev->buf, ev->len);
}

/* The point of send: the one place a key becomes wire bytes, encoded
 * against the modes the remote set on THIS vterm. */
static void send_key_event(const keys_event_t *ke)
{
    keys_mode_t mode = {
        .app_cursor = vterm_app_cursor_keys(),
        .app_keypad = vterm_app_keypad(),
    };
    vterm_key_report(&mode.kitty, &mode.mok);
    uint8_t seq[KEYS_MAX_LEN];
    const size_t n = keys_encode(ke, &mode, seq, sizeof seq);
    if (n) send_bytes(seq, n);
}

void session_send_key(const cyberdeck_input_t *ev)
{
    const keys_event_t ke = {
        .usage = ev->key, .hid_mods = ev->mods,
        .locks = ev->locks, .act = ev->act,
    };
    if (keys_down_feed(&s_down, &ke)) send_key_event(&ke);
}

#ifdef BUILD_SIMULATOR
/* Simulator test hook: a session to the first host with no transport, or
 * the drop of that session. A drop takes the real path: with
 * auto-reconnect it goes back to CONNECTING. */
void cyberdeck_app_debug_session(bool up, uint64_t now)
{
    if (!up) {
        ssh_session_debug_fake_down();
        return;
    }
    ssh_session_policy_t pol = conn_policy();
    ssh_session_debug_fake_up(&app.profiles[0], &pol);
    nav_reset(SCR_SESSION, 0, now);
}
#endif

const nav_screen_t connecting_screen = {
    .name = "connecting", .enter = connecting_enter, .tick = connecting_tick,
    .input = connecting_input, .render = render_connecting,
    .chrome = NAV_CHROME_FULL,
    /* Callers arm the controller before navigating here. */
};

/* No render: the overlay belongs to the remote; the toast chip and the
 * scrollback indicator ride a self-managed pass in session_tick. */
const nav_screen_t session_screen = {
    .name = "session", .enter = session_enter, .resume = session_resume,
    .exit = session_exit,
    .tick = session_tick, .input = session_input,
    .chrome = NAV_CHROME_NONE, .cursor = NAV_CURSOR_SHOW,
};
