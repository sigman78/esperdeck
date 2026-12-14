/*
 * app_saver.h - the saver table and the helpers its entries share.
 * A saver draws the whole idle screen, ten frames a second. The screen,
 * the wake rules and the choice of entry are in app_saver.c.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The largest grid: the 8x16 font on the 800x480 panel. */
#define SAVER_MAX_W 100
#define SAVER_MAX_H 30

/* Frames in one clock cycle, 30 s. No lit cell may outlive a cycle:
 * the panel must not hold one picture for long. */
#define SAVER_CYCLE 300

typedef struct {
    const char *name;        /* settings value and tile title */
    const char *blurb;       /* tile detail: what it does to the clock */
    size_t      state_size;
    /* @p st arrives zeroed. @p seed differs from run to run. */
    void (*start)(void *st, uint32_t seed);
    /* One frame into the cleared overlay. @p frame counts tenths of a
     * second since start. A busy deck skips numbers, so a saver times
     * its events with "at or after", never with "equal". */
    void (*render)(void *st, uint32_t frame);
} saver_def_t;

extern const saver_def_t saver_rain, saver_fire, saver_life, saver_sparks,
                         saver_snow;

/* "HH:MM" in a 6x7 block font, with one pixel between the glyphs. */
#define SAVER_CLK_W 34
#define SAVER_CLK_H 7

typedef struct {
    uint8_t glyph[5];        /* 0-9, and 10 for the colon */
    bool    colon_on;        /* the colon blinks at 1 Hz  */
} saver_clk_t;

/** Read the wall clock. False until the deck has the time. */
bool saver_clk_read(saver_clk_t *c);

/** Is font pixel (@p px, @p py) of the clock lit? False outside it. */
bool saver_clk_px(const saver_clk_t *c, int px, int py);

/** Spot number @p n for a block of @p w by @p h cells, two cells clear
 *  of every edge. The spots of successive numbers look random. */
void saver_spot(uint32_t n, int w, int h, int *x, int *y);

/** Next value of a small generator; @p s must not be 0. */
static inline uint32_t saver_rand(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

/** The block glyph with the quarters of @p bits lit. Bit 1 is the upper
 *  left, 2 the upper right, 4 the lower left, 8 the lower right. No bit
 *  gives a space. Quarters make a heavy pixel field. A braille dot is
 *  one pixel wide in this font, too faint for a saver. */
static inline uint16_t saver_quad(unsigned bits)
{
    static const uint16_t CP[16] = {
        0x0020, 0x2598, 0x259D, 0x2580, 0x2596, 0x258C, 0x259E, 0x259B,
        0x2597, 0x259A, 0x2590, 0x259C, 0x2584, 0x2599, 0x259F, 0x2588,
    };
    return CP[bits & 15];
}
