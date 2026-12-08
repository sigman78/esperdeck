/*
 * app_screens.h — per-screen module surface (internal).
 *
 * Each module exports its nav_screen_t hook table; the id-indexed
 * SCREENS[] table in cyberdeck_app.c maps them. Cross-screen jumps go
 * through the semantic entry points below — thin wrappers that set up
 * intent state and call nav_push/replace/reset.
 */

#pragma once

#include "notif.h"
#include "app_settings.h"
#include "app_internal.h"
#include "ssh_import.h"     /* ssh_import_mode_t */

/* Screen ids — indices into SCREENS[] (cyberdeck_app.c). One
 * compile-time table for every screen, future plugins included; a
 * compiled-out feature stub-swaps its descriptor, never its id. */
typedef enum {
    SCR_BOOT, SCR_HOME, SCR_POWEROFF, SCR_PAIRING, SCR_HOSTKEY,
    SCR_CONNECTING, SCR_SESSION, SCR_MENU, SCR_WIFIPROV,
    SCR_PROFILE, SCR_SSHIMPORT, SCR_UNLOCK, SCR_SAVER, SCR_HOST, SCR_ASK,
    SCR_WIFINET, SCR_WIFIADD, SCR_KBDDEV, SCR_NOTES, SCR_STATUS,
    SCR_COUNT
} scr_id_t;

extern const nav_screen_t boot_screen;

extern const nav_screen_t home_screen, poweroff_screen;
/** Land on HOME (collapses the nav stack — HOME is always the bottom). */
void enter_home(uint64_t now);
/** Session teardown entry: CRT collapse over the dead frame, then HOME. */
void enter_home_after_collapse(uint64_t now);
/** Connect to profile @p idx, or toast when wifi is down. HOME and the
 *  host page share it. */
void connect_checked(int idx, uint64_t now);

/* ---- notifications from the remote (app_notify.c) ---- */

/** Allocate the history. Without memory the feature stays off. */
void notify_init(uint64_t now);
/** Take what the terminal holds, on every shell tick. */
void notify_tick(uint64_t now);
/** The [notify] settings. A set applies at once; app_settings saves. */
void notify_cfg_get(app_notify_cfg_t *c);
void notify_cfg_set(const app_notify_cfg_t *c);
/** The entry on the card and the arrivals it stands in for, or NULL
 *  when no card is up. */
const notif_entry_t *notify_card(int *extra);
/** The text and count notify_card last returned: a card on its way out
 *  draws from it. NULL when the feature is off. */
const notif_entry_t *notify_card_last(int *extra);
/** Take the card down. @p seen marks its entry as read. */
void notify_dismiss(bool seen);
/** Entries that arrived with the terminal hidden, since the last call. */
int notify_take_away(void);
/** History facts; a NULL pointer skips one. False when the mode is Off. */
bool notify_stats(int *count, int *unread, uint32_t *missed);
/** Entry @p i, 0 = newest. NULL when out of range. */
const notif_entry_t *notify_at(int i);
/** The person saw the list: mark all read and drop the return note. */
void notify_mark_read(void);
/** The Clear action: forget every entry and the missed count. */
void notify_clear(void);

/* ---- progress bar (app_progress.c) ---- */

/** Load the [status] settings. */
void progress_init(void);
/** Poll program status and set the bar, on every shell tick. */
void progress_tick(uint64_t now);
/** A key press: in the session it marks results as seen. */
void progress_key(uint64_t now);
/** The [status] settings. A set applies at the next tick. */
void progress_cfg_get(app_status_cfg_t *c);
/* The island over the session (docs/program-status.md). sig changes
 * whenever what it draws changes; 0 while it is down. moving: its spring
 * runs, so the shell wants fast ticks. A tap on it sees a result, or
 * hides any other record until that record changes. */
bool     progress_island_on(void);
bool     progress_island_moving(void);
uint32_t progress_island_sig(void);
void     progress_island_draw(void);
bool     progress_island_hit(int col, int row);
bool     progress_peek_hit(int col, int row);
void     progress_island_tap(uint64_t now);
void progress_cfg_set(const app_status_cfg_t *c);

/* ---- notification history page (app_notes.c) ---- */

extern const nav_screen_t notes_screen;
extern const nav_screen_t status_screen;
void notes_open(uint64_t now);

/* The program status page (app_status.c). */
void status_open(uint64_t now);

/* ---- host page (app_host.c) ---- */
extern const nav_screen_t host_screen;
/** Open the page of profile @p idx (stored or the built-in fallback). */
void enter_host(uint64_t now, int idx);
/** Delete stored profile @p idx with its key files and host pin, each
 *  unless another profile still uses it. Reloads the profile list. A
 *  failed save deletes nothing and returns the error. */
esp_err_t profile_delete_at(int idx);
/** True when stored profile @p idx signs in with a key that no other
 *  stored profile uses. Deleting the profile deletes that key's files. */
bool profile_key_unshared(int idx);

/* ---- saved-network page (app_wifinet.c) ---- */
extern const nav_screen_t wifinet_screen;
/** Open the page of the saved network at position @p idx. */
void enter_wifinet(uint64_t now, int idx);

/* ---- paired-keyboard page and bond helpers (app_kbddev.c) ---- */
#define KBD_BOND_MAX 8
extern const nav_screen_t kbddev_screen;
/** Open the page of the bond at position @p idx of kbd_bonds(). */
void enter_kbddev(uint64_t now, int idx);
/** The bonds, or 0 when the BLE ops have none to give. */
int  kbd_bonds(cyberdeck_ble_bond_t *out, int max);
/** The connected keyboard's address; false when none or no BLE ops. */
bool kbd_connected_addr(uint8_t addr[6]);
bool kbd_is_connected(const cyberdeck_ble_bond_t *b);
/** "A0:B1:C2:D3:E4:F5" (18 bytes), and the bond's name or that address. */
void kbd_addr_str(const uint8_t a[6], char *buf, size_t sz);
void kbd_label(const cyberdeck_ble_bond_t *b, char *buf, size_t sz);

/* ---- by-hand network form (app_wifiadd.c) ---- */
extern const nav_screen_t wifiadd_screen;
void enter_wifiadd(uint64_t now);
/** Wipe the draft SSID and password (app_creds_wipe companion). */
void wifiadd_creds_wipe(void);

/* ---- question page (app_ask.c) ---- */
typedef struct {
    const char *title;            /* "Delete nas?"; copied                 */
    const char *line1, *line2;    /* what happens; copied; may be NULL     */
    const char *verb;             /* the confirming button: "Delete"       */
    uint8_t     accent;           /* OVERLAY_COL_*; 0 = red                */
    void      (*yes)(intptr_t arg, uint64_t now);
    intptr_t    arg;
    /* Optional second answer, a button between Cancel and the verb.
     * Cancel and Esc still only go back. */
    const char *no_verb;
    void      (*no)(intptr_t arg, uint64_t now);
} ask_t;
extern const nav_screen_t ask_screen;
/** Push the question page. The verb pops it, then calls yes(arg, now);
 *  the second answer calls no(arg, now) the same way when set. */
void ask_open(const ask_t *q, uint64_t now);

/* ---- screensaver (app_saver.c, plugin) ---- */
/** The saver screen; the saver plugin pushes it when session_guard says
 *  the deck idles on HOME or the gate pad. Any input pops it. */
extern const nav_screen_t saver_screen;
/** The saver table. The savers that are on take turns on the idle
 *  screen; Setup > Saver ticks them. */
int         saver_count(void);
const char *saver_name(int i);
const char *saver_blurb(int i);
bool        saver_on(int i);
int         saver_on_count(void);
/** Tick or untick saver @p i. False, with no change, for the last
 *  saver that is on. */
bool        saver_toggle(int i);
/** The names of the savers that are on, with commas between: the "on"
 *  value of [saver]. A name that does not fit whole stays out. */
void        saver_on_list(char *buf, size_t sz);
/** The master switch: off, the saver never comes up. */
bool        saver_enabled(void);
void        saver_set_enabled(bool on);

extern const nav_screen_t pairing_screen;
void enter_pairing(uint64_t now);

/* ---- hostkey TOFU modal (app_hostkey.c) ---- */
extern const nav_screen_t hostkey_screen;
/** Enter the prompt for the fingerprint ssh_client just reported. */
void hostkey_open(bool mismatch, uint64_t now);

extern const nav_screen_t unlock_screen;
/** Keystore PIN pad. @p resume_connect: re-arm the connect to
 *  app.conn.active once unlocked (the lazy on-first-key-use trigger). */
void unlock_open(uint64_t now, bool resume_connect);
/** Set-code flow from the menu: create (store absent) or change. */
void unlock_open_setpin(uint64_t now);
/** Remove-keystore flow: prove the code, unwrap keys to plaintext. */
void unlock_open_remove(uint64_t now);
/** DEVICE gate pad (boot/wake/Lock deck): non-skippable, rain-capable. */
void unlock_open_gate(uint64_t now);
/** True while the pad on screen is the non-skippable device gate (and
 *  not mid-derive) — the saver plugin may rain over it. */
bool unlock_is_gate(void);

extern const nav_screen_t connecting_screen, session_screen;
/** The profile snapshot that is connecting or already connected
 *  (hostkey prompt). */
const conn_profile_t *conn_active(void);
/** session_enter() time — the menu's UP clock. */
uint64_t conn_session_start(void);
/** Wipe the snapshot's secret (app_creds_wipe companion). */
void conn_creds_wipe(void);
/** Session housekeeping on every tick, whatever screen is up. */
void conn_tick(uint64_t now);
/** Arm a connect to profile @p idx (snapshots it into the conn state). */
void start_connect(int idx, uint64_t not_before, uint64_t now);
/** Re-arm a connect to the ACTIVE snapshot (unlock-screen resume). */
void connect_resume_active(uint64_t now);
/** Re-arm a connect to the active snapshot, pinning @p fp of key @p type
 *  (hostkey trust). */
void connect_arm_pinned(const char *fp, const char *type, uint64_t now);
/** Session died and we are NOT auto-reconnecting: NO CARRIER + collapse. */
void session_dropped(uint64_t now);
/** Note scrollback activity: raises the right-edge indicator and restarts
 *  its linger timer. Call after any change to the scroll offset. */
void session_scroll_seen(uint64_t now);

/* ---- profile editor (app_profile.c) ---- */
extern const nav_screen_t profile_screen;
/** Open the editor: @p edit_idx = stored profile to edit, -1 = new. */
void enter_profile(uint64_t now, int edit_idx);
/** Wipe the draft's secret (app_creds_wipe companion). */
void profile_creds_wipe(void);

extern const nav_screen_t menu_screen;
/** Open the in-session root menu (F12 / long-press). */
void menu_open(uint64_t now);
/** Encode a key edge against the live terminal modes and send it. */
void session_send_key(const cyberdeck_input_t *ev);

/* ---- the deck's shortcuts (app_shortcut.c) ---- */
/** Read [keys] from settings.ini over the defaults. */
void shortcut_load(void);
/** Open the menu once a lone F12 has waited long enough. */
void shortcut_tick(uint64_t now);
/** Every input passes here first. True when the shortcut took it. A
 *  menu key away from the session comes back in @p k as K_MENU. */
bool shortcut_route(const cyberdeck_input_t *ev, uint64_t now, ui_key_t *k);
/** Open the config hub directly from HOME (no session behind it). */
void menu_open_config(uint64_t now);
/** Open Setup's Status page; Back returns to the caller. */
void menu_open_status(uint64_t now);
/** Switch to menu screen @p sc (menu_screen_t), resetting selection/arm. */
void menu_goto(int sc);
/** Post an action-feedback line under the menu tiles (0 ms = sticky). */
void menu_note(uint64_t now, uint32_t ms, bool live_wifi, const char *text);

/* ---- wifi provisioning (app_wifiprov.c) ---- */
extern const nav_screen_t wifiprov_screen;
void enter_wifiprov(uint64_t now);

/* ---- ssh profile import (app_sshimport.c) ---- */
extern const nav_screen_t sshimport_screen;
void enter_sshimport(uint64_t now, ssh_import_mode_t mode);
