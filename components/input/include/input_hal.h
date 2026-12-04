/*
 * Input HAL — public API
 *
 * Backends (BLE HID, USB-Serial-JTAG, touch) post events to a shared
 * FreeRTOS queue. The shell task calls input_hal_read() without caring
 * which backend fired.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* Event type identifiers */
#define INPUT_EVENT_KEY        0   /* keyboard byte sequence: buf[0..len-1] */
#define INPUT_EVENT_TAP        1   /* touch tap: x and y are valid */
#define INPUT_EVENT_LONG_PRESS 2   /* touch long-press: x and y are valid */
#define INPUT_EVENT_SCROLL     3   /* edge drag: dy is valid (x,y = current) */
#define INPUT_EVENT_HIDKEY     4   /* key edge: key, mods, act, locks valid */
/* Finger down at x,y. Exactly one of TAP, LONG_PRESS or RELEASE follows. */
#define INPUT_EVENT_PRESS      5
/* The press ended as no gesture: a slow lift, or a drag that became a
 * scroll. */
#define INPUT_EVENT_RELEASE    6
/* A press at the top edge dragged down: x,y = the press. RELEASE ends
 * the press right after it, and the lift that follows posts nothing. */
#define INPUT_EVENT_SWIPE      7

#define INPUT_EVENT_MAX_LEN  8

/* Keys. A keyboard posts HIDKEY for every key edge. The event holds the
 * USB HID usage and the HID modifier byte, left and right apart. It also
 * holds the action and the lock state. A modifier key on its own is an event too (usages 0xE0-0xE7).
 * Nothing here decides what a key types: the shell does, at the point
 * of send (docs/keyboard.md). KEY carries raw bytes, for backends that
 * only have bytes (the UART). */
#define INPUT_KEY_PRESS    0
#define INPUT_KEY_REPEAT   1
#define INPUT_KEY_RELEASE  2

typedef struct {
    uint8_t  type;                  /* INPUT_EVENT_*                        */
    uint8_t  len;                   /* byte count in buf (KEY events only)  */
    uint8_t  buf[INPUT_EVENT_MAX_LEN];
    uint8_t  key;                   /* HIDKEY: USB HID usage ID             */
    uint8_t  mods;                  /* HIDKEY: HID modifier byte            */
    uint8_t  act;                   /* HIDKEY: INPUT_KEY_*                  */
    uint8_t  locks;                 /* HIDKEY: BLE_KBD_LOCK_* at the event  */
    uint16_t x;                     /* touch X coordinate (touch events)    */
    uint16_t y;                     /* touch Y coordinate (touch events)    */
    /* SCROLL: pixels moved since the last event; down is positive. */
    int16_t  dy;
} input_event_t;

/**
 * Create the shared queue and initialise enabled backends.
 * Call this after esp_event_loop_create_default() (WiFi init does this).
 */
esp_err_t input_hal_init(void);

/**
 * Block until an input event arrives or timeout_ms elapses.
 *
 * @param ev         Output event; valid only if this call returns true.
 * @param timeout_ms Milliseconds to wait; portMAX_DELAY if 0.
 * @return true if an event arrived, false on timeout.
 */
bool input_hal_read(input_event_t *ev, uint32_t timeout_ms);

/**
 * Arm the right-edge scroll-drag strip.
 *
 * A press that starts within @p width_px of the right edge becomes a
 * scroll stream. This happens once it moves vertically past a small
 * threshold; otherwise it produces the usual tap or long-press. This
 * strip anchors on the press origin, not the current position. A drag
 * that wanders out of the strip keeps scrolling, matching what a finger
 * does.
 *
 * @param width_px  Strip width in pixels; 0 disables the gesture entirely.
 */
void input_hal_set_scroll_edge(int width_px);

/**
 * Arm the top-edge swipe. A press within @p edge_px of the top edge can
 * move down far enough. Then it posts INPUT_EVENT_SWIPE in place of its
 * tap or long-press. The right-edge strip wins where the two meet.
 *
 * @param edge_px  Strip height in pixels; 0 disables the gesture.
 */
void input_hal_set_top_swipe(int edge_px);
