/*
 * keys_proto.c -- the kitty keyboard protocol (all five flags) and
 * xterm's modifyOtherKeys (levels 1 and 2). The rules come from kitty's
 * protocol specification and xterm's US PC105 key table. docs/keyboard.md, "Built
 * so far", lists the one departure and the conflicts between xterm texts.
 */

#include "keys_internal.h"

#define KITTY_DISAMBIGUATE 0x01u
#define KITTY_EVENTS       0x02u
#define KITTY_ALTERNATES   0x04u
#define KITTY_ALL_KEYS     0x08u
#define KITTY_TEXT         0x10u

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

/* One kitty key event. type: 1 press, 2 repeat, 3 release. text: the
 * code point the key types, 0 for none. */
typedef struct {
    uint32_t num, shifted, mods, text;
    uint8_t  type;
    char     final;
} kev_t;

/* CSI num[:shifted][;mods[:type]][;text] final. A letter final with
 * nothing to add is the short form, CSI A. */
static size_t csi(uint8_t *t, const kev_t *k)
{
    size_t n = 0;
    t[n++] = KEYS_ESC;
    t[n++] = '[';
    const bool letter = k->final != 'u' && k->final != '~';
    const bool modf   = k->mods != 1 || k->type != 1;
    if (!(letter && k->num == 1 && !modf)) {
        n = put_num(t, n, k->num);
        if (k->shifted) { t[n++] = ':'; n = put_num(t, n, k->shifted); }
        if (modf || k->text) t[n++] = ';';
        if (modf) {
            n = put_num(t, n, k->mods);
            if (k->type != 1) { t[n++] = ':'; t[n++] = (uint8_t)('0' + k->type); }
        }
        if (k->text) { t[n++] = ';'; n = put_num(t, n, k->text); }
    }
    t[n++] = (uint8_t)k->final;
    return n;
}

/* Keys with no character: kitty keeps xterm's forms where they exist. */
typedef struct { uint8_t usage; uint16_t num; char final; } fkey_t;
static const fkey_t s_fkeys[] = {
    { 0x3A, 1, 'P' },  { 0x3B, 1, 'Q' },  { 0x3C, 13, '~' }, { 0x3D, 1, 'S' },
    { 0x3E, 15, '~' }, { 0x3F, 17, '~' }, { 0x40, 18, '~' }, { 0x41, 19, '~' },
    { 0x42, 20, '~' }, { 0x43, 21, '~' }, { 0x44, 23, '~' }, { 0x45, 24, '~' },
    { 0x46, 57361, 'u' },                        /* PrintScreen */
    { 0x47, 57359, 'u' },                        /* Scroll Lock */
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

/* Modifier and lock keys, HID 0xE0-0xE7 then Caps and Num Lock. */
static uint32_t modifier_code(uint8_t u)
{
    static const uint16_t mods[8] = {
        57442, 57441, 57443, 57444,              /* left Ctrl Shift Alt Super  */
        57448, 57447, 57449, 57450,              /* right Ctrl Shift Alt Super */
    };
    if (u >= KEYS_HID_LCTRL && u <= KEYS_HID_RGUI) return mods[u - KEYS_HID_LCTRL];
    return u == KEYS_HID_CAPSLOCK ? 57358u : 57360u;
}

static uint8_t event_type(uint8_t act)
{
    return act == KEYS_RELEASE ? 3 : act == KEYS_REPEAT ? 2 : 1;
}

size_t keys_kitty(const keys_event_t *ev, uint8_t flags, uint8_t *t)
{
    const uint8_t u      = ev->usage;
    const bool    all    = flags & KITTY_ALL_KEYS;
    const bool    events = flags & KITTY_EVENTS;
    const uint8_t real   = keys_mods(ev->hid_mods);
    /* Without flag 2 a repeat is a press and a release sends nothing. */
    if (!events && ev->act == KEYS_RELEASE) return 0;
    kev_t k = {
        .mods  = 1u + real + ((ev->locks & KEYS_LOCK_CAPS) ? KITTY_CAPS : 0u) +
                 ((ev->locks & KEYS_LOCK_NUM) ? KITTY_NUM : 0u),
        .type  = events ? event_type(ev->act) : 1,
        .final = 'u',
    };
    /* With Shift alone or no modifier a key types its text. Flag 8 sends
     * the key instead; without it, the text goes and no events do. */
    const bool  text  = (real & (uint8_t)~KEYS_MOD_SHIFT) == 0;
    const bool  plain = text && !all;

    if (keys_is_modifier(u)) {
        if (!all) return 0;                  /* lone modifiers need flag 8 */
        k.num = modifier_code(u);
        return csi(t, &k);
    }

    /* With no modifier, Enter, Tab and Backspace keep their bytes. A
     * shell then stays usable after a program dies with the flags on.
     * Below flag 8 they send no releases, for the same reason. */
    uint8_t c0 = 0;
    switch (u) {
    case 0x28: c0 = '\r'; k.num = 13;  break;
    case 0x2B: c0 = '\t'; k.num = 9;   break;
    case 0x2A: c0 = 0x7F; k.num = 127; break;
    case 0x29: k.num = 27; return csi(t, &k);
    default:   break;
    }
    if (c0) {
        if (!all && ev->act == KEYS_RELEASE) return 0;
        if (!all && !real) { t[0] = c0; return 1; }
        return csi(t, &k);
    }

    char base, shifted;
    if (keys_us_pair(u, &base, &shifted)) {
        const char ch = keys_char(u, ev->hid_mods, ev->locks);
        if (plain) {
            if (ev->act == KEYS_RELEASE) return 0;
            t[0] = (uint8_t)ch;
            return 1;
        }
        k.num = (uint8_t)base;
        if ((flags & KITTY_ALTERNATES) && (real & KEYS_MOD_SHIFT) && shifted != base)
            k.shifted = (uint8_t)shifted;
        if ((flags & KITTY_TEXT) && text && ev->act != KEYS_RELEASE)
            k.text = (uint8_t)ch;
        return csi(t, &k);
    }

    const keys_kp_t *kp = keys_keypad(u);
    if (kp) {
        if (kp->digit && !(ev->locks & KEYS_LOCK_NUM)) {
            if (kp->knav == 1) { k.num = 1; k.final = 'E'; }
            else                 k.num = kp->knav;
            return csi(t, &k);
        }
        const bool kp_text = text && kp->ch != '\r';
        if (kp_text && !all) {
            if (ev->act == KEYS_RELEASE) return 0;
            t[0] = (uint8_t)kp->ch;
            return 1;
        }
        k.num = kp->kcode;
        if ((flags & KITTY_TEXT) && kp_text && ev->act != KEYS_RELEASE)
            k.text = (uint8_t)kp->ch;
        return csi(t, &k);
    }

    if (u >= 0x68 && u <= 0x73) {                  /* F13-F24 */
        k.num = 57376u + (u - 0x68u);
        return csi(t, &k);
    }
    const fkey_t *f = fkey(u);
    if (!f) return 0;
    k.num = f->num;
    k.final = f->final;
    return csi(t, &k);
}

size_t keys_kitty_events(const keys_event_t *ev, uint8_t *t)
{
    /* Flag 2 alone. Only the legacy CSI forms of the navigation keys and
     * F-keys have a modifier field for the event type. */
    uint8_t u = ev->usage;
    const keys_kp_t *kp = keys_keypad(u);
    if (kp && kp->digit && !(ev->locks & KEYS_LOCK_NUM)) u = keys_nav(u, ev->locks);
    const fkey_t *f = fkey(u);
    if (!f || f->final == 'u') return 0;
    const keys_event_t legacy = { u, ev->hid_mods, 0, ev->act };
    return keys_kitty(&legacy, KITTY_DISAMBIGUATE | KITTY_EVENTS, t);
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
