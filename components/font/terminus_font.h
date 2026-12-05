#pragma once
#include <stdint.h>
#include <stddef.h>
#include "font.h"

/*
 * Glyph table format "v2". tools/gen_terminus.py writes the tables;
 * docs/font-format.md is the byte-level spec.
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

typedef struct {
    const FontDirEntry  *dir;
    const uint16_t      *anchor;
    const uint8_t       *delta;
    const uint8_t       *pool;
    const uint16_t      *palette;     /* rb==2 sizes only */
    const FontBoldRange *bold_ranges; /* NULL without FONT_BOLD_ENABLED */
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
    uint8_t              smear_left;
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
