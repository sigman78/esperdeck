/*
 * hid_report -- one boot-keyboard report to key edges. Pure C, host-tested
 * (tests/input). A boot report lists every held key each time; this diff
 * against the last report gives the presses and releases.
 */

#ifndef HID_REPORT_H
#define HID_REPORT_H

#include <stddef.h>
#include <stdint.h>

#define HID_KC_CAPSLOCK 0x39
#define HID_KC_NUMLOCK  0x53

#define HID_REPORT_LOCK_CAPS 0x01u   /* = BLE_KBD_LOCK_CAPS */
#define HID_REPORT_LOCK_NUM  0x02u   /* = BLE_KBD_LOCK_NUM  */

/* 6 releases, 8 modifier edges, 6 presses. */
#define HID_REPORT_MAX_EDGES 20

#define HID_REPORT_PRESS   0         /* = INPUT_KEY_PRESS   */
#define HID_REPORT_RELEASE 2         /* = INPUT_KEY_RELEASE */

typedef struct {
    uint8_t keys[6];
    uint8_t mods;
    uint8_t locks;    /* the deck, as host, owns Caps and Num Lock */
} hid_report_state_t;

typedef struct {
    uint8_t usage;    /* 0xE0-0xE7 for a modifier key */
    uint8_t mods;     /* the modifier byte of the new report */
    uint8_t act;      /* HID_REPORT_PRESS or HID_REPORT_RELEASE */
    uint8_t locks;    /* after this edge */
} hid_edge_t;

/** Diff @p report against @p s and update @p s. Writes releases, then
 *  modifier edges, then presses: a chord's modifier goes down before its
 *  key and up after it. A Caps Lock or Num Lock press flips its lock.
 *  Returns the edge count. A report under 3 bytes, or one with
 *  ErrorRollOver (0x01), gives 0 and keeps the state. */
int hid_report_diff(hid_report_state_t *s, const uint8_t *report, size_t len,
                    hid_edge_t out[HID_REPORT_MAX_EDGES]);

#endif /* HID_REPORT_H */
