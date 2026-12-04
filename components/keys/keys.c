/*
 * keys.c -- the US layout and xterm's legacy encoding of a key event.
 *
 * Text keys follow the legacy rules of the kitty specification. Alt puts
 * ESC first. Ctrl maps through its table and leaves other ASCII alone.
 * Keys with no character go through vtkeys. docs/keyboard.md, "The
 * encoder", lists every rule and why.
 */

#include "keys_internal.h"
#include "vtkeys.h"

#define ESC KEYS_ESC

/* HID modifier byte: bit 0 LCtrl, 1 LShift, 2 LAlt, 3 LGUI, 4-7 right. */
uint8_t keys_mods(uint8_t m)
{
    return (uint8_t)((m & 0x22u ? KEYS_MOD_SHIFT : 0u) |
                     (m & 0x44u ? KEYS_MOD_ALT   : 0u) |
                     (m & 0x11u ? KEYS_MOD_CTRL  : 0u) |
                     (m & 0x88u ? KEYS_MOD_SUPER : 0u));
}

bool keys_is_modifier(uint8_t u)
{
    return (u >= KEYS_HID_LCTRL && u <= KEYS_HID_RGUI) ||
           u == KEYS_HID_CAPSLOCK || u == KEYS_HID_NUMLOCK;
}

/* { unshifted, shifted } for usages 0x04..0x38. Enter to Space have no
 * character here: keys_encode handles them on their own. */
static const char s_us[][2] = {
    /* 0x04 */ { 'a', 'A' }, { 'b', 'B' }, { 'c', 'C' }, { 'd', 'D' },
    /* 0x08 */ { 'e', 'E' }, { 'f', 'F' }, { 'g', 'G' }, { 'h', 'H' },
    /* 0x0C */ { 'i', 'I' }, { 'j', 'J' }, { 'k', 'K' }, { 'l', 'L' },
    /* 0x10 */ { 'm', 'M' }, { 'n', 'N' }, { 'o', 'O' }, { 'p', 'P' },
    /* 0x14 */ { 'q', 'Q' }, { 'r', 'R' }, { 's', 'S' }, { 't', 'T' },
    /* 0x18 */ { 'u', 'U' }, { 'v', 'V' }, { 'w', 'W' }, { 'x', 'X' },
    /* 0x1C */ { 'y', 'Y' }, { 'z', 'Z' },
    /* 0x1E */ { '1', '!' }, { '2', '@' }, { '3', '#' }, { '4', '$' },
    /* 0x22 */ { '5', '%' }, { '6', '^' }, { '7', '&' }, { '8', '*' },
    /* 0x26 */ { '9', '(' }, { '0', ')' },
    /* 0x28 */ { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },
    /* 0x2C */ { ' ', ' ' }, { '-', '_' }, { '=', '+' }, { '[', '{' },
    /* 0x30 */ { ']', '}' }, { '\\', '|' }, { '#', '~' }, { ';', ':' },
    /* 0x34 */ { '\'', '"' }, { '`', '~' }, { ',', '<' }, { '.', '>' },
    /* 0x38 */ { '/', '?' },
};

#define US_MIN     0x04u
#define US_MAX     0x38u
#define LETTER_MAX 0x1Du
#define NONUS_BSL  0x64u    /* the ISO key beside left Shift */

/* Keypad usages: character, SS3 final in DECKPAM, kitty codes. */
static const keys_kp_t s_kp[] = {
    { 0x54, '/', 'o', false, 57410, 0 }, { 0x55, '*', 'j', false, 57411, 0 },
    { 0x56, '-', 'm', false, 57412, 0 }, { 0x57, '+', 'k', false, 57413, 0 },
    { 0x58, '\r', 'M', false, 57414, 0 },
    { 0x59, '1', 'q', true, 57400, 57424 }, { 0x5A, '2', 'r', true, 57401, 57420 },
    { 0x5B, '3', 's', true, 57402, 57422 }, { 0x5C, '4', 't', true, 57403, 57417 },
    { 0x5D, '5', 'u', true, 57404, 1 },     { 0x5E, '6', 'v', true, 57405, 57418 },
    { 0x5F, '7', 'w', true, 57406, 57423 }, { 0x60, '8', 'x', true, 57407, 57419 },
    { 0x61, '9', 'y', true, 57408, 57421 }, { 0x62, '0', 'p', true, 57399, 57425 },
    { 0x63, '.', 'n', true, 57409, 57426 },
    { 0x67, '=', 'X', false, 57415, 0 },
};

const keys_kp_t *keys_keypad(uint8_t u)
{
    for (size_t i = 0; i < sizeof s_kp / sizeof s_kp[0]; i++)
        if (s_kp[i].usage == u) return &s_kp[i];
    return NULL;
}

bool keys_us_pair(uint8_t u, char *base, char *shifted)
{
    if (u == NONUS_BSL) { *base = '\\'; *shifted = '|'; return true; }
    if (u < US_MIN || u > US_MAX || !s_us[u - US_MIN][0]) return false;
    *base    = s_us[u - US_MIN][0];
    *shifted = s_us[u - US_MIN][1];
    return true;
}

/* Num Lock off: the keypad's printed navigation key. 5 has none. */
uint8_t keys_nav(uint8_t u, uint8_t locks)
{
    /* Keypad 1..9, 0, . in usage order (0x59..0x63). */
    static const uint8_t nav[] = {
        0x4D, 0x51, 0x4E, 0x50, 0x5D, 0x4F, 0x4A, 0x52, 0x4B, 0x49, 0x4C,
    };
    if (locks & KEYS_LOCK_NUM) return u;
    if (u >= 0x59 && u <= 0x63) return nav[u - 0x59];
    return u;
}

char keys_char(uint8_t u, uint8_t hid_mods, uint8_t locks)
{
    const bool shift = (keys_mods(hid_mods) & KEYS_MOD_SHIFT) != 0;
    if (u >= US_MIN && u <= US_MAX) {
        bool up = shift;
        if ((locks & KEYS_LOCK_CAPS) && u <= LETTER_MAX) up = !up;
        return s_us[u - US_MIN][up ? 1 : 0];
    }
    if (u == NONUS_BSL) return shift ? '|' : '\\';
    const keys_kp_t *k = keys_keypad(u);
    if (k && k->ch != '\r' && (!k->digit || (locks & KEYS_LOCK_NUM)))
        return k->ch;
    return 0;
}

uint8_t keys_ctrl_byte(char c)
{
    if (c >= 'a' && c <= 'z') return (uint8_t)(c - 'a' + 1);
    if (c >= 'A' && c <= 'Z') return (uint8_t)(c - 'A' + 1);
    switch (c) {
    case ' ': case '2': case '@':  return 0;
    case '3': case '[':            return 27;
    case '4': case '\\':           return 28;
    case '5': case ']':            return 29;
    case '6': case '^': case '~':  return 30;
    case '7': case '/': case '_':  return 31;
    case '8': case '?':            return 127;
    default:                       return (uint8_t)c;
    }
}

/* The keypad's 5 with Num Lock off: xterm's "Begin", CSI E. */
static size_t begin_key(uint8_t mods, bool app_cursor, uint8_t *t)
{
    size_t n = 0;
    t[n++] = ESC;
    mods &= KEYS_MOD_SHIFT | KEYS_MOD_ALT | KEYS_MOD_CTRL;
    if (!mods) {
        t[n++] = app_cursor ? 'O' : '[';
    } else {
        t[n++] = '['; t[n++] = '1'; t[n++] = ';';
        t[n++] = (uint8_t)('1' + mods);
    }
    t[n++] = 'E';
    return n;
}

/* Alt prefix, then one byte. */
static size_t one(bool alt, uint8_t b, uint8_t *t)
{
    size_t n = 0;
    if (alt) t[n++] = ESC;
    t[n++] = b;
    return n;
}

size_t keys_encode(const keys_event_t *ev, const keys_mode_t *mode,
                   uint8_t *buf, size_t cap)
{
    if (!ev || !buf) return 0;
    const keys_mode_t none = { 0 };
    if (!mode) mode = &none;

    uint8_t t[KEYS_MAX_LEN];
    size_t  n = 0;
    if (mode->kitty & 0x09u) {           /* flag 1 or 8; 4 and 16 add to them */
        n = keys_kitty(ev, mode->kitty, t);
        goto out;
    }
    if ((mode->kitty & 0x02u) && ev->act != KEYS_PRESS) {
        /* Flag 2 alone: the press stays legacy, its events take kitty's
         * form, as kitty sends them. */
        n = keys_kitty(ev, mode->kitty | 0x01u, t);
        goto out;
    }
    if (ev->act == KEYS_RELEASE || keys_is_modifier(ev->usage)) return 0;
    if (mode->mok && (n = keys_mok(ev, mode->mok, t)) != 0) goto out;

    const uint8_t m     = keys_mods(ev->hid_mods);
    const bool    alt   = m & KEYS_MOD_ALT;
    const bool    ctrl  = m & KEYS_MOD_CTRL;
    const bool    shift = m & KEYS_MOD_SHIFT;
    uint8_t       u     = ev->usage;

    const keys_kp_t *kp = keys_keypad(u);
    if (kp && kp->digit && !(ev->locks & KEYS_LOCK_NUM)) {
        u = keys_nav(u, ev->locks);
        if (u == 0x5D) {
            n = begin_key(m, mode->app_cursor, t);
            goto out;
        }
        kp = NULL;                    /* now a navigation key */
    } else if (kp && mode->app_keypad && !alt && !ctrl) {
        t[n++] = ESC; t[n++] = 'O'; t[n++] = (uint8_t)kp->ss3;
        goto out;
    }

    if (u == 0x28 || (kp && kp->ch == '\r')) {
        n = one(alt, '\r', t);
    } else if (u == 0x29) {
        n = one(alt, ESC, t);
    } else if (u == 0x2A) {
        n = one(alt, ctrl ? 0x08 : 0x7F, t);
    } else if (u == 0x2B) {
        if (alt) t[n++] = ESC;
        if (shift) { t[n++] = ESC; t[n++] = '['; t[n++] = 'Z'; }
        else         t[n++] = '\t';
    } else {
        const char c = keys_char(u, ev->hid_mods, ev->locks);
        if (c) {
            n = one(alt, ctrl ? keys_ctrl_byte(c) : (uint8_t)c, t);
        } else {
            n = vtkeys_encode(vtkeys_from_hid(u),
                              vtkeys_mods_from_hid(ev->hid_mods),
                              mode->app_cursor, t, sizeof t);
        }
    }

out:
    if (n == 0 || n > cap) return 0;
    for (size_t i = 0; i < n; i++) buf[i] = t[i];
    return n;
}
