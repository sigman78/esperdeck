/*
 * test_keys.c -- Unity tests for the keys component: the US layout, the
 * legacy encoder, the keypad, chords and the taken-key set.
 *
 * A wrong usage in a table is invisible until someone presses that key on
 * real hardware, so the tables are pinned key by key.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "unity.h"
#include "keys.h"

/* HID modifier byte bits, as the keyboard sends them. */
#define M_LCTRL   (1u << 0)
#define M_LSHIFT  (1u << 1)
#define M_LALT    (1u << 2)
#define M_LGUI    (1u << 3)
#define M_RCTRL   (1u << 4)
#define M_RSHIFT  (1u << 5)
#define M_RALT    (1u << 6)
#define M_RGUI    (1u << 7)

#define CAPS KEYS_LOCK_CAPS
#define NUM  KEYS_LOCK_NUM

void setUp(void) {}
void tearDown(void) {}

static void expect_mode(uint8_t usage, uint8_t mods, uint8_t locks,
                        bool app_cursor, bool app_keypad, const char *want,
                        size_t want_len)
{
    const keys_event_t ev = { usage, mods, locks, KEYS_PRESS };
    const keys_mode_t mode = { app_cursor, app_keypad };
    uint8_t buf[KEYS_MAX_LEN];
    size_t n = keys_encode(&ev, &mode, buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(want_len, n);
    TEST_ASSERT_EQUAL_UINT8_ARRAY((const uint8_t *)want, buf, n);
}

static void expect(uint8_t usage, uint8_t mods, uint8_t locks, const char *want)
{
    expect_mode(usage, mods, locks, false, false, want, strlen(want));
}

/* For sequences that hold a NUL byte. */
static void expect_byte(uint8_t usage, uint8_t mods, uint8_t byte)
{
    const char b[1] = { (char)byte };
    expect_mode(usage, mods, 0, false, false, b, 1);
}

static keys_chord_t chord(const char *s)
{
    keys_chord_t c = { 0xFF, 0xFF };
    TEST_ASSERT_TRUE_MESSAGE(keys_chord_parse(s, &c), s);
    return c;
}

static uint8_t key(const char *name) { return chord(name).usage; }

/* One press under kitty flags @p kitty and modifyOtherKeys level @p mok. */
static void expect_ext(uint8_t usage, uint8_t mods, uint8_t locks, uint8_t kitty,
                       uint8_t mok, bool app_cursor, const char *want, size_t len)
{
    const keys_event_t ev = { usage, mods, locks, KEYS_PRESS };
    const keys_mode_t mode = { app_cursor, false, kitty, mok };
    uint8_t buf[KEYS_MAX_LEN];
    size_t n = keys_encode(&ev, &mode, buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(len, n);
    if (n) TEST_ASSERT_EQUAL_UINT8_ARRAY((const uint8_t *)want, buf, n);
}

static void kitty(const char *k, uint8_t mods, uint8_t locks, const char *want)
{
    expect_ext(key(k), mods, locks, 1, 0, false, want, strlen(want));
}

static void kitty4(const char *k, uint8_t mods, const char *want)
{
    expect_ext(key(k), mods, 0, 5, 0, false, want, strlen(want));
}

static void mok(int level, const char *k, uint8_t mods, const char *want, size_t len)
{
    expect_ext(key(k), mods, 0, 0, (uint8_t)level, false, want, len);
}
#define MOK(level, k, mods, want) mok(level, k, mods, want, sizeof(want) - 1)

/* One event under kitty flags @p flags. */
static void kev(const char *k, uint8_t mods, uint8_t locks, uint8_t act,
                uint8_t flags, const char *want)
{
    const keys_event_t ev = { key(k), mods, locks, act };
    const keys_mode_t mode = { false, false, flags, 0 };
    uint8_t buf[KEYS_MAX_LEN];
    const size_t n = keys_encode(&ev, &mode, buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(strlen(want), n);
    if (n) TEST_ASSERT_EQUAL_UINT8_ARRAY((const uint8_t *)want, buf, n);
}

static void kusage(uint8_t usage, uint8_t mods, uint8_t locks, uint8_t act,
                   uint8_t flags, const char *want)
{
    const keys_event_t ev = { usage, mods, locks, act };
    const keys_mode_t mode = { false, false, flags, 0 };
    uint8_t buf[KEYS_MAX_LEN];
    const size_t n = keys_encode(&ev, &mode, buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(strlen(want), n);
    if (n) TEST_ASSERT_EQUAL_UINT8_ARRAY((const uint8_t *)want, buf, n);
}
#define P KEYS_PRESS
#define R KEYS_REPEAT
#define U KEYS_RELEASE

void test_printable_unshifted_and_shifted(void)
{
    expect(0x04, 0,        0, "a");
    expect(0x04, M_LSHIFT, 0, "A");
    expect(0x1E, 0,        0, "1");
    expect(0x1E, M_LSHIFT, 0, "!");
    expect(0x2C, 0,        0, " ");
    expect(0x64, 0,        0, "\\");
    expect(0x64, M_LSHIFT, 0, "|");
}

void test_right_hand_modifiers_count(void)
{
    expect(0x04, M_RSHIFT, 0, "A");
    expect(0x04, M_RCTRL,  0, "\x01");
    expect(0x04, M_RALT,   0, "\x1b" "a");
}

void test_ctrl_letters(void)
{
    expect(0x04, M_LCTRL, 0, "\x01");
    expect(0x06, M_LCTRL, 0, "\x03");
    expect(0x17, M_LCTRL, 0, "\x14");
    expect(0x04, M_LCTRL | M_LSHIFT, 0, "\x01");
}

/* kitty's legacy table: digits 2-8 and [ \ ] ^ _ / ? @ ~ map. */
void test_ctrl_table(void)
{
    const uint8_t S = M_LCTRL | M_LSHIFT;
    expect_byte(key("2"), M_LCTRL, 0x00);
    expect_byte(key("space"), M_LCTRL, 0x00);
    expect(key("3"), M_LCTRL, 0, "\x1b");
    expect(key("4"), M_LCTRL, 0, "\x1c");
    expect(key("5"), M_LCTRL, 0, "\x1d");
    expect(key("6"), M_LCTRL, 0, "\x1e");
    expect(key("7"), M_LCTRL, 0, "\x1f");
    expect(key("8"), M_LCTRL, 0, "\x7f");
    expect(key("lbracket"), M_LCTRL, 0, "\x1b");
    expect(key("backslash"), M_LCTRL, 0, "\x1c");
    expect(key("rbracket"), M_LCTRL, 0, "\x1d");
    expect(key("slash"), M_LCTRL, 0, "\x1f");
    expect(key("slash"), S, 0, "\x7f");
    expect(key("minus"), S, 0, "\x1f");
    expect(key("6"), S, 0, "\x1e");
    expect_byte(key("2"), S, 0x00);
}

/* The old driver masked every character with 0x1F: Ctrl+; was Esc,
 * Ctrl+, a form feed. Characters outside the table stay as they are. */
void test_ctrl_leaves_other_ascii_alone(void)
{
    expect(0x33, M_LCTRL, 0, ";");
    expect(0x36, M_LCTRL, 0, ",");
    expect(0x37, M_LCTRL, 0, ".");
    expect(0x2D, M_LCTRL, 0, "-");
    expect(0x2E, M_LCTRL, 0, "=");
    expect(0x34, M_LCTRL, 0, "'");
    expect(0x1E, M_LCTRL, 0, "1");
    expect(0x26, M_LCTRL, 0, "9");
    expect(0x27, M_LCTRL, 0, "0");
}

void test_alt_prefixes_escape(void)
{
    expect(0x04, M_LALT,           0, "\x1b" "a");
    expect(0x04, M_LALT | M_LCTRL, 0, "\x1b\x01");
    expect(0x04, M_LALT | M_LSHIFT, 0, "\x1b" "A");
}

void test_caps_lock_inverts_shift_on_letters(void)
{
    expect(0x04, 0,        CAPS, "A");
    expect(0x04, M_LSHIFT, CAPS, "a");
    expect(0x1D, 0,        CAPS, "Z");
    expect(0x04, M_LALT,   CAPS, "\x1b" "A");
}

void test_caps_lock_leaves_other_keys_alone(void)
{
    expect(0x1E, 0,        CAPS, "1");
    expect(0x1E, M_LSHIFT, CAPS, "!");
    expect(0x2D, 0,        CAPS, "-");
    expect(0x33, 0,        CAPS, ";");
    expect(0x04, M_LCTRL,  CAPS, "\x01");
    expect(0x28, 0,        CAPS, "\r");
}

/* Super has no legacy encoding: the key goes out without it. */
void test_super_drops_in_legacy(void)
{
    expect(0x04, M_LGUI, 0, "a");
    expect(0x50, M_LGUI | M_LCTRL, 0, "\x1b[1;5D");
}

void test_enter(void)
{
    expect(0x28, 0, 0, "\r");
    expect(0x28, M_LCTRL, 0, "\r");
    expect(0x28, M_LSHIFT, 0, "\r");
    expect(0x28, M_LALT, 0, "\x1b\r");
    expect(0x28, M_LALT | M_LCTRL, 0, "\x1b\r");
}

void test_escape(void)
{
    expect(0x29, 0, 0, "\x1b");
    expect(0x29, M_LCTRL, 0, "\x1b");
    expect(0x29, M_LALT, 0, "\x1b\x1b");
}

void test_backspace(void)
{
    expect(0x2A, 0, 0, "\x7f");
    expect(0x2A, M_LCTRL, 0, "\x08");
    expect(0x2A, M_LSHIFT, 0, "\x7f");
    expect(0x2A, M_LALT, 0, "\x1b\x7f");
    expect(0x2A, M_LALT | M_LCTRL, 0, "\x1b\x08");
}

void test_tab_and_back_tab(void)
{
    expect(0x2B, 0, 0, "\t");
    expect(0x2B, M_LCTRL, 0, "\t");
    expect(0x2B, M_LSHIFT, 0, "\x1b[Z");
    expect(0x2B, M_RSHIFT, 0, "\x1b[Z");
    expect(0x2B, M_LCTRL | M_LSHIFT, 0, "\x1b[Z");
    expect(0x2B, M_LALT, 0, "\x1b\t");
    expect(0x2B, M_LALT | M_LSHIFT, 0, "\x1b\x1b[Z");
    expect(0x2B, M_LALT | M_LCTRL, 0, "\x1b\t");
}

void test_space(void)
{
    expect(0x2C, M_LSHIFT, 0, " ");
    expect(0x2C, M_LALT, 0, "\x1b ");
    expect_mode(0x2C, M_LALT | M_LCTRL, 0, false, false, "\x1b\x00", 2);
}

void test_arrow_usage_ids(void)
{
    expect(0x52, 0, 0, "\x1b[A");
    expect(0x51, 0, 0, "\x1b[B");
    expect(0x4F, 0, 0, "\x1b[C");
    expect(0x50, 0, 0, "\x1b[D");
}

void test_nav_cluster_usage_ids(void)
{
    expect(0x49, 0, 0, "\x1b[2~");
    expect(0x4A, 0, 0, "\x1b[H");
    expect(0x4B, 0, 0, "\x1b[5~");
    expect(0x4C, 0, 0, "\x1b[3~");
    expect(0x4D, 0, 0, "\x1b[F");
    expect(0x4E, 0, 0, "\x1b[6~");
}

void test_function_key_usage_ids(void)
{
    expect(0x3A, 0, 0, "\x1bOP");
    expect(0x3D, 0, 0, "\x1bOS");
    expect(0x3E, 0, 0, "\x1b[15~");
    expect(0x45, 0, 0, "\x1b[24~");
}

void test_arrows_follow_application_cursor_mode(void)
{
    expect_mode(0x52, 0, 0, true, false, "\x1bOA", 3);
    expect_mode(0x50, M_LCTRL, 0, true, false, "\x1b[1;5D", 6);
}

void test_right_hand_modifiers_on_special_keys(void)
{
    expect(0x50, M_RCTRL,  0, "\x1b[1;5D");
    expect(0x4B, M_RSHIFT, 0, "\x1b[5;2~");
    expect(0x52, M_RALT,   0, "\x1b[1;3A");
}

void test_keypad_num_lock_on_types(void)
{
    expect(0x62, 0, NUM, "0");
    expect(0x59, 0, NUM, "1");
    expect(0x61, 0, NUM, "9");
    expect(0x63, 0, NUM, ".");
    expect(0x54, 0, NUM, "/");
    expect(0x55, 0, NUM, "*");
    expect(0x56, 0, NUM, "-");
    expect(0x57, 0, NUM, "+");
    expect(0x67, 0, NUM, "=");
    expect(0x58, 0, NUM, "\r");
}

void test_keypad_num_lock_off_navigates(void)
{
    expect(key("kp8"), 0, 0, "\x1b[A");
    expect(key("kp2"), 0, 0, "\x1b[B");
    expect(key("kp4"), 0, 0, "\x1b[D");
    expect(key("kp6"), 0, 0, "\x1b[C");
    expect(key("kp7"), 0, 0, "\x1b[H");
    expect(key("kp1"), 0, 0, "\x1b[F");
    expect(key("kp9"), 0, 0, "\x1b[5~");
    expect(key("kp3"), 0, 0, "\x1b[6~");
    expect(key("kp0"), 0, 0, "\x1b[2~");
    expect(key("kpdot"), 0, 0, "\x1b[3~");
    expect(key("kp5"), 0, 0, "\x1b[E");
    expect(key("kp5"), M_LCTRL, 0, "\x1b[1;5E");
    expect_mode(key("kp5"), 0, 0, true, false, "\x1bOE", 3);
    expect_mode(key("kp8"), 0, 0, true, false, "\x1bOA", 3);
}

/* Operators and Enter do not depend on Num Lock. */
void test_keypad_operators_ignore_num_lock(void)
{
    expect(0x54, 0, 0, "/");
    expect(0x57, 0, 0, "+");
    expect(0x58, 0, 0, "\r");
    expect(0x58, M_LALT, 0, "\x1b\r");
}

/* DECKPAM: xterm's SS3 forms while Num Lock is on. */
void test_keypad_application_mode(void)
{
    expect_mode(0x62, 0, NUM, false, true, "\x1bOp", 3);
    expect_mode(0x61, 0, NUM, false, true, "\x1bOy", 3);
    expect_mode(0x63, 0, NUM, false, true, "\x1bOn", 3);
    expect_mode(0x54, 0, NUM, false, true, "\x1bOo", 3);
    expect_mode(0x55, 0, NUM, false, true, "\x1bOj", 3);
    expect_mode(0x56, 0, NUM, false, true, "\x1bOm", 3);
    expect_mode(0x57, 0, NUM, false, true, "\x1bOk", 3);
    expect_mode(0x58, 0, NUM, false, true, "\x1bOM", 3);
    expect_mode(0x67, 0, NUM, false, true, "\x1bOX", 3);
    expect_mode(0x58, 0, 0,   false, true, "\x1bOM", 3);
    expect_mode(0x60, 0, 0,   false, true, "\x1b[A", 3);   /* Num Lock off */
}

void test_keys_char_and_nav(void)
{
    TEST_ASSERT_EQUAL_CHAR('a', keys_char(0x04, 0, 0));
    TEST_ASSERT_EQUAL_CHAR('A', keys_char(0x04, M_LSHIFT, 0));
    TEST_ASSERT_EQUAL_CHAR('a', keys_char(0x04, M_LCTRL, 0));
    TEST_ASSERT_EQUAL_CHAR('7', keys_char(0x5F, 0, NUM));
    TEST_ASSERT_EQUAL_CHAR(0,   keys_char(0x5F, 0, 0));
    TEST_ASSERT_EQUAL_CHAR('+', keys_char(0x57, 0, 0));
    TEST_ASSERT_EQUAL_CHAR(0,   keys_char(0x28, 0, 0));
    TEST_ASSERT_EQUAL_CHAR(0,   keys_char(0x52, 0, 0));
    TEST_ASSERT_EQUAL_UINT8(0x52, keys_nav(0x60, 0));
    TEST_ASSERT_EQUAL_UINT8(0x60, keys_nav(0x60, NUM));
    TEST_ASSERT_EQUAL_UINT8(0x04, keys_nav(0x04, 0));
}

void test_release_modifiers_and_unknown_write_nothing(void)
{
    uint8_t buf[KEYS_MAX_LEN];
    keys_event_t ev = { 0x04, 0, 0, KEYS_RELEASE };
    TEST_ASSERT_EQUAL_size_t(0, keys_encode(&ev, NULL, buf, sizeof buf));
    ev.act = KEYS_PRESS;
    const uint8_t none[] = { 0x00, 0x01, 0xE0, 0xE3, 0xE7, 0x39, 0x53, 0xFF };
    for (size_t i = 0; i < sizeof none; i++) {
        ev.usage = none[i];
        TEST_ASSERT_EQUAL_size_t(0, keys_encode(&ev, NULL, buf, sizeof buf));
    }
    ev.usage = 0x04;
    ev.act = KEYS_REPEAT;
    TEST_ASSERT_EQUAL_size_t(1, keys_encode(&ev, NULL, buf, sizeof buf));
}

void test_short_buffer_writes_nothing(void)
{
    uint8_t buf[4];
    memset(buf, 0xAA, sizeof buf);
    const keys_event_t ev = { 0x45, M_LCTRL, 0, KEYS_PRESS };
    TEST_ASSERT_EQUAL_size_t(0, keys_encode(&ev, NULL, buf, 3));
    for (size_t i = 0; i < sizeof buf; i++) TEST_ASSERT_EQUAL_UINT8(0xAA, buf[i]);
}

void test_modifier_keys(void)
{
    TEST_ASSERT_TRUE(keys_is_modifier(0xE0));
    TEST_ASSERT_TRUE(keys_is_modifier(0xE7));
    TEST_ASSERT_TRUE(keys_is_modifier(0x39));
    TEST_ASSERT_TRUE(keys_is_modifier(0x53));
    TEST_ASSERT_FALSE(keys_is_modifier(0x04));
    TEST_ASSERT_EQUAL_UINT8(KEYS_MOD_SUPER | KEYS_MOD_CTRL,
                            keys_mods(M_LGUI | M_RCTRL));
}

void test_chord_parse(void)
{
    keys_chord_t c = chord("F12");
    TEST_ASSERT_EQUAL_UINT8(0x45, c.usage);
    TEST_ASSERT_EQUAL_UINT8(0, c.mods);
    c = chord("Super+S");
    TEST_ASSERT_EQUAL_UINT8(0x16, c.usage);
    TEST_ASSERT_EQUAL_UINT8(KEYS_MOD_SUPER, c.mods);
    c = chord(" ctrl + ALT + del ");
    TEST_ASSERT_EQUAL_UINT8(0x4C, c.usage);
    TEST_ASSERT_EQUAL_UINT8(KEYS_MOD_CTRL | KEYS_MOD_ALT, c.mods);
    c = chord("Shift+PgUp");
    TEST_ASSERT_EQUAL_UINT8(0x4B, c.usage);
    TEST_ASSERT_EQUAL_UINT8(0x68, chord("F13").usage);
    TEST_ASSERT_EQUAL_UINT8(0x73, chord("F24").usage);
    TEST_ASSERT_EQUAL_UINT8(0x27, chord("Win+0").usage);
    TEST_ASSERT_EQUAL_UINT8(0x1E, chord("cmd+1").usage);
    TEST_ASSERT_EQUAL_UINT8(0x2C, chord("Space").usage);
    TEST_ASSERT_EQUAL_UINT8(0x62, chord("KP0").usage);
    TEST_ASSERT_EQUAL_UINT8(0x59, chord("kp1").usage);
    TEST_ASSERT_EQUAL_UINT8(0x61, chord("KP9").usage);
    TEST_ASSERT_EQUAL_UINT8(0x58, chord("KPEnter").usage);
}

void test_chord_parse_rejects(void)
{
    keys_chord_t c;
    const char *bad[] = { "", "Super", "Super+", "+S", "Super+S+T", "F25",
                          "F0", "Hyper+S", "Super++S", "Shift+Ctrl", "ab" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        TEST_ASSERT_FALSE_MESSAGE(keys_chord_parse(bad[i], &c), bad[i]);
}

void test_chord_list(void)
{
    keys_chord_t c[2];
    TEST_ASSERT_EQUAL_INT(0, keys_chord_list("", c, 2));
    TEST_ASSERT_EQUAL_INT(0, keys_chord_list("  ", c, 2));
    TEST_ASSERT_EQUAL_INT(2, keys_chord_list("F12, Super+M", c, 2));
    TEST_ASSERT_EQUAL_UINT8(0x10, c[1].usage);
    TEST_ASSERT_EQUAL_INT(-1, keys_chord_list("F12,Super+M,F1", c, 2));
    TEST_ASSERT_EQUAL_INT(-1, keys_chord_list("F12,bogus", c, 2));
    TEST_ASSERT_EQUAL_INT(-1, keys_chord_list("F12,", c, 2));
}

/* Modifiers match exactly, from either hand. */
void test_chord_match(void)
{
    const keys_chord_t s = chord("Super+S");
    TEST_ASSERT_TRUE(keys_chord_match(&s, 0x16, M_LGUI));
    TEST_ASSERT_TRUE(keys_chord_match(&s, 0x16, 0x80));
    TEST_ASSERT_FALSE(keys_chord_match(&s, 0x16, 0));
    TEST_ASSERT_FALSE(keys_chord_match(&s, 0x16, M_LGUI | M_LSHIFT));
    TEST_ASSERT_FALSE(keys_chord_match(&s, 0x17, M_LGUI));
    const keys_chord_t none = { 0, 0 };
    TEST_ASSERT_FALSE(keys_chord_match(&none, 0, 0));
}

/* A taken press takes its repeats and its release, then lets go. */
void test_held_takes_repeat_and_release(void)
{
    keys_held_t h = { { 0 } };
    keys_held_take(&h, 0x45);
    TEST_ASSERT_TRUE(keys_held_feed(&h, 0x45, KEYS_REPEAT));
    TEST_ASSERT_TRUE(keys_held_feed(&h, 0x45, KEYS_REPEAT));
    TEST_ASSERT_FALSE(keys_held_feed(&h, 0x04, KEYS_RELEASE));
    TEST_ASSERT_TRUE(keys_held_feed(&h, 0x45, KEYS_RELEASE));
    TEST_ASSERT_FALSE(keys_held_feed(&h, 0x45, KEYS_RELEASE));
    TEST_ASSERT_FALSE(keys_held_feed(&h, 0x45, KEYS_REPEAT));
}

/* A lost release must not swallow the next press of that key. */
void test_held_press_clears_stale_mark(void)
{
    keys_held_t h = { { 0 } };
    keys_held_take(&h, 0x16);
    TEST_ASSERT_FALSE(keys_held_feed(&h, 0x16, KEYS_PRESS));
    TEST_ASSERT_FALSE(keys_held_feed(&h, 0x16, KEYS_RELEASE));
}

void test_held_full_gives_way(void)
{
    keys_held_t h = { { 0 } };
    for (uint8_t u = 1; u <= KEYS_HELD_MAX; u++) keys_held_take(&h, u);
    keys_held_take(&h, 0x50);
    TEST_ASSERT_TRUE(keys_held_feed(&h, 0x50, KEYS_RELEASE));
    TEST_ASSERT_TRUE(keys_held_feed(&h, KEYS_HELD_MAX, KEYS_RELEASE));
}

/* kitty's own test vectors at flags 1 (kitty_tests/keys.py, dq). */
void test_kitty_disambiguate_vectors(void)
{
    kitty("a", 0, 0, "a");
    kitty("esc", 0, 0, "\x1b[27u");
    kitty("enter", 0, 0, "\r");
    kitty("enter", M_LSHIFT, 0, "\x1b[13;2u");
    kitty("tab", 0, 0, "\t");
    kitty("backspace", 0, 0, "\x7f");
    kitty("tab", M_LSHIFT, 0, "\x1b[9;2u");
    kitty("a", M_LCTRL, 0, "\x1b[97;5u");
    kitty("a", M_LALT, 0, "\x1b[97;3u");
    kitty("a", M_LCTRL | M_LSHIFT, 0, "\x1b[97;6u");
    kitty("a", M_LALT | M_LSHIFT, 0, "\x1b[97;4u");
    kitty("space", M_LCTRL, 0, "\x1b[32;5u");
    kitty("up", 0, 0, "\x1b[A");
    kitty("up", M_LCTRL, 0, "\x1b[1;5A");
}

/* Cases kitty's tests leave out, from the spec's functional key table. */
void test_kitty_disambiguate_rules(void)
{
    kitty("a", M_LSHIFT, 0, "A");
    kitty("space", M_LSHIFT, 0, " ");
    kitty("1", M_LCTRL, 0, "\x1b[49;5u");
    kitty("a", M_LGUI, 0, "\x1b[97;9u");
    kitty("backspace", M_LCTRL, 0, "\x1b[127;5u");
    kitty("esc", M_LALT, 0, "\x1b[27;3u");
    kitty("f1", 0, 0, "\x1b[P");
    kitty("f2", M_LSHIFT, 0, "\x1b[1;2Q");
    kitty("f3", 0, 0, "\x1b[13~");
    kitty("f3", M_LSHIFT, 0, "\x1b[13;2~");
    kitty("f5", 0, 0, "\x1b[15~");
    kitty("f12", M_LCTRL, 0, "\x1b[24;5~");
    kitty("f13", 0, 0, "\x1b[57376u");
    kitty("home", 0, 0, "\x1b[H");
    kitty("end", M_LSHIFT, 0, "\x1b[1;2F");
    kitty("delete", 0, 0, "\x1b[3~");
    kitty("pgup", M_LALT, 0, "\x1b[5;3~");
    kitty("printscreen", 0, 0, "\x1b[57361u");
    kitty("menu", 0, 0, "\x1b[57363u");
    /* DECCKM does not apply. */
    expect_ext(key("up"), 0, 0, 1, 0, true, "\x1b[A", 3);
}

void test_kitty_keypad(void)
{
    kitty("kp0", 0, NUM, "0");
    kitty("kp0", M_LCTRL, NUM, "\x1b[57399;133u");
    kitty("kpplus", 0, 0, "+");
    kitty("kpplus", M_LCTRL, 0, "\x1b[57413;5u");
    kitty("kpenter", 0, 0, "\x1b[57414u");
    kitty("kp8", 0, 0, "\x1b[57419u");
    kitty("kp9", 0, 0, "\x1b[57421u");
    kitty("kpdot", 0, 0, "\x1b[57426u");
    kitty("kp5", 0, 0, "\x1b[E");
    kitty("kp5", M_LCTRL, 0, "\x1b[1;5E");
}

/* Locks ride on keys that send no text, never on text. */
void test_kitty_lock_bits(void)
{
    kitty("esc", 0, CAPS, "\x1b[27;65u");
    kitty("up", 0, NUM, "\x1b[1;129A");
    kitty("a", 0, CAPS, "A");
    kitty("a", M_LCTRL, CAPS, "\x1b[97;69u");
    kitty("enter", 0, NUM, "\r");
    kitty("enter", M_LSHIFT, NUM, "\x1b[13;130u");
}

void test_kitty_sends_no_events_or_lone_keys(void)
{
    const keys_mode_t mode = { false, false, 1, 0 };
    uint8_t buf[KEYS_MAX_LEN];
    keys_event_t ev = { key("a"), 0, 0, KEYS_RELEASE };
    TEST_ASSERT_EQUAL_size_t(0, keys_encode(&ev, &mode, buf, sizeof buf));
    ev.act = KEYS_REPEAT;
    TEST_ASSERT_EQUAL_size_t(1, keys_encode(&ev, &mode, buf, sizeof buf));
    ev = (keys_event_t){ 0xE1, M_LSHIFT, 0, KEYS_PRESS };
    TEST_ASSERT_EQUAL_size_t(0, keys_encode(&ev, &mode, buf, sizeof buf));
    ev = (keys_event_t){ KEYS_HID_CAPSLOCK, 0, CAPS, KEYS_PRESS };
    TEST_ASSERT_EQUAL_size_t(0, keys_encode(&ev, &mode, buf, sizeof buf));
}

/* Flag 4 adds the shifted key, only with Shift down. US has no base-layout
 * key that differs, so that field never shows. */
void test_kitty_alternate_keys(void)
{
    kitty4("a", M_LCTRL | M_LSHIFT, "\x1b[97:65;6u");
    kitty4("1", M_LALT | M_LSHIFT, "\x1b[49:33;4u");
    kitty4("a", M_LSHIFT, "A");
    kitty4("a", M_LCTRL, "\x1b[97;5u");
    kitty4("space", M_LCTRL | M_LSHIFT, "\x1b[32;6u");
    /* Flag 4 alone changes nothing: legacy Ctrl+a. */
    expect_ext(key("a"), M_LCTRL, 0, 4, 0, false, "\x01", 1);
}

/* xterm's US pc105 table, modifyOtherKeys 1 ("user"). */
void test_mok_level1(void)
{
    MOK(1, "a", M_LSHIFT, "A");
    MOK(1, "a", M_LCTRL, "\x01");
    MOK(1, "a", M_LCTRL | M_LSHIFT, "\x01");
    MOK(1, "a", M_LALT, "\x1b[27;3;97~");
    MOK(1, "a", M_LALT | M_LSHIFT, "\x1b[27;4;65~");
    MOK(1, "a", M_LCTRL | M_LALT, "\x1b[27;7;97~");
    MOK(1, "1", M_LCTRL, "\x1b[27;5;49~");
    MOK(1, "1", M_LSHIFT, "!");
    MOK(1, "1", M_LCTRL | M_LSHIFT, "\x1b[27;6;33~");
    MOK(1, "1", M_LALT, "\x1b[27;3;49~");
    MOK(1, "semicolon", M_LCTRL, "\x1b[27;5;59~");
    MOK(1, "semicolon", M_LCTRL | M_LSHIFT, "\x1b[27;6;58~");
    MOK(1, "2", M_LCTRL, "\x00");
    MOK(1, "2", M_LCTRL | M_LSHIFT, "\x00");
    MOK(1, "2", M_LALT, "\x1b[27;3;50~");
    MOK(1, "space", M_LCTRL, "\x00");
    MOK(1, "space", M_LSHIFT, " ");
    MOK(1, "space", M_LALT, "\x1b[27;3;32~");
    MOK(1, "space", M_LCTRL | M_LALT, "\x1b[27;7;32~");
    MOK(1, "tab", M_LCTRL, "\x1b[27;5;9~");
    MOK(1, "tab", M_LALT, "\x1b[27;3;9~");
    MOK(1, "tab", M_LSHIFT, "\x1b[Z");
    MOK(1, "enter", M_LSHIFT, "\x1b[27;2;13~");
    MOK(1, "enter", M_LCTRL, "\x1b[27;5;13~");
    MOK(1, "backspace", M_LCTRL, "\x08");
    MOK(1, "backspace", M_LSHIFT, "\x7f");
    MOK(1, "esc", M_LCTRL, "\x1b");
    MOK(1, "esc", M_LALT, "\x1b[27;3;27~");
}

/* modifyOtherKeys 2 ("program"). */
void test_mok_level2(void)
{
    MOK(2, "a", M_LSHIFT, "\x1b[27;2;65~");
    MOK(2, "a", M_LCTRL, "\x1b[27;5;97~");
    MOK(2, "a", M_LCTRL | M_LSHIFT, "\x1b[27;6;65~");
    MOK(2, "1", M_LSHIFT, "!");
    MOK(2, "semicolon", M_LSHIFT, ":");
    MOK(2, "2", M_LSHIFT, "\x1b[27;2;64~");
    MOK(2, "2", M_LCTRL, "\x1b[27;5;50~");
    MOK(2, "2", M_LCTRL | M_LSHIFT, "\x1b[27;6;64~");
    MOK(2, "space", M_LSHIFT, "\x1b[27;2;32~");
    MOK(2, "space", M_LCTRL, "\x1b[27;5;32~");
    MOK(2, "backspace", M_LSHIFT, "\x1b[27;2;127~");
    MOK(2, "backspace", M_LALT, "\x1b[27;3;127~");
    MOK(2, "backspace", M_LCTRL, "\x08");
    MOK(2, "esc", M_LCTRL, "\x1b[27;5;27~");
    MOK(2, "esc", M_LSHIFT, "\x1b[27;2;27~");
}

/* Keys outside modifyOtherKeys keep their forms; Super goes out bare. */
void test_mok_leaves_other_keys(void)
{
    MOK(2, "a", 0, "a");
    MOK(2, "up", M_LCTRL, "\x1b[1;5A");
    MOK(2, "f5", M_LSHIFT, "\x1b[15;2~");
    MOK(2, "kp1", M_LCTRL, "\x1b[1;5F");
    MOK(2, "a", M_LGUI, "a");
    /* kitty's flag 1 wins over modifyOtherKeys. */
    expect_ext(key("a"), M_LCTRL, 0, 1, 2, false, "\x1b[97;5u", 7);
}

/* Flag 2: repeats and releases ride in the modifier field. Keys that
 * type text keep sending text and get no events. */
void test_kitty_event_types(void)
{
    kev("a", M_LCTRL, 0, P, 3, "\x1b[97;5u");
    kev("a", M_LCTRL, 0, R, 3, "\x1b[97;5:2u");
    kev("a", M_LCTRL, 0, U, 3, "\x1b[97;5:3u");
    kev("esc", 0, 0, U, 3, "\x1b[27;1:3u");
    kev("up", 0, 0, R, 3, "\x1b[1;1:2A");
    kev("up", 0, 0, U, 3, "\x1b[1;1:3A");
    kev("delete", M_LSHIFT, 0, U, 3, "\x1b[3;2:3~");
    kev("f13", 0, 0, U, 3, "\x1b[57376;1:3u");
    /* A text key's press types it; its events go as CSI u, no locks. */
    kev("a", 0, 0, P, 3, "a");
    kev("a", 0, 0, R, 3, "\x1b[97;1:2u");
    kev("a", 0, 0, U, 3, "\x1b[97;1:3u");
    kev("a", M_LSHIFT, 0, U, 3, "\x1b[97;2:3u");
    kev("a", 0, CAPS, U, 3, "\x1b[97;1:3u");
    kev("a", M_LSHIFT, 0, U, 7, "\x1b[97:65;2:3u");
    kev("kp1", 0, NUM, R, 3, "\x1b[57400;1:2u");
    /* Enter, Tab, Backspace: no releases below flag 8. */
    kev("enter", 0, 0, R, 3, "\r");
    kev("enter", 0, 0, U, 3, "");
    kev("enter", M_LSHIFT, 0, R, 3, "\x1b[13;2:2u");
    kev("enter", M_LSHIFT, 0, U, 3, "");
    kev("backspace", 0, 0, U, 3, "");
    /* Without flag 2 a repeat is a press. */
    kev("a", M_LCTRL, 0, R, 1, "\x1b[97;5u");
    kev("a", M_LCTRL, 0, U, 1, "");
    /* Lone modifiers need flag 8. */
    kusage(0xE0, M_LCTRL, 0, P, 3, "");
}

/* Flag 2 without 1 or 8: presses stay legacy, events take kitty's form.
 * The first four rows are kitty's own vectors (key_encoding_flags 0b10). */
void test_kitty_events_on_legacy(void)
{
    kev("a", 0, 0, P, 2, "a");
    kev("a", 0, 0, R, 2, "\x1b[97;1:2u");
    kev("a", 0, 0, U, 2, "\x1b[97;1:3u");
    kev("a", M_LSHIFT, 0, U, 2, "\x1b[97;2:3u");
    kev("up", 0, 0, P, 2, "\x1b[A");
    kev("up", 0, 0, R, 2, "\x1b[1;1:2A");
    kev("up", 0, 0, U, 2, "\x1b[1;1:3A");
    kev("pgdn", M_LCTRL, 0, U, 2, "\x1b[6;5:3~");
    kev("a", M_LCTRL, 0, P, 2, "\x01");
    kev("a", M_LCTRL, 0, R, 2, "\x1b[97;5:2u");
    kev("a", M_LCTRL, 0, U, 2, "\x1b[97;5:3u");
    kev("esc", 0, 0, U, 2, "\x1b[27;1:3u");
    kev("enter", 0, 0, R, 2, "\r");
    kev("enter", 0, 0, U, 2, "");
    /* DECCKM still applies to the press. */
    expect_ext(key("up"), 0, 0, 2, 0, true, "\x1bOA", 3);
}

/* Flag 8: every key is an escape code, lone modifiers included, with
 * lock bits on text keys too. It implies flag 1. */
void test_kitty_all_keys(void)
{
    kev("a", 0, 0, P, 8, "\x1b[97u");
    kev("a", M_LSHIFT, 0, P, 8, "\x1b[97;2u");
    kev("a", 0, CAPS, P, 8, "\x1b[97;65u");
    kev("space", 0, 0, P, 8, "\x1b[32u");
    kev("enter", 0, 0, P, 8, "\x1b[13u");
    kev("tab", 0, 0, P, 8, "\x1b[9u");
    kev("backspace", 0, 0, P, 8, "\x1b[127u");
    kev("kp1", 0, NUM, P, 8, "\x1b[57400;129u");
    kev("kpplus", 0, 0, P, 8, "\x1b[57413u");
    kev("a", 0, 0, U, 8, "");                    /* releases need flag 2 */
    kev("a", 0, 0, U, 10, "\x1b[97;1:3u");
    kev("enter", 0, 0, U, 10, "\x1b[13;1:3u");
    kev("a", M_LSHIFT, 0, P, 12, "\x1b[97:65;2u");
    /* A modifier key carries its own bit on press, not on release. */
    kusage(0xE1, M_LSHIFT, 0, P, 10, "\x1b[57441;2u");
    kusage(0xE1, 0, 0, U, 10, "\x1b[57441;1:3u");
    kusage(0xE4, M_RCTRL, 0, P, 8, "\x1b[57448;5u");
    kusage(0xE7, M_RGUI, 0, P, 8, "\x1b[57450;9u");
    kusage(KEYS_HID_CAPSLOCK, 0, CAPS, P, 8, "\x1b[57358;65u");
    kusage(KEYS_HID_NUMLOCK, 0, 0, P, 8, "\x1b[57360u");
    kusage(0x47, 0, 0, P, 1, "\x1b[57359u");    /* Scroll Lock types no text */
}

/* Flag 16 adds the text a key types; never a control code, never on a
 * release, and undefined (ignored) without flag 8. */
void test_kitty_associated_text(void)
{
    kev("a", 0, 0, P, 24, "\x1b[97;;97u");
    kev("a", M_LSHIFT, 0, P, 24, "\x1b[97;2;65u");
    kev("a", 0, CAPS, P, 24, "\x1b[97;65;65u");
    kev("a", M_LSHIFT, 0, P, 28, "\x1b[97:65;2;65u");
    kev("a", 0, 0, R, 26, "\x1b[97;1:2;97u");
    kev("a", 0, 0, U, 26, "\x1b[97;1:3u");
    kev("a", M_LCTRL, 0, P, 24, "\x1b[97;5u");
    kev("space", 0, 0, P, 24, "\x1b[32;;32u");
    kev("enter", 0, 0, P, 24, "\x1b[13u");
    kev("kp1", 0, NUM, P, 24, "\x1b[57400;129;49u");
    kev("kpenter", 0, 0, P, 24, "\x1b[57414u");
    kev("a", 0, 0, P, 17, "a");
}

void test_down_drops_unseen_releases(void)
{
    keys_down_t d = { 0 };
    keys_event_t ev = { key("a"), 0, 0, KEYS_RELEASE };
    TEST_ASSERT_FALSE(keys_down_feed(&d, &ev));
    ev.act = KEYS_REPEAT;
    TEST_ASSERT_FALSE(keys_down_feed(&d, &ev));
    ev.act = KEYS_PRESS;
    TEST_ASSERT_TRUE(keys_down_feed(&d, &ev));
    ev.act = KEYS_REPEAT;
    TEST_ASSERT_TRUE(keys_down_feed(&d, &ev));
    ev.act = KEYS_RELEASE;
    TEST_ASSERT_TRUE(keys_down_feed(&d, &ev));
    TEST_ASSERT_FALSE(keys_down_feed(&d, &ev));
    TEST_ASSERT_EQUAL_UINT8(0, d.n);
}

/* On the way out: keys first, then each modifier clearing its own bit. */
void test_down_owes_releases(void)
{
    keys_down_t d = { 0 };
    const keys_event_t evs[] = {
        { 0xE0, M_LCTRL, CAPS, KEYS_PRESS },
        { 0xE1, M_LCTRL | M_LSHIFT, CAPS, KEYS_PRESS },
        { key("a"), M_LCTRL | M_LSHIFT, CAPS, KEYS_PRESS },
    };
    for (size_t i = 0; i < 3; i++) TEST_ASSERT_TRUE(keys_down_feed(&d, &evs[i]));

    keys_event_t out;
    TEST_ASSERT_TRUE(keys_down_next_release(&d, &out));
    TEST_ASSERT_EQUAL_HEX8(key("a"), out.usage);
    TEST_ASSERT_EQUAL_HEX8(M_LCTRL | M_LSHIFT, out.hid_mods);
    TEST_ASSERT_EQUAL_UINT8(KEYS_RELEASE, out.act);
    TEST_ASSERT_EQUAL_UINT8(CAPS, out.locks);

    uint8_t mods_after = 0xFF;
    int seen = 0;
    while (keys_down_next_release(&d, &out)) {
        TEST_ASSERT_TRUE(keys_is_modifier(out.usage));
        TEST_ASSERT_EQUAL_HEX8(0, out.hid_mods & (1u << (out.usage - 0xE0)));
        mods_after = out.hid_mods;
        seen++;
    }
    TEST_ASSERT_EQUAL_INT(2, seen);
    TEST_ASSERT_EQUAL_HEX8(0, mods_after);
}

/* A full set still sends the press. The remote then gets no release. */
void test_down_full(void)
{
    keys_down_t d = { 0 };
    for (uint8_t i = 0; i < KEYS_DOWN_MAX + 2; i++) {
        const keys_event_t ev = { (uint8_t)(0x04 + i), 0, 0, KEYS_PRESS };
        TEST_ASSERT_TRUE(keys_down_feed(&d, &ev));
    }
    TEST_ASSERT_EQUAL_UINT8(KEYS_DOWN_MAX, d.n);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_printable_unshifted_and_shifted);
    RUN_TEST(test_right_hand_modifiers_count);
    RUN_TEST(test_ctrl_letters);
    RUN_TEST(test_ctrl_table);
    RUN_TEST(test_ctrl_leaves_other_ascii_alone);
    RUN_TEST(test_alt_prefixes_escape);
    RUN_TEST(test_caps_lock_inverts_shift_on_letters);
    RUN_TEST(test_caps_lock_leaves_other_keys_alone);
    RUN_TEST(test_super_drops_in_legacy);
    RUN_TEST(test_enter);
    RUN_TEST(test_escape);
    RUN_TEST(test_backspace);
    RUN_TEST(test_tab_and_back_tab);
    RUN_TEST(test_space);
    RUN_TEST(test_arrow_usage_ids);
    RUN_TEST(test_nav_cluster_usage_ids);
    RUN_TEST(test_function_key_usage_ids);
    RUN_TEST(test_arrows_follow_application_cursor_mode);
    RUN_TEST(test_right_hand_modifiers_on_special_keys);
    RUN_TEST(test_keypad_num_lock_on_types);
    RUN_TEST(test_keypad_num_lock_off_navigates);
    RUN_TEST(test_keypad_operators_ignore_num_lock);
    RUN_TEST(test_keypad_application_mode);
    RUN_TEST(test_keys_char_and_nav);
    RUN_TEST(test_release_modifiers_and_unknown_write_nothing);
    RUN_TEST(test_short_buffer_writes_nothing);
    RUN_TEST(test_modifier_keys);
    RUN_TEST(test_chord_parse);
    RUN_TEST(test_chord_parse_rejects);
    RUN_TEST(test_chord_list);
    RUN_TEST(test_chord_match);
    RUN_TEST(test_held_takes_repeat_and_release);
    RUN_TEST(test_held_press_clears_stale_mark);
    RUN_TEST(test_held_full_gives_way);
    RUN_TEST(test_kitty_disambiguate_vectors);
    RUN_TEST(test_kitty_disambiguate_rules);
    RUN_TEST(test_kitty_keypad);
    RUN_TEST(test_kitty_lock_bits);
    RUN_TEST(test_kitty_sends_no_events_or_lone_keys);
    RUN_TEST(test_kitty_alternate_keys);
    RUN_TEST(test_mok_level1);
    RUN_TEST(test_mok_level2);
    RUN_TEST(test_mok_leaves_other_keys);
    RUN_TEST(test_kitty_event_types);
    RUN_TEST(test_kitty_events_on_legacy);
    RUN_TEST(test_kitty_all_keys);
    RUN_TEST(test_kitty_associated_text);
    RUN_TEST(test_down_drops_unseen_releases);
    RUN_TEST(test_down_owes_releases);
    RUN_TEST(test_down_full);
    return UNITY_END();
}
