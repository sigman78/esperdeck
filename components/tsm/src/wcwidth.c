/*
 * tsm -- character widths, glibc rules (docs/wide-chars.md, stage 1).
 * The table format is described in tools/gen_wcwidth.py.
 *
 * SPDX-License-Identifier: MIT
 */
#include "tsm.h"
#include "wcwidth_table.h"

_Static_assert(TSM_WCWIDTH_FIRST >= TSM_WIDTH_ONE_BELOW,
               "the table starts below the print fast path");

#define NINDEX ((int)(sizeof s_wcw_index / sizeof s_wcw_index[0]))

static inline uint32_t varint(const uint8_t **p)
{
    uint32_t n = 0;
    for (int shift = 0;; shift += 7) {
        uint8_t b = *(*p)++;
        n |= (uint32_t)(b & 0x7Fu) << shift;
        if (!(b & 0x80u)) return n;
    }
}

int tsm_wcwidth(uint32_t cp)
{
    if (cp < TSM_WCWIDTH_FIRST) return 1;
    if (cp < 0x10000u) {
        uint32_t page = cp / TSM_WCWIDTH_PAGE, bit = 1u << (page & 31u);
        if (s_wcw_plain[page >> 5] & bit) return 1;
        if (s_wcw_wide[page >> 5] & bit)  return 2;
    }

    /* Last block whose first gap counts from at or below cp. */
    int lo = 0, hi = NINDEX - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) >> 1;
        if ((s_wcw_index[mid] >> 11) <= cp) lo = mid;
        else                                hi = mid - 1;
    }
    uint32_t       at  = s_wcw_index[lo] >> 11;
    const uint8_t *p   = s_wcw_runs + (s_wcw_index[lo] & 0x7FFu);
    const uint8_t *end = s_wcw_runs + sizeof s_wcw_runs;
    for (int n = 0; n < TSM_WCWIDTH_BLOCK && p < end; n++) {
        uint32_t first = at + varint(&p);
        if (cp < first) return 1;
        uint32_t lw   = varint(&p);
        uint32_t last = first + (lw >> 1);
        if (cp <= last) return (lw & 1u) ? 2 : 0;
        at = last + 1;
    }
    return 1;
}
