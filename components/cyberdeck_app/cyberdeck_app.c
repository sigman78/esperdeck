/*
 * cyberdeck_app.c — the shell's core: shared state, init, dispatch.
 *
 * BOOT → HOME → CONNECTING → SESSION, with PAIRING/HOSTKEY/MENU/PROFILE/
 * WIFIPROV/SSHIMPORT as modals. All shell UI lives in the display overlay
 * layer (app_ui); the vterm cell buffer belongs to the boot splash and the
 * SSH session. This file owns the shared state instance, decodes input
 * once, and dispatches tick/input to the module for app.state.
 */

#include "app_internal.h"
#include "app_screens.h"
#include "app_settings.h"
#include "app_widgets.h"
#include "app_wifi.h"
#include "cyberdeck_plugin.h"
#include "session_guard.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "display_fx.h"
#include "keystore.h"       /* keystore_wipe for the cred scratch */
#include "storage_cred.h"   /* the shared credential staging buffer */
#include "keys.h"           /* HIDKEY events -> ui_key_t */
#include "wifi_manager.h"

static const char *TAG = "cyberdeck_app";

/* The one shared shell state instance (declared in app_internal.h). */
struct app_state app;

static ui_key_t decode_key(const cyberdeck_input_t *ev, char *ch)
{
    if (ev->type == CYBERDECK_INPUT_HIDKEY) {
        switch (keys_nav(ev->key, ev->locks)) {
        case 0x52: return K_UP;
        case 0x51: return K_DOWN;
        case 0x50: return K_LEFT;
        case 0x4F: return K_RIGHT;
        case 0x4B: return K_SCROLL_UP;      /* PgUp */
        case 0x4E: return K_SCROLL_DOWN;    /* PgDn */
        case 0x28: case 0x58: return K_ENTER;
        case 0x29: return K_ESC;
        case 0x2A: return K_BACKSPACE;
        case 0x2B: return K_TAB;
        default:   break;
        }
        if (keys_mods(ev->mods) & (KEYS_MOD_CTRL | KEYS_MOD_ALT | KEYS_MOD_SUPER))
            return K_NONE;
        const char c = keys_char(ev->key, ev->mods, ev->locks);
        if (!c) return K_NONE;
        if (ch) *ch = c;
        return K_CHAR;
    }

    const uint8_t *b = ev->buf;
    if (ev->len == 1) {
        if (b[0] == 0x1B) return K_ESC;
        if (b[0] == '\r' || b[0] == '\n') return K_ENTER;
        if (b[0] == 0x08 || b[0] == 0x7F) return K_BACKSPACE;
        if (b[0] == 0x09) return K_TAB;
        if (b[0] >= 0x20 && b[0] < 0x7F) { if (ch) *ch = (char)b[0]; return K_CHAR; }
    }
    return K_NONE;
}

/* The strip width is a build-time constant; only the on/off state is a
 * runtime setting, so "apply" is simply width-or-zero. This call goes
 * through the platform seam, so the driver alone owns the armed
 * state. A stale copy of app state can therefore never leave it
 * armed. */
void app_touch_scroll_apply(void)
{
    if (!app.cfg.set_scroll_edge) return;
    app.cfg.set_scroll_edge(app.touch_scroll ? app.cfg.scroll_edge_px : 0);
}

void load_profiles(void)
{
    app.profile_count = 0;
    int n = 0;
    if (storage_load_profiles(app.profiles, &n, MAX_PROFILES - 1) != ESP_OK)
        n = 0;
    app.profile_count = n;
    app.stored_count  = n;   /* real, on-flash profiles (before any synth below) */

    /* Synthesize "(default)" from the Kconfig fallback ONLY when profiles.ini
     * gave us nothing — a populated file must not get a redundant extra. */
    if (n == 0 && app.cfg.fallback_host && app.cfg.fallback_host[0]) {
        conn_profile_t *p = &app.profiles[app.profile_count++];
        memset(p, 0, sizeof(*p));
        snprintf(p->name, sizeof(p->name), "(default)");
        snprintf(p->host, sizeof(p->host), "%s", app.cfg.fallback_host);
        p->port = app.cfg.fallback_port ? app.cfg.fallback_port : 22;
        snprintf(p->user, sizeof(p->user), "%s",
                 app.cfg.fallback_user ? app.cfg.fallback_user : "root");
        p->auth = STORAGE_AUTH_PASSWORD;
        snprintf(p->password, sizeof(p->password), "%s",
                 app.cfg.fallback_password ? app.cfg.fallback_password : "");
    }
}

/* Lock companion — see app_internal.h. keystore_lock() wipes the MK
 * and the secrets cache inside the vault. But load_profiles() has
 * already copied the hydrated passwords out here. Three places carry
 * these plaintext secrets: HOME's list (app.profiles), the connect
 * snapshot (conn), and the editor draft (profile). Each one holds a
 * login password or a key passphrase. Without this wipe, the panic
 * button and the idle auto-lock would leave every credential sitting
 * in .bss. The lock would then only really cover the key files.
 *
 * Only the secret fields go. Names, hosts, users, and ports are
 * explicitly not secret (docs/storage_auth.md "orthogonal model" axis
 * 1). HOME also draws its tile grid before any unlock. The next
 * successful unlock re-hydrates via load_profiles(). */
void app_creds_wipe(void)
{
    for (int i = 0; i < MAX_PROFILES; i++)
        keystore_wipe(app.profiles[i].password,
                      sizeof(app.profiles[i].password));
    conn_creds_wipe();      /* the active-connect snapshot */
    profile_creds_wipe();   /* the editor draft            */
    wifiadd_creds_wipe();   /* the by-hand network draft   */
}

const void *cyberdeck_service(const char *name)
{
    for (int i = 0; i < app.cfg.n_services; i++)
        if (strcmp(app.cfg.services[i].name, name) == 0)
            return app.cfg.services[i].ops;
    return NULL;
}

bool ble_has_bond(void)
{
    if (!app.ble) return false;
    ble_device_info_t d[STORAGE_BLE_MAX];
    int n = 0;
    storage_ble_list(d, STORAGE_BLE_MAX, &n);
    return n > 0;
}

/* This is a one-time migration. A past firmware persisted a WiFi
 * credential into the driver's NVS. wifi init captures it, then folds
 * it into storage (the secrets bundle) unless the SSID is already
 * known. The store is open on the post-unlock path that calls this. */
void wifi_migrate_nvs_cred(void)
{
    /* Shared cred scratch (storage.h) — never on this stack: the main
     * task has 3.5 KB and this runs on the kick_wifi call chain. */
    storage_cred_scratch_t *sc = storage_cred_scratch();
    if (!wifi_manager_take_nvs_cred(&sc->one)) return;

    wifi_profile_t *nets = sc->nets;
    int n = 0;
    storage_wifi_load(nets, &n, STORAGE_WIFI_MAX);
    bool known = false;
    for (int i = 0; i < n && !known; i++)
        known = strcmp(nets[i].ssid, sc->one.ssid) == 0;
    if (!known && n < STORAGE_WIFI_MAX) {
        nets[n++] = sc->one;
        if (storage_wifi_save(nets, n) == ESP_OK) {
            ESP_LOGW(TAG, "Migrated WiFi credential '%s' from driver NVS "
                          "into storage", sc->one.ssid);
            /* Saved and verifiable — ONLY NOW may the NVS copy go. */
            wifi_manager_clear_nvs_cred();
        }
    } else if (known) {
        wifi_manager_clear_nvs_cred();   /* already in storage: redundant */
    }
    keystore_wipe(sc, sizeof(*sc));
}

/* One-time seed: a Kconfig fallback credential with a real PSK moves
 * into storage, so a later rebuild can blank sdkconfig. A firmware
 * image must not carry a usable pre-shared key in .rodata. Runs once:
 * settings.ini [wifi] seeded stops a forgotten network coming back. */
static void wifi_seed_fallback(void)
{
    if (!app.cfg.fallback_wifi_ssid || !app.cfg.fallback_wifi_ssid[0] ||
        !app.cfg.fallback_wifi_password || !app.cfg.fallback_wifi_password[0] ||
        app_wifi_seeded())
        return;

    wifi_profile_t *nets = storage_cred_scratch()->nets;
    int n = 0;
    storage_wifi_load(nets, &n, STORAGE_WIFI_MAX);
    bool done = false;
    for (int i = 0; i < n && !done; i++)
        done = strcmp(nets[i].ssid, app.cfg.fallback_wifi_ssid) == 0;
    if (!done && n < STORAGE_WIFI_MAX) {
        memset(&nets[n], 0, sizeof(nets[n]));
        snprintf(nets[n].ssid, sizeof(nets[n].ssid), "%s",
                 app.cfg.fallback_wifi_ssid);
        snprintf(nets[n].password, sizeof(nets[n].password), "%s",
                 app.cfg.fallback_wifi_password);
        n++;
        done = storage_wifi_save(nets, n) == ESP_OK;
        if (done)
            ESP_LOGW(TAG, "Seeded fallback WiFi '%s' into storage — blank "
                          "CONFIG_WIFI_PASSWORD now",
                     app.cfg.fallback_wifi_ssid);
    }
    keystore_wipe(nets, sizeof(*nets) * STORAGE_WIFI_MAX);
    if (done) app_wifi_set_seeded();
}

void kick_wifi(void)
{
    /* Init is idempotent and captures any credential a past firmware left
     * in the driver's NVS; the migration folds it into storage — the
     * bundle when the store is open, plaintext wifi.ini otherwise (a
     * store-less deck keeps working; a locked one adopts at unlock). */
    wifi_manager_init();
    wifi_migrate_nvs_cred();
    wifi_seed_fallback();

    /* Both helpers above have finished with the shared scratch. */
    wifi_profile_t *nets = storage_cred_scratch()->nets;
    int n = 0;
    storage_wifi_load(nets, &n, STORAGE_WIFI_MAX);

    /* Rows still wearing the @bundle marker are unreadable until unlock —
     * joining with the literal marker (or as an open net) would only
     * thrash the AP. They rejoin at the post-unlock kick. */
    int usable = 0, gated = 0;
    for (int i = 0; i < n; i++) {
        if (strcmp(nets[i].password, STORAGE_PW_BUNDLED) == 0) {
            gated++;
            continue;
        }
        if (usable != i) nets[usable] = nets[i];
        usable++;
    }
    if (gated) ESP_LOGI(TAG, "%d WiFi network(s) await unlock", gated);
    n = usable;

    if (n == 0 && app.cfg.fallback_wifi_ssid && app.cfg.fallback_wifi_ssid[0] &&
        !app_wifi_seeded()) {
        memset(&nets[0], 0, sizeof(nets[0]));
        snprintf(nets[0].ssid, sizeof(nets[0].ssid), "%s",
                 app.cfg.fallback_wifi_ssid);
        snprintf(nets[0].password, sizeof(nets[0].password), "%s",
                 app.cfg.fallback_wifi_password ? app.cfg.fallback_wifi_password : "");
        n = 1;
    }

    if (n > 0) {
        wifi_manager_connect(nets, n);     /* copies what it needs */
    } else if (gated == 0) {               /* gated nets already logged */
        ESP_LOGW(TAG, "no WiFi profiles (wifi.ini empty, no fallback)");
    }
    keystore_wipe(nets, sizeof(*nets) * STORAGE_WIFI_MAX);
}

void toast_for(uint64_t now, uint32_t ms, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(app.toast, sizeof(app.toast), fmt, ap);
    va_end(ap);
    app.toast_until = now + ms;
    app.toast_ok    = false;   /* only enter_session() garnishes with a checkmark */
    app.toast_wifi  = false;   /* menu_note() sets it after this call */
}

/* The whole surface at a glance, scr_id_t-indexed (designated, so array
 * order can't drift from the enum). Every screen — future plugins
 * included — is a line here; no runtime registration (extensibility.md
 * status log 2026-08-26). */
static const nav_screen_t *const SCREENS[SCR_COUNT] = {
    [SCR_BOOT]       = &boot_screen,
    [SCR_HOME]       = &home_screen,
    [SCR_POWEROFF]   = &poweroff_screen,
    [SCR_PAIRING]    = &pairing_screen,
    [SCR_HOSTKEY]    = &hostkey_screen,
    [SCR_CONNECTING] = &connecting_screen,
    [SCR_SESSION]    = &session_screen,
    [SCR_MENU]       = &menu_screen,
    [SCR_WIFIPROV]   = &wifiprov_screen,
    [SCR_PROFILE]    = &profile_screen,
    [SCR_SSHIMPORT]  = &sshimport_screen,
    [SCR_UNLOCK]     = &unlock_screen,
    [SCR_SAVER]      = &saver_screen,
    [SCR_HOST]       = &host_screen,
    [SCR_ASK]        = &ask_screen,
    [SCR_WIFINET]    = &wifinet_screen,
    [SCR_WIFIADD]    = &wifiadd_screen,
    [SCR_KBDDEV]     = &kbddev_screen,
    [SCR_NOTES]      = &notes_screen,
    [SCR_STATUS]     = &status_screen,
};

esp_err_t cyberdeck_app_init(const cyberdeck_app_config_t *cfg, uint64_t now_ms)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;

    memset(&app, 0, sizeof(app));
    app.cfg = *cfg;
    app.ble      = cyberdeck_service(CYBERDECK_SVC_BLE_KEYBOARD);
    app.presence = cyberdeck_service(CYBERDECK_SVC_PRESENCE);
    app_touch_cfg_t tc = { .scroll = true };
    storage_kv_load(cyberdeck_settings_ini, app_touch_section, app_touch_fields, &tc);
    app.touch_scroll = tc.scroll;
    app_touch_scroll_apply();
    app_settings_register_reset();
    session_guard_init(now_ms);   /* [saver] load + idle timer starts at boot */
    notify_init(now_ms);
    progress_init();
    shortcut_load();

    esp_err_t err = ui_init();
    if (err != ESP_OK) return err;

    load_profiles();
    kick_wifi();

    if (!nav_init(SCREENS, SCR_COUNT)) return ESP_FAIL;
    if (!nav_reset(SCR_BOOT, 0, now_ms)) return ESP_FAIL;

    /* Render-effect tunables: defaults overlaid with settings.ini [fx] (internal-DRAM
     * startup task — flash I/O is safe here). */
    display_fx_cfg_t fxc;
    display_fx_defaults(&fxc);
    storage_kv_load(cyberdeck_settings_ini, app_fx_section, app_fx_fields, &fxc);
    display_fx_set(&fxc);

    /* Plugins (plugin_table.c): settings load, then init.
     * cyberdeck_app_init logs and skips a failing plugin; the deck
     * boots without it. */
    for (int i = 0; i < cyberdeck_plugin_count; i++) {
        const cyberdeck_plugin_t *p = cyberdeck_plugins[i];
        if (p->settings && p->settings_obj)
            storage_kv_load(cyberdeck_settings_ini, p->name,
                            p->settings, p->settings_obj);
        if (p->init && p->init() != ESP_OK)
            ESP_LOGE(TAG, "plugin %s failed to init", p->name);
    }

    ESP_LOGI(TAG, "shell up: %d profile(s), %d plugin(s)",
             app.profile_count, cyberdeck_plugin_count);
    return ESP_OK;
}

bool cyberdeck_app_in_session(void)
{
    return nav_current() == SCR_SESSION || nav_current() == SCR_MENU;
}

#ifdef BUILD_SIMULATOR
const char *cyberdeck_app_debug_screen(void)
{
    return nav_current_name();
}

void cyberdeck_app_debug_stack(char *buf, size_t sz)
{
    nav_debug_stack(buf, sz);
}

bool cyberdeck_app_debug_overlay_contains(const char *text)
{
    return ui_debug_contains(text);
}

bool cyberdeck_app_debug_status_idle(void)
{
    return status_idle();
}
#endif

/* Only the session opens the status page on a swipe down. Arm the
 * swipe while the session is in front. */
static void top_swipe_arm(void)
{
    static int armed = -1;
    const int want = nav_current() == SCR_SESSION ? app.cfg.top_swipe_px : 0;
    if (want == armed || !app.cfg.set_top_swipe) return;
    armed = want;
    app.cfg.set_top_swipe(want);
}

void cyberdeck_app_tick(uint64_t now)
{
    const uint32_t frame = (uint32_t)(now / ANIM_PERIOD_MS);
    const bool next = frame != app.anim_frame;
    app.anim_frame = frame;
    ui_frame(frame);            /* clock for hot-region animation */
    /* A pressed flash ends on its own. A still page draws that frame too. */
    if (next && ui_hot_animating()) nav_invalidate();

    conn_tick(now);              /* mosh: Wi-Fi rejoin, ended-session cleanup */
    status_tick(now);            /* toast expiry + chip announcements */
    app_settings_idle_flush();   /* deferred settings saves, once held pages close */
    session_guard_tick(now);     /* idle + walk-away lock, saver or not */
    notify_tick(now);            /* notifications from the remote */
    progress_tick(now);          /* program status: the top-edge bar */
    shortcut_tick(now);          /* a lone F12 opens the menu */
    top_swipe_arm();

    for (int i = 0; i < cyberdeck_plugin_count; i++) {
        const cyberdeck_plugin_t *p = cyberdeck_plugins[i];
        if (p->tick)       p->tick(now);
        if (p->idle_flush) p->idle_flush();
    }

    nav_frame(now);
}

static uint64_t s_quiet_until;   /* the shell drops touch before this time */
static bool     s_quiet_touch;   /* drop the touch now down to its end */
static bool     s_finger_down;   /* a PRESS came and its end did not yet */

void touch_quiet(uint64_t now, uint32_t ms)
{
    s_quiet_until = now + ms;
    if (s_finger_down) s_quiet_touch = true;
}

/* A dropped PRESS also drops the TAP, LONG_PRESS or RELEASE that ends it. */
static bool touch_dropped(const cyberdeck_input_t *ev, uint64_t now)
{
    const bool quiet = now < s_quiet_until;
    switch (ev->type) {
    case CYBERDECK_INPUT_PRESS:
        s_finger_down = true;
        s_quiet_touch = quiet;
        return quiet;
    case CYBERDECK_INPUT_TAP:
    case CYBERDECK_INPUT_LONG_PRESS:
    case CYBERDECK_INPUT_RELEASE: {
        const bool drop = quiet || s_quiet_touch;
        s_finger_down = false;
        s_quiet_touch = false;
        return drop;
    }
    case CYBERDECK_INPUT_SCROLL:
    case CYBERDECK_INPUT_SWIPE:
        return quiet || s_quiet_touch;
    default:
        return false;
    }
}

uint32_t cyberdeck_app_wait_ms(void)
{
    return progress_island_moving() ? CYBERDECK_WAIT_MOTION_MS
                                    : CYBERDECK_WAIT_IDLE_MS;
}

void cyberdeck_app_handle_input(const cyberdeck_input_t *ev, uint64_t now)
{
    if (!ev) return;

    session_guard_activity(now);   /* every input feeds the idle timer */
    if (touch_dropped(ev, now)) return;

    ui_key_t k = K_NONE;
    if (shortcut_route(ev, now, &k)) return;

    char ch = 0;
    /* Releases and lone modifiers pass through only to the session. */
    const bool edge = ev->type == CYBERDECK_INPUT_HIDKEY &&
                      (ev->act == CYBERDECK_KEY_RELEASE || keys_is_modifier(ev->key));
    const bool key = !edge && (ev->type == CYBERDECK_INPUT_KEY ||
                               ev->type == CYBERDECK_INPUT_HIDKEY);
    if (key && k == K_NONE) k = decode_key(ev, &ch);
    if (key) progress_key(now);

    nav_dispatch_input(ev, k, ch, now);
}
