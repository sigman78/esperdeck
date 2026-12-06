/*
 * termstate.c — VT terminal model
 *
 * Handles the full state machine for a VT100/VT220/xterm-compatible terminal:
 *   - SGR attributes (bold, dim, italic, underline, blink, inverse, …)
 *   - 16/256/truecolor foreground and background
 *   - Cursor movement and scrolling
 *   - Primary and alternate screen buffers
 *   - DECSC/DECRC save/restore
 *   - Scroll region (DECSTBM)
 *   - Character set designation (G0/G1: ASCII, DEC Special Graphics)
 *   - Insert / line / character erase operations
 *   - Repeat (REP) and tab-stop motion (CHT/CBT, fixed 8-column stops)
 *   - Auto-wrap mode (DECAWM)
 *   - Origin mode (DECOM)
 *   - Soft reset (DECSTR) and hard reset (RIS)
 *   - OSC 0/2 title, OSC 9 and OSC 777 notifications (reported through
 *     tsm_set_msg_cb; nothing is stored here)
 *
 * Mouse reporting: stubs only; see TODO: MOUSE below.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "termstate.h"

/* Bench instrumentation (parse-vs-state split + scroll accounting) — see
 * tsm.h tsm_bench_t. Host test build never defines CONFIG_VTERM_BENCH, so
 * this (and esp_cpu.h) compiles away entirely there. */
#ifdef CONFIG_VTERM_BENCH
#include "esp_cpu.h"
static tsm_bench_t s_tsm_bench;
#endif

static void send_response(tsm_t *t, const char *s, int len)
{
    if (t->response_cb)
        t->response_cb(s, (size_t)len, t->response_user);
}

void tsm_set_response_cb(tsm_t *t, tsm_response_fn_t cb, void *user)
{
    t->response_cb   = cb;
    t->response_user = user;
}

void tsm_set_bell_cb(tsm_t *t, tsm_bell_fn_t cb, void *user)
{
    t->bell_cb = cb;
    t->bell_user = user;
}

void tsm_set_msg_cb(tsm_t *t, tsm_msg_fn_t cb, void *user)
{
    t->msg_cb = cb;
    t->msg_user = user;
}

/* Resolve a CSI parameter; return def if the slot is -1 (omitted). */
static inline int32_t param(const int32_t *params, int nparams, int i, int32_t def)
{
    if (i >= nparams || params[i] < 0) return def;
    return params[i];
}

/* Physical row of logical row r under the ring. base and r are both in
 * [0, rows), so one conditional subtract replaces the modulo. */
static inline int phys_row(const tsm_t *t, int r)
{
    int p = r + t->base;
    if (p >= t->rows) p -= t->rows;
    return p;
}

/* Pointer to the first cell of logical row on the active screen. */
static inline tsm_cell_t *row_ptr(tsm_t *t, int row)
{
    return &t->cells[phys_row(t, row) * t->cols];
}

/* Pointer to cell (col, row) on the active screen. */
static inline tsm_cell_t *cell_at(tsm_t *t, int col, int row)
{
    return row_ptr(t, row) + col;
}

static inline void mark_dirty(tsm_t *t, int row, int l, int r)
{
    if (t->dirty[row].l > (uint8_t)l) t->dirty[row].l = (uint8_t)l;
    if (t->dirty[row].r < (uint8_t)r) t->dirty[row].r = (uint8_t)r;
}

static inline void mark_row_dirty(tsm_t *t, int row)
{
    mark_dirty(t, row, 0, t->cols - 1);
}

/* ── Blank cell using current SGR ────────────────────────────────────────── */

static inline tsm_cell_t blank_cell(tsm_t *t)
{
    return (tsm_cell_t){ .cp = ' ', .fg = t->fg, .bg = t->bg,
                         .attrs = 0, .attrs2 = 0 };
}

#define WIDE_BITS (CELL_ATTR2_WIDE | CELL_ATTR2_WIDE_RIGHT)

/* Blank one half of a pair that loses its other half. Use the current
 * colours, as an erase does (xterm). */
static void drop_half(tsm_t *t, int row, int col)
{
    *cell_at(t, col, row) = blank_cell(t);
    mark_dirty(t, row, col, col);
}

/* Call before cells [l, r] change. A pair across either edge loses its
 * half outside the range. */
static inline void split_pairs(tsm_t *t, int row, int l, int r)
{
    const tsm_cell_t *rp = row_ptr(t, row);
    if (!((rp[l].attrs2 | rp[r].attrs2) & WIDE_BITS)) return;
    if (rp[l].attrs2 & CELL_ATTR2_WIDE_RIGHT) drop_half(t, row, l - 1);
    if (rp[r].attrs2 & CELL_ATTR2_WIDE)       drop_half(t, row, r + 1);
}

/* Shift [col, cols) right by n and blank the gap (ICH, insert mode). A pair
 * cut at col goes; a pair pushed half off the right margin goes. */
static void insert_blanks(tsm_t *t, int row, int col, int n)
{
    const int cols = t->cols;
    if (n > cols - col) n = cols - col;
    tsm_cell_t *rp = row_ptr(t, row);
    if (rp[col].attrs2 & CELL_ATTR2_WIDE_RIGHT) {
        drop_half(t, row, col - 1);
        drop_half(t, row, col);
    }
    memmove(&rp[col + n], &rp[col], (size_t)(cols - col - n) * sizeof(tsm_cell_t));
    const tsm_cell_t b = blank_cell(t);
    for (int c = col; c < col + n; c++) rp[c] = b;
    if (rp[cols - 1].attrs2 & CELL_ATTR2_WIDE) drop_half(t, row, cols - 1);
    mark_dirty(t, row, col, cols - 1);
}

/* Erase columns [l, r] on row with current bg color. */
static inline void erase_range(tsm_t *t, int row, int l, int r)
{
    split_pairs(t, row, l, r);
    tsm_cell_t b = blank_cell(t);
    for (int c = l; c <= r; c++)
        *cell_at(t, c, row) = b;
    mark_dirty(t, row, l, r);
}

static inline void erase_row(tsm_t *t, int row)
{
    erase_range(t, row, 0, t->cols - 1);
}

static void erase_screen(tsm_t *t)
{
    for (int r = 0; r < t->rows; r++) erase_row(t, r);
}

/* sb_clear() does not touch cell data; sb_len = 0 makes it unreachable. */
static void sb_clear(tsm_t *t)
{
    t->sb_len  = 0;
    t->sb_head = 0;
    t->sb_off  = 0;
}

/* Copy one logical row into the scrollback ring, oldest overwritten first. */
static void sb_push_row(tsm_t *t, int row)
{
    memcpy(&t->sb_cells[(size_t)t->sb_head * (size_t)t->cols],
           row_ptr(t, row), (size_t)t->cols * sizeof(tsm_cell_t));
    if (++t->sb_head >= t->sb_max) t->sb_head = 0;
    if (t->sb_len < t->sb_max) t->sb_len++;

    /* Follow the ring so a held view keeps showing the same content as new
     * output arrives. At sb_off == sb_len history is sliding out from under
     * it and there is nowhere further back to hold. */
    if (t->sb_off > 0 && t->sb_off < t->sb_len) t->sb_off++;
}

/* Scroll [top, bot] up by n lines; new lines at bottom are blank.
 *
 * Full-region scroll rotates the row ring — O(1) bookkeeping plus n erased
 * rows instead of a (span-n)*cols*8 B memmove. A partial region (DECSTBM,
 * IL/DL) copies per logical row. Once base != 0, the physical rows are not
 * contiguous, so the old flat memmove would be wrong. Distinct logical rows
 * never alias physically, so memcpy per row is safe. */
static void scroll_up(tsm_t *t, int n)
{
    if (n <= 0) return;
#ifdef CONFIG_VTERM_BENCH
    s_tsm_bench.scroll_up_calls++;
#endif
    int top  = t->scroll_top;
    int bot  = t->scroll_bot;
    int span = bot - top + 1;

    /* Only the full primary screen makes history: a DECSTBM region is an app
     * managing a pane, not the session scrolling. Must run before the work
     * below, while the rows are still at their old logical positions. */
    if (t->sb_max > 0 && !t->mode.decalt && top == 0 && bot == t->rows - 1) {
        int push = n < span ? n : span;
        for (int r = 0; r < push; r++) sb_push_row(t, r);
    }

    if (n >= span) { for (int r = top; r <= bot; r++) erase_row(t, r); return; }
    if (top == 0 && bot == t->rows - 1) {
        t->base += n;
        if (t->base >= t->rows) t->base -= t->rows;
    } else {
        for (int r = top; r <= bot - n; r++)
            memcpy(row_ptr(t, r), row_ptr(t, r + n),
                   (size_t)t->cols * sizeof(tsm_cell_t));
#ifdef CONFIG_VTERM_BENCH
        s_tsm_bench.scroll_rows += (uint32_t)(span - n);
#endif
    }
    for (int r = bot - n + 1; r <= bot; r++) erase_row(t, r);
    for (int r = top; r <= bot; r++) mark_row_dirty(t, r);
}

/* Scroll [top, bot] down by n lines; new lines at top are blank. */
static void scroll_down(tsm_t *t, int n)
{
    if (n <= 0) return;
#ifdef CONFIG_VTERM_BENCH
    s_tsm_bench.scroll_down_calls++;
#endif
    int top  = t->scroll_top;
    int bot  = t->scroll_bot;
    int span = bot - top + 1;
    if (n >= span) { for (int r = top; r <= bot; r++) erase_row(t, r); return; }
    if (top == 0 && bot == t->rows - 1) {
        t->base -= n;
        if (t->base < 0) t->base += t->rows;
    } else {
        for (int r = bot; r >= top + n; r--)
            memcpy(row_ptr(t, r), row_ptr(t, r - n),
                   (size_t)t->cols * sizeof(tsm_cell_t));
#ifdef CONFIG_VTERM_BENCH
        s_tsm_bench.scroll_rows += (uint32_t)(span - n);
#endif
    }
    for (int r = top; r < top + n; r++) erase_row(t, r);
    for (int r = top; r <= bot; r++) mark_row_dirty(t, r);
}

/* Move cursor to absolute (col, row) — clamped to screen. */
static inline void cursor_goto(tsm_t *t, int col, int row)
{
    int top = t->mode.decom ? t->scroll_top : 0;
    int bot = t->mode.decom ? t->scroll_bot : t->rows - 1;
    t->cx = clampi(col, 0, t->cols - 1);
    t->cy = clampi(row, top, bot);
    t->pending_wrap = false;
}

/* Advance cursor by one cell; handle wrap/scroll. */
static inline void cursor_advance(tsm_t *t)
{
    if (t->cx + 1 < t->cols) {
        t->cx++;
    } else if (t->mode.decawm) {
        t->pending_wrap = true;
    }
}

/* Perform pending wrap (newline + scroll if needed). */
static inline void do_wrap(tsm_t *t)
{
    t->pending_wrap = false;
    t->cx = 0;
    if (t->cy == t->scroll_bot) {
        scroll_up(t, 1);
    } else if (t->cy + 1 < t->rows) {
        t->cy++;
    }
}

static void save_cursor(tsm_t *t, tsm_cursor_save_t *s)
{
    s->col = t->cx; s->row = t->cy;
    s->attrs = t->attrs; s->attrs2 = t->attrs2;
    s->fg = t->fg; s->bg = t->bg;
    s->g0 = t->g[0]; s->g1 = t->g[1]; s->gl = t->gl;
}

static void restore_cursor(tsm_t *t, const tsm_cursor_save_t *s)
{
    t->cx = clampi(s->col, 0, t->cols - 1);
    t->cy = clampi(s->row, 0, t->rows - 1);
    t->attrs = s->attrs; t->attrs2 = s->attrs2;
    t->fg = s->fg; t->bg = s->bg;
    t->g[0] = s->g0; t->g[1] = s->g1; t->gl = s->gl;
    t->pending_wrap = false;
}

/* Each screen has its own DECSC slot, as in xterm. ?1049 keeps the shell's
 * cursor in the primary slot for the whole alt session; an ESC 7 from the
 * app must not replace it. */
static inline tsm_cursor_save_t *cursor_slot(tsm_t *t)
{
    return t->mode.decalt ? &t->alt_saved : &t->saved;
}

/* DECRC with nothing saved goes home with default rendition. A zeroed slot
 * is not that: fg 0 is black, on a black background. */
static void reset_cursor_slot(tsm_cursor_save_t *s)
{
    *s = (tsm_cursor_save_t){ .fg = COLOR_DEFAULT_FG, .bg = COLOR_DEFAULT_BG,
                              .g0 = CHARSET_ASCII, .g1 = CHARSET_ASCII };
}

/* The ring base is per-grid state. It must travel with the cells pointer in
 * every swap. Otherwise a rotated primary screen comes back scrambled on
 * alt exit. */
static void swap_grids(tsm_t *t)
{
    tsm_cell_t *tmp = t->cells;
    t->cells     = t->alt_cells;
    t->alt_cells = tmp;
    int tb       = t->base;
    t->base      = t->alt_base;
    t->alt_base  = tb;
}

static void switch_to_alt(tsm_t *t)
{
    if (t->mode.decalt) return;
    /* An app taking the alt screen owns the whole viewport from here on;
     * a stale scrollback view would leave history stranded above it. */
    t->sb_off = 0;
    save_cursor(t, &t->saved);
    swap_grids(t);
    t->mode.decalt = true;
    erase_screen(t);
    t->base = 0;   /* freshly erased — mapping is free to reset */
    /* The rendition carries over, as in xterm. less prints its first page
     * with no SGR after ?1049h, so it must not inherit a stale one. */
    t->cx = 0; t->cy = 0;
    t->pending_wrap = false;
}

static void switch_to_primary(tsm_t *t)
{
    if (!t->mode.decalt) return;
    swap_grids(t);
    t->mode.decalt = false;
    restore_cursor(t, &t->saved);
    for (int r = 0; r < t->rows; r++) mark_row_dirty(t, r);
}

/* ── SGR (Select Graphic Rendition) ──────────────────────────────────────── */

static uint8_t sgr_comp(int32_t v)
{
    return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

/* One colon group, ITU T.416 form: 38:2::r:g:b (with the colour-space
 * slot), 38:2:r:g:b, 38:5:n, and the same for 48. 4:N turns underline
 * off (0) or on (any style). The loop skips any other group whole, 58
 * included. Returns the index after the group. */
static int sgr_colon_group(tsm_t *t, const int32_t *params, int np, int i)
{
    int end = i + 1;
    while (end < np && vtparse_param_colon(&t->vtp, end)) end++;
    const int n = end - i;
    if (end == VTP_PARAMS_MAX) return end;      /* cut by the slot cap */
    const int32_t p0 = params[i], sub = params[i + 1];
    if ((p0 == 38 || p0 == 48) && (sub == 2 || sub == 5)) {
        uint16_t c;
        if (sub == 5 && n == 3)
            c = color_ansi(sgr_comp(params[i + 2]));
        else if (sub == 2 && (n == 5 || n == 6))
            c = color_rgb(sgr_comp(params[end - 3]), sgr_comp(params[end - 2]),
                          sgr_comp(params[end - 1]));
        else
            return end;
        if (p0 == 38) t->fg = c; else t->bg = c;
    } else if (p0 == 4 && n == 2) {
        if (sub > 0) t->attrs |= CELL_ATTR_UNDERLINE;
        else         t->attrs &= ~CELL_ATTR_UNDERLINE;
    }
    return end;
}

static void do_sgr(tsm_t *t, const int32_t *params, int nparams)
{
    int np = nparams;
    if (np == 0) {
        t->attrs = 0; t->attrs2 = 0;
        t->fg = COLOR_DEFAULT_FG; t->bg = COLOR_DEFAULT_BG;
        return;
    }

    const bool colon = t->vtp.colon != 0;
    for (int i = 0; i < np; ) {
        if (colon && vtparse_param_colon(&t->vtp, i + 1)) {
            i = sgr_colon_group(t, params, np, i);
            continue;
        }
        int32_t p0 = params[i] < 0 ? 0 : params[i];
        switch (p0) {
        case  0: t->attrs = 0; t->attrs2 = 0;
                 t->fg = COLOR_DEFAULT_FG; t->bg = COLOR_DEFAULT_BG; i++; break;
        case  1: t->attrs |=  CELL_ATTR_BOLD;      i++; break;
        case  2: t->attrs |=  CELL_ATTR_DIM;       i++; break;
        case  3: t->attrs |=  CELL_ATTR_ITALIC;    i++; break;
        case  4: t->attrs |=  CELL_ATTR_UNDERLINE; i++; break;
        case  5: t->attrs |=  CELL_ATTR_BLINK;     i++; break;
        case  7: t->attrs |=  CELL_ATTR_INVERSE;   i++; break;
        case  8: t->attrs |=  CELL_ATTR_INVISIBLE; i++; break;
        case  9: t->attrs |=  CELL_ATTR_STRIKE;    i++; break;
        case 22: t->attrs &= ~(CELL_ATTR_BOLD | CELL_ATTR_DIM); i++; break;
        case 23: t->attrs &= ~CELL_ATTR_ITALIC;    i++; break;
        case 24: t->attrs &= ~CELL_ATTR_UNDERLINE; i++; break;
        case 25: t->attrs &= ~CELL_ATTR_BLINK;     i++; break;
        case 27: t->attrs &= ~CELL_ATTR_INVERSE;   i++; break;
        case 28: t->attrs &= ~CELL_ATTR_INVISIBLE; i++; break;
        case 29: t->attrs &= ~CELL_ATTR_STRIKE;    i++; break;
        case 39: t->fg = COLOR_DEFAULT_FG; i++; break;
        case 49: t->bg = COLOR_DEFAULT_BG; i++; break;
        case 53: t->attrs2 |=  CELL_ATTR2_OVERLINE; i++; break;
        case 55: t->attrs2 &= ~CELL_ATTR2_OVERLINE; i++; break;
        default:
            if (p0 >= 30 && p0 <= 37) { t->fg = color_ansi((uint8_t)(p0-30)); i++; break; }
            if (p0 >= 40 && p0 <= 47) { t->bg = color_ansi((uint8_t)(p0-40)); i++; break; }
            if (p0 >= 90 && p0 <= 97) { t->fg = color_ansi((uint8_t)(p0-90+8)); i++; break; }
            if (p0 >= 100 && p0 <= 107) { t->bg = color_ansi((uint8_t)(p0-100+8)); i++; break; }
            /* 38 / 48: extended color */
            if ((p0 == 38 || p0 == 48) && i + 1 < np) {
                int32_t mode = params[i+1] < 0 ? 0 : params[i+1];
                bool is_fg = (p0 == 38);
                if (mode == 5 && i + 2 < np) {
                    /* 256-color: 38;5;n or 48;5;n */
                    int32_t idx = params[i+2];
                    uint16_t c = color_ansi(idx < 0 ? 0 : (uint8_t)idx);
                    if (is_fg) t->fg = c; else t->bg = c;
                    i += 3;
                } else if (mode == 2 && i + 4 < np) {
                    /* truecolor: 38;2;r;g;b or 48;2;r;g;b */
                    int32_t r = params[i+2];
                    int32_t g = params[i+3];
                    int32_t b = params[i+4];
                    uint16_t c = color_rgb(r<0?0:(uint8_t)r, g<0?0:(uint8_t)g, b<0?0:(uint8_t)b);
                    if (is_fg) t->fg = c; else t->bg = c;
                    i += 5;
                } else { i++; }
                break;
            }
            /* 58: underline colour, not drawn. Skip its arguments too. */
            if (p0 == 58 && i + 1 < np) {
                const int32_t mode = params[i + 1];
                i += mode == 5 ? 3 : mode == 2 ? 5 : 1;
                break;
            }
            i++; /* unknown — skip */
            break;
        }
    }
}

/* Print one glyph of width 1 or 2 at the cursor. As xterm: a wide glyph
 * at the last column wraps first and leaves that cell. Without autowrap,
 * or in one column, tsm drops it. */
static void put_glyph(tsm_t *t, uint16_t glyph, int w)
{
    if (w == 2 && t->cols < 2) return;
    if (t->pending_wrap) do_wrap(t);
    if (w == 2 && t->cx == t->cols - 1) {
        if (!t->mode.decawm) return;
        do_wrap(t);
    }
    const int cx = t->cx, cy = t->cy;
    if (t->mode.irm) insert_blanks(t, cy, cx, w);
    split_pairs(t, cy, cx, cx + w - 1);

    tsm_cell_t *c = cell_at(t, cx, cy);
    c[0] = (tsm_cell_t){ .cp = glyph, .fg = t->fg, .bg = t->bg,
                         .attrs = t->attrs, .attrs2 = t->attrs2 };
    if (w == 2) {
        c[1] = c[0];
        c[1].cp      = ' ';
        c[0].attrs2 |= CELL_ATTR2_WIDE;
        c[1].attrs2 |= CELL_ATTR2_WIDE_RIGHT;
    }
    mark_dirty(t, cy, cx, cx + w - 1);
    t->last_glyph = glyph;
    t->last_width = (uint8_t)w;

    if (cx + w < t->cols) {
        t->cx = cx + w;
    } else {
        t->cx = t->cols - 1;
        if (t->mode.decawm) t->pending_wrap = true;
    }
}

/* Keep REP independent of cursor position, including a parked right margin. */
static void do_rep(tsm_t *t, int32_t count)
{
    if (!t->last_glyph) return;
    const int w   = t->last_width == 2 && t->cols >= 2 ? 2 : 1;
    const int per = t->cols / w;          /* glyphs per row once wrapping */

    int n = count < 1 ? 1 : count;
    /* Once the viewport and history contain this glyph, whole further rows
     * leave their contents unchanged. Retain the per-row remainder so cursor,
     * pending wrap and the final partial row match literal printing. At an
     * odd width, a wide glyph never writes the last cell of a row. Old rows
     * keep that cell until they leave history, so allow one more screen. */
    int64_t settle = ((int64_t)t->rows * (w == 2 ? 2 : 1) + t->sb_max + 1) * per;
    if (n > settle) n = (int)(settle + (n - settle) % per);
    if (!t->mode.decawm && n > t->cols) n = t->cols;
    const uint16_t glyph = t->last_glyph;
    while (n-- > 0) put_glyph(t, glyph, w);
}

/* DECSET / DECRST for one private mode number. */
static void set_private_mode(tsm_t *t, int32_t mode_n, bool set)
{
    switch (mode_n) {
    case    1: t->mode.decckm   = set;                        break; /* DECCKM */
    case    3: /* DECCOLM 80/132 — ignored */                 break;
    case    5: /* DECSCNM reverse screen — ignored */         break;
    case    6: t->mode.decom    = set;                        break;
    case    7: t->mode.decawm   = set;                        break;
    case   12: /* cursor blink — ignored */                   break;
    case   25: t->mode.dectcem  = set;                        break;
    case 1000: t->mode.mouse_btn = set; /* TODO: MOUSE */     break;
    case 1006: /* SGR mouse encoding — stub */                break;
    case   47:  /* alt screen — no cursor save (original xterm) */
    case 1047:  /* alt screen — no cursor save (xterm variant)  */
        if (set)   switch_to_alt(t);
        else       switch_to_primary(t);
        break;
    case 1048:  /* cursor save/restore only — no screen switch  */
        if (set)   save_cursor(t, cursor_slot(t));
        else       restore_cursor(t, cursor_slot(t));
        break;
    case 1049:
        if (set)   switch_to_alt(t);
        else       switch_to_primary(t);
        break;
    case 2004: t->mode.bracketed = set; /* TODO: BRACKETED */ break;
    case 2026: /* BSU/ESU */
        t->mode.sync_update = set;
        if (set) t->sync_bsu++; else t->sync_esu++;
        break;
    default: break;
    }
}

/* The modes XTSAVE keeps, as kitty does. A list names private modes. The
 * empty list (kitty's extension) takes the modes with no side effects. It
 * also takes the ANSI modes IRM (-4) and LNM (-20). The alt screens and
 * 2026 are never saved. */
typedef struct { int16_t mode; bool in_all; } saveable_t;
static const saveable_t s_saveable[] = {
    { 1, true }, { 6, false }, { 7, true }, { 25, true }, { 1000, true },
    { 2004, true }, { -4, true }, { -20, true },
};
#define SAVEABLE_N ((int)(sizeof s_saveable / sizeof s_saveable[0]))

static bool saved_mode_value(const tsm_t *t, int32_t m)
{
    switch (m) {
    case    1: return t->mode.decckm;
    case    6: return t->mode.decom;
    case    7: return t->mode.decawm;
    case   25: return t->mode.dectcem;
    case 1000: return t->mode.mouse_btn;
    case 2004: return t->mode.bracketed;
    case   -4: return t->mode.irm;
    case  -20: return t->mode.lnm;
    default:   return false;
    }
}

static void set_saved_mode(tsm_t *t, int32_t m, bool on)
{
    if (m == -4)       t->mode.irm = on;
    else if (m == -20) t->mode.lnm = on;
    else               set_private_mode(t, m, on);
}

/* XTSAVE CSI ? Pm s and XTRESTORE CSI ? Pm r. */
static void save_restore_modes(tsm_t *t, bool save, const int32_t *params,
                               int nparams)
{
    for (int k = 0; k < SAVEABLE_N; k++) {
        const int32_t m = s_saveable[k].mode;
        bool named = nparams == 0 && s_saveable[k].in_all;
        for (int i = 0; i < nparams && !named; i++) named = params[i] == m && m > 0;
        if (!named) continue;
        const uint16_t bit = (uint16_t)(1u << k);
        const bool cur = saved_mode_value(t, m);
        if (save) {
            t->mode.saved_mask |= bit;
            if (cur) t->mode.saved_vals |= bit;
            else     t->mode.saved_vals &= (uint16_t)~bit;
        } else if (t->mode.saved_mask & bit) {
            const bool want = (t->mode.saved_vals & bit) != 0;
            if (want != cur) set_saved_mode(t, m, want);
        }
    }
}

/* DECSTR. The screen, the cursor position and the alt-screen state stay.
 * Auto-wrap goes back ON, as in xterm; the DEC table turns it off, but
 * terminfo is2 for xterm-256color sends no ?7h after CSI ! p. */
static void do_soft_reset(tsm_t *t)
{
    t->attrs = 0; t->attrs2 = 0;
    t->fg = COLOR_DEFAULT_FG; t->bg = COLOR_DEFAULT_BG;
    t->g[0] = CHARSET_ASCII; t->g[1] = CHARSET_ASCII; t->gl = 0;
    t->scroll_top = 0; t->scroll_bot = t->rows - 1;
    t->mode.irm     = false;
    t->mode.decom   = false;
    t->mode.decckm  = false;
    t->mode.deckpam = false;
    t->mode.mok     = 0;
    t->mode.kitty_n[0] = t->mode.kitty_n[1] = 0;
    t->mode.decawm  = true;
    t->mode.dectcem = true;
    reset_cursor_slot(cursor_slot(t));
}

/* kitty keyboard flag stacks, one per screen. A push onto a full stack
 * drops the oldest entry; a pop past the bottom empties it. */
static uint8_t *kitty_stack(tsm_t *t, uint8_t **n)
{
    const int s = t->mode.decalt ? 1 : 0;
    *n = &t->mode.kitty_n[s];
    return t->mode.kitty[s];
}

static void kitty_push(tsm_t *t, int32_t flags)
{
    uint8_t *n, *st = kitty_stack(t, &n);
    if (*n == TSM_KITTY_DEPTH) {
        memmove(st, st + 1, TSM_KITTY_DEPTH - 1);
        (*n)--;
    }
    st[(*n)++] = (uint8_t)(flags & TSM_KITTY_FLAGS);
}

/* kitty: CSI > u pushes, CSI < u pops, CSI = u sets. modifyOtherKeys:
 * CSI > 4 m and CSI > 4 n. True when the sequence was one of them. */
static bool do_key_request(tsm_t *t, uint8_t prefix, uint8_t final,
                           const int32_t *params, int nparams)
{
    const int32_t p1 = param(params, nparams, 0, -1);
    const int32_t p2 = param(params, nparams, 1, -1);
    uint8_t *n, *st;

    if (final == 'u') {
        switch (prefix) {
        case '>':
            kitty_push(t, p1 < 0 ? 0 : p1);
            return true;
        case '<': {
            const int32_t k = p1 <= 0 ? 1 : p1;
            (void)kitty_stack(t, &n);
            *n = k >= *n ? 0 : (uint8_t)(*n - k);
            return true;
        }
        case '=': {
            const uint8_t f = (uint8_t)((p1 < 0 ? 0 : p1) & TSM_KITTY_FLAGS);
            const uint8_t cur = tsm_kitty_flags(t);
            uint8_t v;
            switch (p2 < 0 ? 1 : p2) {
            case 1:  v = f;               break;
            case 2:  v = cur | f;         break;
            case 3:  v = cur & (uint8_t)~f; break;
            default: return true;
            }
            st = kitty_stack(t, &n);
            if (*n == 0) kitty_push(t, v);
            else         st[*n - 1] = v;
            return true;
        }
        default:
            return false;
        }
    }
    if (prefix != '>') return false;
    if (final == 'm') {
        /* No parameters resets every key resource; Pp 4 alone resets
         * modifyOtherKeys. Level 3 is not built: 2 is the most it gets. */
        if (nparams == 0 || p1 < 0) t->mode.mok = 0;
        else if (p1 == 4) t->mode.mok = (uint8_t)(p2 <= 0 ? 0 : p2 > 2 ? 2 : p2);
        return true;
    }
    if (final == 'n') {
        if (p1 == 4) t->mode.mok = 0;
        return true;
    }
    return false;
}

static void do_csi(tsm_t *t, uint8_t prefix, uint8_t intermediate, uint8_t final,
                   const int32_t *params, int nparams)
{
    int32_t p1 = param(params, nparams, 0, -1);
    int32_t p2 = param(params, nparams, 1, -1);

    /* Private sequences (prefix '?') */
    if (prefix == '?') {
        int32_t mode_n = p1 < 0 ? 0 : p1;
        bool set   = (final == 'h');
        bool reset = (final == 'l');
        /* DECRQM — CSI ? 2026 $ p: query mode state */
        if (intermediate == '$' && final == 'p' && mode_n == 2026) {
            char buf[16];
            int n = snprintf(buf, sizeof(buf), "\x1b[?2026;%d$y",
                             t->mode.sync_update ? 1 : 2);
            if (n > 0 && n < (int)sizeof(buf))
                send_response(t, buf, (size_t)n);
            return;
        }
        /* The two keyboard queries. Each answer holds only numbers the
         * deck chose (docs/host-messages.md, "Answers"). */
        if (intermediate == 0 && (final == 'u' || final == 'm')) {
            char buf[16];
            int n = 0;
            if (final == 'u')
                n = snprintf(buf, sizeof buf, "\x1b[?%uu", tsm_kitty_flags(t));
            else if (p1 == 4)
                n = snprintf(buf, sizeof buf, "\x1b[>4;%um", t->mode.mok);
            if (n > 0 && n < (int)sizeof buf) send_response(t, buf, (size_t)n);
            return;
        }
        if (intermediate == 0 && (final == 's' || final == 'r')) {
            save_restore_modes(t, final == 's', params, nparams);
            return;
        }
        if ((!set && !reset) || intermediate != 0) return;
        /* One sequence may carry a list of modes: terminfo cvvis is
         * CSI ? 12 ; 25 h. */
        for (int i = 0; i < nparams; i++)
            set_private_mode(t, params[i] < 0 ? 0 : params[i], set);
        return;
    }

    if (prefix == 0 && intermediate == '!' && final == 'p') {
        do_soft_reset(t);
        return;
    }

    /* Every case below is the unmarked form. A '<' '=' '>' marker or an
     * intermediate byte turns the same final into another function. tsm has
     * none of those. Vim sends CSI > 4 ; 2 m (xterm modifyOtherKeys) at
     * startup; that is not SGR underline + dim. */
    if (intermediate == 0 && prefix != 0 &&
        do_key_request(t, prefix, final, params, nparams))
        return;
    if (prefix != 0 || intermediate != 0) return;

    switch (final) {

    case 'A': /* CUU — cursor up */
        cursor_goto(t, t->cx, t->cy - (int)(p1 < 1 ? 1 : p1));
        break;
    case 'B': /* CUD — cursor down */
        cursor_goto(t, t->cx, t->cy + clampi(p1, 1, t->rows - t->cy));
        break;
    case 'C': /* CUF — cursor forward */
        cursor_goto(t, t->cx + clampi(p1, 1, t->cols - t->cx), t->cy);
        break;
    case 'D': /* CUB — cursor backward */
        cursor_goto(t, t->cx - (int)(p1 < 1 ? 1 : p1), t->cy);
        break;
    case 'E': /* CNL — cursor next line */
        cursor_goto(t, 0, t->cy + clampi(p1, 1, t->rows - t->cy));
        break;
    case 'F': /* CPL — cursor preceding line */
        cursor_goto(t, 0, t->cy - (int)(p1 < 1 ? 1 : p1));
        break;
    case 'G': /* CHA — cursor horizontal absolute */
        cursor_goto(t, (int)(p1 < 1 ? 1 : p1) - 1, t->cy);
        break;
    case 'H': /* CUP — cursor position */
    case 'f': /* HVP — horizontal vertical position */
    {
        int row = (int)(p1 < 1 ? 1 : p1) - 1;
        int col = (int)(p2 < 1 ? 1 : p2) - 1;
        if (t->mode.decom) {
            row = clampi(row, 0, t->scroll_bot - t->scroll_top) + t->scroll_top;
        }
        cursor_goto(t, col, row);
        break;
    }
    case 'd': /* VPA — vertical position absolute */
        cursor_goto(t, t->cx, (int)(p1 < 1 ? 1 : p1) - 1);
        break;
    case 'I': /* CHT — forward n tab stops, 8 columns apart */
    {
        int n = clampi(p1, 1, t->cols);
        t->cx = clampi((t->cx / 8 + n) * 8, 0, t->cols - 1);
        t->pending_wrap = false;
        break;
    }
    case 'Z': /* CBT — back n tab stops */
    {
        int n = clampi(p1, 1, t->cols);
        t->cx = clampi(((t->cx + 7) / 8 - n) * 8, 0, t->cols - 1);
        t->pending_wrap = false;
        break;
    }
    case 'b': /* REP — repeat the preceding graphic character */
        do_rep(t, p1);
        break;

    case 'J': /* ED — erase display */
        switch (p1 < 0 ? 0 : p1) {
        case 0: /* from cursor to end */
            erase_range(t, t->cy, t->cx, t->cols - 1);
            for (int r = t->cy + 1; r < t->rows; r++) erase_row(t, r);
            break;
        case 1: /* from start to cursor */
            for (int r = 0; r < t->cy; r++) erase_row(t, r);
            erase_range(t, t->cy, 0, t->cx);
            break;
        case 2: /* whole screen — history is NOT touched */
            erase_screen(t);
            break;
        case 3: /* whole screen + scrollback (xterm ED 3) */
            /* Must NOT share a body with case 2. ED 2 is what every
             * full-screen app sends on exit. Clearing history there
             * throws the session away the moment you quit mc. */
            sb_clear(t);
            erase_screen(t);
            break;
        }
        break;
    case 'K': /* EL — erase line */
        switch (p1 < 0 ? 0 : p1) {
        case 0: erase_range(t, t->cy, t->cx, t->cols - 1); break;
        case 1: erase_range(t, t->cy, 0, t->cx); break;
        case 2: erase_row(t, t->cy); break;
        }
        break;

    case 'L': /* IL — insert lines */
    {
        int n = (int)(p1 < 1 ? 1 : p1);
        if (t->cy >= t->scroll_top && t->cy <= t->scroll_bot) {
            int saved_top = t->scroll_top;
            t->scroll_top = t->cy;
            scroll_down(t, n);
            t->scroll_top = saved_top;
        }
        break;
    }
    case 'M': /* DL — delete lines */
    {
        int n = (int)(p1 < 1 ? 1 : p1);
        if (t->cy >= t->scroll_top && t->cy <= t->scroll_bot) {
            int saved_top = t->scroll_top;
            t->scroll_top = t->cy;
            scroll_up(t, n);
            t->scroll_top = saved_top;
        }
        break;
    }
    case '@': /* ICH — insert characters */
        insert_blanks(t, t->cy, t->cx, (int)(p1 < 1 ? 1 : p1));
        break;
    case 'P': /* DCH — delete characters */
    {
        int n = (int)(p1 < 1 ? 1 : p1);
        if (n > t->cols - t->cx) n = t->cols - t->cx;
        split_pairs(t, t->cy, t->cx, t->cx + n - 1);
        memmove(cell_at(t, t->cx,     t->cy),
                cell_at(t, t->cx + n, t->cy),
                (size_t)(t->cols - t->cx - n) * sizeof(tsm_cell_t));
        /* The tail holds stale copies of moved cells: blank it without
         * erase_range(), whose pair check would read them. */
        const tsm_cell_t b = blank_cell(t);
        for (int c = t->cols - n; c < t->cols; c++) *cell_at(t, c, t->cy) = b;
        mark_dirty(t, t->cy, t->cx, t->cols - 1);
        break;
    }
    case 'X': /* ECH — erase characters */
    {
        int n = clampi(p1, 1, t->cols - t->cx);
        int end = t->cx + n - 1;
        if (end >= t->cols) end = t->cols - 1;
        erase_range(t, t->cy, t->cx, end);
        break;
    }

    case 'S': /* SU — scroll up */
        scroll_up(t, (int)(p1 < 1 ? 1 : p1));
        break;
    case 'T': /* SD — scroll down */
        scroll_down(t, (int)(p1 < 1 ? 1 : p1));
        break;

    case 'm': /* SGR */
        do_sgr(t, params, nparams);
        break;
    case 'r': /* DECSTBM — set scroll region */
    {
        int top = (int)(p1 < 1 ? 1 : p1) - 1;
        int bot = (int)(p2 < 1 ? (int32_t)t->rows : p2) - 1;
        if (top < bot && bot < t->rows) {
            t->scroll_top = top;
            t->scroll_bot = bot;
        }
        cursor_goto(t, 0, t->mode.decom ? t->scroll_top : 0);
        break;
    }
    case 's': /* DECSC: save cursor. CSI s does the same thing. */
        save_cursor(t, cursor_slot(t));
        break;
    case 'u': /* DECRC: restore cursor. CSI u does the same thing. */
        restore_cursor(t, cursor_slot(t));
        break;
    case 'h': /* SM — set mode */
    case 'l': /* RM — reset mode */
        for (int i = 0; i < nparams; i++) {
            if (params[i] == 4)  t->mode.irm = (final == 'h');   /* IRM */
            if (params[i] == 20) t->mode.lnm = (final == 'h');   /* LNM */
        }
        break;
    case 'n': /* DSR — device status report */
        if (p1 == 5) {
            send_response(t, "\x1b[0n", 4);
        } else if (p1 == 6) {
            char buf[16];
            int  n = snprintf(buf, sizeof(buf), "\x1b[%d;%dR",
                              t->cy + 1, t->cx + 1);
            if (n > 0 && n < (int)sizeof(buf))
                send_response(t, buf, n);
        }
        break;
    case 'c': /* DA1 — device attributes */
        if (p1 <= 0)
            send_response(t, "\x1b[?1;2c", 7);
        break;
    default:  break;
    }
}

static void do_hard_reset(tsm_t *t)
{
    if (t->mode.decalt)            /* return to primary first */
        swap_grids(t);
    sb_clear(t);                   /* RIS drops history, as xterm does */
    /* SGR resets to defaults before the erase. blank_cell() clears with the
     * CURRENT colors (BCE, correct for ED), but RIS must not keep them.
     * Erasing first would leave the whole grid in the old session's colors. */
    t->attrs = 0; t->attrs2 = 0;
    t->fg = COLOR_DEFAULT_FG; t->bg = COLOR_DEFAULT_BG;
    erase_screen(t);
    t->base = 0;                   /* freshly erased — mapping is free to reset */
    t->cx = 0; t->cy = 0;
    t->g[0] = CHARSET_ASCII; t->g[1] = CHARSET_ASCII; t->gl = 0;
    t->scroll_top = 0; t->scroll_bot = t->rows - 1;
    memset(&t->mode, 0, sizeof(t->mode));
    t->mode.decawm = true; t->mode.dectcem = true;
    t->last_glyph = 0;
    t->last_width = 0;
    t->pending_wrap = false;
    reset_cursor_slot(&t->saved);
    reset_cursor_slot(&t->alt_saved);
}

static void send_msg(tsm_t *t, tsm_msg_kind_t kind, const char *title,
                     int title_len, const char *body, int body_len);

static void do_esc(tsm_t *t, uint8_t intermediate, uint8_t final)
{
    if (intermediate == '(') {
        t->g[0] = (final == '0') ? CHARSET_DEC_GFX : CHARSET_ASCII;
    } else if (intermediate == ')') {
        t->g[1] = (final == '0') ? CHARSET_DEC_GFX : CHARSET_ASCII;
    } else if (intermediate == 0) {
        switch (final) {
        case '7': save_cursor(t, cursor_slot(t));    break; /* DECSC */
        case '8': restore_cursor(t, cursor_slot(t)); break; /* DECRC */
        case '=': t->mode.deckpam = true;  break;           /* DECKPAM */
        case '>': t->mode.deckpam = false; break;           /* DECKPNM */
        case 'D': /* IND — index (like LF) */
            if (t->cy == t->scroll_bot) scroll_up(t, 1);
            else if (t->cy + 1 < t->rows) t->cy++;
            break;
        case 'E': /* NEL — next line */
            t->cx = 0;
            if (t->cy == t->scroll_bot) scroll_up(t, 1);
            else if (t->cy + 1 < t->rows) t->cy++;
            break;
        case 'M': /* RI — reverse index */
            if (t->cy == t->scroll_top) scroll_down(t, 1);
            else if (t->cy > 0) t->cy--;
            break;
        case 'c': /* RIS — full reset */
            do_hard_reset(t);
            if (t->msg_cb) send_msg(t, TSM_MSG_RESET, "", 0, "", 0);
            break;
        default: break;
        }
    }
}

static void send_msg(tsm_t *t, tsm_msg_kind_t kind, const char *title,
                     int title_len, const char *body, int body_len)
{
    const tsm_msg_t m = {
        .kind = kind,
        .title = title, .title_len = (size_t)title_len,
        .body = body, .body_len = (size_t)body_len,
    };
    t->msg_cb(&m, t->msg_user);
}

/* Two terminals claim OSC 9. iTerm2 sends a notification. ConEmu sends
 * sub-commands 1..12, and many tools emit its 9;4 progress report. A
 * leading sub-command number closed by ';' or the end is not a message. */
static bool osc9_is_conemu(const char *s, int n)
{
    int i = 0, sub = 0;
    while (i < n && i < 2 && s[i] >= '0' && s[i] <= '9')
        sub = sub * 10 + (s[i++] - '0');
    return i > 0 && sub >= 1 && sub <= 12 && (i == n || s[i] == ';');
}

/* OSC 777 from rxvt-unicode: "notify;<title>;<body>". The body keeps any
 * further ';'. Other 777 commands (precmd, preexec) are not messages. */
static void osc777(tsm_t *t, const char *s, int n)
{
    static const char CMD[] = "notify;";
    const int cl = (int)sizeof(CMD) - 1;
    if (n <= cl || memcmp(s, CMD, (size_t)cl) != 0) return;
    s += cl; n -= cl;
    const char *sep = memchr(s, ';', (size_t)n);
    const int tl = sep ? (int)(sep - s) : n;
    const int bl = sep ? n - tl - 1 : 0;
    if (tl == 0 && bl == 0) return;
    send_msg(t, TSM_MSG_NOTIFY, s, tl, s + n - bl, bl);
}

/* OSC 7501, program status. The store checks the grammar; this function
 * answers only the support query, with fixed bytes. */
static void osc7501(tsm_t *t, const char *s, int n)
{
    static const char REPLY[] =
        "]7501;?:states=idle,working,done,blocked,error"
        ":kinds=permission,question,auth\\";
    if (vtparse_osc_cut(&t->vtp)) return;
    int a = 0, b = n;
    while (a < b && s[a] == ' ') a++;
    while (b > a && s[b - 1] == ' ') b--;
    if (b - a == 1 && s[a] == '?')
        send_response(t, REPLY, (int)sizeof REPLY - 1);
    else
        send_msg(t, TSM_MSG_STATUS, s, 0, s, n);
}

/* The number must be digits closed by ';'. A string with no number is not
 * a title. Unknown numbers drop here, and nothing is ever sent back. */
static void do_osc(tsm_t *t, const uint8_t *data, int len)
{
    if (!t->msg_cb) return;
    int i = 0, ps = 0;
    while (i < len && i < 4 && data[i] >= '0' && data[i] <= '9')
        ps = ps * 10 + (data[i++] - '0');
    if (i == 0 || i >= len || data[i] != ';') return;
    const char *s = (const char *)data + i + 1;
    const int n = len - i - 1;
    switch (ps) {
    case 0:
    case 2:
        send_msg(t, TSM_MSG_TITLE, s, n, s + n, 0);
        break;
    case 9:
        if (n > 0 && !osc9_is_conemu(s, n))
            send_msg(t, TSM_MSG_NOTIFY, s, 0, s, n);
        else if (n >= 2 && s[0] == '4' && s[1] == ';')
            send_msg(t, TSM_MSG_PROGRESS, s, 0, s, n);
        break;
    case 133:
        if (n >= 1 && s[0] == 'A' && (n == 1 || s[1] == ';'))
            send_msg(t, TSM_MSG_PROMPT, s, 0, s, 0);
        break;
    case 777:
        osc777(t, s, n);
        break;
    case 7501:
        osc7501(t, s, n);
        break;
    default:
        break;
    }
}

static void do_c0(tsm_t *t, uint8_t byte)
{
    switch (byte) {
    case 0x07: /* BEL */
        if (t->bell_cb) t->bell_cb(t->bell_user);
        break;
    case 0x08: /* BS */
        if (t->cx > 0) { t->cx--; t->pending_wrap = false; }
        break;
    case 0x09: /* HT — horizontal tab (advance to next tab stop, 8-col) */
    {
        int next = (t->cx + 8) & ~7;
        if (next >= t->cols) next = t->cols - 1;
        t->cx = next;
        t->pending_wrap = false;
        break;
    }
    case 0x0A: /* LF */
    case 0x0B: /* VT */
    case 0x0C: /* FF */
        if (t->cy == t->scroll_bot) scroll_up(t, 1);
        else if (t->cy + 1 < t->rows) t->cy++;
        if (t->mode.lnm) t->cx = 0;
        t->pending_wrap = false;
        break;
    case 0x0D: /* CR */
        t->cx = 0;
        t->pending_wrap = false;
        break;
    case 0x0E: /* SO — shift out: activate G1 */
        t->gl = 1;
        break;
    case 0x0F: /* SI — shift in: activate G0 */
        t->gl = 0;
        break;
    default: break;
    }
}

/* The glyph a printed code point stores. U+FDD0..U+FDEF are noncharacters
 * that the display uses for its own wide-character box, so remote text
 * never stores them. Above the BMP only the width survives (stage 1). */
static inline uint16_t store_glyph(uint32_t cp)
{
    if (cp > 0xFFFFu || (cp >= 0xFDD0u && cp <= 0xFDEFu)) return 0xFFFDu;
    return (uint16_t)cp;
}

static void do_print_span_irm(tsm_t *t, const uint32_t *cps, int count)
{
    for (int i = 0; i < count; i++) {
        uint32_t cp = cps[i];
        if (cp < 0x80u) {
            put_glyph(t, charset_xlat(t->g[t->gl], (uint8_t)cp), 1);
            continue;
        }
        int w = tsm_wcwidth(cp);
        if (w > 0) put_glyph(t, store_glyph(cp), w);
    }
}

/* Batched print. SGR state and the active charset cannot change mid-span:
 * every ESC and SO/SI flushes the parser's print buffer first. Runs of
 * one-column glyphs go out as row segments, one template copy per cell.
 * Wide and zero-width code points, and insert mode, go through
 * put_glyph(). Code points below TSM_WIDTH_ONE_BELOW skip the width
 * lookup. */
static inline void do_print_span(tsm_t *t, const uint32_t *cps, int count)
{
    if (t->mode.irm) { do_print_span_irm(t, cps, count); return; }

    const int  cols = t->cols;
    const bool gfx  = (t->g[t->gl] == CHARSET_DEC_GFX);
    tsm_cell_t tmpl = { .cp = 0, .fg = t->fg, .bg = t->bg,
                        .attrs = t->attrs, .attrs2 = t->attrs2 };

    int i = 0;
    while (i < count) {
        if (cps[i] >= TSM_WIDTH_ONE_BELOW) {
            int w = tsm_wcwidth(cps[i]);
            if (w != 1) {
                if (w == 2) put_glyph(t, store_glyph(cps[i]), 2);
                i++;
                continue;
            }
        }
        if (t->pending_wrap) do_wrap(t);
        const int cx = t->cx;
        const int cy = t->cy;
        int lim = count - i;
        if (lim > cols - cx) lim = cols - cx;
        int run = 1;
        while (run < lim && (cps[i + run] < TSM_WIDTH_ONE_BELOW ||
                             tsm_wcwidth(cps[i + run]) == 1))
            run++;
        split_pairs(t, cy, cx, cx + run - 1);

        tsm_cell_t *c = cell_at(t, cx, cy);
        for (int k = 0; k < run; k++) {
            uint32_t cp = cps[i + k];
            if (cp < 0x80u)
                tmpl.cp = gfx ? charset_xlat(CHARSET_DEC_GFX, (uint8_t)cp)
                              : (uint16_t)cp;
            else
                tmpl.cp = store_glyph(cp);
            c[k] = tmpl;
        }
        mark_dirty(t, cy, cx, cx + run - 1);
        i += run;
        t->last_glyph = tmpl.cp;
        t->last_width = 1;

        /* cursor_advance, batched: past the last column the cursor parks at
         * cols-1; with DECAWM the wrap stays pending until the next cell. */
        if (cx + run < cols) {
            t->cx = cx + run;
        } else {
            t->cx = cols - 1;
            if (t->mode.decawm) t->pending_wrap = true;
        }
    }
}

#ifdef CONFIG_VTERM_BENCH
#define TSM_BENCH_T0()      uint32_t __bt0 = esp_cpu_get_cycle_count()
#define TSM_BENCH_ADD(field) (s_tsm_bench.field += (esp_cpu_get_cycle_count() - __bt0))
#else
#define TSM_BENCH_T0()      ((void)0)
#define TSM_BENCH_ADD(field) ((void)0)
#endif

static void on_print(const uint32_t *cps, int ncp, void *user)
{
    TSM_BENCH_T0();
    do_print_span((tsm_t *)user, cps, ncp);
    TSM_BENCH_ADD(print_cycles);
}
static void on_c0(uint8_t byte, void *user)
{
    TSM_BENCH_T0();
    ((tsm_t *)user)->last_glyph = 0;
    do_c0((tsm_t *)user, byte);
    TSM_BENCH_ADD(c0_cycles);
}
static void on_esc(uint8_t intermediate, uint8_t final, void *user)
{
    TSM_BENCH_T0();
    ((tsm_t *)user)->last_glyph = 0;
    do_esc((tsm_t *)user, intermediate, final);
    TSM_BENCH_ADD(other_cycles);
}
static void on_csi(uint8_t prefix, uint8_t intermediate, uint8_t final,
                   const int32_t *params, int nparams, void *user)
{
    TSM_BENCH_T0();
    if (prefix || intermediate || (final != 'b' && final != 'm'))
        ((tsm_t *)user)->last_glyph = 0;
    do_csi((tsm_t *)user, prefix, intermediate, final, params, nparams);
    TSM_BENCH_ADD(csi_cycles);
}
/* XTGETTCAP (DCS + q names ST). The capabilities that tell a program
 * about truecolor, each answered with a fixed reply. A name not in the
 * table gets no reply, so no answer carries bytes the remote sent. */
static const struct { const char *hex; const char *value; } s_tcaps[] = {
    { "5463",           NULL },                             /* Tc      */
    { "524742",         NULL },                             /* RGB     */
    { "73657472676266", "\\E[38;2;%p1%d;%p2%d;%p3%dm" },    /* setrgbf */
    { "73657472676262", "\\E[48;2;%p1%d;%p2%d;%p3%dm" },    /* setrgbb */
};

static bool hex_name_is(const char *name, int len, const char *hex)
{
    if ((int)strlen(hex) != len) return false;
    for (int i = 0; i < len; i++) {
        const char c = name[i] >= 'a' && name[i] <= 'f' ? (char)(name[i] - 32)
                                                        : name[i];
        if (c != hex[i]) return false;
    }
    return true;
}

static void do_xtgettcap(tsm_t *t, const char *data, int len)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int at = 0; at <= len; ) {
        int end = at;
        while (end < len && data[end] != ';') end++;
        for (size_t k = 0; k < sizeof s_tcaps / sizeof s_tcaps[0]; k++) {
            if (!hex_name_is(data + at, end - at, s_tcaps[k].hex)) continue;
            char buf[128];
            int n = snprintf(buf, sizeof buf, "\x1bP1+r%s", s_tcaps[k].hex);
            const char *v = s_tcaps[k].value;
            if (v) {
                buf[n++] = '=';
                for (; *v; v++) {
                    buf[n++] = digits[(uint8_t)*v >> 4];
                    buf[n++] = digits[(uint8_t)*v & 15];
                }
            }
            buf[n++] = '\x1b';
            buf[n++] = '\\';
            send_response(t, buf, (size_t)n);
        }
        at = end + 1;
    }
}

static void on_osc(const uint8_t *data, int len, void *user)
{
    TSM_BENCH_T0();
    ((tsm_t *)user)->last_glyph = 0;
    do_osc((tsm_t *)user, data, len);
    TSM_BENCH_ADD(other_cycles);
}
static void on_dcs(uint8_t prefix, uint8_t intermediate, uint8_t final,
                   const int32_t *params, int nparams, void *user)
{
    (void)params; (void)nparams;
    tsm_t *t = (tsm_t *)user;
    t->last_glyph = 0;
    const uint8_t *data;
    int len;
    if (!vtparse_dcs_end(&t->vtp, &data, &len)) {
        t->dcs_tcap = prefix == 0 && intermediate == '+' && final == 'q';
        return;
    }
    if (t->dcs_tcap && data) do_xtgettcap(t, (const char *)data, len);
    t->dcs_tcap = false;
}

#undef TSM_BENCH_T0
#undef TSM_BENCH_ADD

static const vt_callbacks_t s_tsm_cb = {
    .print = on_print, .c0 = on_c0, .esc = on_esc,
    .csi   = on_csi,   .osc = on_osc, .dcs = on_dcs,
};

static void parser_init(tsm_t *t)
{
    vtparse_init(&t->vtp, &s_tsm_cb, t);
    vtparse_set_long_osc(&t->vtp, t->osc_long, TSM_OSC_LONG_MAX, "7501;");
}

/* Only task context touches tsm's own grids: tsm_feed on the SSH read task,
 * and the vterm dirty-row copy. The display ISR reads vterm's separate
 * internal bridge buffer instead, never these. So the two 24 KB grids live
 * in PSRAM (SPIRAM-first, internal fallback). The tsm_t struct and the
 * dirty array go the OTHER way. They hold the per-byte-hot parser state
 * (embedded vtparse_t, print buffer, cursor). In PSRAM every parsed byte
 * paid cache misses against the grids' traffic; ~1.3 KB of internal DRAM
 * buys that back. */
static void *tsm_calloc(size_t n, size_t sz)
{
    void *p = heap_caps_calloc(n, sz, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (!p) p = heap_caps_calloc(n, sz, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    return p;
}

static void *tsm_calloc_hot(size_t n, size_t sz)
{
    void *p = heap_caps_calloc(n, sz, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!p) p = heap_caps_calloc(n, sz, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    return p;
}

tsm_t *tsm_new(int cols, int rows, int sb_lines)
{
    if (cols <= 0 || rows <= 0) return NULL;

    tsm_t *t = (tsm_t *)tsm_calloc_hot(1, sizeof(tsm_t));
    if (!t) return NULL;

    t->cells     = (tsm_cell_t *)tsm_calloc((size_t)cols * (size_t)rows, sizeof(tsm_cell_t));
    t->alt_cells = (tsm_cell_t *)tsm_calloc((size_t)cols * (size_t)rows, sizeof(tsm_cell_t));
    t->dirty     = (tsm_row_dirty_t *)tsm_calloc_hot((size_t)rows, sizeof(tsm_row_dirty_t));

    if (!t->cells || !t->alt_cells || !t->dirty) { tsm_free(t); return NULL; }

    /* Scrollback is a comfort, not a requirement: halve the request until it
     * fits rather than failing the terminal outright. A deck that comes up
     * with a shorter history beats one that will not come up. */
    for (int want = sb_lines; want > 0; want /= 2) {
        t->sb_cells = (tsm_cell_t *)tsm_calloc((size_t)want * (size_t)cols,
                                               sizeof(tsm_cell_t));
        if (t->sb_cells) { t->sb_max = want; break; }
    }

    t->cols = cols;
    t->rows = rows;

    t->fg = COLOR_DEFAULT_FG;
    t->bg = COLOR_DEFAULT_BG;

    t->mode.decawm  = true;
    t->mode.dectcem = true;

    t->scroll_top = 0;
    t->scroll_bot = rows - 1;

    t->g[0] = CHARSET_ASCII;
    t->g[1] = CHARSET_ASCII;
    t->gl   = 0;

    reset_cursor_slot(&t->saved);
    reset_cursor_slot(&t->alt_saved);

    erase_screen(t);
    tsm_clear_dirty(t);

    /* PSRAM only: without it a long report just arrives cut and drops. */
    t->osc_long = (uint8_t *)heap_caps_calloc(TSM_OSC_LONG_MAX + 1, 1,
                                              MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    parser_init(t);

    return t;
}

void tsm_free(tsm_t *t)
{
    if (!t) return;
    heap_caps_free(t->cells);
    heap_caps_free(t->alt_cells);
    heap_caps_free(t->sb_cells);
    heap_caps_free(t->dirty);
    heap_caps_free(t->osc_long);
    heap_caps_free(t);
}

void tsm_feed(tsm_t *t, const uint8_t *data, size_t len)
{
    vtparse_feed(&t->vtp, data, len);
}

const tsm_cell_t *tsm_row(const tsm_t *t, int row)
{
    if (t->sb_off <= 0)
        return &t->cells[phys_row(t, row) * t->cols];

    /* Scrolled back: the top sb_off rows come from history. The rest is the
     * live grid, shifted down by the same amount. */
    if (row < t->sb_off) {
        int i = t->sb_len - t->sb_off + row;
        int p = t->sb_head - t->sb_len + i;
        if (p < 0) p += t->sb_max;
        return &t->sb_cells[(size_t)p * (size_t)t->cols];
    }
    return &t->cells[phys_row(t, row - t->sb_off) * t->cols];
}

int tsm_sb_capacity(const tsm_t *t) { return t->sb_max; }
int tsm_sb_len(const tsm_t *t)    { return t->sb_len; }
int tsm_sb_offset(const tsm_t *t) { return t->sb_off; }

int tsm_sb_scroll(tsm_t *t, int delta)
{
    /* Alt-screen apps own the whole viewport; paging the primary screen's
     * history in behind them would show a mix of the two. */
    if (t->sb_max <= 0 || t->mode.decalt) return t->sb_off;

    int off = t->sb_off + delta;
    t->sb_off = clampi(off, 0, t->sb_len);
    return t->sb_off;
}

void tsm_sb_reset(tsm_t *t)
{
    t->sb_off = 0;
}

void tsm_cursor(const tsm_t *t, int *col, int *row, bool *visible)
{
    if (col)     *col     = t->cx;
    if (row)     *row     = t->cy;
    if (visible) *visible = t->mode.dectcem;
}

const tsm_row_dirty_t *tsm_dirty(const tsm_t *t)
{
    return t->dirty;
}

void tsm_clear_dirty(tsm_t *t)
{
    for (int r = 0; r < t->rows; r++) {
        t->dirty[r].l = TSM_DIRTY_L_CLEAN;
        t->dirty[r].r = TSM_DIRTY_R_CLEAN;
    }
}

int tsm_cols(const tsm_t *t) { return t->cols; }
int tsm_rows(const tsm_t *t) { return t->rows; }

void tsm_reset(tsm_t *t)
{
    parser_init(t);
    do_hard_reset(t);
}

bool tsm_app_cursor_keys(const tsm_t *t) { return t->mode.decckm; }
bool tsm_app_keypad(const tsm_t *t) { return t->mode.deckpam; }
bool tsm_alt_screen(const tsm_t *t) { return t->mode.decalt; }

uint8_t tsm_kitty_flags(const tsm_t *t)
{
    const int s = t->mode.decalt ? 1 : 0;
    const uint8_t n = t->mode.kitty_n[s];
    return n ? t->mode.kitty[s][n - 1] : 0;
}

uint8_t tsm_mok_level(const tsm_t *t) { return t->mode.mok; }

bool tsm_sync_update(const tsm_t *t) { return t->mode.sync_update; }

void tsm_sync_update_end(tsm_t *t) { t->mode.sync_update = false; }

void tsm_sync_counts(const tsm_t *t, uint32_t *bsu, uint32_t *esu)
{
    if (bsu) *bsu = t->sync_bsu;
    if (esu) *esu = t->sync_esu;
}

void tsm_bench_get(tsm_bench_t *out)
{
    if (!out) return;
#ifdef CONFIG_VTERM_BENCH
    *out = s_tsm_bench;
#else
    memset(out, 0, sizeof(*out));
#endif
}

void tsm_bench_reset(void)
{
#ifdef CONFIG_VTERM_BENCH
    memset(&s_tsm_bench, 0, sizeof(s_tsm_bench));
#endif
}

/* ── Snapshots (docs/mosh.md, "Screens: a snapshot ring") ────────────────── */

#define TSM_SNAP_MAGIC 0x50414E53u   /* "SNAP" */

typedef struct {
    uint32_t          magic;
    int32_t           cols, rows;
    int32_t           cx, cy;
    int32_t           scroll_top, scroll_bot;
    int32_t           gl;
    charset_id_t      g[2];
    uint16_t          fg, bg;
    uint16_t          last_glyph;
    uint8_t           last_width;
    uint8_t           attrs, attrs2;
    bool              pending_wrap;
    tsm_cursor_save_t saved;
    tsm_mode_t        mode;
} tsm_snap_hdr_t;

size_t tsm_snap_size(int cols, int rows)
{
    return sizeof(tsm_snap_hdr_t) + (size_t)cols * (size_t)rows * sizeof(tsm_cell_t);
}

void tsm_save(const tsm_t *t, void *snap)
{
    tsm_snap_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.magic        = TSM_SNAP_MAGIC;
    h.cols         = t->cols;
    h.rows         = t->rows;
    h.cx           = t->cx;
    h.cy           = t->cy;
    h.scroll_top   = t->scroll_top;
    h.scroll_bot   = t->scroll_bot;
    h.gl           = t->gl;
    h.g[0]         = t->g[0];
    h.g[1]         = t->g[1];
    h.fg           = t->fg;
    h.bg           = t->bg;
    h.last_glyph   = t->last_glyph;
    h.last_width   = t->last_width;
    h.attrs        = t->attrs;
    h.attrs2       = t->attrs2;
    h.pending_wrap = t->pending_wrap;
    h.saved        = t->saved;
    h.mode         = t->mode;
    h.mode.decalt  = false;
    memcpy(snap, &h, sizeof(h));

    tsm_cell_t *out = (tsm_cell_t *)((uint8_t *)snap + sizeof(h));
    for (int r = 0; r < t->rows; r++)
        memcpy(out + (size_t)r * t->cols, row_ptr((tsm_t *)t, r),
               (size_t)t->cols * sizeof(tsm_cell_t));
}

tsm_cell_t *tsm_snap_cells(void *snap)
{
    return (tsm_cell_t *)((uint8_t *)snap + sizeof(tsm_snap_hdr_t));
}

const tsm_cell_t *tsm_snap_cells_ro(const void *snap)
{
    return (const tsm_cell_t *)((const uint8_t *)snap + sizeof(tsm_snap_hdr_t));
}

void tsm_snap_cursor(const void *snap, int *row, int *col)
{
    tsm_snap_hdr_t h;
    memcpy(&h, snap, sizeof(h));
    *row = h.cy;
    *col = h.cx;
}

void tsm_snap_set_cursor(void *snap, int row, int col)
{
    tsm_snap_hdr_t h;
    memcpy(&h, snap, sizeof(h));
    h.cy = row;
    h.cx = col;
    h.pending_wrap = false;
    memcpy(snap, &h, sizeof(h));
}

void tsm_snap_pen(const void *snap, tsm_cell_t *pen)
{
    tsm_snap_hdr_t h;
    memcpy(&h, snap, sizeof(h));
    *pen = (tsm_cell_t){ .cp = ' ', .fg = h.fg, .bg = h.bg,
                         .attrs = h.attrs, .attrs2 = h.attrs2 };
}

bool tsm_load(tsm_t *t, const void *snap)
{
    tsm_snap_hdr_t h;
    memcpy(&h, snap, sizeof(h));
    if (h.magic != TSM_SNAP_MAGIC || h.cols != t->cols || h.rows != t->rows)
        return false;

    if (t->mode.decalt) {
        swap_grids(t);
        for (int r = 0; r < t->rows; r++) mark_row_dirty(t, r);
    }
    const tsm_cell_t *in = (const tsm_cell_t *)((const uint8_t *)snap + sizeof(h));
    const size_t row_bytes = (size_t)t->cols * sizeof(tsm_cell_t);
    for (int r = 0; r < t->rows; r++) {
        tsm_cell_t *dst = row_ptr(t, r);
        const tsm_cell_t *src = in + (size_t)r * t->cols;
        if (memcmp(dst, src, row_bytes) != 0) {
            memcpy(dst, src, row_bytes);
            mark_row_dirty(t, r);
        }
    }

    t->cx           = h.cx;
    t->cy           = h.cy;
    t->scroll_top   = h.scroll_top;
    t->scroll_bot   = h.scroll_bot;
    t->gl           = h.gl;
    t->g[0]         = h.g[0];
    t->g[1]         = h.g[1];
    t->fg           = h.fg;
    t->bg           = h.bg;
    t->last_glyph   = h.last_glyph;
    t->last_width   = h.last_width;
    t->attrs        = h.attrs;
    t->attrs2       = h.attrs2;
    t->pending_wrap = h.pending_wrap;
    t->saved        = h.saved;
    t->mode         = h.mode;
    parser_init(t);
    return true;
}
