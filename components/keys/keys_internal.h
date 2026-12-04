/*
 * keys_internal.h -- the tables keys.c owns, shared with keys_proto.c.
 */

#ifndef KEYS_INTERNAL_H
#define KEYS_INTERNAL_H

#include "keys.h"

#define KEYS_ESC 0x1B

/* A keypad key. ch: its character. ss3: its SS3 final in DECKPAM.
 * kcode, knav: its kitty codes with Num Lock on and off. knav 1 is the
 * Begin key, CSI E. */
typedef struct {
    uint8_t  usage;
    char     ch;
    char     ss3;
    bool     digit;
    uint16_t kcode;
    uint16_t knav;
} keys_kp_t;

const keys_kp_t *keys_keypad(uint8_t usage);

/* A main-block text key's unshifted and shifted character. False for any
 * other key, Enter to Tab included. */
bool keys_us_pair(uint8_t usage, char *base, char *shifted);

/* xterm's legacy Ctrl table; ASCII not in it stays as it is. */
uint8_t keys_ctrl_byte(char c);

/* The kitty and modifyOtherKeys forms. 0 when the key has none there:
 * kitty then sends nothing, modifyOtherKeys falls back to legacy. */
size_t keys_kitty(const keys_event_t *ev, uint8_t flags, uint8_t *t);
/* kitty flag 2 with neither 1 nor 8. A key with a legacy CSI form gets
 * its repeat or release form. Every other key gets 0. */
size_t keys_kitty_events(const keys_event_t *ev, uint8_t *t);
size_t keys_mok(const keys_event_t *ev, uint8_t level, uint8_t *t);

#endif /* KEYS_INTERNAL_H */
