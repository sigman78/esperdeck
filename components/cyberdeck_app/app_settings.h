/*
 * app_settings.h — the shell's settings tables (internal): one kv table
 * per settings.ini section, schema and defaults live with the owner.
 * The file name and the [font] contract are public (cyberdeck_app.h) —
 * main reads [font] at boot. All names defined once, in app_settings.c.
 */

#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"       /* provides CONFIG_INPUT_TOUCH_SCROLL (sim: -D flag) */
#endif

#include "cyberdeck_app.h"   /* cyberdeck_settings_ini, the font contract */
#include "display_fx.h"
#include "storage_kv.h"
#include <stdbool.h>
#include <stdint.h>

/* [fx] — display_fx_cfg_t; pre-fill with display_fx_defaults(), the
 * apply path range-clamps, so the table carries no ranges. */
extern const char app_fx_section[];
extern const storage_kv_field_t app_fx_fields[];

/* [saver] — idle minutes; doubles as the auto-lock interval. enabled
 * off keeps the saver down; the idle lock still runs. on lists the
 * savers of app_saver.c that take turns: "rain,snow". */
#define APP_SAVER_DEFAULT_MIN 3u
typedef struct { uint32_t idle_min; bool enabled; char on[96]; } app_saver_cfg_t;
extern const char app_saver_section[];
extern const storage_kv_field_t app_saver_fields[];

/* [notify] — notifications from the remote. mode is a notif_mode_t.
 * popup_s is the card time in seconds; 0 keeps the card until a tap. */
#define APP_NOTIFY_DEFAULT_MODE    2
#define APP_NOTIFY_DEFAULT_POPUP_S 8
typedef struct { uint8_t mode; uint8_t popup_s; } app_notify_cfg_t;
extern const char app_notify_section[];
extern const storage_kv_field_t app_notify_fields[];

/* [status] — program status display. bar: the progress bar along the
 * top edge. wait and result: how long a blocked record and a result
 * keep the bar and the island, an app_show_t. line: the island, an
 * island_mode_t. peek: the tree peek under the island. */
typedef enum { APP_SHOW_STAY, APP_SHOW_BRIEF, APP_SHOW_SILENT, APP_SHOW_N } app_show_t;
typedef struct {
    bool    bar;
    uint8_t wait, result, line;
    bool    peek;
} app_status_cfg_t;
extern const char app_keys_section[];
extern const char app_status_section[];
extern const storage_kv_field_t app_status_fields[];

/* [touch] — gesture toggles. */
typedef struct { bool scroll; } app_touch_cfg_t;
extern const char app_touch_section[];
extern const storage_kv_field_t app_touch_fields[];

/* [wifi] — seeded: true after the Kconfig fallback seed ran. */
typedef struct { bool seeded; } app_wifi_cfg_t;
extern const char app_wifi_section[];
extern const storage_kv_field_t app_wifi_fields[];

/* Register settings.ini for factory reset; call once at init. */
void app_settings_register_reset(void);

/* Value choice and deferred persistence for the menu's tunable items
 * (extensibility item 3). The owning page defers writes while it stays
 * open. A flash write pauses the render ISR for the cache-off window,
 * landing a visible hiccup on the keypress. The app tick flushes the
 * write once the hold lifts, so forced exits still save. */

typedef enum {
    APP_FX_SCAN, APP_FX_MONO, APP_FX_BOLD, APP_FX_WOBBLE,
#if DISPLAY_FX_ROW_GLOW
    APP_FX_GLOW, APP_FX_DECAY,
#endif
    APP_FX_WIPE, APP_FX_COLLAPSE, APP_FX_STATIC,
} app_fx_tunable_t;

/* Each tunable is an ordered table of quantized presets (settings.ini
 * keeps byte-granular control; index() snaps hand-edited values to the
 * nearest preset). set() applies live and previews the event effects;
 * the flash write stays deferred. count/index/set is the Slider/Stepper
 * contract (ui-spec). */
int         app_settings_fx_count(app_fx_tunable_t t);
int         app_settings_fx_index(app_fx_tunable_t t);
const char *app_settings_fx_label(app_fx_tunable_t t, int idx);
void        app_settings_fx_set(app_fx_tunable_t t, int idx);

/* Saver and lock timeout: the steps 1/3/5/10/30 min. The index is -1 for
 * a hand-edited value that is no step. */
int         app_settings_saver_count(void);
int         app_settings_saver_index(void);
const char *app_settings_saver_label(int idx);
void        app_settings_saver_set(int idx);
bool        app_settings_saver_toggle(int idx);
void        app_settings_saver_enable_flip(void);

#if CONFIG_INPUT_TOUCH_SCROLL
void        app_settings_touch_toggle(void);
#endif

/* Notifications: the mode (off, quiet, popup) and the card time (4 s,
 * 8 s, 15 s, stay). The index is -1 for a hand-edited value that is no
 * step. */
typedef enum { APP_NOTIFY_MODE, APP_NOTIFY_TIME } app_notify_tunable_t;
int         app_settings_notify_count(app_notify_tunable_t t);
int         app_settings_notify_index(app_notify_tunable_t t);
const char *app_settings_notify_label(app_notify_tunable_t t, int idx);
void        app_settings_notify_set(app_notify_tunable_t t, int idx);

/* The progress bar switch: flips [status] bar. */
void        app_settings_bar_toggle(void);
bool        app_settings_bar_on(void);

/* The tree peek switch: flips [status] peek. */
void        app_settings_peek_toggle(void);
bool        app_settings_peek_on(void);

/* The status page's picks: Needs you and Result take an app_show_t,
 * Status line an island_mode_t. */
typedef enum { APP_STATUS_WAIT, APP_STATUS_RESULT, APP_STATUS_LINE } app_status_pick_t;
int         app_settings_status_get(app_status_pick_t p);
void        app_settings_status_set(app_status_pick_t p, int show);

enum { APP_SETTINGS_HOLD_FX = 1 << 0, APP_SETTINGS_HOLD_SYS = 1 << 1 };
/* Defer dirty writes for the given groups (the menu sets this while the
 * EFFECTS/SYSTEM page is open; 0 releases everything). */
void app_settings_hold(uint8_t mask);
/* Write whatever is dirty and not held. Call from the app tick. */
void app_settings_idle_flush(void);
/* Forget pending writes (factory reset must not resurrect the file). */
void app_settings_dirty_discard(void);
