/*
 * test_hid_report.c -- Unity tests for the boot-keyboard report diff: edge
 * order, modifier edges, ErrorRollOver, the deck-owned locks.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <string.h>
#include "unity.h"
#include "hid_report.h"

#define LCTRL  0x01
#define LSHIFT 0x02
#define KC_A   0x04
#define KC_B   0x05
#define KC_C   0x06
#define P HID_REPORT_PRESS
#define R HID_REPORT_RELEASE

static hid_report_state_t st;
static hid_edge_t e[HID_REPORT_MAX_EDGES];

void setUp(void) { memset(&st, 0, sizeof st); }
void tearDown(void) {}

/* One 8-byte boot report: modifiers, reserved, six key slots. */
static int report(uint8_t mods, uint8_t k0, uint8_t k1, uint8_t k2)
{
    const uint8_t r[8] = { mods, 0, k0, k1, k2, 0, 0, 0 };
    return hid_report_diff(&st, r, sizeof r, e);
}

static void edge(int i, uint8_t usage, uint8_t act, uint8_t mods)
{
    TEST_ASSERT_EQUAL_HEX8(usage, e[i].usage);
    TEST_ASSERT_EQUAL_UINT8(act, e[i].act);
    TEST_ASSERT_EQUAL_HEX8(mods, e[i].mods);
}

void test_press_then_release(void)
{
    TEST_ASSERT_EQUAL_INT(1, report(0, KC_A, 0, 0));
    edge(0, KC_A, P, 0);
    TEST_ASSERT_EQUAL_INT(0, report(0, KC_A, 0, 0));
    TEST_ASSERT_EQUAL_INT(1, report(0, 0, 0, 0));
    edge(0, KC_A, R, 0);
}

/* Ctrl goes down before its key and comes up after it. */
void test_chord_order(void)
{
    TEST_ASSERT_EQUAL_INT(2, report(LCTRL, KC_C, 0, 0));
    edge(0, 0xE0, P, LCTRL);
    edge(1, KC_C, P, LCTRL);
    TEST_ASSERT_EQUAL_INT(2, report(0, 0, 0, 0));
    edge(0, KC_C, R, 0);
    edge(1, 0xE0, R, 0);
}

void test_lone_modifier_and_both_shifts(void)
{
    TEST_ASSERT_EQUAL_INT(1, report(LSHIFT, 0, 0, 0));
    edge(0, 0xE1, P, LSHIFT);
    TEST_ASSERT_EQUAL_INT(1, report(LSHIFT | 0x20, 0, 0, 0));
    edge(0, 0xE5, P, LSHIFT | 0x20);
}

/* A rollover from A to B in one report: A's release comes first. */
void test_rollover_releases_first(void)
{
    report(0, KC_A, 0, 0);
    TEST_ASSERT_EQUAL_INT(2, report(0, KC_B, 0, 0));
    edge(0, KC_A, R, 0);
    edge(1, KC_B, P, 0);
}

void test_key_order_in_report_does_not_matter(void)
{
    report(0, KC_A, KC_B, 0);
    TEST_ASSERT_EQUAL_INT(0, report(0, KC_B, KC_A, 0));
}

void test_error_rollover_keeps_state(void)
{
    report(0, KC_A, 0, 0);
    TEST_ASSERT_EQUAL_INT(0, report(0, 0x01, 0x01, 0x01));
    TEST_ASSERT_EQUAL_INT(0, report(0, KC_A, 0, 0));
    TEST_ASSERT_EQUAL_INT(1, report(0, 0, 0, 0));
    edge(0, KC_A, R, 0);
}

void test_short_report_ignored(void)
{
    const uint8_t r[2] = { LCTRL, 0 };
    TEST_ASSERT_EQUAL_INT(0, hid_report_diff(&st, r, sizeof r, e));
    TEST_ASSERT_EQUAL_HEX8(0, st.mods);
}

/* Some keyboards send a 7-byte report or a longer one; the diff reads
 * at most six key slots. */
void test_report_lengths(void)
{
    const uint8_t r7[7] = { 0, 0, KC_A, 0, 0, 0, 0 };
    TEST_ASSERT_EQUAL_INT(1, hid_report_diff(&st, r7, sizeof r7, e));
    const uint8_t r9[9] = { 0, 0, KC_A, 0, 0, 0, 0, 0, KC_B };
    TEST_ASSERT_EQUAL_INT(0, hid_report_diff(&st, r9, sizeof r9, e));
}

void test_modifier_usages_in_key_slots_ignored(void)
{
    TEST_ASSERT_EQUAL_INT(1, report(LCTRL, 0xE0, 0, 0));
    edge(0, 0xE0, P, LCTRL);
}

void test_duplicate_slot_is_one_key(void)
{
    TEST_ASSERT_EQUAL_INT(1, report(0, KC_A, KC_A, 0));
    TEST_ASSERT_EQUAL_INT(1, report(0, 0, 0, 0));
}

/* The press that flips a lock carries the new state; a release does not
 * flip it back. */
void test_locks_toggle_on_press(void)
{
    TEST_ASSERT_EQUAL_INT(1, report(0, HID_KC_CAPSLOCK, 0, 0));
    TEST_ASSERT_EQUAL_HEX8(HID_REPORT_LOCK_CAPS, e[0].locks);
    report(0, 0, 0, 0);
    TEST_ASSERT_EQUAL_HEX8(HID_REPORT_LOCK_CAPS, e[0].locks);
    report(0, HID_KC_NUMLOCK, 0, 0);
    TEST_ASSERT_EQUAL_HEX8(HID_REPORT_LOCK_CAPS | HID_REPORT_LOCK_NUM, st.locks);
    report(0, 0, 0, 0);
    report(0, HID_KC_CAPSLOCK, 0, 0);
    TEST_ASSERT_EQUAL_HEX8(HID_REPORT_LOCK_NUM, st.locks);
}

void test_full_report_fits(void)
{
    const uint8_t r[8] = { 0xFF, 0, 4, 5, 6, 7, 8, 9 };
    TEST_ASSERT_EQUAL_INT(14, hid_report_diff(&st, r, sizeof r, e));
    const uint8_t z[8] = { 0 };
    TEST_ASSERT_EQUAL_INT(14, hid_report_diff(&st, z, sizeof z, e));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_press_then_release);
    RUN_TEST(test_chord_order);
    RUN_TEST(test_lone_modifier_and_both_shifts);
    RUN_TEST(test_rollover_releases_first);
    RUN_TEST(test_key_order_in_report_does_not_matter);
    RUN_TEST(test_error_rollover_keeps_state);
    RUN_TEST(test_short_report_ignored);
    RUN_TEST(test_report_lengths);
    RUN_TEST(test_modifier_usages_in_key_slots_ignored);
    RUN_TEST(test_duplicate_slot_is_one_key);
    RUN_TEST(test_locks_toggle_on_press);
    RUN_TEST(test_full_report_fits);
    return UNITY_END();
}
