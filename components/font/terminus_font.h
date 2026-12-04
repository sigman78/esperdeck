#pragma once
#include <stdint.h>
#include <stddef.h>
#include "font.h"

/*
 * Compressed glyph table format ("v2") — encoder in tools/gen_terminus.py,
 * which also generates the committed terminusWxH.c tables from the upstream
 * Terminus BDF release. Walkthrough: docs/font-format.md.
 *
 * One table set per size; the regular and bold faces share it.
 *
 *   slots    — one per codepoint in a directory range, then one per stored
 *              bold glyph (from bold_base on).
 *   dir      — sorted ranges, num_ranges entries plus an end entry. Range
 *              i covers first .. first + (dir[i+1].base - dir[i].base) - 1;
 *              codepoint first + k is slot base + k.
 *   anchor   — one u16 pool offset per 8 slots.
 *   delta    — one u8 per slot: the record is at pool + anchor[slot/8] +
 *              delta. 0xFF = no glyph (a range gap): draw '?'.
 *   pool     — records, <= 65535 bytes. A record starting with
 *              0xFE is an alias: a u16 LE pool offset of the real record
 *              follows. 0xFF is reserved. Anything else is a plain record:
 *              header  h==16: 1 byte  start:4 | (len-1):4.
 *                      h>16:  2 bytes start, len   (len==0 -> blank).
 *              body    PackBits stream producing exactly len rows; rows
 *                      outside [start, start+len) are zero.
 *              control c < 0x80: literal, c+1 symbols follow.
 *                      c >= 0x80: repeat next symbol (c & 0x7F) + 2 times.
 *              symbol  rb==1: raw row byte.
 *                      rb==2: u8 index into palette[]; 0xFF = escape,
 *                             2 raw row bytes (LE) follow inline.
 *   palette  — rb==2 sizes only, <= 255 uint16_t rows.
 *   braille  — U+2800..28FF are drawn by a rule and never stored: dot row
 *              i (0..3) covers rows row0 + i*pitch .. + dot_h - 1, left
 *              dots set mask_l, right dots mask_r. dot_h == 0: no rule.
 *   bold     — the bold ranges number their codepoints 0.. in order. Bit
 *              n of bold_exc set: the glyph is stored, in slot bold_base +
 *              bold_rank[n/32] + (set bits of that word below n). Else the
 *              regular glyph is smeared one pixel, left when smear_left
 *              XOR bit n of bold_opp. Outside the ranges, bold = regular.
 */

typedef struct {
    uint16_t first;
    uint16_t base;
} FontDirEntry;

typedef struct {
    uint16_t first;
    uint16_t count;
} FontBoldRange;

typedef struct {
    uint8_t  row0;
    uint8_t  pitch;
    uint8_t  dot_h;
    uint16_t mask_l;
    uint16_t mask_r;
} FontBraille;

/* One size's complete table. Each generated terminusWxH.c exports one;
 * the arrays behind it are static. */
typedef struct {
    const FontDirEntry  *dir;
    const uint16_t      *anchor;
    const uint8_t       *delta;
    const uint8_t       *pool;
    const uint16_t      *palette;     /* rb==2 sizes, else NULL      */
    const FontBoldRange *bold_ranges; /* NULL when bold is compiled out */
    const uint32_t      *bold_exc;
    const uint32_t      *bold_opp;
    const uint8_t       *bold_rank;
    uint16_t             num_ranges;
    uint16_t             num_slots;
    uint16_t             pool_bytes;
    uint16_t             palette_len;
    uint16_t             bold_base;
    uint8_t              num_bold_ranges;
    uint8_t              bold_words;
    uint8_t              smear_left;  /* 1 = default smear is left (8x16) */
    FontBraille          braille;
} FontTables;

#define FONT_SLOT_EMPTY  0xFFu
#define FONT_REC_ALIAS   0xFEu

#if FONT_RT_8X16
extern const FontTables terminus8x16;
#endif
#if FONT_RT_10X20
extern const FontTables terminus10x20;
#endif
#if FONT_RT_12X24
extern const FontTables terminus12x24;
#endif
