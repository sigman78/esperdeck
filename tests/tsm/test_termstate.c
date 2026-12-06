/*
 * test_termstate.c -- Unity tests for tsm termstate
 *
 * Covers: color conversion, charset translation, terminal model
 * (cursor movement, SGR, erase, scroll, alt-screen, charsets, wrap).
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "unity.h"
#include "tsm.h"
#include "color.h"
#include "charsets.h"
#define TSM_WCWIDTH_MACROS_ONLY   /* the checksum, not the tables */
#include "wcwidth_table.h"

/* Feed a C string (no NUL) to the terminal. */
static void feed(tsm_t *t, const char *s)
{
    tsm_feed(t, (const uint8_t *)s, strlen(s));
}

static tsm_cell_t cell(tsm_t *t, int col, int row)
{
    return tsm_row(t, row)[col];
}

/* Get codepoint at (col, row). */
static uint16_t cp_at(tsm_t *t, int col, int row)
{
    return cell(t, col, row).cp;
}

void setUp(void) {}
void tearDown(void) {}

void test_color_rgb_black(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x0000, color_rgb(0, 0, 0));
}

void test_color_rgb_white(void)
{
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, color_rgb(255, 255, 255));
}

void test_color_rgb_red(void)
{
    /* r=0xF8 → bits[15:11]=11111; g=0, b=0 → 0xF800 */
    TEST_ASSERT_EQUAL_HEX16(0xF800, color_rgb(0xFF, 0, 0));
}

void test_color_rgb_green(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x07E0, color_rgb(0, 0xFF, 0));
}

void test_color_rgb_blue(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x001F, color_rgb(0, 0, 0xFF));
}

void test_color_ansi_named_black(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x0000, color_ansi(0));
}

void test_color_ansi_named_white(void)
{
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, color_ansi(15));
}

void test_color_ansi_cube_first(void)
{
    /* Index 16: r=0, g=0, b=0 → black */
    TEST_ASSERT_EQUAL_HEX16(0x0000, color_ansi(16));
}

void test_color_ansi_cube_white(void)
{
    /* Index 231: r=5, g=5, b=5 → 255,255,255 → 0xFFFF */
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, color_ansi(231));
}

void test_color_ansi_cube_red(void)
{
    /* Index 196: r=5,g=0,b=0 → r=255 → 0xF800 */
    TEST_ASSERT_EQUAL_HEX16(0xF800, color_ansi(196));
}

void test_color_ansi_grayscale_first(void)
{
    /* Index 232: v=8 → RGB565(8,8,8) = (0<<11)|(0<<5)|0 ≈ 0x0841 */
    uint16_t got = color_ansi(232);
    /* Just check it's not black and not white */
    TEST_ASSERT_NOT_EQUAL(0x0000, got);
    TEST_ASSERT_NOT_EQUAL(0xFFFF, got);
}

void test_color_ansi_grayscale_last(void)
{
    /* Index 255: v=238 → close to white but not 255 */
    uint16_t got = color_ansi(255);
    TEST_ASSERT_NOT_EQUAL(0x0000, got);
}

void test_charset_ascii_identity(void)
{
    for (uint8_t i = 0x20; i < 0x7F; i++)
        TEST_ASSERT_EQUAL_HEX16(i, charset_xlat(CHARSET_ASCII, i));
}

void test_charset_dec_gfx_horizontal_line(void)
{
    /* 'q' (0x71) → U+2500 ─ */
    TEST_ASSERT_EQUAL_HEX16(0x2500, charset_xlat(CHARSET_DEC_GFX, 0x71));
}

void test_charset_dec_gfx_box_upper_left(void)
{
    /* 'l' (0x6C) → U+250C ┌ */
    TEST_ASSERT_EQUAL_HEX16(0x250C, charset_xlat(CHARSET_DEC_GFX, 0x6C));
}

void test_charset_dec_gfx_box_cross(void)
{
    /* 'n' (0x6E) → U+253C ┼ */
    TEST_ASSERT_EQUAL_HEX16(0x253C, charset_xlat(CHARSET_DEC_GFX, 0x6E));
}

void test_charset_dec_gfx_diamond(void)
{
    /* '`' (0x60) → U+25C6 ◆ */
    TEST_ASSERT_EQUAL_HEX16(0x25C6, charset_xlat(CHARSET_DEC_GFX, 0x60));
}

void test_charset_dec_gfx_tilde(void)
{
    /* '~' (0x7E) → U+00B7 · */
    TEST_ASSERT_EQUAL_HEX16(0x00B7, charset_xlat(CHARSET_DEC_GFX, 0x7E));
}

void test_charset_dec_gfx_below_range_passthrough(void)
{
    /* 0x5F '_' is below 0x60 → identity */
    TEST_ASSERT_EQUAL_HEX16(0x5F, charset_xlat(CHARSET_DEC_GFX, 0x5F));
}

void test_charset_dec_gfx_ascii_passthrough(void)
{
    /* 'A' (0x41) — not in remapped range */
    TEST_ASSERT_EQUAL_HEX16(0x41, charset_xlat(CHARSET_DEC_GFX, 0x41));
}

void test_tsm_new_basic(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_INT(80, tsm_cols(t));
    TEST_ASSERT_EQUAL_INT(24, tsm_rows(t));
    tsm_free(t);
}

void test_tsm_new_initial_cursor(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(0, col);
    TEST_ASSERT_EQUAL_UINT8(0, row);
    TEST_ASSERT_TRUE(vis);
    tsm_free(t);
}

void test_tsm_new_initial_cells_blank(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    /* All cells should be spaces with default colors */
    for (int r = 0; r < 24; r++)
        for (int c = 0; c < 80; c++) {
            tsm_cell_t ce = cell(t, (uint8_t)c, (uint8_t)r);
            TEST_ASSERT_EQUAL_HEX16(' ', ce.cp);
        }
    tsm_free(t);
}

void test_tsm_new_null_on_zero_cols(void)
{
    TEST_ASSERT_NULL(tsm_new(0, 24, 0));
}

void test_tsm_new_null_on_zero_rows(void)
{
    TEST_ASSERT_NULL(tsm_new(80, 0, 0));
}

void test_print_writes_cell(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "A");
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    tsm_free(t);
}

void test_print_advances_cursor(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "AB");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(2, col);
    TEST_ASSERT_EQUAL_UINT8(0, row);
    tsm_free(t);
}

void test_print_auto_wrap(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    /* Fill first row exactly */
    feed(t, "0123456789");
    /* Next char should wrap to row 1, col 0 */
    feed(t, "X");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 1));
    tsm_free(t);
}

void test_print_utf8_two_byte(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    /* U+00E9 é — UTF-8: 0xC3 0xA9 */
    uint8_t bytes[] = {0xC3, 0xA9};
    tsm_feed(t, bytes, 2);
    TEST_ASSERT_EQUAL_HEX16(0x00E9, cp_at(t, 0, 0));
    tsm_free(t);
}

void test_print_utf8_three_byte(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    /* U+2500 ─ — UTF-8: 0xE2 0x94 0x80 */
    uint8_t bytes[] = {0xE2, 0x94, 0x80};
    tsm_feed(t, bytes, 3);
    TEST_ASSERT_EQUAL_HEX16(0x2500, cp_at(t, 0, 0));
    tsm_free(t);
}

void test_c0_cr(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "ABC\r");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(0, col);
    TEST_ASSERT_EQUAL_UINT8(0, row);
    tsm_free(t);
}

void test_c0_lf_moves_down(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\n");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(1, row);
    tsm_free(t);
}

void test_c0_bs_moves_left(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "AB\x08");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(1, col);
    tsm_free(t);
}

void test_c0_ht_tab_stop(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\t");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(8, col);
    tsm_free(t);
}

void test_c0_lf_scrolls_at_bottom(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "A\r\nB\r\nC\r\n");
    /* After CR+LF at bottom row, rows scroll up: row0='B', row1='C', row2=blank */
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 2));
    tsm_free(t);
}

void test_csi_cup_moves_cursor(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[5;10H");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(9, col);   /* 1-based → 0-based */
    TEST_ASSERT_EQUAL_UINT8(4, row);
    tsm_free(t);
}

void test_csi_cup_default_params(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "ABCDE");
    feed(t, "\x1b[H");  /* home */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(0, col);
    TEST_ASSERT_EQUAL_UINT8(0, row);
    tsm_free(t);
}

void test_csi_cursor_up(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[5;1H\x1b[2A");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(2, row);
    tsm_free(t);
}

void test_csi_cursor_down(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[3B");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(3, row);
    tsm_free(t);
}

void test_csi_cursor_forward(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[5C");
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(5, col);
    tsm_free(t);
}

void test_csi_cursor_backward(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[1;10H\x1b[3D");   /* row 1 col 10 (1-based), then back 3 */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(6, col);  /* col 9 (0-based) - 3 = 6 */
    tsm_free(t);
}

void test_csi_cha(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "ABCDE\x1b[3G");  /* CHA: move to col 3 (1-based) */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(2, col);  /* 0-based */
    tsm_free(t);
}

void test_csi_ed2_clears_screen(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "AAAA\nBBBB\nCCCC");
    feed(t, "\x1b[2J");
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 10; c++)
            TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, (uint8_t)c, (uint8_t)r));
    tsm_free(t);
}

void test_csi_el0_erase_to_end_of_line(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ABCDEFGHIJ");
    feed(t, "\x1b[1;4H\x1b[K");  /* move to col 4 row 1, erase to end */
    /* cols 0-2 = 'A','B','C'; cols 3-9 = ' ' */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 2, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 3, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 9, 0));
    tsm_free(t);
}

void test_csi_el1_erase_to_start_of_line(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ABCDEFGHIJ");
    feed(t, "\x1b[1;5H\x1b[1K");  /* move to col 5, erase to start */
    /* cols 0-4 = ' '; cols 5-9 = 'F'-'J' */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 4, 0));
    TEST_ASSERT_EQUAL_HEX16('F', cp_at(t, 5, 0));
    tsm_free(t);
}

void test_csi_el2_erase_full_line(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ABCDEFGHIJ");
    feed(t, "\x1b[2K");
    for (int c = 0; c < 10; c++)
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, (uint8_t)c, 0));
    tsm_free(t);
}

void test_sgr_bold(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[1mA");
    TEST_ASSERT_BITS(CELL_ATTR_BOLD, CELL_ATTR_BOLD, cell(t, 0, 0).attrs);
    tsm_free(t);
}

void test_sgr_reset(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[1;4mA\x1b[0mB");
    TEST_ASSERT_BITS(CELL_ATTR_BOLD | CELL_ATTR_UNDERLINE, CELL_ATTR_BOLD | CELL_ATTR_UNDERLINE,
                     cell(t, 0, 0).attrs);
    TEST_ASSERT_EQUAL_UINT8(0, cell(t, 1, 0).attrs);
    tsm_free(t);
}

void test_sgr_256_fg(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[38;5;196mA");  /* 256-color fg: index 196 = bright red */
    uint16_t expected = color_ansi(196);
    TEST_ASSERT_EQUAL_HEX16(expected, cell(t, 0, 0).fg);
    tsm_free(t);
}

void test_sgr_256_bg(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[48;5;21mA");  /* 256-color bg: index 21 = bright blue */
    uint16_t expected = color_ansi(21);
    TEST_ASSERT_EQUAL_HEX16(expected, cell(t, 0, 0).bg);
    tsm_free(t);
}

void test_sgr_truecolor_fg(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[38;2;255;0;0mA");  /* truecolor red */
    TEST_ASSERT_EQUAL_HEX16(color_rgb(255, 0, 0), cell(t, 0, 0).fg);
    tsm_free(t);
}

void test_sgr_default_colors_restored(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[31;42mA\x1b[39;49mB");  /* set fg+bg, then reset both */
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 1, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 1, 0).bg);
    tsm_free(t);
}

void test_scroll_region_decstbm(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    /* Set scroll region rows 2-4 (1-based) */
    feed(t, "\x1b[2;4r");
    /* Put content in rows */
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC\x1b[4;1HD\x1b[5;1HE");
    /* Position in scroll region and do LF to scroll */
    feed(t, "\x1b[4;1H\n");
    /* Row 1 (0-based 0) = 'A' unchanged */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    /* Row 5 (0-based 4) = 'E' unchanged */
    TEST_ASSERT_EQUAL_HEX16('E', cp_at(t, 0, 4));
    /* Scroll region scrolled up: row 1 now has 'C', row 2 has 'D', row 3 blank */
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('D', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 3));
    tsm_free(t);
}

void test_csi_su_scroll_up(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC");
    feed(t, "\x1b[1S");  /* scroll up 1 */
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 2));
    tsm_free(t);
}

void test_csi_sd_scroll_down(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC");
    feed(t, "\x1b[1T");  /* scroll down 1 */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 2));
    tsm_free(t);
}

/* ── Row-ring: full-screen scrolls rotate a base index instead of moving
 * cells. Everything below runs with a non-zero base, to prove the ring
 * mapping composes with the rest of the model. ── */

/* Rotate the full-screen ring by n: n LFs issued from the bottom row. */
static void rotate_ring(tsm_t *t, int n)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "\x1b[%d;1H", tsm_rows(t));
    feed(t, buf);
    for (int i = 0; i < n; i++) feed(t, "\n");
}

void test_ring_scroll_wraps_past_rows(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    /* ls-style: print at bottom, CRLF, repeat — 4 scrolls on a 3-row grid
     * wraps the base (4 % 3 = 1). */
    feed(t, "\x1b[3;1H");
    feed(t, "1\r\n2\r\n3\r\n4\r\n");
    TEST_ASSERT_EQUAL_HEX16('3', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('4', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 2));
    /* Writes after the wrap land where the mapping says they do. */
    feed(t, "\x1b[1;5HX");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 4, 0));
    tsm_free(t);
}

void test_ring_alt_screen_roundtrip(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    rotate_ring(t, 2);                       /* primary base = 2 */
    feed(t, "\x1b[1;1HP\x1b[2;1HQ\x1b[3;1HR");
    feed(t, "\x1b[?1049h");                  /* enter alt */
    feed(t, "\x1b[3;1Halt\n\n");             /* rotate the ALT ring too */
    feed(t, "\x1b[?1049l");                  /* back to primary */
    /* Primary content must survive the alt session's own rotations. */
    TEST_ASSERT_EQUAL_HEX16('P', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('Q', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('R', cp_at(t, 0, 2));
    tsm_free(t);
}

void test_ring_then_decstbm_partial_scroll(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    rotate_ring(t, 2);
    feed(t, "\x1b[2;4r");                    /* region rows 2-4 (1-based) */
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC\x1b[4;1HD\x1b[5;1HE");
    feed(t, "\x1b[4;1H\n");                  /* LF at region bottom */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('D', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 3));
    TEST_ASSERT_EQUAL_HEX16('E', cp_at(t, 0, 4));
    tsm_free(t);
}

void test_ring_then_insert_delete_lines(void)
{
    tsm_t *t = tsm_new(10, 4, 0);
    rotate_ring(t, 1);
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC\x1b[4;1HD");
    feed(t, "\x1b[2;1H\x1b[2L");             /* insert 2 lines at row 2 */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 3));
    feed(t, "\x1b[2;1H\x1b[2M");             /* delete them again */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 3));
    tsm_free(t);
}

void test_ring_then_insert_delete_chars(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    rotate_ring(t, 1);
    feed(t, "\x1b[2;1HABCDEF");
    feed(t, "\x1b[2;3H\x1b[2P");             /* DCH 2 at col 3 */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 1, 1));
    TEST_ASSERT_EQUAL_HEX16('E', cp_at(t, 2, 1));
    TEST_ASSERT_EQUAL_HEX16('F', cp_at(t, 3, 1));
    feed(t, "\x1b[2;3H\x1b[2@");             /* ICH 2 back */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 2, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 3, 1));
    TEST_ASSERT_EQUAL_HEX16('E', cp_at(t, 4, 1));
    tsm_free(t);
}

void test_ring_reverse_index_wraps_negative(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[1;1HA\x1b[2;1HB");
    feed(t, "\x1b[1;1H\x1bM");               /* RI at top: base 0 -> rows-1 */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 2));
    feed(t, "\x1b[1;1HZ");
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
    tsm_free(t);
}

/* ── Batched print: wrap and autowrap-off edges ── */

void test_print_span_wraps_across_rows(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    /* 25 chars from col 6 (0-based 5): fills cols 5-9, wraps twice. */
    feed(t, "\x1b[1;6HABCDEFGHIJKLMNOPQRSTUVWXY");
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 5, 0));
    TEST_ASSERT_EQUAL_HEX16('E', cp_at(t, 9, 0));
    TEST_ASSERT_EQUAL_HEX16('F', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('O', cp_at(t, 9, 1));
    TEST_ASSERT_EQUAL_HEX16('P', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16('Y', cp_at(t, 9, 2));
    /* Last char landed in the last column: wrap still pending. */
    int cx, cy; bool vis;
    tsm_cursor(t, &cx, &cy, &vis);
    TEST_ASSERT_EQUAL_INT(9, cx);
    TEST_ASSERT_EQUAL_INT(2, cy);
    tsm_free(t);
}

void test_print_span_autowrap_off_parks_at_margin(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[?7l");                     /* DECAWM off */
    feed(t, "\x1b[2;6HABCDEFGHIJ");          /* 10 chars from col 5 */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 5, 1));
    TEST_ASSERT_EQUAL_HEX16('D', cp_at(t, 8, 1));
    /* Chars past the margin overwrite the last column in turn. */
    TEST_ASSERT_EQUAL_HEX16('J', cp_at(t, 9, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 2));
    int cx, cy; bool vis;
    tsm_cursor(t, &cx, &cy, &vis);
    TEST_ASSERT_EQUAL_INT(9, cx);
    TEST_ASSERT_EQUAL_INT(1, cy);
    tsm_free(t);
}

void test_print_span_wrap_scrolls_ring_at_bottom(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    /* 15 chars at the bottom row: wraps once, scrolling the full screen —
     * 'top' (row 0) scrolls off, the filled row lands on row 1. */
    feed(t, "\x1b[1;1Htop");
    feed(t, "\x1b[3;1HABCDEFGHIJKLMNO");
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('J', cp_at(t, 9, 1));
    TEST_ASSERT_EQUAL_HEX16('K', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16('O', cp_at(t, 4, 2));
    tsm_free(t);
}

void test_ring_hard_reset_clears_base(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    rotate_ring(t, 2);
    feed(t, "\x1b[1;1HA");
    feed(t, "\x1b" "c");                     /* RIS */
    for (int r = 0; r < 3; r++)
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, r));
    feed(t, "Z");
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
    tsm_free(t);
}

void test_csi_il_insert_line(void)
{
    tsm_t *t = tsm_new(10, 4, 0);
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC\x1b[4;1HD");
    feed(t, "\x1b[2;1H\x1b[1L");  /* cursor row 2, insert 1 line */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 1));  /* new blank line */
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 0, 3));  /* D scrolled off */
    tsm_free(t);
}

void test_csi_dl_delete_line(void)
{
    tsm_t *t = tsm_new(10, 4, 0);
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC\x1b[4;1HD");
    feed(t, "\x1b[2;1H\x1b[1M");  /* cursor row 2, delete 1 line */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('D', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 3));
    tsm_free(t);
}

void test_csi_ich_insert_chars(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ABCDE");
    feed(t, "\x1b[1;3H\x1b[2@");  /* pos col 3, insert 2 chars */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 2, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 3, 0));
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 4, 0));
    tsm_free(t);
}

void test_csi_dch_delete_chars(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ABCDE");
    feed(t, "\x1b[1;2H\x1b[2P");  /* pos col 2, delete 2 chars */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('D', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16('E', cp_at(t, 2, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 3, 0));
    tsm_free(t);
}

void test_decsc_decrc(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[5;10H\x1b""7");   /* move to (10,5) then DECSC */
    feed(t, "\x1b[1;1H");           /* move away */
    feed(t, "\x1b""8");             /* DECRC */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(9, col);
    TEST_ASSERT_EQUAL_UINT8(4, row);
    tsm_free(t);
}

void test_alt_screen_switch(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "Primary");
    feed(t, "\x1b[?1049h");  /* switch to alt screen */
    /* Alt screen should be blank */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    feed(t, "Alt");
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 0));
    feed(t, "\x1b[?1049l");  /* switch back to primary */
    /* Primary screen content restored */
    TEST_ASSERT_EQUAL_HEX16('P', cp_at(t, 0, 0));
    tsm_free(t);
}

void test_dectcem_hide_show(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    bool vis; int c, r;
    feed(t, "\x1b[?25l");   /* hide cursor */
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_FALSE(vis);
    feed(t, "\x1b[?25h");   /* show cursor */
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_TRUE(vis);
    tsm_free(t);
}

/* XTSAVE / XTRESTORE. kitty's TUI tools save every mode with CSI ? s,
 * hide the cursor, and on exit send only CSI ? r. */
void test_xtsave_xtrestore_all(void)
{
    tsm_t *t = tsm_new(20, 5, 0);
    bool vis; int c, r;
    feed(t, "\x1b[?s\x1b[?25l\x1b[?1h\x1b[?2004h");
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_FALSE(vis);
    TEST_ASSERT_TRUE(tsm_app_cursor_keys(t));
    feed(t, "\x1b[?r");
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_TRUE(vis);
    TEST_ASSERT_FALSE(tsm_app_cursor_keys(t));
    tsm_free(t);
}

void test_xtsave_xtrestore_list(void)
{
    tsm_t *t = tsm_new(20, 5, 0);
    bool vis; int c, r;
    feed(t, "\x1b[?25l\x1b[?25;1s");          /* saves hidden, DECCKM off */
    feed(t, "\x1b[?25h\x1b[?1h");
    feed(t, "\x1b[?1r");                       /* restore DECCKM only */
    TEST_ASSERT_FALSE(tsm_app_cursor_keys(t));
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_TRUE(vis);
    feed(t, "\x1b[?25r");
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_FALSE(vis);
    /* A mode never saved, or one tsm does not keep, restores nothing. */
    feed(t, "\x1b[?1h\x1b[?6r\x1b[?9999s\x1b[?9999r");
    TEST_ASSERT_TRUE(tsm_app_cursor_keys(t));
    tsm_free(t);
}

/* As in kitty, the alt screens are never saved: a restore stays on the
 * screen it is on. The empty list leaves DECOM alone. */
void test_xtrestore_skips_alt_screen(void)
{
    tsm_t *t = tsm_new(20, 5, 0);
    feed(t, "P\x1b[?s\x1b[?1049s\x1b[?1049h");
    feed(t, "\x1b[?r\x1b[?1049r");
    TEST_ASSERT_NOT_EQUAL('P', cp_at(t, 0, 0));      /* still the alt screen */
    feed(t, "\x1b[?1049l");
    TEST_ASSERT_EQUAL_HEX16('P', cp_at(t, 0, 0));
    tsm_free(t);
}

/* kitty's extension: the empty list also keeps IRM and LNM. */
void test_xtrestore_ansi_modes(void)
{
    tsm_t *t = tsm_new(20, 5, 0);
    feed(t, "\x1b[?s\x1b[4h\x1b[20h\x1b[?r");
    feed(t, "AB\rX\nC");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 1, 0));    /* IRM off: X replaced A */
    TEST_ASSERT_EQUAL_HEX16('C', cp_at(t, 1, 1));    /* LNM off: no CR */
    /* A list cannot name them: 4 and 20 are private numbers there. */
    feed(t, "\x1b[2J\x1b[H\x1b[?4;20s\x1b[4h\x1b[?4;20r");
    feed(t, "AB\rX");
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 1, 0));    /* IRM still on */
    tsm_free(t);
}

/* RIS forgets what XTSAVE kept. */
void test_xtsave_cleared_by_ris(void)
{
    tsm_t *t = tsm_new(20, 5, 0);
    bool vis; int c, r;
    feed(t, "\x1b[?25l\x1b[?s\x1b" "c\x1b[?r");
    tsm_cursor(t, &c, &r, &vis);
    TEST_ASSERT_TRUE(vis);
    tsm_free(t);
}

void test_esc_ri_reverse_index(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    feed(t, "\x1b[3;1H");  /* row 3 */
    feed(t, "\x1bM");       /* RI — reverse index */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    /* Row 3 (1-based) moves up one to row 2, i.e. row 1 in 0-based terms. */
    TEST_ASSERT_EQUAL_UINT8(1, row);
    tsm_free(t);
}

void test_esc_ri_scrolls_at_top(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[1;1HA\x1b[2;1HB\x1b[3;1HC");
    feed(t, "\x1b[1;1H\x1bM");  /* RI at top of screen → scroll down */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));  /* new blank row at top */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 0, 2));
    tsm_free(t);
}

void test_esc_nel(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    feed(t, "\x1b[1;5H");   /* col 5, row 1 */
    feed(t, "\x1b" "E");     /* NEL — next line */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(0, col);
    TEST_ASSERT_EQUAL_UINT8(1, row);
    tsm_free(t);
}

void test_charset_dec_gfx_active(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b(0");   /* designate G0 = DEC Special Graphics */
    feed(t, "q");        /* 'q' → U+2500 ─ */
    TEST_ASSERT_EQUAL_HEX16(0x2500, cp_at(t, 0, 0));
    feed(t, "\x1b(B");   /* restore G0 = ASCII */
    feed(t, "q");
    TEST_ASSERT_EQUAL_HEX16('q', cp_at(t, 1, 0));
    tsm_free(t);
}

void test_dirty_after_print(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    tsm_clear_dirty(t);
    feed(t, "ABC");
    const tsm_row_dirty_t *d = tsm_dirty(t);
    TEST_ASSERT_EQUAL_UINT8(0, d[0].l);
    TEST_ASSERT_EQUAL_UINT8(2, d[0].r);
    /* Other rows clean */
    TEST_ASSERT_GREATER_THAN_UINT8(d[1].r, d[1].l);
    tsm_free(t);
}

void test_dirty_cleared(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ABC");
    tsm_clear_dirty(t);
    const tsm_row_dirty_t *d = tsm_dirty(t);
    for (int r = 0; r < 3; r++)
        TEST_ASSERT_GREATER_THAN_UINT8(d[r].r, d[r].l);
    tsm_free(t);
}

void test_esc_ris_full_reset(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[1mABCDE");
    feed(t, "\x1b" "c");  /* RIS */
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_UINT8(0, col);
    TEST_ASSERT_EQUAL_UINT8(0, row);
    /* Screen cleared */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    /* Attrs reset */
    TEST_ASSERT_EQUAL_UINT8(0, cell(t, 0, 0).attrs);
    tsm_free(t);
}

static char   s_resp_buf[64];
static size_t s_resp_len;

static void capture_response(const char *data, size_t len, void *user)
{
    (void)user;
    if (len < sizeof(s_resp_buf)) {
        memcpy(s_resp_buf, data, len);
        s_resp_len = len;
    }
}

static void clear_response(void)
{
    memset(s_resp_buf, 0, sizeof(s_resp_buf));
    s_resp_len = 0;
}

void test_da1_response(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[c");   /* DA1 — no param */
    TEST_ASSERT_EQUAL_size_t(7, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[?1;2c", s_resp_buf, 7);
    tsm_free(t);
}

void test_da1_param0(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[0c");  /* DA1 — param 0, same reply */
    TEST_ASSERT_EQUAL_size_t(7, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[?1;2c", s_resp_buf, 7);
    tsm_free(t);
}

void test_dsr_status(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[5n");  /* DSR — status report */
    TEST_ASSERT_EQUAL_size_t(4, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[0n", s_resp_buf, 4);
    tsm_free(t);
}

void test_dsr_cpr(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[3;6H");  /* move to row=3, col=6 (1-based) */
    feed(t, "\x1b[6n");    /* CPR */
    /* expect ESC [ 3 ; 6 R */
    TEST_ASSERT_EQUAL_size_t(6, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[3;6R", s_resp_buf, 6);
    tsm_free(t);
}

void test_no_response_when_cb_null(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    /* No callback set — must not crash */
    feed(t, "\x1b[c");
    feed(t, "\x1b[5n");
    feed(t, "\x1b[6n");
    tsm_free(t);
}

/* switch_to_primary marks rows dirty → display updates */
void test_alt_screen_exit_marks_dirty(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "HELLO");
    tsm_clear_dirty(t);          /* simulate post-flush state */
    feed(t, "\x1b[?1049h");     /* enter alt screen */
    tsm_clear_dirty(t);          /* simulate flush */
    feed(t, "\x1b[?1049l");     /* exit alt screen */
    /* All rows must be dirty so renderer re-copies primary */
    const tsm_row_dirty_t *d = tsm_dirty(t);
    for (int r = 0; r < tsm_rows(t); r++)
        TEST_ASSERT_TRUE(d[r].l <= d[r].r);
    tsm_free(t);
}

void test_alt_screen_47_exit(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "HELLO");
    feed(t, "\x1b[?47h");   /* enter alt screen */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    feed(t, "\x1b[?47l");   /* exit alt screen */
    TEST_ASSERT_EQUAL_HEX16('H', cp_at(t, 0, 0));
    tsm_free(t);
}

void test_alt_screen_1047_exit(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "HELLO");
    feed(t, "\x1b[?1047h");
    feed(t, "\x1b[?1047l");
    TEST_ASSERT_EQUAL_HEX16('H', cp_at(t, 0, 0));
    tsm_free(t);
}

/* After a hard reset from the alt screen, the active grid is primary
 * again and it renders blank. */
void test_reset_from_alt_screen(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[?1049h");   /* enter alt */
    feed(t, "ALT");
    tsm_reset(t);
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_INT(0, col);
    TEST_ASSERT_EQUAL_INT(0, row);
    /* Active screen is blank (primary erased by reset) */
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    tsm_free(t);
}

/* Reset erases with DEFAULT colors, not the SGR state it is resetting.
 * Regression: the erase used to run before the color reset. Then the
 * whole grid kept the old session's colors on every untouched cell. */
void test_reset_erases_with_default_colors(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[37;44mX");     /* white on blue, print one cell */
    tsm_reset(t);
    TEST_ASSERT_EQUAL_HEX16(' ', cell(t, 0, 0).cp);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 0, 0).bg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 9, 2).bg);
    tsm_free(t);
}

/* Same via the wire: RIS (ESC c) sent by the remote mid-session. */
void test_ris_erases_with_default_colors(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[37;44mX\x1b" "c");
    TEST_ASSERT_EQUAL_HEX16(' ', cell(t, 0, 0).cp);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 0, 0).bg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 9, 2).bg);
    tsm_free(t);
}

void test_sync_initial_state(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    TEST_ASSERT_FALSE(tsm_sync_update(t));
    tsm_free(t);
}

void test_sync_mode_bsu(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?2026h");
    TEST_ASSERT_TRUE(tsm_sync_update(t));
    tsm_free(t);
}

void test_sync_mode_esu(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?2026l");
    TEST_ASSERT_FALSE(tsm_sync_update(t));
    tsm_free(t);
}

void test_sync_bsu_esu_roundtrip(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?2026h");
    TEST_ASSERT_TRUE(tsm_sync_update(t));
    feed(t, "\x1b[?2026l");
    TEST_ASSERT_FALSE(tsm_sync_update(t));
    tsm_free(t);
}

void test_sync_decrqm_inactive(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[?2026$p");
    /* mode reset → N=2: CSI ? 2026 ; 2 $ y  (11 bytes) */
    TEST_ASSERT_EQUAL_size_t(11, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[?2026;2$y", s_resp_buf, 11);
    tsm_free(t);
}

void test_sync_decrqm_active(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?2026h");
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[?2026$p");
    /* mode set → N=1: CSI ? 2026 ; 1 $ y  (11 bytes) */
    TEST_ASSERT_EQUAL_size_t(11, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[?2026;1$y", s_resp_buf, 11);
    tsm_free(t);
}

void test_sync_reset_clears_mode(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?2026h");
    TEST_ASSERT_TRUE(tsm_sync_update(t));
    tsm_reset(t);
    TEST_ASSERT_FALSE(tsm_sync_update(t));
    tsm_free(t);
}

/* Fill a 3-row terminal with numbered lines so history is identifiable.
 * The newline goes BEFORE each line, not after. A trailing newline would
 * scroll once more and leave a blank row on screen. That would make every
 * expectation below one off from what you would naively write. So n lines
 * leaves exactly n-3..n-1 on screen and 0..n-4 in history. */
static tsm_t *sb_term(int sb_lines, int nlines)
{
    tsm_t *t = tsm_new(10, 3, sb_lines);
    if (!t) return NULL;
    for (int i = 0; i < nlines; i++) {
        char line[16];
        snprintf(line, sizeof(line), "%s%d", i ? "\r\n" : "", i);
        feed(t, line);
    }
    return t;
}

/* First codepoint of a view row, as the digit it encodes. */
static int row_digit(tsm_t *t, int row)
{
    return (int)tsm_row(t, row)[0].cp - '0';
}

/* Built with scrollback off, every entry point must be inert rather than
 * merely unused — the ring pointer is NULL and nothing may dereference it. */
void test_sb_disabled_stores_nothing(void)
{
    tsm_t *t = sb_term(0, 10);
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_capacity(t));
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_len(t));
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_scroll(t, 5));
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_scroll(t, -5));
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_offset(t));
    tsm_sb_reset(t);

    /* The view is still the live grid, and the clear paths still work. */
    TEST_ASSERT_EQUAL_UINT16('7', tsm_row(t, 0)[0].cp);
    feed(t, "\x1b[3J");
    feed(t, "\x1b" "c");
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_len(t));
    tsm_free(t);
}

/* Capacity is what tsm_new() allocated; length is what has accumulated.
 * The app keys off capacity, so it must not conflate the two. */
void test_sb_capacity_distinct_from_length(void)
{
    tsm_t *t = tsm_new(10, 3, 50);
    TEST_ASSERT_EQUAL_INT(50, tsm_sb_capacity(t));
    TEST_ASSERT_EQUAL_INT(0,  tsm_sb_len(t));      /* fresh: nothing yet */
    feed(t, "a\r\nb\r\nc\r\nd");
    TEST_ASSERT_EQUAL_INT(50, tsm_sb_capacity(t)); /* unchanged by use   */
    TEST_ASSERT_EQUAL_INT(1,  tsm_sb_len(t));
    tsm_free(t);
}

void test_sb_accumulates_evicted_rows(void)
{
    /* 6 lines on a 3-row screen: 3,4,5 stay visible, 0,1,2 become history. */
    tsm_t *t = sb_term(100, 6);
    TEST_ASSERT_EQUAL_INT(3, tsm_sb_len(t));
    tsm_free(t);
}

void test_sb_capacity_caps_length(void)
{
    tsm_t *t = sb_term(2, 20);
    TEST_ASSERT_EQUAL_INT(2, tsm_sb_len(t));
    tsm_free(t);
}

void test_sb_scroll_reveals_history(void)
{
    tsm_t *t = sb_term(100, 6);        /* screen shows 3,4,5; history 0,1,2 */
    TEST_ASSERT_EQUAL_INT(3, row_digit(t, 0));

    TEST_ASSERT_EQUAL_INT(1, tsm_sb_scroll(t, 1));
    TEST_ASSERT_EQUAL_INT(2, row_digit(t, 0));   /* one row of history */
    TEST_ASSERT_EQUAL_INT(3, row_digit(t, 1));   /* live grid shifted down */
    TEST_ASSERT_EQUAL_INT(4, row_digit(t, 2));

    TEST_ASSERT_EQUAL_INT(3, tsm_sb_scroll(t, 2));
    TEST_ASSERT_EQUAL_INT(0, row_digit(t, 0));   /* oldest stored row */
    TEST_ASSERT_EQUAL_INT(1, row_digit(t, 1));
    TEST_ASSERT_EQUAL_INT(2, row_digit(t, 2));
    tsm_free(t);
}

void test_sb_scroll_clamps_both_ends(void)
{
    tsm_t *t = sb_term(100, 6);
    TEST_ASSERT_EQUAL_INT(3, tsm_sb_scroll(t, 999));   /* clamped to sb_len */
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_scroll(t, -999));  /* clamped to live   */
    tsm_free(t);
}

void test_sb_reset_returns_to_live(void)
{
    tsm_t *t = sb_term(100, 6);
    tsm_sb_scroll(t, 2);
    tsm_sb_reset(t);
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_offset(t));
    TEST_ASSERT_EQUAL_INT(3, row_digit(t, 0));
    tsm_free(t);
}

/* Output arriving while scrolled back must not drag the view forward. */
void test_sb_view_holds_content_as_ring_grows(void)
{
    tsm_t *t = sb_term(100, 6);
    tsm_sb_scroll(t, 2);
    int top = row_digit(t, 0);
    TEST_ASSERT_EQUAL_INT(1, top);

    feed(t, "9\r\n");
    TEST_ASSERT_EQUAL_INT(3, tsm_sb_offset(t));   /* followed the ring */
    TEST_ASSERT_EQUAL_INT(top, row_digit(t, 0));  /* same content on screen */
    tsm_free(t);
}

/* Alt-screen apps repaint their own viewport; that is not session history. */
void test_sb_alt_screen_does_not_feed_history(void)
{
    tsm_t *t = sb_term(100, 6);
    int before = tsm_sb_len(t);

    feed(t, "\x1b[?1049h");                       /* enter alt screen */
    feed(t, "a\r\nb\r\nc\r\nd\r\ne\r\n");         /* scrolls the alt grid */
    TEST_ASSERT_EQUAL_INT(before, tsm_sb_len(t));

    feed(t, "\x1b[?1049l");                       /* back to primary  */
    TEST_ASSERT_EQUAL_INT(before, tsm_sb_len(t));
    tsm_free(t);
}

void test_sb_scroll_refused_on_alt_screen(void)
{
    tsm_t *t = sb_term(100, 6);
    feed(t, "\x1b[?1049h");
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_scroll(t, 2));
    tsm_free(t);
}

/* Entering the alt screen while scrolled back must snap to live.
 * Otherwise the app would draw into a viewport partly showing history. */
void test_sb_alt_screen_entry_snaps_to_live(void)
{
    tsm_t *t = sb_term(100, 6);
    tsm_sb_scroll(t, 2);
    feed(t, "\x1b[?1049h");
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_offset(t));
    tsm_free(t);
}

/* ED 2 is what a full-screen app or `clear` sends on the way out; it must
 * leave history alone. Sharing a case body with ED 3 once made quitting mc
 * wipe the whole buffer. */
void test_sb_ed2_keeps_history(void)
{
    tsm_t *t = sb_term(100, 6);
    int before = tsm_sb_len(t);
    TEST_ASSERT_GREATER_THAN_INT(0, before);
    feed(t, "\x1b[2J");
    TEST_ASSERT_EQUAL_INT(before, tsm_sb_len(t));
    feed(t, "\x1b[J");                            /* ED 0, default param */
    feed(t, "\x1b[1J");                           /* ED 1                */
    TEST_ASSERT_EQUAL_INT(before, tsm_sb_len(t));
    tsm_free(t);
}

/* The full quit-a-full-screen-app sequence, in the order a real one sends
 * it: alt screen, redraw, clear, leave. History must come back untouched. */
void test_sb_survives_alt_screen_app_exit(void)
{
    tsm_t *t = sb_term(100, 6);
    int before = tsm_sb_len(t);

    feed(t, "\x1b[?1049h");                       /* enter alt        */
    feed(t, "panel\r\npanel\r\npanel\r\npanel");  /* app draws        */
    feed(t, "\x1b[2J");                           /* app clears       */
    feed(t, "\x1b[?1049l");                       /* leave alt        */

    TEST_ASSERT_EQUAL_INT(before, tsm_sb_len(t));
    TEST_ASSERT_EQUAL_INT(before, tsm_sb_scroll(t, before));
    tsm_free(t);
}

void test_sb_ed3_clears_history(void)
{
    tsm_t *t = sb_term(100, 6);
    TEST_ASSERT_GREATER_THAN_INT(0, tsm_sb_len(t));
    feed(t, "\x1b[3J");
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_len(t));
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_offset(t));
    tsm_free(t);
}

void test_sb_hard_reset_clears_history(void)
{
    tsm_t *t = sb_term(100, 6);
    tsm_sb_scroll(t, 2);
    /* RIS: two adjacent literals stop the \x1b hex escape from reading c
     * as another hex digit. */
    feed(t, "\x1b" "c");
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_len(t));
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_offset(t));
    tsm_free(t);
}

/* A scroll region is an app managing a pane, not the session scrolling. */
void test_sb_partial_region_scroll_is_not_history(void)
{
    tsm_t *t = tsm_new(10, 5, 100);
    feed(t, "\x1b[2;4r");                         /* DECSTBM rows 2..4 */
    feed(t, "\x1b[4;1H");                         /* park on region bottom */
    feed(t, "a\r\nb\r\nc\r\nd\r\n");
    TEST_ASSERT_EQUAL_INT(0, tsm_sb_len(t));
    tsm_free(t);
}

/* The ring wraps; history must still read oldest-to-newest across the seam. */
void test_sb_ring_wraps_in_order(void)
{
    tsm_t *t = sb_term(3, 20);                    /* far more lines than slots */
    TEST_ASSERT_EQUAL_INT(3, tsm_sb_len(t));

    /* 20 lines on a 3-row screen: 17,18,19 live, so history holds 14,15,16. */
    tsm_sb_scroll(t, 3);
    TEST_ASSERT_EQUAL_UINT16('1', tsm_row(t, 0)[0].cp);
    TEST_ASSERT_EQUAL_UINT16('4', tsm_row(t, 0)[1].cp);
    TEST_ASSERT_EQUAL_UINT16('1', tsm_row(t, 1)[0].cp);
    TEST_ASSERT_EQUAL_UINT16('5', tsm_row(t, 1)[1].cp);
    TEST_ASSERT_EQUAL_UINT16('1', tsm_row(t, 2)[0].cp);
    TEST_ASSERT_EQUAL_UINT16('6', tsm_row(t, 2)[1].cp);
    tsm_free(t);
}

void test_large_cursor_movement_clamps_before_addition(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    TEST_ASSERT_NOT_NULL(t);
    feed(t, "\x1b[2;3H\x1b[2147483647B\x1b[2147483647C");
    int col, row;
    tsm_cursor(t, &col, &row, NULL);
    TEST_ASSERT_EQUAL_INT(9, col);
    TEST_ASSERT_EQUAL_INT(4, row);
    feed(t, "\x1b[2;3H\x1b[2147483647E");
    tsm_cursor(t, &col, &row, NULL);
    TEST_ASSERT_EQUAL_INT(0, col);
    TEST_ASSERT_EQUAL_INT(4, row);
    tsm_free(t);
}

void test_large_origin_position_clamps_before_addition(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    TEST_ASSERT_NOT_NULL(t);
    feed(t, "\x1b[3;5r\x1b[?6h\x1b[2147483647;1H");
    int row;
    tsm_cursor(t, NULL, &row, NULL);
    TEST_ASSERT_EQUAL_INT(4, row);
    tsm_free(t);
}

void test_large_erase_count_clamps_before_addition(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    TEST_ASSERT_NOT_NULL(t);
    feed(t, "abcdefghij\x1b[1;3H\x1b[2147483647X");
    TEST_ASSERT_EQUAL_UINT16('b', cp_at(t, 1, 0));
    for (int c = 2; c < 10; ++c) TEST_ASSERT_EQUAL_UINT16(' ', cp_at(t, c, 0));
    tsm_free(t);
}

static int cursor_col(tsm_t *t)
{
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    return col;
}

static int cursor_row(tsm_t *t)
{
    int col, row; bool vis;
    tsm_cursor(t, &col, &row, &vis);
    return row;
}

/* The exact shape ncurses emits for xterm-256color `rep`: char, CSI n-1 b. */
void test_csi_rep_repeats_last_char(void)
{
    tsm_t *t = tsm_new(20, 4, 0);
    feed(t, "-\x1b[4b|");
    for (int c = 0; c < 5; c++)
        TEST_ASSERT_EQUAL_HEX16('-', cp_at(t, c, 0));
    TEST_ASSERT_EQUAL_HEX16('|', cp_at(t, 5, 0));
    TEST_ASSERT_EQUAL_INT(6, cursor_col(t));
    tsm_free(t);
}

void test_csi_rep_default_and_zero_mean_one(void)
{
    tsm_t *t = tsm_new(20, 4, 0);
    feed(t, "a\x1b[b");
    TEST_ASSERT_EQUAL_INT(2, cursor_col(t));
    feed(t, "\x1b[0b");
    TEST_ASSERT_EQUAL_INT(3, cursor_col(t));
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 2, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 3, 0));
    tsm_free(t);
}

/* Repeats take the SGR in force at the REP, as a retyped character would. */
void test_csi_rep_uses_current_sgr(void)
{
    tsm_t *t = tsm_new(20, 4, 0);
    feed(t, "x\x1b[31m\x1b[2b");
    TEST_ASSERT_EQUAL_HEX16('x', cp_at(t, 2, 0));
    TEST_ASSERT_EQUAL_HEX16(color_ansi(1), cell(t, 1, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(color_ansi(1), cell(t, 2, 0).fg);
    TEST_ASSERT_NOT_EQUAL(color_ansi(1), cell(t, 0, 0).fg);
    tsm_free(t);
}

/* ncurses draws box edges this way: a line-drawing glyph, then REP. */
void test_csi_rep_repeats_dec_graphics_glyph(void)
{
    tsm_t *t = tsm_new(20, 4, 0);
    feed(t, "\x1b(0q\x1b[3b\x1b(B");
    for (int c = 0; c < 4; c++)
        TEST_ASSERT_EQUAL_HEX16(0x2500, cp_at(t, c, 0));
    tsm_free(t);
}

void test_csi_rep_repeats_utf8_char(void)
{
    tsm_t *t = tsm_new(20, 4, 0);
    feed(t, "\xe2\x96\x88\x1b[2b");          /* U+2588 full block */
    for (int c = 0; c < 3; c++)
        TEST_ASSERT_EQUAL_HEX16(0x2588, cp_at(t, c, 0));
    tsm_free(t);
}

/* A char in the last column leaves the wrap pending; REP continues on the
 * next row with that char, not the one left of it. */
void test_csi_rep_wraps_from_last_column(void)
{
    tsm_t *t = tsm_new(5, 3, 0);
    feed(t, "abcd#\x1b[3b");
    TEST_ASSERT_EQUAL_HEX16('#', cp_at(t, 4, 0));
    for (int c = 0; c < 3; c++)
        TEST_ASSERT_EQUAL_HEX16('#', cp_at(t, c, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 3, 1));
    TEST_ASSERT_EQUAL_INT(1, cursor_row(t));
    TEST_ASSERT_EQUAL_INT(3, cursor_col(t));
    tsm_free(t);
}

void test_csi_rep_scrolls_at_bottom(void)
{
    tsm_t *t = tsm_new(4, 2, 0);
    feed(t, "\x1b[2;1Hab\x1b[4b");         /* 6 cells from the bottom row */
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, 3, 0));
    TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, 1, 1));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 2, 1));
    tsm_free(t);
}

void test_csi_rep_without_autowrap_stops_at_margin(void)
{
    tsm_t *t = tsm_new(5, 2, 0);
    feed(t, "\x1b[?7lab\x1b[20b");
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 0, 0));
    for (int c = 1; c < 5; c++)
        TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, c, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_INT(0, cursor_row(t));
    tsm_free(t);
}

void test_csi_rep_at_line_start_is_noop(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "ab\r\n\x1b[5b");
    for (int c = 0; c < 10; c++)
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, c, 1));
    TEST_ASSERT_EQUAL_INT(0, cursor_col(t));
    tsm_free(t);
}

void test_csi_rep_insert_mode_shifts_line(void)
{
    tsm_t *t = tsm_new(10, 2, 0);
    feed(t, "XYZ\x1b[1;1H\x1b[4ha\x1b[2b");
    /* cursor sits after 'a'; two more 'a' push XYZ right */
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 2, 0));
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 3, 0));
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 5, 0));
    tsm_free(t);
}

/* 2^31 total glyphs fill whole rows on an eight-column screen. */
void test_csi_rep_huge_count_is_bounded(void)
{
    tsm_t *t = tsm_new(8, 3, 8);
    feed(t, "z\x1b[2147483647b");
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 8; c++)
            TEST_ASSERT_EQUAL_HEX16('z', cp_at(t, c, r));
    TEST_ASSERT_EQUAL_INT(2, cursor_row(t));
    TEST_ASSERT_EQUAL_INT(7, cursor_col(t));
    TEST_ASSERT_EQUAL_INT(8, tsm_sb_len(t));
    tsm_sb_scroll(t, 8);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 8; c++)
            TEST_ASSERT_EQUAL_HEX16('z', cp_at(t, c, r));
    tsm_sb_reset(t);
    feed(t, "X");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_INT(1, cursor_col(t));
    tsm_free(t);
}

void test_csi_rep_marks_rows_dirty(void)
{
    tsm_t *t = tsm_new(5, 3, 0);
    feed(t, "abcd#");
    tsm_clear_dirty(t);
    feed(t, "\x1b[2b");
    const tsm_row_dirty_t *d = tsm_dirty(t);
    TEST_ASSERT_EQUAL_UINT8(0, d[1].l);
    TEST_ASSERT_EQUAL_UINT8(1, d[1].r);
    tsm_free(t);
}

/* Private-marker or intermediate forms are other sequences, not REP. */
void test_csi_rep_ignores_prefixed_forms(void)
{
    tsm_t *t = tsm_new(10, 2, 0);
    feed(t, "a\x1b[>3b\x1b[3 b");
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_INT(1, cursor_col(t));
    tsm_free(t);
}

void test_csi_cbt_moves_to_previous_tab_stop(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[1;20H\x1b[Z");            /* col 19 -> 16 */
    TEST_ASSERT_EQUAL_INT(16, cursor_col(t));
    feed(t, "\x1b[Z");                       /* on a stop -> the one before */
    TEST_ASSERT_EQUAL_INT(8, cursor_col(t));
    feed(t, "\x1b[1;20H\x1b[2Z");           /* 19 -> 16 -> 8 */
    TEST_ASSERT_EQUAL_INT(8, cursor_col(t));
    feed(t, "\x1b[99Z");                     /* clamps at the left margin */
    TEST_ASSERT_EQUAL_INT(0, cursor_col(t));
    feed(t, "\x1b[Z");
    TEST_ASSERT_EQUAL_INT(0, cursor_col(t));
    tsm_free(t);
}

void test_csi_cht_moves_to_next_tab_stop(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "ab\x1b[I");
    TEST_ASSERT_EQUAL_INT(8, cursor_col(t));
    feed(t, "\x1b[3I");
    TEST_ASSERT_EQUAL_INT(32, cursor_col(t));
    feed(t, "\x1b[2147483647I");             /* clamps at the right margin */
    TEST_ASSERT_EQUAL_INT(79, cursor_col(t));
    tsm_free(t);
}

/* Tab motion cancels a pending wrap, as HT and the cursor moves do. */
void test_csi_cbt_clears_pending_wrap(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "0123456789\x1b[ZX");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 8, 0));
    TEST_ASSERT_EQUAL_INT(0, cursor_row(t));
    tsm_free(t);
}

void test_csi_rep_at_nowrap_right_edge_uses_last_print(void)
{
    for (int cols = 1; cols <= 5; cols += 4) {
        tsm_t *t = tsm_new(cols, 2, 0);
        feed(t, "\x1b[?7labcd#\x1b[31m\x1b[b");
        TEST_ASSERT_EQUAL_HEX16('#', cp_at(t, cols - 1, 0));
        TEST_ASSERT_EQUAL_HEX16(color_ansi(1), cell(t, cols - 1, 0).fg);
        tsm_free(t);
    }
}

static void assert_same_rep_view(tsm_t *a, tsm_t *b)
{
    for (int row = 0; row < tsm_rows(a); row++)
        TEST_ASSERT_EQUAL_MEMORY(tsm_row(a, row), tsm_row(b, row),
                                 (size_t)tsm_cols(a) * sizeof(tsm_cell_t));
}

/* Compare REP of @p glyph (UTF-8) with printing it count times. Try every
 * width in @p widths and every mode that changes where the glyph lands. */
static void check_rep_matches_literal(const char *glyph, const int *widths,
                                      int nwidths)
{
    const int counts[] = {1, 11, 120, 511};
    for (int w = 0; w < nwidths; w++)
    for (int rows = 1; rows <= 4; rows += 3)
    for (int flags = 0; flags < 32; flags++)
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        const int cols = widths[w];
        tsm_t *a = tsm_new(cols, rows, 3);
        tsm_t *b = tsm_new(cols, rows, 3);
        char last[32];
        snprintf(last, sizeof last, "\x1b[2;3H\x1b[1;31m%s", glyph);
        const char *setup[] = {
            "abc\r\ndef\r\nghi\r\njkl\r\nmno\r\npqr",
            flags & 1 ? "\x1b[?7l" : "\x1b[?7h",
            flags & 2 ? "\x1b[4h" : "\x1b[4l",
            flags & 4 ? "\x1b[?1049h" : "",
            flags & 8 && rows > 1 ? "\x1b[2;3r" : "",
            last
        };
        for (size_t j = 0; j < sizeof(setup) / sizeof(setup[0]); j++) {
            feed(a, setup[j]); feed(b, setup[j]);
        }
        if (flags & 16) { tsm_sb_scroll(a, 1); tsm_sb_scroll(b, 1); }
        tsm_clear_dirty(a); tsm_clear_dirty(b);
        char seq[32];
        snprintf(seq, sizeof(seq), "\x1b[%db", counts[i]);
        feed(a, seq);
        for (int j = 0; j < counts[i]; j++) feed(b, glyph);
        TEST_ASSERT_EQUAL_INT(cursor_col(b), cursor_col(a));
        TEST_ASSERT_EQUAL_INT(cursor_row(b), cursor_row(a));
        TEST_ASSERT_EQUAL_INT(tsm_sb_len(b), tsm_sb_len(a));
        TEST_ASSERT_EQUAL_INT(tsm_sb_offset(b), tsm_sb_offset(a));
        TEST_ASSERT_EQUAL_MEMORY(tsm_dirty(b), tsm_dirty(a),
                                 (size_t)rows * sizeof(tsm_row_dirty_t));
        assert_same_rep_view(a, b);
        tsm_sb_reset(a); tsm_sb_reset(b);
        assert_same_rep_view(a, b);
        for (int j = 0; j < tsm_sb_len(a); j++) {
            tsm_sb_scroll(a, 1); tsm_sb_scroll(b, 1);
            assert_same_rep_view(a, b);
        }
        tsm_sb_reset(a); tsm_sb_reset(b);
        feed(a, "X\r\nY"); feed(b, "X\r\nY");
        assert_same_rep_view(a, b);
        TEST_ASSERT_EQUAL_INT(cursor_col(b), cursor_col(a));
        TEST_ASSERT_EQUAL_INT(cursor_row(b), cursor_row(a));
        tsm_free(a); tsm_free(b);
    }
}

void test_csi_rep_matches_literal_printing(void)
{
    const int widths[] = {1, 5};
    check_rep_matches_literal("#", widths, 2);
}

void test_csi_rep_matches_literal_printing_wide(void)
{
    const int widths[] = {1, 2, 3, 4, 5};
    check_rep_matches_literal("\xe4\xb8\xad", widths, 5);
}

static bool cursor_visible(tsm_t *t)
{
    bool vis;
    tsm_cursor(t, NULL, NULL, &vis);
    return vis;
}

/* terminfo cvvis for xterm-256color is CSI ? 12 ; 25 h, and ncurses
 * curs_set(2) sends it on its own. */
void test_decset_list_cvvis_shows_cursor(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?25l");
    TEST_ASSERT_FALSE(cursor_visible(t));
    feed(t, "\x1b[?12;25h");
    TEST_ASSERT_TRUE(cursor_visible(t));
    tsm_free(t);
}

/* DECKPAM / DECKPNM, and both resets put the keypad back to numeric. */
void test_keypad_mode(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    TEST_ASSERT_FALSE(tsm_app_keypad(t));
    feed(t, "\x1b=");
    TEST_ASSERT_TRUE(tsm_app_keypad(t));
    feed(t, "\x1b>");
    TEST_ASSERT_FALSE(tsm_app_keypad(t));
    feed(t, "\x1b=\x1b[!p");
    TEST_ASSERT_FALSE(tsm_app_keypad(t));
    feed(t, "\x1b=\x1b" "c");
    TEST_ASSERT_FALSE(tsm_app_keypad(t));
    feed(t, "\x1b=");
    tsm_reset(t);
    TEST_ASSERT_FALSE(tsm_app_keypad(t));
    TEST_ASSERT_FALSE(tsm_alt_screen(t));
    feed(t, "\x1b[?1049h");
    TEST_ASSERT_TRUE(tsm_alt_screen(t));
    feed(t, "\x1b[?1049l");
    TEST_ASSERT_FALSE(tsm_alt_screen(t));
    tsm_free(t);
}

/* Every answer in order, for the keyboard queries. */
static char   s_all_buf[128];
static size_t s_all_len;

static void append_response(const char *data, size_t len, void *user)
{
    (void)user;
    if (s_all_len + len < sizeof(s_all_buf)) {
        memcpy(s_all_buf + s_all_len, data, len);
        s_all_len += len;
    }
}

static tsm_t *keys_term(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    s_all_len = 0;
    tsm_set_response_cb(t, append_response, NULL);
    return t;
}

static void expect_answer(const char *want)
{
    TEST_ASSERT_EQUAL_size_t(strlen(want), s_all_len);
    if (s_all_len) TEST_ASSERT_EQUAL_MEMORY(want, s_all_buf, s_all_len);
    s_all_len = 0;
}

/* Truecolor SGR in the colon form (ITU T.416), with and without the
 * colour-space slot, and the indexed form. */
void test_sgr_colon_colours(void)
{
    tsm_t *t = tsm_new(20, 3, 0);
    feed(t, "\x1b[38:2::10:20:30mA\x1b[48:2:40:50:60mB\x1b[38:5:196mC");
    TEST_ASSERT_EQUAL_HEX16(color_rgb(10, 20, 30), cell(t, 0, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(0, cell(t, 0, 0).attrs & CELL_ATTR_BOLD);
    TEST_ASSERT_EQUAL_HEX16(color_rgb(40, 50, 60), cell(t, 1, 0).bg);
    TEST_ASSERT_EQUAL_HEX16(color_ansi(196), cell(t, 2, 0).fg);
    /* A blue of 1 used to leak out as SGR 1, bold. */
    feed(t, "\x1b[0;38:2::0:0:1mD");
    TEST_ASSERT_EQUAL_HEX16(color_rgb(0, 0, 1), cell(t, 3, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(0, cell(t, 3, 0).attrs & CELL_ATTR_BOLD);
    /* The semicolon form works as before. */
    feed(t, "\x1b[0;38;2;70;80;90;1mE");
    TEST_ASSERT_EQUAL_HEX16(color_rgb(70, 80, 90), cell(t, 4, 0).fg);
    TEST_ASSERT_BITS(CELL_ATTR_BOLD, CELL_ATTR_BOLD, cell(t, 4, 0).attrs);
    tsm_free(t);
}

/* 4:N sets or clears underline. tsm skips 58 (underline colour) whole in
 * both forms, and the SGR after it still applies. */
void test_sgr_underline_style_and_colour(void)
{
    tsm_t *t = tsm_new(20, 3, 0);
    feed(t, "\x1b[4:3mA\x1b[4:0mB");
    TEST_ASSERT_BITS(CELL_ATTR_UNDERLINE, CELL_ATTR_UNDERLINE, cell(t, 0, 0).attrs);
    TEST_ASSERT_EQUAL_HEX16(0, cell(t, 0, 0).attrs & CELL_ATTR_ITALIC);
    TEST_ASSERT_EQUAL_HEX16(0, cell(t, 1, 0).attrs & CELL_ATTR_UNDERLINE);
    feed(t, "\x1b[0;58:2::1:4:3;9mC\x1b[0;58;2;1;4;3;9mD\x1b[0;58;5;1;9mE");
    for (int c = 2; c <= 4; c++) {
        const tsm_cell_t ce = cell(t, c, 0);
        TEST_ASSERT_BITS(CELL_ATTR_STRIKE, CELL_ATTR_STRIKE, ce.attrs);
        TEST_ASSERT_EQUAL_HEX16(0, ce.attrs & (CELL_ATTR_DIM | CELL_ATTR_UNDERLINE |
                                               CELL_ATTR_BOLD | CELL_ATTR_ITALIC));
    }
    tsm_free(t);
}

/* XTGETTCAP: tsm gives each truecolor capability a fixed reply. An
 * unknown name gets none, so nothing the remote wrote comes back. */
void test_xtgettcap_truecolor(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1bP+q5463;524742\x1b\\");
    expect_answer("\x1bP1+r5463\x1b\\\x1bP1+r524742\x1b\\");
    feed(t, "\x1bP+q73657472676266\x1b\\");
    expect_answer("\x1bP1+r73657472676266="
                  "5C455B33383B323B25703125643B25703225643B25703325646D\x1b\\");
    feed(t, "\x1bP+q636F6C6F7273;6b6d6f7573\x1b\\");      /* colors;kmous */
    expect_answer("");
    /* Another DCS, or a query cut by CAN, answers nothing. */
    feed(t, "\x1bP$q5463\x1b\\\x1bP+q5463\x18");
    expect_answer("");
    tsm_free(t);
}

void test_kitty_push_pop_query(void)
{
    tsm_t *t = keys_term();
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[?u");
    expect_answer("\x1b[?0u");
    feed(t, "\x1b[>1u");
    TEST_ASSERT_EQUAL_UINT8(1, tsm_kitty_flags(t));
    feed(t, "\x1b[>5u\x1b[>63u");          /* 32 is not a flag */
    TEST_ASSERT_EQUAL_UINT8(31, tsm_kitty_flags(t));
    feed(t, "\x1b[?u");
    expect_answer("\x1b[?31u");
    feed(t, "\x1b[<u");
    TEST_ASSERT_EQUAL_UINT8(5, tsm_kitty_flags(t));
    feed(t, "\x1b[<1u");
    TEST_ASSERT_EQUAL_UINT8(1, tsm_kitty_flags(t));
    feed(t, "\x1b[<u\x1b[<u");              /* a pop past the bottom */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>u");                     /* push with no flags */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    tsm_free(t);
}

/* Counts and levels far past the range neither wrap nor truncate. */
void test_key_requests_out_of_range(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1b[>1u\x1b[>5u\x1b[>1u");
    feed(t, "\x1b[<300u");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>1u\x1b[>5u");
    feed(t, "\x1b[<65535u");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>4u\x1b[<99999999999u");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>261u");                   /* 0x105: the deck drops bit 8 */
    TEST_ASSERT_EQUAL_UINT8(5, tsm_kitty_flags(t));
    feed(t, "\x1b[>4;99m");
    TEST_ASSERT_EQUAL_UINT8(2, tsm_mok_level(t));
    feed(t, "\x1b[>4;99999999999m");
    TEST_ASSERT_EQUAL_UINT8(2, tsm_mok_level(t));
    feed(t, "\x1b[>4;-1m");
    TEST_ASSERT_EQUAL_UINT8(2, tsm_mok_level(t));
    feed(t, "\x1b[?u\x1b[?4m");
    expect_answer("\x1b[?5u\x1b[>4;2m");
    tsm_free(t);
}

void test_kitty_set_modes(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1b[=5;1u");                  /* empty stack: set pushes */
    TEST_ASSERT_EQUAL_UINT8(5, tsm_kitty_flags(t));
    feed(t, "\x1b[=1;3u");
    TEST_ASSERT_EQUAL_UINT8(4, tsm_kitty_flags(t));
    feed(t, "\x1b[=1;2u");
    TEST_ASSERT_EQUAL_UINT8(5, tsm_kitty_flags(t));
    feed(t, "\x1b[=1u");                    /* mode defaults to replace */
    TEST_ASSERT_EQUAL_UINT8(1, tsm_kitty_flags(t));
    feed(t, "\x1b[=4;9u");                  /* unknown mode */
    TEST_ASSERT_EQUAL_UINT8(1, tsm_kitty_flags(t));
    feed(t, "\x1b[<u");                     /* set did not grow the stack */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    tsm_free(t);
}

/* Each screen keeps its own stack; switching does not clear either. */
void test_kitty_stack_per_screen(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1b[>1u\x1b[?1049h");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>4u");
    TEST_ASSERT_EQUAL_UINT8(4, tsm_kitty_flags(t));
    feed(t, "\x1b[?1049l");
    TEST_ASSERT_EQUAL_UINT8(1, tsm_kitty_flags(t));
    feed(t, "\x1b[?u");
    expect_answer("\x1b[?1u");
    feed(t, "\x1b[?1049h");
    TEST_ASSERT_EQUAL_UINT8(4, tsm_kitty_flags(t));
    tsm_free(t);
}

void test_kitty_stack_overflow_drops_oldest(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1b[>1u");
    for (int i = 0; i < TSM_KITTY_DEPTH; i++) feed(t, "\x1b[>4u");
    feed(t, "\x1b[<15u");
    TEST_ASSERT_EQUAL_UINT8(4, tsm_kitty_flags(t));
    feed(t, "\x1b[<u");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>1u\x1b[<2147483647u");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[>4294967295u\x1b[=-5u");
    TEST_ASSERT_TRUE(tsm_kitty_flags(t) <= TSM_KITTY_FLAGS);
    tsm_free(t);
}

void test_modify_other_keys(void)
{
    tsm_t *t = keys_term();
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    feed(t, "\x1b[>4;2m");
    TEST_ASSERT_EQUAL_UINT8(2, tsm_mok_level(t));
    feed(t, "\x1b[?4m");
    expect_answer("\x1b[>4;2m");
    feed(t, "\x1b[>4;1m");
    TEST_ASSERT_EQUAL_UINT8(1, tsm_mok_level(t));
    feed(t, "\x1b[>4m");                    /* back to the default */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    feed(t, "\x1b[>4;2m\x1b[>4n");          /* disable */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    feed(t, "\x1b[>4;3m");                  /* level 3 is not built */
    TEST_ASSERT_EQUAL_UINT8(2, tsm_mok_level(t));
    feed(t, "\x1b[>1;2m\x1b[>2;0m\x1b[>5n");
    TEST_ASSERT_EQUAL_UINT8(2, tsm_mok_level(t));
    feed(t, "\x1b[>m");                     /* every resource */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    feed(t, "\x1b[?1m");                    /* other resources: no answer */
    expect_answer("");
    tsm_free(t);
}

/* A program asks for the flags, then DA1: the flags answer comes first. */
void test_kitty_query_answers_before_da1(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1b[?u\x1b[c");
    expect_answer("\x1b[?0u\x1b[?1;2c");
    tsm_free(t);
}

void test_key_modes_cleared_by_resets(void)
{
    tsm_t *t = keys_term();
    feed(t, "\x1b[>1u\x1b[>4;2m\x1b[?1049h\x1b[>5u\x1b[?1049l");
    feed(t, "\x1b[!p");                     /* DECSTR */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    feed(t, "\x1b[?1049h");
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    feed(t, "\x1b[?1049l\x1b[>1u\x1b[>4;2m\x1b" "c");   /* RIS */
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    feed(t, "\x1b[>1u\x1b[>4;2m");
    tsm_reset(t);
    TEST_ASSERT_EQUAL_UINT8(0, tsm_kitty_flags(t));
    TEST_ASSERT_EQUAL_UINT8(0, tsm_mok_level(t));
    tsm_free(t);
}

void test_decrst_list_resets_every_mode(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?1h");
    TEST_ASSERT_TRUE(tsm_app_cursor_keys(t));
    feed(t, "\x1b[?1;25l");
    TEST_ASSERT_FALSE(tsm_app_cursor_keys(t));
    TEST_ASSERT_FALSE(cursor_visible(t));
    tsm_free(t);
}

void test_decset_list_applies_in_order(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "P\x1b[?1;1049;25h");
    TEST_ASSERT_TRUE(tsm_app_cursor_keys(t));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));   /* alt screen is blank */
    feed(t, "\x1b[?25;1049l");
    TEST_ASSERT_EQUAL_HEX16('P', cp_at(t, 0, 0));
    TEST_ASSERT_FALSE(cursor_visible(t));
    tsm_free(t);
}

void test_decset_list_skips_empty_and_unknown_slots(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    feed(t, "\x1b[?;9999;25l");
    TEST_ASSERT_FALSE(cursor_visible(t));
    feed(t, "\x1b[?25;h");
    TEST_ASSERT_TRUE(cursor_visible(t));
    tsm_free(t);
}

void test_decset_list_counts_one_bsu(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    uint32_t bsu, esu;
    feed(t, "\x1b[?25;2026h");
    TEST_ASSERT_TRUE(tsm_sync_update(t));
    feed(t, "\x1b[?2026;25l");
    TEST_ASSERT_FALSE(tsm_sync_update(t));
    tsm_sync_counts(t, &bsu, &esu);
    TEST_ASSERT_EQUAL_UINT32(1, bsu);
    TEST_ASSERT_EQUAL_UINT32(1, esu);
    tsm_free(t);
}

/* A mode list is not a DECRQM query: only the $ p form replies. */
void test_decset_list_sends_no_response(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[?2026;25h\x1b[?25;2026l");
    TEST_ASSERT_EQUAL_size_t(0, s_resp_len);
    tsm_free(t);
}

void test_sm_rm_list_sets_and_resets_irm_and_lnm(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[4;20h" "abc\x1b[1;1HX");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 0));   /* IRM: inserted */
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 1, 0));
    feed(t, "\n");
    TEST_ASSERT_EQUAL_INT(0, cursor_col(t));        /* LNM: LF returns */
    TEST_ASSERT_EQUAL_INT(1, cursor_row(t));

    feed(t, "\x1b[20;4l" "abc\x1b[2;1HX");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 1));   /* overwrites, no shift */
    TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, 1, 1));
    feed(t, "\n");
    TEST_ASSERT_EQUAL_INT(1, cursor_col(t));
    tsm_free(t);
}

/* Vim and Neovim send CSI > 4 ; 2 m (xterm modifyOtherKeys) at startup.
 * Read as SGR it would underline and dim everything that follows. */
void test_csi_modify_other_keys_is_not_sgr(void)
{
    tsm_t *t = tsm_new(10, 2, 0);
    feed(t, "\x1b[>4;2m" "a" "\x1b[>4;m" "b" "\x1b[<1m" "c" "\x1b[=7m" "d");
    for (int c = 0; c < 4; c++) {
        TEST_ASSERT_EQUAL_UINT8(0, cell(t, c, 0).attrs);
        TEST_ASSERT_EQUAL_HEX16(0, cell(t, c, 0).bg);
    }
    feed(t, "\x1b[4m" "e");
    TEST_ASSERT_BITS(CELL_ATTR_UNDERLINE, CELL_ATTR_UNDERLINE,
                     cell(t, 4, 0).attrs);
    tsm_free(t);
}

/* XTSMTITLE reset (CSI > Ps T) shares its final byte with SD.
 * The key-modifier reset (CSI > Ps n) shares one with DSR. */
void test_csi_private_marker_forms_are_ignored(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "top\x1b[2;3H");
    feed(t, "\x1b[>1T" "\x1b[>5n" "\x1b[>6n" "\x1b[>c" "\x1b[=c"
            "\x1b[>2A" "\x1b[<3C" "\x1b[=2J" "\x1b[>4;20h");
    TEST_ASSERT_EQUAL_HEX16('t', cp_at(t, 0, 0));   /* not scrolled, not erased */
    TEST_ASSERT_EQUAL_INT(1, cursor_row(t));
    TEST_ASSERT_EQUAL_INT(2, cursor_col(t));
    TEST_ASSERT_EQUAL_size_t(0, s_resp_len);
    feed(t, "\x1b[1;1HX");
    TEST_ASSERT_EQUAL_HEX16('o', cp_at(t, 1, 0));   /* IRM stayed off */
    tsm_free(t);
}

/* DECCARA (CSI Pt;Pl;Pb;Pr;Ps $ r) is not DECSTBM. SR (CSI Ps SP A) is
 * not CUU. SL (CSI Ps SP @) is not ICH. */
void test_csi_intermediate_forms_are_ignored(void)
{
    tsm_t *t = tsm_new(10, 4, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "abc\x1b[3;2H");
    feed(t, "\x1b[1;1;2;5;7$r" "\x1b[2 A" "\x1b[5 n" "\x1b[2 q");
    TEST_ASSERT_EQUAL_INT(2, cursor_row(t));
    TEST_ASSERT_EQUAL_INT(1, cursor_col(t));
    TEST_ASSERT_EQUAL_size_t(0, s_resp_len);
    feed(t, "\x1b[1;1H\x1b[2 @");
    TEST_ASSERT_EQUAL_HEX16('a', cp_at(t, 0, 0));

    /* The scroll region is still the full screen: LF on the last row
     * scrolls row 0 away. */
    feed(t, "\x1b[4;1H\n");
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    tsm_free(t);
}

/* The unmarked forms keep working next to their private lookalikes. */
void test_csi_plain_forms_unaffected_by_marker_gate(void)
{
    tsm_t *t = tsm_new(10, 4, 0);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[>c\x1b[c");
    TEST_ASSERT_EQUAL_size_t(7, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[?1;2c", s_resp_buf, 7);
    feed(t, "\x1b[2;3r");
    TEST_ASSERT_EQUAL_INT(0, cursor_row(t));        /* DECSTBM homes */
    feed(t, "\x1b[3;4H\x1b[s\x1b[1;1H\x1b[>1u\x1b[u");
    TEST_ASSERT_EQUAL_INT(2, cursor_row(t));
    TEST_ASSERT_EQUAL_INT(3, cursor_col(t));
    tsm_free(t);
}

void test_private_mode_intermediates_cannot_change_modes(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[?25l\x1b[?1;25$h");
    TEST_ASSERT_FALSE(tsm_app_cursor_keys(t));
    TEST_ASSERT_FALSE(cursor_visible(t));
    feed(t, "\x1b[?1;25h\x1b[?1;25!l");
    TEST_ASSERT_TRUE(tsm_app_cursor_keys(t));
    TEST_ASSERT_TRUE(cursor_visible(t));
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[?2026$p");
    TEST_ASSERT_EQUAL_size_t(sizeof("\x1b[?2026;2$y") - 1, s_resp_len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[?2026;2$y", s_resp_buf, sizeof("\x1b[?2026;2$y") - 1);
    tsm_free(t);
}

/* less prints its first page with no SGR after smcup. These are the bytes
 * it sends for a plain file under TERM=xterm-256color. */
void test_alt_entry_first_page_is_visible(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[?1049h\x1b[22;0;0t\x1b[?1h\x1b=\rhello");
    TEST_ASSERT_EQUAL_HEX16('h', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 0, 0).bg);
    tsm_free(t);
}

void test_alt_entry_keeps_current_rendition(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[1;31m\x1b[?1049hX");
    TEST_ASSERT_EQUAL_HEX16(color_ansi(1), cell(t, 0, 0).fg);
    TEST_ASSERT_BITS_HIGH(CELL_ATTR_BOLD, cell(t, 0, 0).attrs);
    tsm_free(t);
}

/* A second alt session starts clean; the first one's cursor and colors
 * are gone. */
void test_alt_reentry_does_not_resume_previous_session(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[?1049h\x1b[4;10H\x1b[32m\x1b[?1049l");
    feed(t, "\x1b[?1049hY");
    TEST_ASSERT_EQUAL_HEX16('Y', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    tsm_free(t);
}

/* The shell's cursor, saved by ?1049h, must survive an app that uses
 * DECSC/DECRC on the alt screen. */
void test_alt_decsc_keeps_1049_cursor(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[5;10H\x1b[?1049h");
    feed(t, "\x1b[2;2H\x1b""7\x1b[1;1H\x1b""8");
    TEST_ASSERT_EQUAL_INT(1, cursor_col(t));        /* DECRC works in alt */
    TEST_ASSERT_EQUAL_INT(1, cursor_row(t));
    feed(t, "\x1b[?1049l");
    TEST_ASSERT_EQUAL_INT(9, cursor_col(t));
    TEST_ASSERT_EQUAL_INT(4, cursor_row(t));
    tsm_free(t);
}

void test_alt_csi_s_and_1048_keep_1049_cursor(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[5;10H\x1b[?1049h");
    feed(t, "\x1b[2;2H\x1b[s\x1b[3;3H\x1b[?1048h\x1b[1;1H\x1b[?1048l");
    TEST_ASSERT_EQUAL_INT(2, cursor_col(t));
    TEST_ASSERT_EQUAL_INT(2, cursor_row(t));
    feed(t, "\x1b[?1049l");
    TEST_ASSERT_EQUAL_INT(9, cursor_col(t));
    TEST_ASSERT_EQUAL_INT(4, cursor_row(t));
    tsm_free(t);
}

/* The primary slot is not reachable from the alt screen, and comes back
 * unchanged for a DECRC after the session. */
void test_primary_decsc_slot_survives_alt_47_session(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[3;4H\x1b[?47h\x1b[6;6H\x1b""7\x1b[?47l");
    feed(t, "\x1b[1;1H\x1b""8");
    TEST_ASSERT_EQUAL_INT(3, cursor_col(t));
    TEST_ASSERT_EQUAL_INT(2, cursor_row(t));
    tsm_free(t);
}

void test_decrc_without_decsc_homes_with_defaults(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[3;5H\x1b[31;44m\x1b""8X");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, cell(t, 0, 0).bg);
    tsm_free(t);
}

void test_decrc_without_decsc_on_alt_screen(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[?1049h\x1b[3;5H\x1b[31m\x1b""8X");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    tsm_free(t);
}

void test_ris_forgets_saved_cursor(void)
{
    tsm_t *t = tsm_new(20, 6, 0);
    feed(t, "\x1b[4;7H\x1b[31m\x1b""7\x1b""c\x1b""8Z");
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);

    feed(t, "\x1b[4;7H\x1b[31m\x1b""7");
    tsm_reset(t);
    feed(t, "\x1b""8Z");
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    tsm_free(t);
}

/* terminfo is2/rs2 for xterm-256color: what `tput init` sends. */
#define XTERM_IS2 "\x1b[!p\x1b[?3;4l\x1b[4l\x1b>"

void test_decstr_resets_modes(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    /* IRM, DECOM, no auto-wrap, hidden cursor, application cursor keys */
    feed(t, "\x1b[4h\x1b[?6;1h\x1b[?7;25l");
    feed(t, XTERM_IS2);
    TEST_ASSERT_TRUE(cursor_visible(t));
    TEST_ASSERT_FALSE(tsm_app_cursor_keys(t));

    feed(t, "\x1b[1;1Habc\x1b[1;1HX");             /* replace, not insert */
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('b', cp_at(t, 1, 0));

    feed(t, "\x1b[1;9H123");                        /* auto-wrap is back */
    TEST_ASSERT_EQUAL_HEX16('3', cp_at(t, 0, 1));
    tsm_free(t);
}

void test_decstr_resets_scroll_region_and_origin(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    feed(t, "\x1b[2;3r\x1b[?6h");
    feed(t, "\x1b[!p");
    feed(t, "\x1b[1;1H");
    TEST_ASSERT_EQUAL_INT(0, cursor_row(t));        /* DECOM is off */
    feed(t, "\x1b[5;1HA\nB");                       /* LF on the last row */
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 0, 3));   /* whole screen scrolled */
    TEST_ASSERT_EQUAL_HEX16('B', cp_at(t, 1, 4));
    tsm_free(t);
}

void test_decstr_resets_rendition_and_charset(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    feed(t, "\x1b[1;4;31;44m\x1b(0\x1b)0\x0e");
    feed(t, "\x1b[!pq");
    tsm_cell_t c = cell(t, 0, 0);
    TEST_ASSERT_EQUAL_HEX16('q', c.cp);             /* not a line-drawing glyph */
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, c.fg);
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_BG, c.bg);
    TEST_ASSERT_EQUAL_HEX8(0, c.attrs);
    tsm_free(t);
}

void test_decstr_forgets_saved_cursor(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    feed(t, "\x1b[3;4H\x1b[31m\x1b""7\x1b[!p\x1b""8X");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    tsm_free(t);
}

/* A soft reset is not RIS: the page, the cursor, the alt screen and the
 * history all stay. */
void test_decstr_keeps_screen_cursor_and_history(void)
{
    tsm_t *t = sb_term(100, 6);
    int history = tsm_sb_len(t);
    clear_response();
    tsm_set_response_cb(t, capture_response, NULL);
    feed(t, "\x1b[2;3HK");
    feed(t, "\x1b[!p");
    TEST_ASSERT_EQUAL_HEX16('K', cp_at(t, 2, 1));
    TEST_ASSERT_EQUAL_INT(3, cursor_col(t));
    TEST_ASSERT_EQUAL_INT(1, cursor_row(t));
    TEST_ASSERT_EQUAL_INT(history, tsm_sb_len(t));
    TEST_ASSERT_EQUAL_size_t(0, s_resp_len);

    feed(t, "\x1b[?1049h\x1b[2;3HA\x1b[!p");
    TEST_ASSERT_EQUAL_HEX16('A', cp_at(t, 2, 1));   /* still the alt page */
    feed(t, "\x1b[?1049l");
    TEST_ASSERT_EQUAL_HEX16('K', cp_at(t, 2, 1));
    TEST_ASSERT_EQUAL_INT(3, cursor_col(t));        /* the ?1049 cursor too */
    TEST_ASSERT_EQUAL_INT(1, cursor_row(t));
    tsm_free(t);
}

/* Only CSI ! p is DECSTR. The lookalikes change nothing. */
void test_decstr_lookalikes_are_ignored(void)
{
    tsm_t *t = tsm_new(10, 5, 0);
    feed(t, "\x1b[?25l\x1b[31m");
    feed(t, "\x1b[p\x1b[?!p\x1b[>!p\x1b[\"p\x1b[!q\x1b[!\"pX");
    TEST_ASSERT_FALSE(cursor_visible(t));
    TEST_ASSERT_EQUAL_HEX16(color_ansi(1), cell(t, 0, 0).fg);
    tsm_free(t);
}

void test_alt_entry_keeps_active_charset_and_ris_clears_alt_slot(void)
{
    tsm_t *t = tsm_new(10, 4, 0);
    feed(t, "\x1b)0\x0e\x1b[?1049hq");
    TEST_ASSERT_EQUAL_HEX16(0x2500, cp_at(t, 0, 0));
    feed(t, "\x1b[3;4H\x1b[31m\x1b" "7\x1b" "c");
    feed(t, "\x1b[?1049h\x1b" "8q");
    TEST_ASSERT_EQUAL_HEX16('q', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(COLOR_DEFAULT_FG, cell(t, 0, 0).fg);
    tsm_free(t);
}

void test_decstr_preserves_pending_wrap_and_lnm(void)
{
    tsm_t *t = tsm_new(4, 3, 0);
    feed(t, "\x1b[20habcd\x1b[!pX");
    TEST_ASSERT_EQUAL_HEX16('X', cp_at(t, 0, 1));
    feed(t, "\nY");
    TEST_ASSERT_EQUAL_HEX16('Y', cp_at(t, 0, 2));
    tsm_free(t);
}

static int s_bell_hits;
static void count_bell(void *user) { (*(int *)user)++; }

void test_bell_cb_fires_for_data_stream_bel(void)
{
    tsm_t *t = tsm_new(20, 3, 0);
    s_bell_hits = 0;
    tsm_set_bell_cb(t, count_bell, &s_bell_hits);
    feed(t, "a\ab");
    TEST_ASSERT_EQUAL_INT(1, s_bell_hits);
    tsm_free(t);
}

void test_bell_cb_ignores_osc_terminator(void)
{
    tsm_t *t = tsm_new(20, 3, 0);
    s_bell_hits = 0;
    tsm_set_bell_cb(t, count_bell, &s_bell_hits);
    feed(t, "\x1b]2;title\x07");          /* BEL terminates the OSC */
    TEST_ASSERT_EQUAL_INT(0, s_bell_hits);
    tsm_free(t);
}

void test_bell_cb_ignores_utf8_title_terminator(void)
{
    /* The reported case: OSC 2 "<U+2713> model - path" rewritten per frame. */
    tsm_t *t = tsm_new(40, 3, 0);
    s_bell_hits = 0;
    tsm_set_bell_cb(t, count_bell, &s_bell_hits);
    feed(t, "\x1b]2;\xe2\x9c\x93 model\x07");
    TEST_ASSERT_EQUAL_INT(0, s_bell_hits);
    tsm_free(t);
}

void test_osc_utf8_title_does_not_reach_grid(void)
{
    tsm_t *t = tsm_new(40, 3, 0);
    feed(t, "\x1b]2;\xe2\x9c\x93 model\x07");
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 10, 0));
    tsm_free(t);
}

/* Host messages (OSC 0/2 title, OSC 9 and OSC 777 notifications) */

typedef struct {
    int  count;
    int  kind;
    char title[300];
    char body[300];
} msg_log_t;

static void log_msg(const tsm_msg_t *m, void *user)
{
    msg_log_t *l = user;
    l->count++;
    l->kind = (int)m->kind;
    memcpy(l->title, m->title, m->title_len);
    l->title[m->title_len] = '\0';
    memcpy(l->body, m->body, m->body_len);
    l->body[m->body_len] = '\0';
}

/* Feed @p s to a fresh terminal and return what the callback saw. */
static msg_log_t msg_of(const char *s)
{
    msg_log_t l = { 0 };
    l.kind = -1;
    tsm_t *t = tsm_new(40, 3, 0);
    tsm_set_msg_cb(t, log_msg, &l);
    feed(t, s);
    tsm_free(t);
    return l;
}

void test_msg_title_from_osc_0_and_2(void)
{
    msg_log_t l = msg_of("\x1b]0;user@box: ~\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_TITLE, l.kind);
    TEST_ASSERT_EQUAL_STRING("user@box: ~", l.title);
    TEST_ASSERT_EQUAL_STRING("", l.body);

    l = msg_of("\x1b]2;vim notes.md\x1b\\");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("vim notes.md", l.title);
}

void test_msg_title_keeps_utf8(void)
{
    msg_log_t l = msg_of("\x1b]2;\xe2\x9c\x93 model - caf\xc3\xa9\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("\xe2\x9c\x93 model - caf\xc3\xa9", l.title);
}

void test_msg_empty_title_clears(void)
{
    msg_log_t l = msg_of("\x1b]2;\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_TITLE, l.kind);
    TEST_ASSERT_EQUAL_STRING("", l.title);
}

void test_msg_ignores_other_osc(void)
{
    static const char *const quiet[] = {
        "\x1b]1;icon name\x07",          /* OSC 1 is not the title      */
        "\x1b]2\x07",                    /* no ';' after the number     */
        "\x1b]foo;bar\x07",              /* not a number: no title      */
        "\x1b];bar\x07",
        "\x1b]52;c;aGVsbG8=\x07",        /* clipboard                   */
        "\x1b]7;file://box/home\x07",    /* working directory           */
        "\x1b]133;B\x07",                /* command start, not a prompt */
        "\x1b]20;x\x07", "\x1b]99999999999;x\x07",
    };
    for (size_t i = 0; i < sizeof(quiet) / sizeof(quiet[0]); i++) {
        msg_log_t l = msg_of(quiet[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, l.count, quiet[i] + 1);
    }
}

void test_msg_osc9_notification(void)
{
    msg_log_t l = msg_of("\x1b]9;build finished\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_NOTIFY, l.kind);
    TEST_ASSERT_EQUAL_STRING("", l.title);
    TEST_ASSERT_EQUAL_STRING("build finished", l.body);

    /* A leading number is text unless ';' or the end follows it. */
    l = msg_of("\x1b]9;5 files changed\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("5 files changed", l.body);

    /* 13 and up are not ConEmu sub-commands. */
    l = msg_of("\x1b]9;13;x\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("13;x", l.body);
}

void test_msg_osc9_conemu_subcommands_are_not_notifications(void)
{
    static const char *const quiet[] = {
        "\x1b]9;4;1;50\x07",             /* progress, the common one    */
        "\x1b]9;4;0\x07", "\x1b]9;4;3\x1b\\",
        "\x1b]9;9;/home/user\x07",       /* working directory           */
        "\x1b]9;1;500\x07", "\x1b]9;2;message box\x07",
        "\x1b]9;12\x07",                 /* prompt start: no ';' after  */
        "\x1b]9;12;\x07",
        "\x1b]9;\x07",                   /* empty                       */
    };
    for (size_t i = 0; i < sizeof(quiet) / sizeof(quiet[0]); i++) {
        msg_log_t l = msg_of(quiet[i]);
        TEST_ASSERT_TRUE_MESSAGE(l.count == 0 || l.kind == TSM_MSG_PROGRESS,
                                 quiet[i] + 1);
    }
}

void test_msg_osc777_notification(void)
{
    msg_log_t l = msg_of("\x1b]777;notify;Build;done; 3 warnings\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_NOTIFY, l.kind);
    TEST_ASSERT_EQUAL_STRING("Build", l.title);
    TEST_ASSERT_EQUAL_STRING("done; 3 warnings", l.body);   /* body keeps ';' */

    l = msg_of("\x1b]777;notify;Only a title\x1b\\");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("Only a title", l.title);
    TEST_ASSERT_EQUAL_STRING("", l.body);

    l = msg_of("\x1b]777;notify;;only a body\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("", l.title);
    TEST_ASSERT_EQUAL_STRING("only a body", l.body);
}

void test_msg_osc777_other_forms_are_quiet(void)
{
    static const char *const quiet[] = {
        "\x1b]777;notify\x07", "\x1b]777;notify;\x07", "\x1b]777;notify;;\x07",
        "\x1b]777;precmd\x07", "\x1b]777;preexec\x07",
        "\x1b]777;notifyX;a;b\x07", "\x1b]777;\x07",
    };
    for (size_t i = 0; i < sizeof(quiet) / sizeof(quiet[0]); i++) {
        msg_log_t l = msg_of(quiet[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, l.count, quiet[i] + 1);
    }
}

void test_msg_survives_every_feed_split(void)
{
    static const char s[] = "\x1b]777;notify;caf\xc3\xa9;\xe2\x9c\x93 done\x1b\\Z";
    const size_t len = sizeof(s) - 1;
    for (size_t split = 0; split <= len; split++) {
        msg_log_t l = { 0 };
        tsm_t *t = tsm_new(40, 3, 0);
        tsm_set_msg_cb(t, log_msg, &l);
        tsm_feed(t, (const uint8_t *)s, split);
        tsm_feed(t, (const uint8_t *)s + split, len - split);
        TEST_ASSERT_EQUAL_INT(1, l.count);
        TEST_ASSERT_EQUAL_STRING("caf\xc3\xa9", l.title);
        TEST_ASSERT_EQUAL_STRING("\xe2\x9c\x93 done", l.body);
        TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));   /* grid untouched */
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 1, 0));
        tsm_free(t);
    }
}

void test_msg_is_silent_and_optional(void)
{
    /* No callback registered: nothing happens. With one: no bell rings. */
    tsm_t *t = tsm_new(20, 3, 0);
    feed(t, "\x1b]9;hello\x07\x1b]2;t\x07");
    int hits = 0;
    msg_log_t l = { 0 };
    tsm_set_bell_cb(t, count_bell, &hits);
    tsm_set_msg_cb(t, log_msg, &l);
    feed(t, "\x1b]9;hello\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(0, hits);
    tsm_set_msg_cb(t, NULL, NULL);
    feed(t, "\x1b]9;again\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    tsm_free(t);
}

void test_msg_overlong_notification_is_cut_not_dropped(void)
{
    char s[600];
    int n = snprintf(s, sizeof s, "\x1b]777;notify;T;");
    memset(s + n, 'b', 400);
    strcpy(s + n + 400, "\x07");
    msg_log_t l = msg_of(s);
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_STRING("T", l.title);
    TEST_ASSERT_TRUE(strlen(l.body) > 200 && strlen(l.body) < 300);
}

void test_utf8_strings_preserve_grid_at_every_feed_split(void)
{
    const char *prefixes[] = {
        "\x1b]2;", "\x1bP", "\x1bP1;", "\x1bP ", "\x1bPq",
        "\x1bP:", "\x1bX", "\x1b^", "\x1b_"
    };
    const char *payloads[] = {
        "\xc2\x9c", "\xe2\x9c\x93", "\xe2\x80\x9c", "\xf0\x9f\x9c\x80"
    };
    const char *ends[] = { "\x1b\\", "\x9c", "\a" };
    char stream[80];
    for (size_t p = 0; p < sizeof(prefixes) / sizeof(prefixes[0]); p++) {
        for (size_t u = 0; u < sizeof(payloads) / sizeof(payloads[0]); u++) {
            /* BEL terminates OSC only. */
            for (size_t e = 0; e < (p == 0 ? 3u : 2u); e++) {
                snprintf(stream, sizeof(stream), "%s%s hidden%sZ\a",
                         prefixes[p], payloads[u], ends[e]);
                size_t len = strlen(stream);
                for (size_t split = 0; split <= len; split++) {
                    tsm_t *t = tsm_new(100, 30, 0);
                    TEST_ASSERT_NOT_NULL(t);
                    feed(t, "\x1b[30;1H> ");
                    int hits = 0;
                    tsm_set_bell_cb(t, count_bell, &hits);
                    tsm_feed(t, (const uint8_t *)stream, split);
                    tsm_feed(t, (const uint8_t *)stream + split, len - split);
                    TEST_ASSERT_EQUAL_INT(1, hits);
                    TEST_ASSERT_EQUAL_HEX16('>', cp_at(t, 0, 29));
                    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 2, 29));
                    for (int x = 3; x < 100; x++)
                        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, x, 29));
                    int x, y; bool visible;
                    tsm_cursor(t, &x, &y, &visible);
                    TEST_ASSERT_EQUAL_INT(3, x);
                    TEST_ASSERT_EQUAL_INT(29, y);
                    tsm_free(t);
                }
            }
        }
    }
}

void test_incomplete_utf8_strings_recover_on_controls(void)
{
    const char *streams[] = {
        "\x1b]2;\xe2\aZ", "\x1b]2;\xe2\x9c\x1b\\Z",
        "\x1b]2;\xe2\x18Z", "\x1bPq\xf0\x9c\x1aZ",
        "\x1b_\xe2\x1b\\Z", "\x1b]2;\xe2 title\aZ"
    };
    for (size_t i = 0; i < sizeof(streams) / sizeof(streams[0]); i++) {
        tsm_t *t = tsm_new(20, 3, 0);
        int hits = 0;
        tsm_set_bell_cb(t, count_bell, &hits);
        for (size_t j = 0; j < strlen(streams[i]); j++)
            tsm_feed(t, (const uint8_t *)streams[i] + j, 1);
        TEST_ASSERT_EQUAL_INT(0, hits);
        TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 1, 0));
        tsm_free(t);
    }
}

void test_bell_callback_registration_and_reset(void)
{
    tsm_t *t = tsm_new(20, 3, 0);
    feed(t, "\a");
    int first = 0, second = 0;
    tsm_set_bell_cb(t, count_bell, &first);
    feed(t, "\a\a");
    TEST_ASSERT_EQUAL_INT(2, first);
    tsm_set_bell_cb(t, count_bell, &second);
    feed(t, "\x1b" "c\a\x1b[!p\a");
    TEST_ASSERT_EQUAL_INT(2, first);
    TEST_ASSERT_EQUAL_INT(2, second);
    tsm_set_bell_cb(t, NULL, NULL);
    feed(t, "\a");
    TEST_ASSERT_EQUAL_INT(2, second);
    tsm_free(t);
}

void test_bel_inside_ignored_strings_does_not_ring_or_terminate(void)
{
    const char *prefixes[] = { "\x1bPq", "\x1bP:", "\x1bX", "\x1b^", "\x1b_" };
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        tsm_t *t = tsm_new(20, 3, 0);
        int hits = 0;
        tsm_set_bell_cb(t, count_bell, &hits);
        feed(t, prefixes[i]);
        feed(t, "\a hidden\x1b\\Z\a");
        TEST_ASSERT_EQUAL_INT(1, hits);
        TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 1, 0));
        tsm_free(t);
    }
}

void test_utf8_inside_csi_keeps_grid_clean(void)
{
    /* U+2713 inside SGR 31: no U+FFFD, no leaked 'm', the colour applies. */
    tsm_t *t = tsm_new(20, 3, 0);
    feed(t, "\x1b[31\xe2\x9c\x93mZ");
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 1, 0));
    TEST_ASSERT_NOT_EQUAL(cell(t, 1, 0).fg, cell(t, 0, 0).fg);
    tsm_free(t);
}

void test_overlong_utf8_never_writes_control_codepoints(void)
{
    tsm_t *t = tsm_new(20, 3, 0);
    feed(t, "\xe0\x80\x9b\xf0\x80\x80\x87Z");
    TEST_ASSERT_EQUAL_HEX16(0xFFFD, cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16(0xFFFD, cp_at(t, 1, 0));
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 2, 0));
    tsm_free(t);
}

void test_c0_inside_csi_executes_and_rings(void)
{
    /* LF and BEL inside a CSI execute; the SGR still completes. */
    tsm_t *t = tsm_new(20, 3, 0);
    int hits = 0;
    tsm_set_bell_cb(t, count_bell, &hits);
    feed(t, "\x1b[3\n\a1mZ");
    TEST_ASSERT_EQUAL_INT(1, hits);
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_HEX16('Z', cp_at(t, 0, 1));
    TEST_ASSERT_NOT_EQUAL(cell(t, 1, 1).fg, cell(t, 0, 1).fg);
    tsm_free(t);
}

static char  *s_big_dst;
static size_t s_big_len;
static void capture_big(const char *data, size_t len, void *user)
{
    s_big_dst = user;
    if (len < 200) { memcpy(s_big_dst, data, len); s_big_len = len; }
}

/* Program status (OSC 7501, OSC 9;4, OSC 133;A, RIS) */

typedef struct {
    int    count;
    int    kind;
    size_t body_len;
    char   body[4200];
} status_log_t;

static void log_status(const tsm_msg_t *m, void *user)
{
    status_log_t *l = user;
    l->count++;
    l->kind = (int)m->kind;
    l->body_len = m->body_len;
    memcpy(l->body, m->body, m->body_len);
    l->body[m->body_len] = '\0';
}

static size_t status_string(char *out, int value_len)
{
    size_t k = (size_t)sprintf(out, "\x1b]7501;state=done:msg=");
    memset(out + k, 'Q', (size_t)value_len);
    k += (size_t)value_len;
    memcpy(out + k, "\x1b\\", 2);
    return k + 2;
}

void test_status_short_report(void)
{
    static status_log_t l;
    memset(&l, 0, sizeof l);
    tsm_t *t = tsm_new(40, 3, 0);
    tsm_set_msg_cb(t, log_status, &l);
    feed(t, "\x1b]7501;state=working:progress=40\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_STATUS, l.kind);
    TEST_ASSERT_EQUAL_STRING("state=working:progress=40", l.body);
    tsm_free(t);
}

void test_status_long_report_arrives_whole_at_every_split(void)
{
    static char s[4200];
    static status_log_t l;
    const size_t n = status_string(s, 3000);
    for (size_t split = 0; split <= n; split += (split < 16 ? 1 : 211)) {
        memset(&l, 0, sizeof l);
        tsm_t *t = tsm_new(40, 3, 0);
        tsm_set_msg_cb(t, log_status, &l);
        tsm_feed(t, (const uint8_t *)s, split);
        tsm_feed(t, (const uint8_t *)s + split, n - split);
        TEST_ASSERT_EQUAL_INT(1, l.count);
        TEST_ASSERT_EQUAL_size_t(n - 2 - 7, l.body_len);
        TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, 0, 0));
        tsm_free(t);
    }
}

void test_status_report_over_the_limit_is_dropped(void)
{
    static char s[4300];
    static status_log_t l;
    memset(&l, 0, sizeof l);
    tsm_t *t = tsm_new(40, 3, 0);
    tsm_set_msg_cb(t, log_status, &l);
    tsm_feed(t, (const uint8_t *)s, status_string(s, 4100));
    TEST_ASSERT_EQUAL_INT(0, l.count);
    tsm_free(t);
}

void test_status_long_buffer_survives_tsm_reset(void)
{
    static char s[4200];
    static status_log_t l;
    memset(&l, 0, sizeof l);
    tsm_t *t = tsm_new(40, 3, 0);
    tsm_set_msg_cb(t, log_status, &l);
    tsm_reset(t);
    tsm_feed(t, (const uint8_t *)s, status_string(s, 1000));
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_STATUS, l.kind);
    TEST_ASSERT_EQUAL_size_t(1000 + 15, l.body_len);
    tsm_free(t);
}

void test_status_query_gets_the_fixed_reply(void)
{
    static const char want[] =
        "\x1b]7501;?:states=idle,working,done,blocked,error"
        ":kinds=permission,question,auth\x1b\\";
    static char big[200];
    static status_log_t l;
    size_t got_len = 0;
    memset(&l, 0, sizeof l);
    tsm_t *t = tsm_new(40, 3, 0);
    tsm_set_msg_cb(t, log_status, &l);
    tsm_set_response_cb(t, capture_big, big);
    s_big_len = 0;
    feed(t, "\x1b]7501;?\x1b\\");
    got_len = s_big_len;
    TEST_ASSERT_EQUAL_size_t(sizeof want - 1, got_len);
    TEST_ASSERT_EQUAL_MEMORY(want, big, sizeof want - 1);
    s_big_len = 0;
    feed(t, "\x1b]7501; ? \x07");
    TEST_ASSERT_EQUAL_size_t(sizeof want - 1, s_big_len);
    TEST_ASSERT_EQUAL_INT(0, l.count);
    /* Not a query: "??" is a report the store refuses. */
    s_big_len = 0;
    feed(t, "\x1b]7501;??\x07");
    TEST_ASSERT_EQUAL_size_t(0, s_big_len);
    TEST_ASSERT_EQUAL_INT(1, l.count);
    /* Nobody listening for status: no reply. */
    tsm_set_msg_cb(t, NULL, NULL);
    feed(t, "\x1b]7501;?\x07");
    TEST_ASSERT_EQUAL_size_t(0, s_big_len);
    tsm_free(t);
}

void test_status_progress_and_prompt_kinds(void)
{
    msg_log_t l = msg_of("\x1b]9;4;1;50\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_PROGRESS, l.kind);
    TEST_ASSERT_EQUAL_STRING("4;1;50", l.body);

    l = msg_of("\x1b]133;A\x07");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_PROMPT, l.kind);
    l = msg_of("\x1b]133;A;cl=m;aid=7\x1b\\");
    TEST_ASSERT_EQUAL_INT(TSM_MSG_PROMPT, l.kind);

    const char *quiet[] = { "\x1b]9;4\x07", "\x1b]9;5;1\x07", "\x1b]133;B\x07",
                            "\x1b]133;AB\x07", "\x1b]133;\x07" };
    for (size_t i = 0; i < sizeof quiet / sizeof *quiet; i++)
        TEST_ASSERT_EQUAL_INT(0, msg_of(quiet[i]).count);
}

void test_status_ris_reports_reset_but_tsm_reset_does_not(void)
{
    msg_log_t l = msg_of("\x1b" "c");
    TEST_ASSERT_EQUAL_INT(1, l.count);
    TEST_ASSERT_EQUAL_INT(TSM_MSG_RESET, l.kind);

    msg_log_t m = { 0 };
    tsm_t *t = tsm_new(40, 3, 0);
    tsm_set_msg_cb(t, log_msg, &m);
    tsm_reset(t);
    TEST_ASSERT_EQUAL_INT(0, m.count);
    tsm_free(t);
}


/* ── Wide characters (docs/wide-chars.md, stage 1) ───────────────────────── */

#define ZHONG "\xe4\xb8\xad"        /* U+4E2D, width 2 */
#define WEN   "\xe6\x96\x87"        /* U+6587, width 2 */
#define GRIN  "\xf0\x9f\x98\x80"    /* U+1F600, width 2, above the BMP */
#define ACUTE "\xcc\x81"            /* U+0301, width 0 */

#define WB (CELL_ATTR2_WIDE | CELL_ATTR2_WIDE_RIGHT)

/* Every WIDE cell has a WIDE_RIGHT right of it and nothing else does. */
static void assert_pairs(tsm_t *t)
{
    for (int r = 0; r < tsm_rows(t); r++) {
        const tsm_cell_t *row = tsm_row(t, r);
        for (int c = 0; c < tsm_cols(t); c++) {
            bool left  = (row[c].attrs2 & CELL_ATTR2_WIDE) != 0;
            bool right = (row[c].attrs2 & CELL_ATTR2_WIDE_RIGHT) != 0;
            TEST_ASSERT_FALSE(left && right);
            if (left) {
                TEST_ASSERT_TRUE_MESSAGE(c + 1 < tsm_cols(t), "pair at margin");
                TEST_ASSERT_TRUE(row[c + 1].attrs2 & CELL_ATTR2_WIDE_RIGHT);
            }
            if (right) {
                TEST_ASSERT_TRUE(c > 0);
                TEST_ASSERT_TRUE(row[c - 1].attrs2 & CELL_ATTR2_WIDE);
            }
        }
    }
}

static void assert_plain(tsm_t *t, int col, int row, uint16_t cp)
{
    TEST_ASSERT_EQUAL_HEX16(cp, cp_at(t, col, row));
    TEST_ASSERT_EQUAL_HEX8(0, cell(t, col, row).attrs2 & WB);
}

static void assert_wide(tsm_t *t, int col, int row, uint16_t cp)
{
    TEST_ASSERT_EQUAL_HEX16(cp, cp_at(t, col, row));
    TEST_ASSERT_EQUAL_HEX8(CELL_ATTR2_WIDE, cell(t, col, row).attrs2 & WB);
    TEST_ASSERT_EQUAL_HEX16(' ', cp_at(t, col + 1, row));
    TEST_ASSERT_EQUAL_HEX8(CELL_ATTR2_WIDE_RIGHT, cell(t, col + 1, row).attrs2 & WB);
}

static void assert_cursor(tsm_t *t, int col, int row)
{
    int c, r; bool v;
    tsm_cursor(t, &c, &r, &v);
    TEST_ASSERT_EQUAL_INT(col, c);
    TEST_ASSERT_EQUAL_INT(row, r);
}

void test_wcwidth_table(void)
{
    static const struct { uint32_t cp; int w; const char *name; } cases[] = {
        {0x0041,   1, "Latin A"},
        {0x00AD,   1, "soft hyphen"},
        {0x0301,   0, "combining acute"},
        {0x0410,   1, "Cyrillic A"},
        {0x0600,   1, "prepended mark"},
        {0x1160,   0, "Hangul medial"},
        {0x200B,   0, "zero width space"},
        {0x200D,   0, "ZWJ"},
        {0x2500,   1, "box drawing"},
        {0x2800,   1, "braille"},
        {0x231A,   2, "watch, emoji"},
        {0x3000,   2, "ideographic space"},
        {0x3248,   2, "glibc's extra"},
        {0x4E2D,   2, "CJK ideograph"},
        {0xAC00,   2, "Hangul syllable"},
        {0xE000,   1, "Private Use"},
        {0xFE0F,   0, "VS16"},
        {0xFF21,   2, "fullwidth A"},
        {0xFFFD,   1, "replacement character"},
        {0x1F600,  2, "emoji above the BMP"},
        {0x20000,  2, "CJK Ext B"},
        {0xE0100,  0, "VS17"},
        {0x10FFFF, 1, "last code point"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        TEST_ASSERT_EQUAL_INT_MESSAGE(cases[i].w, tsm_wcwidth(cases[i].cp), cases[i].name);
}

/* The decoder against the generator: every code point, one checksum. */
void test_wcwidth_matches_generator_everywhere(void)
{
    uint32_t h = 0x811C9DC5u;
    for (uint32_t cp = 0; cp <= 0x10FFFFu; cp++)
        h = (h ^ (uint32_t)tsm_wcwidth(cp)) * 0x01000193u;
    TEST_ASSERT_EQUAL_HEX32(TSM_WCWIDTH_CHECK, h);
}

void test_wide_takes_two_cells(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "a" ZHONG "b");
    assert_plain(t, 0, 0, 'a');
    assert_wide(t, 1, 0, 0x4E2D);
    assert_plain(t, 3, 0, 'b');
    assert_cursor(t, 4, 0);
    assert_pairs(t);
    tsm_free(t);
}

void test_wide_carries_sgr_on_both_halves(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[4;41m" ZHONG);
    TEST_ASSERT_EQUAL_HEX16(cell(t, 0, 0).bg, cell(t, 1, 0).bg);
    TEST_ASSERT_TRUE(cell(t, 1, 0).attrs & CELL_ATTR_UNDERLINE);
    tsm_free(t);
}

void test_wide_above_bmp_stores_fffd(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, GRIN "x");
    assert_wide(t, 0, 0, 0xFFFD);
    assert_plain(t, 2, 0, 'x');
    assert_cursor(t, 3, 0);
    tsm_free(t);
}

void test_zero_width_is_dropped(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "e" ACUTE "x\xe2\x80\x8d" "y");      /* ZWJ between x and y */
    assert_plain(t, 0, 0, 'e');
    assert_plain(t, 1, 0, 'x');
    assert_plain(t, 2, 0, 'y');
    assert_cursor(t, 3, 0);
    tsm_free(t);
}

void test_noncharacters_never_reach_the_grid(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\xef\xb7\x90" "\xef\xb7\xaf");      /* U+FDD0, U+FDEF */
    assert_plain(t, 0, 0, 0xFFFD);
    assert_plain(t, 1, 0, 0xFFFD);
    tsm_free(t);
}

void test_wide_at_last_column_wraps_first(void)
{
    tsm_t *t = tsm_new(5, 3, 0);
    feed(t, "abcd" ZHONG);
    assert_plain(t, 3, 0, 'd');
    assert_plain(t, 4, 0, ' ');
    assert_wide(t, 0, 1, 0x4E2D);
    assert_cursor(t, 2, 1);
    assert_pairs(t);
    tsm_free(t);
}

void test_wide_filling_the_row_leaves_wrap_pending(void)
{
    tsm_t *t = tsm_new(4, 3, 0);
    feed(t, "ab" ZHONG);
    assert_wide(t, 2, 0, 0x4E2D);
    assert_cursor(t, 3, 0);
    feed(t, "x");
    assert_wide(t, 2, 0, 0x4E2D);
    assert_plain(t, 0, 1, 'x');
    tsm_free(t);
}

void test_wide_without_autowrap_is_dropped(void)
{
    /* xterm drops a wide character that does not fit; the cursor stays. */
    tsm_t *t = tsm_new(5, 3, 0);
    feed(t, "\x1b[?7l" "abcd" ZHONG);
    assert_plain(t, 3, 0, 'd');
    assert_plain(t, 4, 0, ' ');
    assert_cursor(t, 4, 0);
    feed(t, "x");
    assert_plain(t, 4, 0, 'x');
    feed(t, "\x1b[4G" WEN);                      /* fits at 3..4 */
    assert_wide(t, 3, 0, 0x6587);
    assert_cursor(t, 4, 0);
    assert_pairs(t);
    tsm_free(t);
}

void test_wide_in_one_column_terminal_is_dropped(void)
{
    tsm_t *t = tsm_new(1, 3, 0);
    feed(t, ZHONG ZHONG "x");
    assert_plain(t, 0, 0, 'x');
    assert_plain(t, 0, 1, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_dropped_half_takes_current_colours(void)
{
    /* As an erase leaves it (xterm), not the pair's old colours. */
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, "\x1b[42m" ZHONG "\x1b[44m\r" "x");
    TEST_ASSERT_EQUAL_HEX16(cell(t, 0, 0).bg, cell(t, 1, 0).bg);
    assert_plain(t, 1, 0, ' ');
    tsm_free(t);
}

void test_overwrite_left_half_drops_right(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG "\r" "x");
    assert_plain(t, 0, 0, 'x');
    assert_plain(t, 1, 0, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_overwrite_right_half_drops_left(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG "\x1b[2G" "x");
    assert_plain(t, 0, 0, ' ');
    assert_plain(t, 1, 0, 'x');
    assert_pairs(t);
    tsm_free(t);
}

void test_wide_over_two_pairs_drops_both_outer_halves(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG WEN "\x1b[2G" GRIN);           /* lands on 1..2 */
    assert_plain(t, 0, 0, ' ');
    assert_wide(t, 1, 0, 0xFFFD);
    assert_plain(t, 3, 0, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_erase_line_from_right_half(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG WEN "\x1b[2G\x1b[K");
    for (int c = 0; c < 10; c++) assert_plain(t, c, 0, ' ');
    tsm_free(t);
}

void test_erase_line_to_left_half(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG WEN "x" "\x1b[3G\x1b[1K");     /* to the left half of WEN */
    for (int c = 0; c < 4; c++) assert_plain(t, c, 0, ' ');
    assert_plain(t, 4, 0, 'x');
    assert_pairs(t);
    tsm_free(t);
}

void test_ech_on_right_half(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG "x" "\x1b[2G\x1b[X");
    assert_plain(t, 0, 0, ' ');
    assert_plain(t, 1, 0, ' ');
    assert_plain(t, 2, 0, 'x');
    assert_pairs(t);
    tsm_free(t);
}

void test_ich_inside_pair_drops_it(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG "x" "\x1b[2G\x1b[@");
    assert_plain(t, 0, 0, ' ');
    assert_plain(t, 1, 0, ' ');
    assert_plain(t, 2, 0, ' ');
    assert_plain(t, 3, 0, 'x');
    assert_pairs(t);
    tsm_free(t);
}

void test_ich_pushes_pair_off_the_margin(void)
{
    tsm_t *t = tsm_new(4, 3, 0);
    feed(t, "ab" ZHONG "\x1b[1G\x1b[@");
    assert_plain(t, 1, 0, 'a');
    assert_plain(t, 2, 0, 'b');
    assert_plain(t, 3, 0, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_ich_moves_whole_pair(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG "\x1b[1G\x1b[2@");
    assert_wide(t, 2, 0, 0x4E2D);
    assert_pairs(t);
    tsm_free(t);
}

void test_dch_on_left_half_drops_right(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG "x" "\x1b[1G\x1b[P");
    assert_plain(t, 0, 0, ' ');
    assert_plain(t, 1, 0, 'x');
    assert_pairs(t);
    tsm_free(t);
}

void test_dch_keeps_pair_that_ended_at_the_margin(void)
{
    /* From fuzz_termstate. The tail kept a stale right half, and erasing
     * it blanked the pair that DCH had just moved in. */
    tsm_t *t = tsm_new(7, 3, 0);
    feed(t, "\x1b[6G" ZHONG "\x1b[1G\x1b[P");
    assert_wide(t, 4, 0, 0x4E2D);
    assert_plain(t, 6, 0, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_dch_between_two_pairs_keeps_neither_half(void)
{
    tsm_t *t = tsm_new(10, 3, 0);
    feed(t, ZHONG WEN "\x1b[2G\x1b[2P");         /* cut both pairs */
    assert_plain(t, 0, 0, ' ');
    assert_plain(t, 1, 0, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_insert_mode_wide(void)
{
    tsm_t *t = tsm_new(5, 3, 0);
    feed(t, "abc" "\x1b[1G\x1b[4h" ZHONG);
    assert_wide(t, 0, 0, 0x4E2D);
    assert_plain(t, 2, 0, 'a');
    assert_plain(t, 3, 0, 'b');
    assert_plain(t, 4, 0, 'c');
    assert_cursor(t, 2, 0);
    feed(t, "\x1b[1G" "y");                      /* pushes the pair right */
    assert_plain(t, 0, 0, 'y');
    assert_wide(t, 1, 0, 0x4E2D);
    assert_plain(t, 3, 0, 'a');
    assert_plain(t, 4, 0, 'b');
    feed(t, "\x1b[1G" "z");                      /* pair half off the edge */
    assert_plain(t, 0, 0, 'z');
    assert_plain(t, 1, 0, 'y');
    assert_wide(t, 2, 0, 0x4E2D);
    assert_plain(t, 4, 0, 'a');
    feed(t, "\x1b[1G" "w");                      /* pair now at the edge */
    assert_wide(t, 3, 0, 0x4E2D);
    feed(t, "\x1b[1G" "v");                      /* and half off it */
    assert_plain(t, 3, 0, 'y');
    assert_plain(t, 4, 0, ' ');
    assert_pairs(t);
    tsm_free(t);
}

void test_rep_repeats_wide(void)
{
    tsm_t *t = tsm_new(5, 3, 0);
    feed(t, ZHONG "\x1b[2b");
    assert_wide(t, 0, 0, 0x4E2D);
    assert_wide(t, 2, 0, 0x4E2D);
    assert_plain(t, 4, 0, ' ');
    assert_wide(t, 0, 1, 0x4E2D);
    assert_cursor(t, 2, 1);
    assert_pairs(t);
    tsm_free(t);
}

void test_wide_survives_scroll_and_history(void)
{
    tsm_t *t = tsm_new(4, 2, 4);
    feed(t, ZHONG "\r\n\r\n");
    tsm_sb_scroll(t, 1);
    assert_wide(t, 0, 0, 0x4E2D);
    tsm_sb_reset(t);
    assert_pairs(t);
    tsm_free(t);
}

static void *snap_of(const tsm_t *t)
{
    void *s = malloc(tsm_snap_size(tsm_cols(t), tsm_rows(t)));
    TEST_ASSERT_NOT_NULL(s);
    tsm_save(t, s);
    return s;
}

static void assert_same_state(const tsm_t *a, const tsm_t *b)
{
    void *sa = snap_of(a), *sb = snap_of(b);
    TEST_ASSERT_EQUAL_MEMORY(sa, sb, tsm_snap_size(tsm_cols(a), tsm_rows(a)));
    free(sa);
    free(sb);
}

/* A loaded snapshot must carry on exactly like the terminal it came from.
 * The state covers pending wrap, a non-default SGR and a scroll region.
 * It also covers a hidden cursor, a rotated row ring and a wide character
 * at the margin. */
static void test_snap_load_continues_like_the_original(void)
{
    tsm_t *a = tsm_new(80, 24, 0), *b = tsm_new(80, 24, 50);
    for (int i = 0; i < 30; i++) feed(a, "line\r\n");
    feed(a, "\x1b[1;38;5;100;48;2;10;20;30m\x1b[?25l");
    feed(a, "\x1b[10;79H\xe4\xb8\xad");
    feed(a, "\x1b[3;20r\x1b[5;80HZ");
    void *s = snap_of(a);
    TEST_ASSERT_TRUE(tsm_load(b, s));
    free(s);
    assert_same_state(a, b);

    const char *more = "Q\x1b[K\x1b[20;1H\n\nscrolled\x1b[0m tail\x1b[?25h";
    feed(a, more);
    feed(b, more);
    assert_same_state(a, b);
    TEST_ASSERT_EQUAL_UINT16('Q', cp_at(b, 0, 3));   /* wrapped, then scrolled up 2 */
    tsm_free(a);
    tsm_free(b);
}

static void test_snap_size_mismatch_changes_nothing(void)
{
    tsm_t *small = tsm_new(40, 10, 0), *t = tsm_new(80, 24, 0);
    feed(t, "keep");
    void *s = snap_of(small), *before = snap_of(t);
    TEST_ASSERT_FALSE(tsm_load(t, s));
    void *after = snap_of(t);
    TEST_ASSERT_EQUAL_MEMORY(before, after, tsm_snap_size(80, 24));
    free(s); free(before); free(after);
    tsm_free(small);
    tsm_free(t);
}

static void test_snap_load_dirties_only_changed_rows(void)
{
    tsm_t *a = tsm_new(80, 24, 0), *b = tsm_new(80, 24, 0);
    feed(a, "same\r\nsame\r\nsame\r\nnew row");
    feed(b, "same\r\nsame\r\nsame\r\nold row");
    void *s = snap_of(a);
    tsm_clear_dirty(b);
    TEST_ASSERT_TRUE(tsm_load(b, s));
    free(s);
    const tsm_row_dirty_t *d = tsm_dirty(b);
    for (int r = 0; r < 24; r++) {
        if (r == 3) TEST_ASSERT_TRUE(d[r].l <= d[r].r);
        else        TEST_ASSERT_TRUE(d[r].l > d[r].r);
    }
    tsm_free(a);
    tsm_free(b);
}

static void test_snap_load_leaves_alt_screen(void)
{
    tsm_t *a = tsm_new(80, 24, 0), *b = tsm_new(80, 24, 0);
    feed(a, "primary");
    feed(b, "\x1b[?1049hin alt");
    TEST_ASSERT_TRUE(tsm_alt_screen(b));
    void *s = snap_of(a);
    TEST_ASSERT_TRUE(tsm_load(b, s));
    free(s);
    TEST_ASSERT_FALSE(tsm_alt_screen(b));
    assert_same_state(a, b);
    tsm_free(a);
    tsm_free(b);
}

static void test_snap_load_resets_parser(void)
{
    tsm_t *a = tsm_new(80, 24, 0), *b = tsm_new(80, 24, 0);
    feed(b, "\x1b[3");
    void *s = snap_of(a);
    TEST_ASSERT_TRUE(tsm_load(b, s));
    free(s);
    feed(b, "1mA");
    TEST_ASSERT_EQUAL_UINT16('1', cp_at(b, 0, 0));
    TEST_ASSERT_EQUAL_UINT16('m', cp_at(b, 1, 0));
    TEST_ASSERT_EQUAL_UINT16('A', cp_at(b, 2, 0));
    tsm_free(a);
    tsm_free(b);
}

/* Bytes a mosh-server diff can carry that the tmux replay cannot deliver
 * (docs/mosh.md, "tsm conformance"). */
static int s_replies;
static void count_reply(const char *data, size_t len, void *user)
{
    (void)data; (void)len; (void)user;
    s_replies++;
}

static void test_mosh_diff_constructs(void)
{
    tsm_t *t = tsm_new(80, 24, 0);
    tsm_set_response_cb(t, count_reply, NULL);
    s_replies = 0;
    int col, row;
    bool vis;

    /* a cell that starts with a combining mark: U+00A0 carries it */
    feed(t, "\x1b[0m\xc2\xa0\xcc\x81x");
    TEST_ASSERT_EQUAL_UINT16(0x00A0, cp_at(t, 0, 0));
    TEST_ASSERT_EQUAL_UINT16('x', cp_at(t, 1, 0));
    tsm_cursor(t, &col, &row, &vis);
    TEST_ASSERT_EQUAL_INT(2, col);

    /* OSC 52 and OSC 8 longer than the OSC buffer: swallowed whole */
    char buf[1200];
    int n = snprintf(buf, sizeof(buf), "\x1b[2;1H\x1b]52;c;");
    for (int i = 0; i < 600; i++) buf[n++] = 'Q';
    n += snprintf(buf + n, sizeof(buf) - (size_t)n, "\x07y");
    feed(t, buf);
    n = snprintf(buf, sizeof(buf), "\x1b]8;;http://example.invalid/");
    for (int i = 0; i < 400; i++) buf[n++] = 'p';
    n += snprintf(buf + n, sizeof(buf) - (size_t)n, "\x1b\\link\x1b]8;;\x1b\\z");
    feed(t, buf);
    TEST_ASSERT_EQUAL_UINT16('y', cp_at(t, 0, 1));
    TEST_ASSERT_EQUAL_UINT16('l', cp_at(t, 1, 1));
    TEST_ASSERT_EQUAL_UINT16('z', cp_at(t, 5, 1));
    TEST_ASSERT_EQUAL_UINT16(' ', cp_at(t, 6, 1));

    /* focus, X10 mouse and the mouse encodings: no reply, nothing drawn */
    feed(t, "\x1b[3;1H\x1b[?1004h\x1b[?9h\x1b[?1005h\x1b[?1015hm"
            "\x1b[?1004l\x1b[?9l\x1b[?1005l\x1b[?1015l");
    TEST_ASSERT_EQUAL_UINT16('m', cp_at(t, 0, 2));
    TEST_ASSERT_EQUAL_UINT16(' ', cp_at(t, 1, 2));
    TEST_ASSERT_EQUAL_INT(0, s_replies);
    tsm_free(t);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_utf8_strings_preserve_grid_at_every_feed_split);
    RUN_TEST(test_utf8_inside_csi_keeps_grid_clean);
    RUN_TEST(test_overlong_utf8_never_writes_control_codepoints);
    RUN_TEST(test_c0_inside_csi_executes_and_rings);
    RUN_TEST(test_incomplete_utf8_strings_recover_on_controls);
    RUN_TEST(test_bell_callback_registration_and_reset);
    RUN_TEST(test_bel_inside_ignored_strings_does_not_ring_or_terminate);
    RUN_TEST(test_alt_entry_keeps_active_charset_and_ris_clears_alt_slot);
    RUN_TEST(test_decstr_preserves_pending_wrap_and_lnm);
    RUN_TEST(test_private_mode_intermediates_cannot_change_modes);
    RUN_TEST(test_csi_rep_matches_literal_printing);
    RUN_TEST(test_csi_rep_at_nowrap_right_edge_uses_last_print);
    RUN_TEST(test_large_cursor_movement_clamps_before_addition);
    RUN_TEST(test_large_origin_position_clamps_before_addition);
    RUN_TEST(test_large_erase_count_clamps_before_addition);

    /* color */
    RUN_TEST(test_color_rgb_black);
    RUN_TEST(test_color_rgb_white);
    RUN_TEST(test_color_rgb_red);
    RUN_TEST(test_color_rgb_green);
    RUN_TEST(test_color_rgb_blue);
    RUN_TEST(test_color_ansi_named_black);
    RUN_TEST(test_color_ansi_named_white);
    RUN_TEST(test_color_ansi_cube_first);
    RUN_TEST(test_color_ansi_cube_white);
    RUN_TEST(test_color_ansi_cube_red);
    RUN_TEST(test_color_ansi_grayscale_first);
    RUN_TEST(test_color_ansi_grayscale_last);

    /* charsets */
    RUN_TEST(test_charset_ascii_identity);
    RUN_TEST(test_charset_dec_gfx_horizontal_line);
    RUN_TEST(test_charset_dec_gfx_box_upper_left);
    RUN_TEST(test_charset_dec_gfx_box_cross);
    RUN_TEST(test_charset_dec_gfx_diamond);
    RUN_TEST(test_charset_dec_gfx_tilde);
    RUN_TEST(test_charset_dec_gfx_below_range_passthrough);
    RUN_TEST(test_charset_dec_gfx_ascii_passthrough);

    /* lifecycle */
    RUN_TEST(test_tsm_new_basic);
    RUN_TEST(test_tsm_new_initial_cursor);
    RUN_TEST(test_tsm_new_initial_cells_blank);
    RUN_TEST(test_tsm_new_null_on_zero_cols);
    RUN_TEST(test_tsm_new_null_on_zero_rows);

    /* print / wrap / utf8 */
    RUN_TEST(test_print_writes_cell);
    RUN_TEST(test_print_advances_cursor);
    RUN_TEST(test_print_auto_wrap);
    RUN_TEST(test_print_utf8_two_byte);
    RUN_TEST(test_print_utf8_three_byte);

    /* C0 */
    RUN_TEST(test_c0_cr);
    RUN_TEST(test_c0_lf_moves_down);
    RUN_TEST(test_c0_bs_moves_left);
    RUN_TEST(test_c0_ht_tab_stop);
    RUN_TEST(test_c0_lf_scrolls_at_bottom);

    RUN_TEST(test_bell_cb_fires_for_data_stream_bel);
    RUN_TEST(test_bell_cb_ignores_osc_terminator);
    RUN_TEST(test_bell_cb_ignores_utf8_title_terminator);
    RUN_TEST(test_osc_utf8_title_does_not_reach_grid);

    /* host messages */
    RUN_TEST(test_msg_title_from_osc_0_and_2);
    RUN_TEST(test_msg_title_keeps_utf8);
    RUN_TEST(test_msg_empty_title_clears);
    RUN_TEST(test_msg_ignores_other_osc);
    RUN_TEST(test_msg_osc9_notification);
    RUN_TEST(test_msg_osc9_conemu_subcommands_are_not_notifications);
    RUN_TEST(test_msg_osc777_notification);
    RUN_TEST(test_msg_osc777_other_forms_are_quiet);
    RUN_TEST(test_msg_survives_every_feed_split);
    RUN_TEST(test_msg_is_silent_and_optional);
    RUN_TEST(test_msg_overlong_notification_is_cut_not_dropped);
    RUN_TEST(test_status_short_report);
    RUN_TEST(test_status_long_report_arrives_whole_at_every_split);
    RUN_TEST(test_status_report_over_the_limit_is_dropped);
    RUN_TEST(test_status_long_buffer_survives_tsm_reset);
    RUN_TEST(test_status_query_gets_the_fixed_reply);
    RUN_TEST(test_status_progress_and_prompt_kinds);
    RUN_TEST(test_status_ris_reports_reset_but_tsm_reset_does_not);

    /* cursor movement */
    RUN_TEST(test_csi_cup_moves_cursor);
    RUN_TEST(test_csi_cup_default_params);
    RUN_TEST(test_csi_cursor_up);
    RUN_TEST(test_csi_cursor_down);
    RUN_TEST(test_csi_cursor_forward);
    RUN_TEST(test_csi_cursor_backward);
    RUN_TEST(test_csi_cha);

    /* erase */
    RUN_TEST(test_csi_ed2_clears_screen);
    RUN_TEST(test_csi_el0_erase_to_end_of_line);
    RUN_TEST(test_csi_el1_erase_to_start_of_line);
    RUN_TEST(test_csi_el2_erase_full_line);

    /* SGR */
    RUN_TEST(test_sgr_bold);
    RUN_TEST(test_sgr_reset);
    RUN_TEST(test_sgr_256_fg);
    RUN_TEST(test_sgr_256_bg);
    RUN_TEST(test_sgr_truecolor_fg);
    RUN_TEST(test_sgr_default_colors_restored);

    /* scrolling */
    RUN_TEST(test_scroll_region_decstbm);
    RUN_TEST(test_csi_su_scroll_up);
    RUN_TEST(test_csi_sd_scroll_down);

    /* row ring (base != 0 compositions) */
    RUN_TEST(test_ring_scroll_wraps_past_rows);
    RUN_TEST(test_ring_alt_screen_roundtrip);
    RUN_TEST(test_ring_then_decstbm_partial_scroll);
    RUN_TEST(test_ring_then_insert_delete_lines);
    RUN_TEST(test_ring_then_insert_delete_chars);
    RUN_TEST(test_ring_reverse_index_wraps_negative);
    RUN_TEST(test_ring_hard_reset_clears_base);

    /* batched print */
    RUN_TEST(test_print_span_wraps_across_rows);
    RUN_TEST(test_print_span_autowrap_off_parks_at_margin);
    RUN_TEST(test_print_span_wrap_scrolls_ring_at_bottom);

    /* insert / delete */
    RUN_TEST(test_csi_il_insert_line);
    RUN_TEST(test_csi_dl_delete_line);
    RUN_TEST(test_csi_ich_insert_chars);
    RUN_TEST(test_csi_dch_delete_chars);

    /* save/restore */
    RUN_TEST(test_decsc_decrc);

    RUN_TEST(test_alt_screen_switch);
    RUN_TEST(test_alt_screen_exit_marks_dirty);
    RUN_TEST(test_alt_screen_47_exit);
    RUN_TEST(test_alt_screen_1047_exit);
    RUN_TEST(test_reset_from_alt_screen);
    RUN_TEST(test_reset_erases_with_default_colors);
    RUN_TEST(test_ris_erases_with_default_colors);

    /* cursor visibility */
    RUN_TEST(test_dectcem_hide_show);
    RUN_TEST(test_xtsave_xtrestore_all);
    RUN_TEST(test_xtsave_xtrestore_list);
    RUN_TEST(test_xtrestore_skips_alt_screen);
    RUN_TEST(test_xtrestore_ansi_modes);
    RUN_TEST(test_xtsave_cleared_by_ris);
    RUN_TEST(test_sgr_colon_colours);
    RUN_TEST(test_sgr_underline_style_and_colour);
    RUN_TEST(test_xtgettcap_truecolor);

    /* ESC sequences */
    RUN_TEST(test_esc_ri_reverse_index);
    RUN_TEST(test_esc_ri_scrolls_at_top);
    RUN_TEST(test_esc_nel);

    /* charset */
    RUN_TEST(test_charset_dec_gfx_active);

    /* dirty */
    RUN_TEST(test_dirty_after_print);
    RUN_TEST(test_dirty_cleared);

    /* reset */
    RUN_TEST(test_esc_ris_full_reset);

    /* DA1 / DSR / CPR */
    RUN_TEST(test_da1_response);
    RUN_TEST(test_da1_param0);
    RUN_TEST(test_dsr_status);
    RUN_TEST(test_dsr_cpr);
    RUN_TEST(test_no_response_when_cb_null);

    /* Synchronized output — mode ?2026 */
    RUN_TEST(test_sync_initial_state);
    RUN_TEST(test_sync_mode_bsu);
    RUN_TEST(test_sync_mode_esu);
    RUN_TEST(test_sync_bsu_esu_roundtrip);
    RUN_TEST(test_sync_decrqm_inactive);
    RUN_TEST(test_sync_decrqm_active);
    RUN_TEST(test_sync_reset_clears_mode);

    /* scrollback */
    RUN_TEST(test_sb_disabled_stores_nothing);
    RUN_TEST(test_sb_capacity_distinct_from_length);
    RUN_TEST(test_sb_accumulates_evicted_rows);
    RUN_TEST(test_sb_capacity_caps_length);
    RUN_TEST(test_sb_scroll_reveals_history);
    RUN_TEST(test_sb_scroll_clamps_both_ends);
    RUN_TEST(test_sb_reset_returns_to_live);
    RUN_TEST(test_sb_view_holds_content_as_ring_grows);
    RUN_TEST(test_sb_alt_screen_does_not_feed_history);
    RUN_TEST(test_sb_scroll_refused_on_alt_screen);
    RUN_TEST(test_sb_alt_screen_entry_snaps_to_live);
    RUN_TEST(test_sb_ed2_keeps_history);
    RUN_TEST(test_sb_survives_alt_screen_app_exit);
    RUN_TEST(test_sb_ed3_clears_history);
    RUN_TEST(test_sb_hard_reset_clears_history);
    RUN_TEST(test_sb_partial_region_scroll_is_not_history);
    RUN_TEST(test_sb_ring_wraps_in_order);
    RUN_TEST(test_csi_rep_repeats_last_char);
    RUN_TEST(test_csi_rep_default_and_zero_mean_one);
    RUN_TEST(test_csi_rep_uses_current_sgr);
    RUN_TEST(test_csi_rep_repeats_dec_graphics_glyph);
    RUN_TEST(test_csi_rep_repeats_utf8_char);
    RUN_TEST(test_csi_rep_wraps_from_last_column);
    RUN_TEST(test_csi_rep_scrolls_at_bottom);
    RUN_TEST(test_csi_rep_without_autowrap_stops_at_margin);
    RUN_TEST(test_csi_rep_at_line_start_is_noop);
    RUN_TEST(test_csi_rep_insert_mode_shifts_line);
    RUN_TEST(test_csi_rep_huge_count_is_bounded);
    RUN_TEST(test_csi_rep_marks_rows_dirty);
    RUN_TEST(test_csi_rep_ignores_prefixed_forms);
    RUN_TEST(test_csi_cbt_moves_to_previous_tab_stop);
    RUN_TEST(test_csi_cht_moves_to_next_tab_stop);
    RUN_TEST(test_csi_cbt_clears_pending_wrap);

    /* mode lists */
    RUN_TEST(test_decset_list_cvvis_shows_cursor);
    RUN_TEST(test_keypad_mode);
    RUN_TEST(test_kitty_push_pop_query);
    RUN_TEST(test_kitty_set_modes);
    RUN_TEST(test_key_requests_out_of_range);
    RUN_TEST(test_kitty_stack_per_screen);
    RUN_TEST(test_kitty_stack_overflow_drops_oldest);
    RUN_TEST(test_modify_other_keys);
    RUN_TEST(test_kitty_query_answers_before_da1);
    RUN_TEST(test_key_modes_cleared_by_resets);
    RUN_TEST(test_decrst_list_resets_every_mode);
    RUN_TEST(test_decset_list_applies_in_order);
    RUN_TEST(test_decset_list_skips_empty_and_unknown_slots);
    RUN_TEST(test_decset_list_counts_one_bsu);
    RUN_TEST(test_decset_list_sends_no_response);
    RUN_TEST(test_sm_rm_list_sets_and_resets_irm_and_lnm);

    /* private-marker and intermediate CSI forms */
    RUN_TEST(test_csi_modify_other_keys_is_not_sgr);
    RUN_TEST(test_csi_private_marker_forms_are_ignored);
    RUN_TEST(test_csi_intermediate_forms_are_ignored);
    RUN_TEST(test_csi_plain_forms_unaffected_by_marker_gate);

    /* saved-cursor slots and alt-screen entry */
    RUN_TEST(test_alt_entry_first_page_is_visible);
    RUN_TEST(test_alt_entry_keeps_current_rendition);
    RUN_TEST(test_alt_reentry_does_not_resume_previous_session);
    RUN_TEST(test_alt_decsc_keeps_1049_cursor);
    RUN_TEST(test_alt_csi_s_and_1048_keep_1049_cursor);
    RUN_TEST(test_primary_decsc_slot_survives_alt_47_session);
    RUN_TEST(test_decrc_without_decsc_homes_with_defaults);
    RUN_TEST(test_decrc_without_decsc_on_alt_screen);
    RUN_TEST(test_ris_forgets_saved_cursor);

    /* CSI ! p */
    RUN_TEST(test_decstr_resets_modes);
    RUN_TEST(test_decstr_resets_scroll_region_and_origin);
    RUN_TEST(test_decstr_resets_rendition_and_charset);
    RUN_TEST(test_decstr_forgets_saved_cursor);
    RUN_TEST(test_decstr_keeps_screen_cursor_and_history);
    RUN_TEST(test_decstr_lookalikes_are_ignored);

    /* wide characters */
    RUN_TEST(test_wcwidth_table);
    RUN_TEST(test_wcwidth_matches_generator_everywhere);
    RUN_TEST(test_wide_takes_two_cells);
    RUN_TEST(test_wide_carries_sgr_on_both_halves);
    RUN_TEST(test_wide_above_bmp_stores_fffd);
    RUN_TEST(test_zero_width_is_dropped);
    RUN_TEST(test_noncharacters_never_reach_the_grid);
    RUN_TEST(test_wide_at_last_column_wraps_first);
    RUN_TEST(test_wide_filling_the_row_leaves_wrap_pending);
    RUN_TEST(test_wide_without_autowrap_is_dropped);
    RUN_TEST(test_wide_in_one_column_terminal_is_dropped);
    RUN_TEST(test_dropped_half_takes_current_colours);
    RUN_TEST(test_overwrite_left_half_drops_right);
    RUN_TEST(test_overwrite_right_half_drops_left);
    RUN_TEST(test_wide_over_two_pairs_drops_both_outer_halves);
    RUN_TEST(test_erase_line_from_right_half);
    RUN_TEST(test_erase_line_to_left_half);
    RUN_TEST(test_ech_on_right_half);
    RUN_TEST(test_ich_inside_pair_drops_it);
    RUN_TEST(test_ich_pushes_pair_off_the_margin);
    RUN_TEST(test_ich_moves_whole_pair);
    RUN_TEST(test_dch_on_left_half_drops_right);
    RUN_TEST(test_dch_keeps_pair_that_ended_at_the_margin);
    RUN_TEST(test_dch_between_two_pairs_keeps_neither_half);
    RUN_TEST(test_insert_mode_wide);
    RUN_TEST(test_rep_repeats_wide);
    RUN_TEST(test_wide_survives_scroll_and_history);
    RUN_TEST(test_csi_rep_matches_literal_printing_wide);
    RUN_TEST(test_snap_load_continues_like_the_original);
    RUN_TEST(test_snap_size_mismatch_changes_nothing);
    RUN_TEST(test_snap_load_dirties_only_changed_rows);
    RUN_TEST(test_snap_load_leaves_alt_screen);
    RUN_TEST(test_snap_load_resets_parser);
    RUN_TEST(test_mosh_diff_constructs);

    return UNITY_END();
}
