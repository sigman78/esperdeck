#include "hid_report.h"
#include <stdbool.h>
#include <string.h>

#define KC_ERROR_ROLLOVER 0x01

static bool has(const uint8_t *keys, size_t n, uint8_t kc)
{
    return memchr(keys, kc, n) != NULL;
}

int hid_report_diff(hid_report_state_t *s, const uint8_t *report, size_t len,
                    hid_edge_t out[HID_REPORT_MAX_EDGES])
{
    if (len < 3) return 0;
    const size_t n = len < 8 ? len : 8;
    /* Too many keys: the report does not say which. */
    if (has(report + 2, n - 2, KC_ERROR_ROLLOVER)) return 0;

    const uint8_t mods = report[0];
    uint8_t keys[6] = {0};
    size_t nk = 0;
    for (size_t i = 2; i < n && nk < sizeof keys; i++) {
        const uint8_t kc = report[i];
        if (kc != 0 && kc < 0xE0 && !has(keys, nk, kc)) keys[nk++] = kc;
    }

    int ne = 0;
    for (size_t j = 0; j < sizeof s->keys; j++) {
        const uint8_t kc = s->keys[j];
        if (kc == 0 || has(keys, nk, kc)) continue;
        out[ne++] = (hid_edge_t){ kc, mods, HID_REPORT_RELEASE, s->locks };
    }
    for (uint8_t b = 0; b < 8; b++) {
        const uint8_t bit = (uint8_t)(1u << b);
        if (!((mods ^ s->mods) & bit)) continue;
        out[ne++] = (hid_edge_t){ (uint8_t)(0xE0 + b), mods,
                                  (mods & bit) ? HID_REPORT_PRESS : HID_REPORT_RELEASE,
                                  s->locks };
    }
    for (size_t i = 0; i < nk; i++) {
        const uint8_t kc = keys[i];
        if (has(s->keys, sizeof s->keys, kc)) continue;
        if (kc == HID_KC_CAPSLOCK) s->locks ^= HID_REPORT_LOCK_CAPS;
        if (kc == HID_KC_NUMLOCK)  s->locks ^= HID_REPORT_LOCK_NUM;
        out[ne++] = (hid_edge_t){ kc, mods, HID_REPORT_PRESS, s->locks };
    }

    s->mods = mods;
    memset(s->keys, 0, sizeof s->keys);
    memcpy(s->keys, keys, nk);
    return ne;
}
