/*
 * ptty_app — the shell: boot, WiFi bring-up, profile picker TUI, BLE
 * pairing, SSH session with host-key pinning, in-session menu.
 * Platform-neutral: the composition root supplies timestamps and input
 * events and calls tick() from its main loop.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "storage.h"    /* conn_profile_t, wifi_profile_t, ble_device_info_t */
#include "storage_kv.h"

/* ---- settings shared with the composition root --------------------------
 * The shell owns settings.ini; main reads [font] at boot, before the shell
 * runs. One definition each (app_settings.c) — rename in one place. */

extern const char pt_settings_ini[];    /* "settings.ini" */
extern const char pt_font_section[];    /* "font"         */

typedef struct { char size[16]; } pt_font_cfg_t;
extern const storage_kv_field_t pt_font_fields[];

/* ---- input events (mirrors input_hal layout; sim builds without it) ----
 * HIDKEY is one key edge: USB HID usage, HID modifier byte, action and
 * lock state. The shell matches its shortcuts first. The session then
 * encodes the rest at the point of send, against live terminal state
 * (docs/keyboard.md). KEY carries raw bytes, from backends that only
 * have bytes (the UART, the simulator's typing steps). */

#define PT_INPUT_KEY        0
#define PT_INPUT_TAP        1
#define PT_INPUT_LONG_PRESS 2
#define PT_INPUT_SCROLL     3
#define PT_INPUT_HIDKEY     4

/* HIDKEY actions. */
#define PT_KEY_PRESS        0
#define PT_KEY_REPEAT       1
#define PT_KEY_RELEASE      2
/* Finger down at x,y. Exactly one of TAP, LONG_PRESS or RELEASE follows.
 * Feedback only: a screen acts on the TAP, never on the PRESS. */
#define PT_INPUT_PRESS      5
#define PT_INPUT_RELEASE    6
/* A press at the top edge dragged down (x,y = the press). It comes
 * between the PRESS and its RELEASE. */
#define PT_INPUT_SWIPE      7

/* Height of the top-edge strip where a swipe down starts, in pixels:
 * about one text row at the largest font. */
#define PT_TOP_SWIPE_PX     32

typedef struct {
    uint8_t  type;
    uint8_t  len;       /* KEY: bytes in buf */
    uint8_t  buf[8];
    uint8_t  key;       /* HIDKEY: USB HID usage ID */
    uint8_t  mods;      /* HIDKEY: HID modifier byte */
    uint8_t  act;       /* HIDKEY: PT_KEY_* */
    uint8_t  locks;     /* HIDKEY: PT_KBD_LOCK_* at the event */
    uint16_t x, y;      /* touch pixel coords */
    int16_t  dy;        /* SCROLL: pixels since the last event, down positive */
} pt_input_t;

/* Capability services (extensibility item 5b). A service is a named
 * ops struct. The composition root registers it for a capability that
 * may be absent on a platform (BLE on the simulator). The shell and
 * plugins resolve optional dependencies by name, instead of growing a
 * typed field per capability in this config. The array and every ops
 * struct it points at must outlive the app — pass statics. */

#define PT_SVC_BLE_KEYBOARD "ble-keyboard"  /* pt_ble_ops_t      */
#define PT_SVC_PRESENCE     "presence"      /* pt_presence_ops_t */

typedef struct {
    const char *name;   /* PT_SVC_* */
    const void *ops;    /* the capability's ops struct (type per name) */
} pt_service_t;

/** The ops registered under @p name, or NULL where the platform has none.
 *  Valid after pt_app_init(); the caller casts to the ops type the
 *  name documents. */
const void *pt_service(const char *name);

/* BLE keyboard service (PT_SVC_BLE_KEYBOARD). States mirror the
 * input component's ble_state_t. The shell is platform-neutral and
 * cannot see that header. So main.c (the one file that sees both)
 * static-asserts the two enums stay in step. */

typedef enum {
    PT_BLE_IDLE = 0,      /* stack up, not scanning               */
    PT_BLE_RECONNECT,     /* scanning for a known (bonded) device */
    PT_BLE_PAIRING_SCAN,  /* scanning for any HID device          */
    PT_BLE_CONNECTING,    /* connection in progress               */
    PT_BLE_CONNECTED,     /* keyboard active, input flowing       */
} pt_ble_state_t;

/* Keyboard lock toggles reported by get_locks (mirrors the input
 * component's BLE_KBD_LOCK_* bits; pinned in main.c). */
#define PT_KBD_LOCK_CAPS 0x01u
#define PT_KBD_LOCK_NUM  0x02u

/* One bonded keyboard; name is "" when the deck has none. */
typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    char    name[32];
} pt_ble_bond_t;

typedef struct {
    pt_ble_state_t (*get_state)(void);
    void (*enter_pairing)(void);
    void (*exit_pairing)(void);
    int  (*get_scan_results)(ble_device_info_t *out, int max);
    void (*select_device)(const uint8_t addr[6], uint8_t addr_type);
    const char *(*get_name)(void);   /* connected device name, "" if none */
    void (*forget)(void);            /* wipe all bonds (recover a bad store) */
    uint8_t (*get_locks)(void);      /* PT_KBD_LOCK_* bitmask */
    int  (*bonds)(pt_ble_bond_t *out, int max);   /* count written */
    bool (*connected_addr)(uint8_t addr[6]);   /* false when not connected */
    void (*forget_device)(const uint8_t addr[6], uint8_t addr_type);
} pt_ble_ops_t;

/* Prototype policy input for PT_SVC_PRESENCE (docs/feat-ideas.md
 * §8b tier A). Presence gates behavior; it is never key material. Enroll
 * states mirror the input component's ble_presence_enroll_t (same
 * static-assert pin in main.c). */

typedef enum {
    PT_ENROLL_IDLE = 0,     /* not advertising                    */
    PT_ENROLL_ADVERTISING,  /* waiting for the phone to pair      */
    PT_ENROLL_DONE_NOW,     /* pairing just completed (transient) */
} pt_enroll_state_t;

typedef struct {
    bool     (*enrolled)(void);
    bool     (*present)(void);        /* resolved sighting < ~45 s ago     */
    /* is_near is true when present AND RSSI clears the near gate. It
     * avoids the name `near`: windows.h defines that legacy keyword,
     * breaking MSVC. */
    bool     (*is_near)(void);
    uint32_t (*age_ms)(void);         /* ms since last sighting, ~0 = now  */
    int      (*rssi)(void);           /* smoothed, 0 = none yet            */
    void     (*enroll_start)(void);   /* advertise for phone pairing       */
    void     (*enroll_stop)(void);
    pt_enroll_state_t (*enroll_state)(void);
    void     (*forget)(void);
} pt_presence_ops_t;

typedef struct {
    uint64_t boot_delay_ms;       /* splash hold before the shell appears  */
    uint64_t ssh_retry_delay_ms;  /* auto-reconnect backoff                */
    bool     auto_reconnect;      /* reconnect a dropped session           */
    const char *version;          /* firmware version shown in the header  */

    /* Fallbacks when storage holds no profiles (Kconfig / argv). May be
     * NULL/empty. A non-empty fallback_host appears in the picker as
     * profile "(default)". */
    const char *fallback_host;
    uint16_t    fallback_port;
    const char *fallback_user;
    const char *fallback_password;
    const char *fallback_wifi_ssid;
    const char *fallback_wifi_password;

    /* Capability services present on this platform (see pt_service
     * above). NULL/0 = none — every capability degrades to absent. */
    const pt_service_t *services;
    int n_services;

    /* Arm/disarm the right-edge scroll strip, in pixels (0 = off). Same
     * seam as the services above. The shell states what it wants, and
     * the platform owns the touch driver. ptty_app therefore never
     * depends on `input`. NULL where there is no touch panel — the
     * simulator drives the gesture from its own mouse handling. */
    void (*set_scroll_edge)(int width_px);
    int  scroll_edge_px;              /* strip width when the gesture is on */
    /* Arm/disarm the top-edge swipe down, in pixels (0 = off). The shell
     * arms it while the session is in front. */
    void (*set_top_swipe)(int edge_px);
    int  top_swipe_px;                /* strip height when armed */
} pt_app_config_t;

/**
 * Initialize the shell. Call after display/vterm/storage/wifi/ssh init.
 * Loads profiles, kicks the WiFi connect cycle, shows the boot status.
 */
esp_err_t pt_app_init(const pt_app_config_t *cfg, uint64_t now_ms);

/** Drive the state machine; call every main-loop iteration (>=10 Hz). */
void pt_app_tick(uint64_t now_ms);

/* Main-loop input waits: idle, and while something on screen moves. */
#define PT_WAIT_IDLE_MS    50
#define PT_WAIT_MOTION_MS  16

/** How long the main loop may wait for input before the next tick. */
uint32_t pt_app_wait_ms(void);

/** Feed one input event (keyboard bytes or touch). */
void pt_app_handle_input(const pt_input_t *ev, uint64_t now_ms);

/** True while an SSH session is active and forwards bytes. */
bool pt_app_in_session(void);

#ifdef BUILD_SIMULATOR
/* Simulator-only regression hooks; not part of the device/plugin API. */
const char *pt_app_debug_screen(void);
/* The nav stack, bottom first, as comma-joined screen names. */
void pt_app_debug_stack(char *buf, size_t sz);
bool pt_app_debug_overlay_contains(const char *text);
/* True when no chip announcement is live or waiting, and the first one
 * has had its turn. The drive's settle step waits on it. */
bool pt_app_debug_status_idle(void);
/* The notification history as "kept,unread,missed". */
void pt_app_debug_notes(char *buf, size_t sz);
/* The progress bar: "off", "TONE,PERMILLE" or "TONE,moving". */
void pt_app_debug_bar(char *buf, size_t sz);
/* The island: "off" or "SLOT,WIDTH,wide|compact" (its target). */
void pt_app_debug_island(char *buf, size_t sz);
/* The tree peek: "off" or its target rows. */
void pt_app_debug_peek(char *buf, size_t sz);
/* A session with no transport to the first host, or its drop. */
void pt_app_debug_session(bool up, uint64_t now);
/* Put the saver called @p name up at once. False for an unknown name. */
bool pt_app_debug_saver(const char *name, uint64_t now);
/* Name of the saver on screen; "" when the saver is not up. */
const char *pt_app_debug_saver_name(void);
#endif
