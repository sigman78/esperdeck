/*
 * keys_proto.c -- the kitty keyboard protocol (flags 1 and 4) and xterm's
 * modifyOtherKeys (levels 1 and 2). The rules come from kitty's protocol
 * specification and xterm's US PC105 key table. docs/keyboard.md, "Built
 * so far", lists the one departure and the conflicts between xterm texts.
 */

#include "keys_internal.h"

#define KITTY_DISAMBIGUATE 0x01u
#define KITTY_ALTERNATES   0x04u

/* kitty's modifier weights past the four real ones. */
#define KITTY_CAPS 64u
#define KITTY_NUM  128u

static size_t put_num(uint8_t *t, size_t n, uint32_t v)
{
    char d[10];
    int  k = 0;
    do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) t[n++] = (uint8_t)d[--k];
    return n;
}

/* CSI num[:shifted][;mods] final. A letter final with no number and no
 * modifiers is the short form, CSI A. */
static size_t csi(uint8_t *t, uint32_t num, uint32_t shifted, uint32_t mods,
                  char final)
{
    size_t n = 0;
    t[n++] = KEYS_ESC;
    t[n++] = '[';
    const bool letter = final != 'u' && final != '~';
    if (!(letter && num == 1 && mods == 1)) {
        n = put_num(t, n, num);
        if (shifted) { t[n++] = ':'; n = put_num(t, n, shifted); }
        if (mods != 1) { t[n++] = ';'; n = put_num(t, n, mods); }
    }
    t[n++] = (uint8_t)final;
    return n;
}

/* Keys with no character: kitty keeps xterm's forms where they exist. */
typedef struct { uint8_t usage; uint16_t num; char final; } fkey_t;
static const fkey_t s_fkeys[] = {
    { 0x3A, 1, 'P' },  { 0x3B, 1, 'Q' },  { 0x3C, 13, '~' }, { 0x3D, 1, 'S' },
    { 0x3E, 15, '~' }, { 0x3F, 17, '~' }, { 0x40, 18, '~' }, { 0x41, 19, '~' },
    { 0x42, 20, '~' }, { 0x43, 21, '~' }, { 0x44, 23, '~' }, { 0x45, 24, '~' },
    { 0x46, 57361, 'u' },                        /* PrintScreen */
    { 0x48, 57362, 'u' },                        /* Pause       */
    { 0x49, 2, '~' },  { 0x4A, 1, 'H' },  { 0x4B, 5, '~' },  { 0x4C, 3, '~' },
    { 0x4D, 1, 'F' },  { 0x4E, 6, '~' },  { 0x4F, 1, 'C' },  { 0x50, 1, 'D' },
    { 0x51, 1, 'B' },  { 0x52, 1, 'A' },
    { 0x65, 57363, 'u' },                        /* Menu        */
};

static const fkey_t *fkey(uint8_t u)
{
    for (size_t i = 0; i < sizeof s_fkeys / sizeof s_fkeys[0]; i++)
        if (s_fkeys[i].usage == u) return &s_fkeys[i];
    return NULL;
}

size_t keys_kitty(const keys_event_t *ev, uint8_t flags, uint8_t *t)
{
    const uint8_t u = ev->usage;
    if (ev->act == KEYS_RELEASE || keys_is_modifier(u) || u == 0x47)
        return 0;                    /* events and lone keys need flags 2, 8 */

    const uint8_t real = keys_mods(ev->hid_mods);
    /* Lock bits ride along on keys that send no text. */
    const uint32_t mv = 1u + real +
                        ((ev->locks & KEYS_LOCK_CAPS) ? KITTY_CAPS : 0u) +
                        ((ev->locks & KEYS_LOCK_NUM)  ? KITTY_NUM  : 0u);
    const bool text = (real & (uint8_t)~KEYS_MOD_SHIFT) == 0;

    /* With no modifier, Enter, Tab and Backspace keep their bytes. A
     * shell then stays usable after a program dies with the flags on. */
    switch (u) {
    case 0x28: if (!real) { t[0] = '\r'; return 1; } return csi(t, 13, 0, mv, 'u');
    case 0x2B: if (!real) { t[0] = '\t'; return 1; } return csi(t, 9, 0, mv, 'u');
    case 0x2A: if (!real) { t[0] = 0x7F; return 1; } return csi(t, 127, 0, mv, 'u');
    case 0x29: return csi(t, 27, 0, mv, 'u');
    default:   break;
    }

    char base, shifted;
    if (keys_us_pair(u, &base, &shifted)) {
        if (text) {
            t[0] = (uint8_t)keys_char(u, ev->hid_mods, ev->locks);
            return 1;
        }
        const bool alt = (flags & KITTY_ALTERNATES) && (real & KEYS_MOD_SHIFT) &&
                         shifted != base;
        return csi(t, (uint8_t)base, alt ? (uint8_t)shifted : 0u, mv, 'u');
    }

    const keys_kp_t *kp = keys_keypad(u);
    if (kp) {
        if (kp->digit && !(ev->locks & KEYS_LOCK_NUM)) {
            if (kp->knav == 1) return csi(t, 1, 0, mv, 'E');
            return csi(t, kp->knav, 0, mv, 'u');
        }
        if (text && kp->ch != '\r') { t[0] = (uint8_t)kp->ch; return 1; }
        return csi(t, kp->kcode, 0, mv, 'u');
    }

    if (u >= 0x68 && u <= 0x73)                    /* F13-F24 */
        return csi(t, 57376u + (u - 0x68u), 0, mv, 'u');
    const fkey_t *f = fkey(u);
    return f ? csi(t, f->num, 0, mv, f->final) : 0;
}

/* xterm's form: CSI 27 ; mods ; code ~. Shift stays in mods; the code is
 * the character the key types, shifted. */
static size_t mok_form(uint8_t *t, uint8_t mods, uint8_t code)
{
    size_t n = 0;
    t[n++] = KEYS_ESC; t[n++] = '['; t[n++] = '2'; t[n++] = '7'; t[n++] = ';';
    n = put_num(t, n, 1u + mods);
    t[n++] = ';';
    n = put_num(t, n, code);
    t[n++] = '~';
    return n;
}

size_t keys_mok(const keys_event_t *ev, uint8_t level, uint8_t *t)
{
    const uint8_t u  = ev->usage;
    /* Super belongs to the deck: an unbound Super chord goes out without it. */
    const uint8_t rm = keys_mods(ev->hid_mods) & (uint8_t)~KEYS_MOD_SUPER;
    const bool    l2 = level >= 2;
    if (!rm) return 0;

    switch (u) {
    case 0x28:                                    /* Enter */
        return mok_form(t, rm, '\r');
    case 0x2B:                                    /* Tab; Shift+Tab is CSI Z */
        return rm == KEYS_MOD_SHIFT ? 0 : mok_form(t, rm, '\t');
    case 0x2A:                                    /* Backspace */
        return l2 && (rm & (KEYS_MOD_SHIFT | KEYS_MOD_ALT)) ? mok_form(t, rm, 0x7F) : 0;
    case 0x29:                                    /* Esc */
        return l2 || (rm & KEYS_MOD_ALT) ? mok_form(t, rm, KEYS_ESC) : 0;
    case 0x2C:                                    /* Space */
        return l2 || (rm & KEYS_MOD_ALT) ? mok_form(t, rm, ' ') : 0;
    default:
        break;
    }

    char base, shifted;
    if (!keys_us_pair(u, &base, &shifted)) return 0;   /* keypad, F-keys */
    const char c = keys_char(u, ev->hid_mods, ev->locks);
    bool encode;
    if (!l2) {
        /* Level 1 leaves keys with a well-known Ctrl byte alone. */
        const bool ctrl_byte = keys_ctrl_byte(c) != (uint8_t)c;
        encode = ctrl_byte ? (rm & KEYS_MOD_ALT) != 0
                           : (rm & (KEYS_MOD_ALT | KEYS_MOD_CTRL)) != 0;
    } else {
        /* Level 2: Shift alone only for @, letters and the rest of 0x40-0x7E. */
        encode = (rm & (KEYS_MOD_ALT | KEYS_MOD_CTRL)) != 0 ||
                 (c >= 0x40 && c < 0x7F);
    }
    return encode ? mok_form(t, rm, (uint8_t)c) : 0;
}
