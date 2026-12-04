/*
 * keys_chord.c -- shortcut chords: parse "Super+S" and match a key
 * event. It also remembers the keys the shell took, so that their
 * repeats and release never reach the remote.
 */

#include "keys.h"
#include <ctype.h>
#include <string.h>

typedef struct { const char *name; uint8_t usage; } key_name_t;

static const key_name_t s_names[] = {
    { "enter", 0x28 }, { "return", 0x28 }, { "esc", 0x29 }, { "escape", 0x29 },
    { "backspace", 0x2A }, { "tab", 0x2B }, { "space", 0x2C },
    { "minus", 0x2D }, { "equal", 0x2E }, { "lbracket", 0x2F },
    { "rbracket", 0x30 }, { "backslash", 0x31 }, { "semicolon", 0x33 },
    { "quote", 0x34 }, { "grave", 0x35 }, { "comma", 0x36 },
    { "period", 0x37 }, { "slash", 0x38 },
    { "printscreen", 0x46 }, { "scrolllock", 0x47 }, { "pause", 0x48 },
    { "insert", 0x49 }, { "ins", 0x49 }, { "home", 0x4A },
    { "pgup", 0x4B }, { "pageup", 0x4B }, { "delete", 0x4C }, { "del", 0x4C },
    { "end", 0x4D }, { "pgdn", 0x4E }, { "pagedown", 0x4E },
    { "right", 0x4F }, { "left", 0x50 }, { "down", 0x51 }, { "up", 0x52 },
    { "menu", 0x65 },
    { "kpslash", 0x54 }, { "kpstar", 0x55 }, { "kpminus", 0x56 },
    { "kpplus", 0x57 }, { "kpenter", 0x58 }, { "kpdot", 0x63 },
    { "kpequal", 0x67 },
};

typedef struct { const char *name; uint8_t mod; } mod_name_t;

static const mod_name_t s_mods[] = {
    { "ctrl", KEYS_MOD_CTRL }, { "control", KEYS_MOD_CTRL },
    { "alt", KEYS_MOD_ALT }, { "shift", KEYS_MOD_SHIFT },
    { "super", KEYS_MOD_SUPER }, { "win", KEYS_MOD_SUPER },
    { "cmd", KEYS_MOD_SUPER }, { "gui", KEYS_MOD_SUPER },
};

/* Case-free compare of a token [s, s+n) against a lowercase name. */
static bool is(const char *s, size_t n, const char *name)
{
    if (strlen(name) != n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[i]) != name[i]) return false;
    return true;
}

static uint8_t key_usage(const char *s, size_t n)
{
    if (n == 1) {
        const char c = (char)tolower((unsigned char)s[0]);
        if (c >= 'a' && c <= 'z') return (uint8_t)(0x04 + c - 'a');
        if (c >= '1' && c <= '9') return (uint8_t)(0x1E + c - '1');
        if (c == '0') return 0x27;
    }
    if (n == 3 && is(s, 2, "kp") && isdigit((unsigned char)s[2]))
        return s[2] == '0' ? 0x62 : (uint8_t)(0x59 + s[2] - '1');
    if ((n == 2 || n == 3) && (s[0] == 'f' || s[0] == 'F')) {
        int f = 0;
        for (size_t i = 1; i < n; i++) {
            if (!isdigit((unsigned char)s[i])) return 0;
            f = f * 10 + (s[i] - '0');
        }
        if (f >= 1 && f <= 12)  return (uint8_t)(0x3A + f - 1);
        if (f >= 13 && f <= 24) return (uint8_t)(0x68 + f - 13);
        return 0;
    }
    for (size_t i = 0; i < sizeof s_names / sizeof s_names[0]; i++)
        if (is(s, n, s_names[i].name)) return s_names[i].usage;
    return 0;
}

static uint8_t mod_bit(const char *s, size_t n)
{
    for (size_t i = 0; i < sizeof s_mods / sizeof s_mods[0]; i++)
        if (is(s, n, s_mods[i].name)) return s_mods[i].mod;
    return 0;
}

/* Parse [s, end): modifiers joined by '+', the key last. */
static bool parse_span(const char *s, const char *end, keys_chord_t *out)
{
    keys_chord_t c = { 0, 0 };
    while (s < end) {
        while (s < end && isspace((unsigned char)*s)) s++;
        const char *p = s;
        while (p < end && *p != '+') p++;
        const char *q = p;
        while (q > s && isspace((unsigned char)q[-1])) q--;
        const size_t n = (size_t)(q - s);
        if (n == 0 || c.usage) return false;      /* empty, or after the key */
        const uint8_t m = mod_bit(s, n);
        if (m) {
            if (p == end) return false;           /* a modifier is not a key */
            c.mods |= m;
        } else {
            c.usage = key_usage(s, n);
            if (!c.usage) return false;
        }
        s = p < end ? p + 1 : p;
        if (p < end && s == end) return false;    /* trailing '+' */
    }
    if (!c.usage) return false;
    *out = c;
    return true;
}

bool keys_chord_parse(const char *s, keys_chord_t *out)
{
    if (!s || !out) return false;
    return parse_span(s, s + strlen(s), out);
}

int keys_chord_list(const char *s, keys_chord_t *out, int max)
{
    if (!s || !out) return -1;
    const char *p = s;
    while (isspace((unsigned char)*p)) p++;
    if (!*p) return 0;
    int n = 0;
    for (;;) {
        const char *e = strchr(s, ',');
        if (!e) e = s + strlen(s);
        if (n >= max || !parse_span(s, e, &out[n])) return -1;
        n++;
        if (!*e) return n;
        s = e + 1;
    }
}

bool keys_chord_match(const keys_chord_t *c, uint8_t usage, uint8_t hid_mods)
{
    return c && c->usage && c->usage == usage && c->mods == keys_mods(hid_mods);
}

void keys_held_take(keys_held_t *h, uint8_t usage)
{
    int slot = -1;
    for (int i = 0; i < KEYS_HELD_MAX; i++) {
        if (h->usage[i] == usage) return;
        if (h->usage[i] == 0 && slot < 0) slot = i;
    }
    h->usage[slot < 0 ? 0 : slot] = usage;   /* full: the first slot gives way */
}

static int down_find(const keys_down_t *d, uint8_t usage)
{
    for (int i = 0; i < d->n; i++)
        if (d->usage[i] == usage) return i;
    return -1;
}

static void down_drop(keys_down_t *d, int i)
{
    d->usage[i] = d->usage[--d->n];
}

bool keys_down_feed(keys_down_t *d, const keys_event_t *ev)
{
    const int i = down_find(d, ev->usage);
    d->hid_mods = ev->hid_mods;
    d->locks    = ev->locks;
    switch (ev->act) {
    case KEYS_PRESS:
        if (i < 0 && d->n < KEYS_DOWN_MAX) d->usage[d->n++] = ev->usage;
        return true;
    case KEYS_REPEAT:
        return i >= 0;
    default:
        if (i < 0) return false;
        down_drop(d, i);
        return true;
    }
}

bool keys_down_next_release(keys_down_t *d, keys_event_t *out)
{
    if (d->n == 0) return false;
    int i = 0;
    for (int j = 0; j < d->n; j++)
        if (!keys_is_modifier(d->usage[j])) { i = j; break; }
    const uint8_t u = d->usage[i];
    down_drop(d, i);
    if (u >= KEYS_HID_LCTRL && u <= KEYS_HID_RGUI)
        d->hid_mods &= (uint8_t)~(1u << (u - KEYS_HID_LCTRL));
    *out = (keys_event_t){ u, d->hid_mods, d->locks, KEYS_RELEASE };
    return true;
}

bool keys_held_feed(keys_held_t *h, uint8_t usage, uint8_t act)
{
    for (int i = 0; i < KEYS_HELD_MAX; i++) {
        if (h->usage[i] != usage || usage == 0) continue;
        if (act == KEYS_REPEAT) return true;
        h->usage[i] = 0;              /* release, or a press after a lost release */
        return act == KEYS_RELEASE;
    }
    return false;
}
