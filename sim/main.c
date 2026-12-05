/*
 * sim/main.c — host composition root.
 *
 * SDL event pumping and host key translation live here. The shell is the
 * same cyberdeck_app code that runs on the device. It covers the profile
 * picker, session flow, and menus. BLE is not available on the host
 * (ble = NULL); the SDL keyboard stands in for the BLE keyboard.
 *
 * Controls: F12 opens the in-session menu. Alt+Enter changes the window
 * scale. Left-click acts as touch: tap on release under 300 ms, long-press
 * at 500 ms or more, matching GT911 timing. Right-click acts as an
 * instant long-press.
 */

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "cyberdeck_app.h"
#include "display.h"
#include "display_fx.h"
#include "font.h"
#include "keystore_cli.h"
#include "ssh_client.h"
#include "storage.h"
#include "storage_sim.h"
#include "vterm.h"
#include "keys.h"
#include "mosh_debug.h"
#include "wifi_manager.h"


/* SDL modifier state → the HID modifier byte the input event carries.
 * Bit0 LCtrl, bit1 LShift, bit2 LAlt, bit3 LGUI; bits 4-7 the right. */
static uint8_t sdl_to_hidmods(SDL_Keymod mod)
{
    return (uint8_t)(((mod & KMOD_LCTRL)  ? 0x01u : 0u) |
                     ((mod & KMOD_LSHIFT) ? 0x02u : 0u) |
                     ((mod & KMOD_LALT)   ? 0x04u : 0u) |
                     ((mod & KMOD_LGUI)   ? 0x08u : 0u) |
                     ((mod & KMOD_RCTRL)  ? 0x10u : 0u) |
                     ((mod & KMOD_RSHIFT) ? 0x20u : 0u) |
                     ((mod & KMOD_RALT)   ? 0x40u : 0u) |
                     ((mod & KMOD_RGUI)   ? 0x80u : 0u));
}

static uint8_t sdl_to_locks(SDL_Keymod mod)
{
    return (uint8_t)(((mod & KMOD_CAPS) ? CYBERDECK_KBD_LOCK_CAPS : 0u) |
                     ((mod & KMOD_NUM)  ? CYBERDECK_KBD_LOCK_NUM  : 0u));
}

/* One key edge. SDL takes its scancodes from the USB HID usage tables.
 * So a scancode IS the usage that the BLE backend posts on the device. */
static void send_key_edge(uint8_t usage, uint8_t mods, uint8_t locks,
                          uint8_t act, uint64_t now)
{
    cyberdeck_input_t ev = { .type = CYBERDECK_INPUT_HIDKEY, .key = usage,
                             .mods = mods, .act = act, .locks = locks };
    cyberdeck_app_handle_input(&ev, now);
}

/* A whole key stroke, for the drive script. */
static void send_hidkey(uint8_t usage, uint8_t mods, uint64_t now)
{
    send_key_edge(usage, mods, 0, CYBERDECK_KEY_PRESS, now);
    send_key_edge(usage, mods, 0, CYBERDECK_KEY_RELEASE, now);
}

static void send_key_bytes(const char *seq, size_t len, uint64_t now)
{
    if (!seq || len == 0 || len > 8) return;
    cyberdeck_input_t ev = { .type = CYBERDECK_INPUT_KEY, .len = (uint8_t)len };
    memcpy(ev.buf, seq, len);
    cyberdeck_app_handle_input(&ev, now);
}

/*
 * Mouse → touch emulation mirrors the GT911 state machine in
 * touch_input.c. A tap is a press and release within TAP_MAX_MS. A
 * long-press fires while still held at LONG_PRESS_MS. A release in
 * between lands in the dead zone and posts nothing. Events carry the
 * press-down position, mapped from window to framebuffer space, since
 * the window can scale or resize. Right-click skips the hold and posts
 * a long-press immediately.
 */
#define TOUCH_TAP_MAX_MS    300
#define TOUCH_LONG_PRESS_MS 500
/* Matches SCROLL_START_PX in touch_input.c — the travel that turns an edge
 * press into a drag rather than a tap. */
#define TOUCH_SCROLL_START_PX 12
/* Matches SWIPE_START_PX: the travel down that makes a top-edge swipe. */
#define TOUCH_SWIPE_START_PX 48

typedef enum {
    TOUCH_IDLE, TOUCH_TOUCHING, TOUCH_SCROLLING, TOUCH_WAITING_LIFT
} touch_state_t;

static touch_state_t touch_state = TOUCH_IDLE;
static uint64_t      touch_start;
static uint16_t      touch_x, touch_y;

static void send_touch(uint8_t type, uint16_t x, uint16_t y, uint64_t now)
{
    cyberdeck_input_t ev = { .type = type, .x = x, .y = y };
    cyberdeck_app_handle_input(&ev, now);
}

/* Finger down and up in framebuffer pixels; the mouse handlers and the
 * drag: drive step share them. */
static void touch_down(uint16_t x, uint16_t y, uint64_t now)
{
    if (touch_state != TOUCH_IDLE) return;
    touch_x     = x;
    touch_y     = y;
    touch_start = now;
    touch_state = TOUCH_TOUCHING;
    send_touch(CYBERDECK_INPUT_PRESS, x, y, now);
}

static void touch_up(uint64_t now)
{
    if (touch_state == TOUCH_TOUCHING && now - touch_start < TOUCH_TAP_MAX_MS)
        send_touch(CYBERDECK_INPUT_TAP, touch_x, touch_y, now);
    else if (touch_state == TOUCH_TOUCHING)
        send_touch(CYBERDECK_INPUT_RELEASE, touch_x, touch_y, now);
    touch_state = TOUCH_IDLE;
}

static void touch_mouse_down(const SDL_MouseButtonEvent *b, uint64_t now)
{
    uint16_t x, y;
    display_window_to_fb(b->x, b->y, &x, &y);

    if (b->button == SDL_BUTTON_RIGHT) {
        send_touch(CYBERDECK_INPUT_LONG_PRESS, x, y, now);
        return;
    }
    if (b->button != SDL_BUTTON_LEFT || touch_state != TOUCH_IDLE) return;
    SDL_CaptureMouse(SDL_TRUE);  /* see the release even outside the window */
    touch_down(x, y, now);
}

static void touch_mouse_up(const SDL_MouseButtonEvent *b, uint64_t now)
{
    if (b->button != SDL_BUTTON_LEFT || touch_state == TOUCH_IDLE) return;
    SDL_CaptureMouse(SDL_FALSE);
    touch_up(now);
}

/* Right-edge scroll drag mirrors touch_input.c's STATE_SCROLLING. A press that
 * starts in the strip and travels vertically turns into a stream of SCROLL
 * events. It replaces the tap the press would otherwise have been. The
 * shell arms this through sim_set_scroll_edge (the cfg.set_scroll_edge
 * seam). The menu toggle then governs the simulator exactly as it governs
 * the panel. */
static int      s_scroll_edge_px = 0;
static uint16_t s_scroll_last_y;

static void sim_set_scroll_edge(int width_px)
{
    s_scroll_edge_px = width_px < 0 ? 0 : width_px;
}

/* Top-edge swipe, mirroring touch_input.c: armed through cfg.set_top_swipe. */
static int s_top_swipe_px = 0;

static void sim_set_top_swipe(int edge_px)
{
    s_top_swipe_px = edge_px < 0 ? 0 : edge_px;
}

/* Mouse wheel → scroll, sim-only. The panel has no wheel. This rides the
 * same SCROLL event as the edge drag rather than inventing a second path.
 * The code reports one notch as a cell of travel. The shell then scales
 * that by the configured drag speed exactly as it scales a finger. SDL
 * gives positive y for a push away from you. That should show older
 * lines, the same direction as dragging the content down. */
static void mouse_wheel(const SDL_MouseWheelEvent *w, uint64_t now)
{
    if (!w->y) return;
    int notches = w->y;
#if SDL_VERSION_ATLEAST(2, 0, 4)
    if (w->direction == SDL_MOUSEWHEEL_FLIPPED) notches = -notches;
#endif
    cyberdeck_input_t ev = {
        .type = CYBERDECK_INPUT_SCROLL,
        .dy   = (int16_t)(notches * font_height()),
    };
    cyberdeck_app_handle_input(&ev, now);
}

static void touch_move(uint16_t x, uint16_t y, uint64_t now)
{
    if (touch_state != TOUCH_TOUCHING && touch_state != TOUCH_SCROLLING) return;

    if (touch_state == TOUCH_TOUCHING) {
        const int dy = (int)y - (int)touch_y;
        if (s_scroll_edge_px > 0 &&
            (int)touch_x >= DISPLAY_WIDTH - s_scroll_edge_px) {
            if (dy > -TOUCH_SCROLL_START_PX && dy < TOUCH_SCROLL_START_PX) return;
            s_scroll_last_y = y;
            touch_state     = TOUCH_SCROLLING;
            send_touch(CYBERDECK_INPUT_RELEASE, touch_x, touch_y, now);
        } else if ((int)touch_y < s_top_swipe_px && dy >= TOUCH_SWIPE_START_PX) {
            send_touch(CYBERDECK_INPUT_SWIPE, touch_x, touch_y, now);
            send_touch(CYBERDECK_INPUT_RELEASE, touch_x, touch_y, now);
            touch_state = TOUCH_WAITING_LIFT;
        }
        return;
    }

    if (y == s_scroll_last_y) return;
    cyberdeck_input_t ev = {
        .type = CYBERDECK_INPUT_SCROLL,
        .x    = x,
        .y    = y,
        .dy   = (int16_t)((int)y - (int)s_scroll_last_y),
    };
    s_scroll_last_y = y;
    cyberdeck_app_handle_input(&ev, now);
}

static void touch_mouse_motion(const SDL_MouseMotionEvent *m, uint64_t now)
{
    uint16_t x, y;
    display_window_to_fb(m->x, m->y, &x, &y);
    touch_move(x, y, now);
}

static void touch_tick(uint64_t now)
{
    if (touch_state == TOUCH_TOUCHING &&
        now - touch_start >= TOUCH_LONG_PRESS_MS) {
        send_touch(CYBERDECK_INPUT_LONG_PRESS, touch_x, touch_y, now);
        touch_state = TOUCH_WAITING_LIFT;
    }
}

/* -------------------------------------------------------------------------
 * --drive "tap:x,y|key:enter|expect:home|shot:menu.bmp|wait:800|quit" —
 * scripted input for UI screenshot automation and regression runs
 * (framebuffer pixel coords; key names: enter, esc, tab, bs (backspace),
 * up/down/left/right, f12, sbup/sbdn for scrollback paging, or a single
 * character; type:TEXT sends TEXT one character at a time).
 * chord:Shift+Tab presses and releases one key with modifiers, named as
 * in [keys]; it takes no gap. down:KEY and up:KEY send one edge;
 * rep:KEY sends one auto-repeat.
 * expect-sent:TEXT checks the bytes the
 * session sent since the last expect-sent (session:up only). wifi:up,
 * wifi:down and wifi:fail set the mocked link; wifi:rssi:N its signal.
 * With --fake-ble, kbd:up and kbd:down link the keyboard; kbd:caps and
 * kbd:num flip its locks. settle waits until the
 * status chips stop announcing. expect-no-text:TEXT fails when the
 * overlay still shows TEXT. expect-stack:a,b checks the whole nav
 * stack, bottom first. expect-cursor:on|off checks whether the terminal
 * cursor would draw. feed:TEXT hands TEXT to the terminal as remote
 * output (\e is ESC, \a is BEL, \xHH is one byte). expect-term:TEXT
 * checks that a terminal row holds TEXT; expect-no-term:TEXT that none
 * does. expect-title:TEXT
 * checks the window title the remote set; no TEXT means none.
 * expect-notes:K,U,M checks the notification history: kept, unread
 * and missed. expect-status:S,P,M checks the most urgent program status
 * record. S is the state, with /kind when blocked has one. P is the
 * percent (-1 = none). M is how many more records exist. "none" means
 * no record.
 * expect-bar:off|TONE,PERMILLE|TONE,moving checks the progress bar the
 * shell last set. expect-scrolled:on|off checks whether the view is
 * paged back into the scrollback. session:up
 * opens a session with no transport to the first host; session:drop
 * drops it. Touch
 * steps: tap, hold (long press), press and release. drag:X,Y,X1,Y1
 * presses at X,Y, moves to X1,Y1 and lifts. It takes the gesture path
 * of the mouse (edge scroll, top swipe). Expectations
 * exit nonzero on mismatch; quit exits 0. Steps fire 450 ms apart
 * (wait:N overrides the gap; feed and shot take none), starting 2.5 s
 * after boot. Each step
 * injects through the same paths as real input. Sim-only test hook.
 *
 * --headless: no window, virtual clock; sleep:N waits N real ms.
 * --no-fx: display effects off. --fake-ble: a canned BLE keyboard service.
 * Details: docs/DEVELOPMENT.md.
 * ---------------------------------------------------------------------- */
static const char *s_drive      = NULL;
static uint64_t    s_drive_next = 0;
static bool        s_headless   = false;
static uint64_t    s_vnow       = 0;      /* headless deck time, ms */

#define HEADLESS_STEP_MS 16

static uint64_t sim_now(void)
{
    return s_headless ? s_vnow : SDL_GetTicks64();
}

/* --fake-ble: a keyboard service with two canned keyboards, so the pairing
 * page runs on the host. Results show 3 s after the scan starts. */
static bool     s_fake_ble;
static bool     s_fake_scan;
static bool     s_fake_up;
static uint8_t  s_fake_locks;
static uint64_t s_fake_since;

static cyberdeck_ble_state_t fake_ble_state(void)
{
    if (s_fake_up) return CYBERDECK_BLE_CONNECTED;
    return s_fake_scan ? CYBERDECK_BLE_PAIRING_SCAN : CYBERDECK_BLE_IDLE;
}

static void fake_ble_enter(void)
{
    s_fake_scan = true;
    s_fake_since = sim_now();
}

static void fake_ble_exit(void) { s_fake_scan = false; }

static int fake_ble_results(ble_device_info_t *out, int max)
{
    static const char *const names[2] = { "Keychron K2", "Logitech K380" };
    if (!s_fake_scan || sim_now() - s_fake_since < 3000) return 0;
    const int n = max < 2 ? max : 2;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof out[i]);
        out[i].addr[5] = (uint8_t)(0xA0 + i);
        out[i].addr_type = (uint8_t)i;
        snprintf(out[i].name, sizeof out[i].name, "%s", names[i]);
    }
    return n;
}

static void fake_ble_select(const uint8_t addr[6], uint8_t addr_type)
{
    (void)addr; (void)addr_type;
}

static const char *fake_ble_name(void) { return s_fake_up ? "Keychron K2" : ""; }
static uint8_t fake_ble_locks(void) { return s_fake_up ? s_fake_locks : 0; }

/* Two canned bonds; the first is the keyboard kbd:up links. Addresses are
 * little-endian like NimBLE's, so they read A0:00:... on screen. */
static cyberdeck_ble_bond_t s_fake_bonds[2] = {
    { .addr = { [5] = 0xA0 }, .addr_type = 0, .name = "Keychron K2" },
    { .addr = { [5] = 0xA1 }, .addr_type = 1, .name = "Logitech K380" },
};
static int s_fake_nbonds = 2;

static int fake_ble_bonds(cyberdeck_ble_bond_t *out, int max)
{
    const int n = s_fake_nbonds < max ? s_fake_nbonds : max;
    for (int i = 0; i < n; i++) out[i] = s_fake_bonds[i];
    return n;
}

static bool fake_ble_connected_addr(uint8_t addr[6])
{
    if (!s_fake_up) return false;
    memcpy(addr, s_fake_bonds[0].addr, 6);
    return true;
}

static void fake_ble_forget_device(const uint8_t addr[6], uint8_t addr_type)
{
    (void)addr_type;
    for (int i = 0; i < s_fake_nbonds; i++) {
        if (memcmp(s_fake_bonds[i].addr, addr, 6) != 0) continue;
        if (i == 0) s_fake_up = false;
        for (int j = i; j + 1 < s_fake_nbonds; j++)
            s_fake_bonds[j] = s_fake_bonds[j + 1];
        s_fake_nbonds--;
        return;
    }
}

static void fake_ble_forget(void)
{
    s_fake_nbonds = 0;
    s_fake_up = false;
}

static const cyberdeck_ble_ops_t s_fake_ble_ops = {
    .bonds = fake_ble_bonds, .connected_addr = fake_ble_connected_addr,
    .forget_device = fake_ble_forget_device,
    .get_state = fake_ble_state, .enter_pairing = fake_ble_enter,
    .exit_pairing = fake_ble_exit, .get_scan_results = fake_ble_results,
    .select_device = fake_ble_select, .get_name = fake_ble_name,
    .forget = fake_ble_forget, .get_locks = fake_ble_locks,
};

static const cyberdeck_service_t s_fake_services[] = {
    { CYBERDECK_SVC_BLE_KEYBOARD, &s_fake_ble_ops },
};

static void drive_key(const char *name, uint64_t now)
{
    /* HID left-shift bit — sbup/sbdn are Shift+PgUp/PgDn on a keyboard. */
    const uint8_t SHIFT = 0x02;

    const char *seq = NULL;
    char one[2] = { 0, 0 };
    if      (!strcmp(name, "enter")) seq = "\r";
    else if (!strcmp(name, "esc"))   seq = "\x1b";
    else if (!strcmp(name, "tab"))   seq = "\t";
    else if (!strcmp(name, "bs"))    seq = "\x7f";
    else if (name[0] && !name[1])    { one[0] = name[0]; seq = one; }
    /* Special keys travel as HID usages (SDL scancodes ARE the usages). */
    else if (!strcmp(name, "up"))    send_hidkey(SDL_SCANCODE_UP,    0, now);
    else if (!strcmp(name, "down"))  send_hidkey(SDL_SCANCODE_DOWN,  0, now);
    else if (!strcmp(name, "right")) send_hidkey(SDL_SCANCODE_RIGHT, 0, now);
    else if (!strcmp(name, "left"))  send_hidkey(SDL_SCANCODE_LEFT,  0, now);
    else if (!strcmp(name, "f12"))   send_hidkey(SDL_SCANCODE_F12,   0, now);
    /* Scrollback paging — the deck keeps these rather than forwarding. */
    else if (!strcmp(name, "sbup"))  send_hidkey(SDL_SCANCODE_PAGEUP,   SHIFT, now);
    else if (!strcmp(name, "sbdn"))  send_hidkey(SDL_SCANCODE_PAGEDOWN, SHIFT, now);
    if (seq) send_key_bytes(seq, strlen(seq), now);
}

/* chord:Super+S presses and releases one key with its modifiers, under
 * the fake keyboard's locks (kbd:caps, kbd:num). down: and up: send one
 * edge each. */
static void drive_chord(const char *name, bool down, bool up, uint64_t now)
{
    keys_chord_t c;
    if (!keys_chord_parse(name, &c)) {
        fprintf(stderr, "drive: bad chord '%s'\n", name);
        exit(6);
    }
    const uint8_t mods = (uint8_t)(((c.mods & KEYS_MOD_CTRL)  ? 0x01u : 0u) |
                                   ((c.mods & KEYS_MOD_SHIFT) ? 0x02u : 0u) |
                                   ((c.mods & KEYS_MOD_ALT)   ? 0x04u : 0u) |
                                   ((c.mods & KEYS_MOD_SUPER) ? 0x08u : 0u));
    if (down) send_key_edge(c.usage, mods, s_fake_locks, CYBERDECK_KEY_PRESS, now);
    if (up)   send_key_edge(c.usage, mods, s_fake_locks, CYBERDECK_KEY_RELEASE, now);
    if (!down && !up)
        send_key_edge(c.usage, mods, s_fake_locks, CYBERDECK_KEY_REPEAT, now);
}

/* mod-down:N / mod-up:N press or release modifier key N alone. N is the
 * HID bit: 0 LCtrl, 1 LShift, 2 LAlt, 3 LGUI, 4-7 the right ones. The
 * modifier byte includes the edge. */
static uint8_t s_fake_mods;

static void drive_mod(const char *arg, bool down, uint64_t now)
{
    const int b = atoi(arg);
    if (b < 0 || b > 7) {
        fprintf(stderr, "drive: bad modifier '%s'\n", arg);
        exit(6);
    }
    if (down) s_fake_mods |= (uint8_t)(1u << b);
    else      s_fake_mods &= (uint8_t)~(1u << b);
    send_key_edge((uint8_t)(0xE0 + b), s_fake_mods, s_fake_locks,
                  down ? CYBERDECK_KEY_PRESS : CYBERDECK_KEY_RELEASE, now);
}

/* feed:TEXT escapes. A step cannot hold '|', so \x7c stands in. */
static size_t drive_unescape(const char *in, char *out)
{
    size_t n = 0;
    while (*in) {
        char c = *in++;
        if (c == '\\' && *in) {
            const char e = *in++;
            if      (e == 'e') c = 0x1b;
            else if (e == 'a') c = 0x07;
            else if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 'x' && in[0] && in[1]) {
                const char hex[3] = { in[0], in[1], 0 };
                c = (char)strtoul(hex, NULL, 16);
                in += 2;
            } else c = e;
        }
        out[n++] = c;
    }
    return n;
}

static void drive_tick(uint64_t now)
{
    if (!s_drive || now < s_drive_next) return;
    if (!*s_drive) {
        /* A window stays up for a look. A headless run has no viewer. */
        if (s_headless) exit(0);
        return;
    }
    char step[64];
    const char *bar = strchr(s_drive, '|');
    size_t n = bar ? (size_t)(bar - s_drive) : strlen(s_drive);
    if (n >= sizeof(step)) n = sizeof(step) - 1;
    memcpy(step, s_drive, n);
    step[n] = '\0';

    /* settle: hold the script until the chips stop announcing. */
    if (!strcmp(step, "settle") && !cyberdeck_app_debug_status_idle()) {
        s_drive_next = now + 50;
        return;
    }
    s_drive = bar ? bar + 1 : "";

    uint64_t gap = 450;
    int x = 0, y = 0, x1 = 0, y1 = 0;
    if (!strncmp(step, "wait:", 5)) {
        gap = strtoul(step + 5, NULL, 10);
    } else if (!strncmp(step, "sleep:", 6)) {
        SDL_Delay((uint32_t)strtoul(step + 6, NULL, 10));
        gap = 0;
    } else if (!strncmp(step, "expect-text:", 12)) {
        const char *want = step + 12;
        if (!cyberdeck_app_debug_overlay_contains(want)) {
            fprintf(stderr, "drive: expected overlay text '%s' on screen '%s'\n",
                    want, cyberdeck_app_debug_screen());
            exit(4);
        }
    } else if (!strncmp(step, "expect-stack:", 13)) {
        char got[160];
        cyberdeck_app_debug_stack(got, sizeof got);
        if (strcmp(got, step + 13) != 0) {
            fprintf(stderr, "drive: expected stack '%s', got '%s'\n",
                    step + 13, got);
            exit(3);
        }
    } else if (!strncmp(step, "expect-cursor:", 14)) {
        const bool want = !strcmp(step + 14, "on");
        if (display_cursor_shown() != want) {
            fprintf(stderr, "drive: expected cursor %s on screen '%s'\n",
                    want ? "on" : "off", cyberdeck_app_debug_screen());
            exit(3);
        }
    } else if (!strncmp(step, "expect-scrolled:", 16)) {
        const bool want = !strcmp(step + 16, "on");
        if ((vterm_scroll_offset() > 0) != want) {
            fprintf(stderr, "drive: expected scrollback %s, offset %d\n",
                    want ? "on" : "off", vterm_scroll_offset());
            exit(3);
        }
    } else if (!strncmp(step, "feed:", 5)) {
        char raw[sizeof(step)];
        const size_t len = drive_unescape(step + 5, raw);
        vterm_write(raw, len);
        gap = 0;
    } else if (!strncmp(step, "expect-term:", 12)) {
        if (!vterm_debug_contains(step + 12)) {
            fprintf(stderr, "drive: expected terminal text '%s'\n", step + 12);
            exit(3);
        }
    } else if (!strncmp(step, "expect-no-term:", 15)) {
        if (vterm_debug_contains(step + 15)) {
            fprintf(stderr, "drive: unexpected terminal text '%s'\n", step + 15);
            exit(3);
        }
    } else if (!strncmp(step, "expect-title:", 13)) {
        char got[VTERM_TITLE_MAX], want[sizeof(step)];
        want[drive_unescape(step + 13, want)] = '\0';
        vterm_title(got, sizeof got);
        if (strcmp(got, want) != 0) {
            fprintf(stderr, "drive: expected title '%s', got '%s'\n",
                    want, got);
            exit(3);
        }
    } else if (!strncmp(step, "session:", 8)) {
        cyberdeck_app_debug_session(!strcmp(step + 8, "up"), now);
    } else if (!strncmp(step, "expect-notes:", 13)) {
        char got[48];
        cyberdeck_app_debug_notes(got, sizeof got);
        if (strcmp(got, step + 13) != 0) {
            fprintf(stderr, "drive: expected notes '%s' (kept,unread,"
                    "missed), got '%s'\n", step + 13, got);
            exit(3);
        }
    } else if (!strncmp(step, "expect-status:", 14)) {
        static const char *const STATE[] =
            { "idle", "done", "working", "error", "blocked" };
        static const char *const KIND[] =
            { "", "/permission", "/question", "/auth" };
        char got[64] = "none";
        pstatus_record_t r;
        int more = 0;
        if (vterm_status_top(&r, &more))
            snprintf(got, sizeof got, "%s%s,%d,%d", STATE[r.state],
                     KIND[r.kind], r.progress, more);
        if (strcmp(got, step + 14) != 0) {
            fprintf(stderr, "drive: expected status '%s' (state[/kind],"
                    "percent,more), got '%s'\n", step + 14, got);
            exit(3);
        }
    } else if (!strncmp(step, "expect-island:", 14)) {
        char got[48];
        cyberdeck_app_debug_island(got, sizeof got);
        if (strcmp(got, step + 14) != 0) {
            fprintf(stderr, "drive: expected island '%s', got '%s'\n",
                    step + 14, got);
            exit(3);
        }
    } else if (!strncmp(step, "expect-peek:", 12)) {
        char got[16];
        cyberdeck_app_debug_peek(got, sizeof got);
        if (strcmp(got, step + 12) != 0) {
            fprintf(stderr, "drive: expected peek '%s', got '%s'\n",
                    step + 12, got);
            exit(3);
        }
    } else if (!strncmp(step, "expect-bar:", 11)) {
        char got[48];
        cyberdeck_app_debug_bar(got, sizeof got);
        if (strcmp(got, step + 11) != 0) {
            fprintf(stderr, "drive: expected bar '%s', got '%s'\n",
                    step + 11, got);
            exit(3);
        }
    } else if (!strncmp(step, "expect-no-text:", 15)) {
        const char *bad = step + 15;
        if (cyberdeck_app_debug_overlay_contains(bad)) {
            fprintf(stderr, "drive: overlay text '%s' still on screen '%s'\n",
                    bad, cyberdeck_app_debug_screen());
            exit(4);
        }
    } else if (!strncmp(step, "saver:", 6)) {
        if (!cyberdeck_app_debug_saver(step + 6, now)) {
            fprintf(stderr, "drive: unknown saver '%s'\n", step + 6);
            exit(6);
        }
    } else if (!strncmp(step, "expect-saver:", 13)) {
        const char *got = cyberdeck_app_debug_saver_name();
        if (strcmp(got, step + 13) != 0) {
            fprintf(stderr, "drive: expected saver '%s', got '%s'\n",
                    step + 13, got);
            exit(3);
        }
    } else if (!strncmp(step, "clock:", 6)) {
        wifi_manager_sim_set_clock(!strcmp(step + 6, "on"));
    } else if (!strncmp(step, "wifi:", 5)) {
        const char *to = step + 5;
        if      (!strcmp(to, "up"))   wifi_manager_sim_set(WIFI_MGR_CONNECTED);
        else if (!strcmp(to, "down")) wifi_manager_sim_set(WIFI_MGR_LOST);
        else if (!strcmp(to, "fail")) wifi_manager_sim_set(WIFI_MGR_FAILED);
        else if (!strncmp(to, "rssi:", 5)) wifi_manager_sim_set_rssi(atoi(to + 5));
        else {
            fprintf(stderr, "drive: unknown wifi state '%s'\n", to);
            exit(6);
        }
    } else if (!strncmp(step, "kbd:", 4)) {
        const char *to = step + 4;
        if      (!strcmp(to, "up"))   s_fake_up = true;
        else if (!strcmp(to, "down")) s_fake_up = false;
        else if (!strcmp(to, "caps")) s_fake_locks ^= CYBERDECK_KBD_LOCK_CAPS;
        else if (!strcmp(to, "num"))  s_fake_locks ^= CYBERDECK_KBD_LOCK_NUM;
        else {
            fprintf(stderr, "drive: unknown kbd step '%s'\n", to);
            exit(6);
        }
    } else if (!strncmp(step, "expect:", 7)) {
        const char *want = step + 7;
        const char *got  = cyberdeck_app_debug_screen();
        if (strcmp(got, want) != 0) {
            fprintf(stderr, "drive: expected screen '%s', got '%s'\n", want, got);
            exit(3);
        }
    } else if (!strcmp(step, "quit")) {
        /* Clean scripted exit after any preceding state/UI assertions;
         * a mismatch or crash anywhere earlier is nonzero. */
        exit(0);
    } else if (!strncmp(step, "shot:", 5)) {
        if (display_screenshot_bmp(step + 5) != ESP_OK) {
            fprintf(stderr, "drive: screenshot '%s' failed\n", step + 5);
            exit(5);
        }
        gap = 0;                   /* a shot only looks: no time passes */
    } else if (sscanf(step, "tap:%d,%d", &x, &y) == 2) {
        send_touch(CYBERDECK_INPUT_TAP, (uint16_t)x, (uint16_t)y, now);
    } else if (sscanf(step, "drag:%d,%d,%d,%d", &x, &y, &x1, &y1) == 4) {
        touch_down((uint16_t)x, (uint16_t)y, now);
        touch_move((uint16_t)x1, (uint16_t)y1, now);
        touch_up(now);
    } else if (sscanf(step, "hold:%d,%d", &x, &y) == 2) {
        send_touch(CYBERDECK_INPUT_LONG_PRESS, (uint16_t)x, (uint16_t)y, now);
    } else if (sscanf(step, "press:%d,%d", &x, &y) == 2) {
        send_touch(CYBERDECK_INPUT_PRESS, (uint16_t)x, (uint16_t)y, now);
    } else if (sscanf(step, "release:%d,%d", &x, &y) == 2) {
        send_touch(CYBERDECK_INPUT_RELEASE, (uint16_t)x, (uint16_t)y, now);
    } else if (!strncmp(step, "key:", 4)) {
        drive_key(step + 4, now);
    } else if (!strncmp(step, "chord:", 6)) {
        drive_chord(step + 6, true, true, now);
        gap = 0;                   /* dispatch is synchronous: add a wait: */
    } else if (!strncmp(step, "mod-down:", 9)) {
        drive_mod(step + 9, true, now);
        gap = 0;
    } else if (!strncmp(step, "mod-up:", 7)) {
        drive_mod(step + 7, false, now);
        gap = 0;
    } else if (!strncmp(step, "down:", 5)) {
        drive_chord(step + 5, true, false, now);
        gap = 0;
    } else if (!strncmp(step, "up:", 3)) {
        drive_chord(step + 3, false, true, now);
        gap = 0;
    } else if (!strncmp(step, "rep:", 4)) {
        drive_chord(step + 4, false, false, now);
        gap = 0;
    } else if (!strncmp(step, "expect-sent:", 12)) {
        char want[64], got[256];
        const size_t wn = drive_unescape(step + 12, want);
        const size_t gn = ssh_client_debug_sent(got, sizeof got);
        if (gn != wn || memcmp(got, want, wn) != 0) {
            fprintf(stderr, "drive: expected sent '%s' (%zu bytes), got %zu bytes:",
                    step + 12, wn, gn);
            for (size_t i = 0; i < gn; i++) fprintf(stderr, " %02x", (uint8_t)got[i]);
            fprintf(stderr, "\n");
            exit(3);
        }
        gap = 0;
    } else if (!strncmp(step, "type:", 5)) {
        for (const char *c = step + 5; *c; c++) send_key_bytes(c, 1, now);
    }
    s_drive_next = now + gap;
}

static int sim_main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    /* SDL owns the original array and frees each entry after we return. */
    char **args = malloc((size_t)(argc + 1) * sizeof(*args));
    if (!args) return 1;
    memcpy(args, argv, (size_t)(argc + 1) * sizeof(*args));
    int rc = sim_main(argc, args);
    free(args);
    return rc;
}

static int sim_main(int argc, char *argv[])
{
    /* Apply storage selection before either the UI or provisioning CLI starts. */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--storage-dir") != 0) continue;
        if (i + 1 >= argc || argv[i + 1][0] == '-' ||
                storage_sim_set_directory(argv[i + 1]) != ESP_OK) {
            fprintf(stderr, "--storage-dir requires a nonempty, supported path\n");
            return 2;
        }
        memmove(&argv[i], &argv[i + 2], (size_t)(argc - i - 1) * sizeof(*argv));
        argc -= 2;
        i--;
    }

    /* --font WxH picks the grid for this run (builds that link every
     * size; a single-size build ignores it). */
    font_size_t font = FONT_SIZE_8X16;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--font") != 0) continue;
        const char *v = i + 1 < argc ? argv[i + 1] : "";
        if      (!strcmp(v, "8x16"))  font = FONT_SIZE_8X16;
        else if (!strcmp(v, "10x20")) font = FONT_SIZE_10X20;
        else if (!strcmp(v, "12x24")) font = FONT_SIZE_12X24;
        else {
            fprintf(stderr, "--font requires 8x16, 10x20 or 12x24\n");
            return 2;
        }
        memmove(&argv[i], &argv[i + 2], (size_t)(argc - i - 1) * sizeof(*argv));
        argc -= 2;
        i--;
    }

    bool no_fx = false;
    for (int i = 1; i < argc; i++) {
        const bool headless = strcmp(argv[i], "--headless") == 0;
        const bool fake_ble = strcmp(argv[i], "--fake-ble") == 0;
        if (!headless && !fake_ble && strcmp(argv[i], "--no-fx") != 0)
            continue;
        if (headless)       s_headless = true;
        else if (fake_ble)  s_fake_ble = true;
        else                no_fx = true;
        memmove(&argv[i], &argv[i + 1], (size_t)(argc - i) * sizeof(*argv));
        argc--;
        i--;
    }

    if (argc > 1 && strcmp(argv[1], "--mosh") == 0)
        return sim_mosh_main(argc, argv, font, s_headless, no_fx);

    /* Keystore provisioning commands run headless and exit (see
     * keystore_cli.c); returns -1 when none is present. */
    int cli_rc = keystore_cli_main(argc, argv);
    if (cli_rc >= 0) return cli_rc;

    /* main() consumes --drive <script> first (scripted-input test hook).
     * The remaining positionals — host [port [user [password]]] — become
     * the "(default)" entry in the profile picker. */
    if (argc > 2 && strcmp(argv[1], "--drive") == 0) {
        s_drive      = argv[2];
        s_drive_next = sim_now() + 2500;
        argv += 2;
        argc -= 2;
    }
    if (s_headless && !s_drive) {
        fprintf(stderr, "--headless needs a --drive script\n");
        return 2;
    }
    const char *host = (argc > 1) ? argv[1] : "";
    int         port = (argc > 2) ? atoi(argv[2]) : 22;
    const char *user = (argc > 3) ? argv[3] : "user";
    const char *pass = (argc > 4) ? argv[4] : "";

#ifdef _WIN32
    /* Log strings are UTF-8 (em dashes etc.); the console default is the
     * OEM codepage, which renders them as mojibake ("ΓÇö"). */
    SetConsoleOutputCP(CP_UTF8);
#endif

    if (storage_init() != ESP_OK) {
        fprintf(stderr, "storage_init() failed\n");
        return 1;
    }

    /* The dummy video driver opens no window and takes no input. */
    if (s_headless) {
        SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
        display_sim_headless();
    }
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    /* A single-size build falls back to the one it links. The caller
     * must still tell the renderer, or it keeps its 8x16 defaults. */
    font_init(font);
    display_render_set_font(font_width(), font_height());
    display_init();
    vterm_init(display_text_cols(), display_text_rows());
    vterm_write("\x1b[2J\x1b[H", 7);
    display_render_frame();

    wifi_manager_init();
    ssh_client_init();

    cyberdeck_app_config_t app_cfg = {
        .boot_delay_ms      = 1500,
        .ssh_retry_delay_ms = 5000,
        .auto_reconnect     = true,
        .version            = "sim",
        .fallback_host      = host,
        .fallback_port      = (uint16_t)port,
        .fallback_user      = user,
        .fallback_password  = pass,
        .fallback_wifi_ssid     = "SIM",
        .fallback_wifi_password = "",
        /* no phone presence; the BLE keyboard exists only with --fake-ble */
        .services   = s_fake_ble ? s_fake_services : NULL,
        .n_services = s_fake_ble ? 1 : 0,
#if CONFIG_INPUT_TOUCH_SCROLL
        .set_scroll_edge = sim_set_scroll_edge,
        .scroll_edge_px  = CONFIG_INPUT_TOUCH_SCROLL_EDGE_PX,
        .set_top_swipe   = sim_set_top_swipe,
        .top_swipe_px    = CYBERDECK_TOP_SWIPE_PX,
#endif
    };
    if (cyberdeck_app_init(&app_cfg, sim_now()) != ESP_OK) {
        fprintf(stderr, "cyberdeck_app_init() failed\n");
        SDL_Quit();
        return 1;
    }
    if (no_fx) {
        const display_fx_cfg_t off = { 0 };
        display_fx_set(&off);
    }

    bool running = true;
    while (running) {
        bool got_input = false;
        uint64_t now = sim_now();

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT:
                running = false;
                break;

            case SDL_KEYDOWN: {
                if ((ev.key.keysym.mod & KMOD_ALT) &&
                    (ev.key.keysym.sym == SDLK_RETURN ||
                     ev.key.keysym.sym == SDLK_KP_ENTER)) {
                    display_toggle_scale();
                    break;
                }
                /* Sim-only fx previews (no SSH events on the host):
                 * Ctrl+F5 wipe, Ctrl+F6 collapse, Ctrl+F7 static burst. */
                if (ev.key.keysym.mod & KMOD_CTRL) {
                    if (ev.key.keysym.sym == SDLK_F5) { display_fx_wipe();     break; }
                    if (ev.key.keysym.sym == SDLK_F6) { display_fx_collapse(); break; }
                    if (ev.key.keysym.sym == SDLK_F7) { display_fx_static();   break; }
                }
                if (ev.key.keysym.scancode < 256)
                    send_key_edge((uint8_t)ev.key.keysym.scancode,
                                  sdl_to_hidmods(ev.key.keysym.mod),
                                  sdl_to_locks(ev.key.keysym.mod),
                                  ev.key.repeat ? CYBERDECK_KEY_REPEAT
                                                : CYBERDECK_KEY_PRESS, now);
                got_input = true;
                break;
            }

            case SDL_KEYUP:
                if (ev.key.keysym.scancode < 256)
                    send_key_edge((uint8_t)ev.key.keysym.scancode,
                                  sdl_to_hidmods(ev.key.keysym.mod),
                                  sdl_to_locks(ev.key.keysym.mod),
                                  CYBERDECK_KEY_RELEASE, now);
                got_input = true;
                break;

            case SDL_MOUSEMOTION:
                touch_mouse_motion(&ev.motion, now);
                break;

            case SDL_MOUSEWHEEL:
                mouse_wheel(&ev.wheel, now);
                got_input = true;
                break;

            case SDL_MOUSEBUTTONDOWN:
                touch_mouse_down(&ev.button, now);
                got_input = true;
                break;

            case SDL_MOUSEBUTTONUP:
                touch_mouse_up(&ev.button, now);
                got_input = true;
                break;

            default:
                break;
            }
        }

        uint64_t tick = sim_now();
        touch_tick(tick);
        drive_tick(tick);
        cyberdeck_app_tick(tick);
        display_render_frame();

        if (s_headless) s_vnow += HEADLESS_STEP_MS;
        else            SDL_Delay(got_input ? 1 : 16);
    }

    ssh_client_disconnect();
    SDL_Quit();
    return 0;
}
