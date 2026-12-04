/*
 * keys -- one key event to terminal bytes, the US layout, and the deck's
 * shortcut chords. Pure C, no OS headers, host-tested (tests/keys).
 *
 * A key crosses the input queue as a USB HID usage and the HID modifier
 * byte, left and right apart. An action and the lock state come with it.
 * Nothing decides what it types until the point of send.
 * docs/keyboard.md has the why.
 */

#ifndef KEYS_H
#define KEYS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Event action. */
#define KEYS_PRESS    0
#define KEYS_REPEAT   1
#define KEYS_RELEASE  2

/* Lock state bits, as the input backends report them. */
#define KEYS_LOCK_CAPS  0x01u
#define KEYS_LOCK_NUM   0x02u

/* Side-free modifier set, kitty's bit weights. */
#define KEYS_MOD_SHIFT  0x01u
#define KEYS_MOD_ALT    0x02u
#define KEYS_MOD_CTRL   0x04u
#define KEYS_MOD_SUPER  0x08u

/* HID usages the shell names. */
#define KEYS_HID_CAPSLOCK  0x39u
#define KEYS_HID_NUMLOCK   0x53u
#define KEYS_HID_LCTRL     0xE0u
#define KEYS_HID_RGUI      0xE7u

/* Longest sequence any mode writes. */
#define KEYS_MAX_LEN  32

typedef struct {
    uint8_t usage;    /* USB HID usage                     */
    uint8_t hid_mods; /* HID modifier byte                 */
    uint8_t locks;    /* KEYS_LOCK_*                       */
    uint8_t act;      /* KEYS_PRESS / REPEAT / RELEASE     */
} keys_event_t;

/* Terminal modes the encoder reads. */
typedef struct {
    bool    app_cursor;  /* DECCKM                                  */
    bool    app_keypad;  /* DECKPAM                                 */
    uint8_t kitty;       /* kitty keyboard flags                    */
    uint8_t mok;         /* xterm modifyOtherKeys level, 0-2        */
} keys_mode_t;

/** Fold a HID modifier byte to KEYS_MOD_*. */
uint8_t keys_mods(uint8_t hid_mods);

/** True for the eight modifier keys and the two lock keys. */
bool keys_is_modifier(uint8_t usage);

/** Bytes a key event sends. kitty's flag 1 or 8 selects kitty's form,
 *  and its flag 2 adds repeats and releases. Else modifyOtherKeys encodes
 *  the keys it covers. Else the key takes xterm's legacy form. A key with
 *  no encoding writes nothing. Returns the count,
 *  0 when nothing fits in @p cap. */
size_t keys_encode(const keys_event_t *ev, const keys_mode_t *mode,
                   uint8_t *buf, size_t cap);

/** The printable ASCII character the key types, or 0. Only Shift and
 *  Caps Lock count; this function ignores Ctrl, Alt and Super. */
char keys_char(uint8_t usage, uint8_t hid_mods, uint8_t locks);

/** With Num Lock off, the main-cluster usage of a keypad key: 8 is Up,
 *  1 is End. Else @p usage unchanged. */
uint8_t keys_nav(uint8_t usage, uint8_t locks);

typedef struct {
    uint8_t usage;    /* 0 = unbound */
    uint8_t mods;     /* KEYS_MOD_*  */
} keys_chord_t;

/** Parse "Super+S" or "Ctrl+Alt+Del" (case does not matter). False on an
 *  unknown name, a missing key or a modifier given as the key. */
bool keys_chord_parse(const char *s, keys_chord_t *out);

/** Parse a list split by ',', up to @p max chords. An empty string is an
 *  empty list. Returns the count, or -1 when any entry does not parse. */
int keys_chord_list(const char *s, keys_chord_t *out, int max);

/** True when a key with these HID modifiers is the chord. */
bool keys_chord_match(const keys_chord_t *c, uint8_t usage, uint8_t hid_mods);

/* Keys the shell took on press. The shell also takes their repeats and
 * release. */
#define KEYS_HELD_MAX 8
typedef struct {
    uint8_t usage[KEYS_HELD_MAX];
} keys_held_t;

/** Mark @p usage as taken until its release. */
void keys_held_take(keys_held_t *h, uint8_t usage);

/** Feed a repeat or release. True when the shell took the key: drop the
 *  event. A release clears the mark. A press clears a stale mark first. */
bool keys_held_feed(keys_held_t *h, uint8_t usage, uint8_t act);

/* Keys the remote saw pressed and has not seen released. A boot report
 * holds 6 keys and 8 modifiers; the two lock keys fit as well. */
#define KEYS_DOWN_MAX 16
typedef struct {
    uint8_t usage[KEYS_DOWN_MAX];
    uint8_t n;
    uint8_t hid_mods;   /* the modifier byte of the last event */
    uint8_t locks;
} keys_down_t;

/** Record an event bound for the remote. False for a repeat or release
 *  of a key the remote never saw pressed: drop that event. */
bool keys_down_feed(keys_down_t *d, const keys_event_t *ev);

/** The next release the remote needs: keys first, then modifiers. A
 *  modifier's release clears its bit for the events after it. False when
 *  the set is empty. */
bool keys_down_next_release(keys_down_t *d, keys_event_t *out);

#endif /* KEYS_H */
