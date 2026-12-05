/*
 * termstate — internal terminal model
 *
 * Not part of the public API; included only by termstate.c.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "tsm.h"
#include "vtparse.h"
#include "charsets.h"
#include "color.h"

#include "esp_heap_caps.h"

typedef struct {
    int          col;
    int          row;
    uint8_t      attrs;
    uint8_t      attrs2;
    uint16_t     fg;
    uint16_t     bg;
    charset_id_t g0;
    charset_id_t g1;
    int          gl;   /* active GL index: 0=G0, 1=G1 */
} tsm_cursor_save_t;

typedef struct {
    bool lnm;        /* LNM — line feed / new line mode          */
    bool irm;        /* IRM — insert / replace mode              */
    bool decom;      /* DECOM — origin mode (scroll region)      */
    bool decawm;     /* DECAWM — auto-wrap mode (default on)     */
    bool dectcem;    /* DECTCEM — cursor visible (default on)    */
    bool decalt;     /* DECALT — alt screen active               */
    bool decckm;     /* DECCKM — application cursor key mode     */
    bool deckpam;    /* DECKPAM — application keypad mode        */
    bool bracketed;  /* bracketed paste mode (stub)              */
    bool mouse_x10;  /* mouse X10 reporting (stub)               */
    bool mouse_btn;  /* mouse button reporting (stub)            */
    bool sync_update;  /* ?2026 — synchronized output: freeze renderer */
    /* Key reporting the remote asked for (docs/keyboard.md). */
    uint8_t mok;                          /* xterm modifyOtherKeys, 0-2 */
    uint8_t kitty[2][TSM_KITTY_DEPTH];    /* flag stacks: main, alt     */
    uint8_t kitty_n[2];
    uint16_t saved_mask;  /* XTSAVE: the saveable modes holding a value */
    uint16_t saved_vals;
} tsm_mode_t;

/* An OSC 7501 report is at most 4096 bytes in all, so its text fits. */
#define TSM_OSC_LONG_MAX 4096

struct tsm_s {
    int cols;
    int rows;

    /* Primary and alternate screen cell grids (heap-allocated) */
    tsm_cell_t *cells;      /* active screen — cols*rows */
    tsm_cell_t *alt_cells;  /* alt screen   — cols*rows */

    /* Row ring: logical row r lives at physical row (r + base) % rows.
     * Full-region scrolls rotate base instead of memmoving the grid
     * (23 KB of PSRAM traffic per scrolled line at 100x30). base belongs
     * to the ACTIVE grid, alt_base to the inactive one — they swap
     * together with the cells/alt_cells pointer swap, always. */
    int base;
    int alt_base;

    /* Rows evicted off the top of the PRIMARY screen, newest last. Alt-screen
     * scrolls never feed it. A full-screen app repainting itself is not
     * history, and would bury the shell output worth scrolling back to.
     *
     * sb_off is the VIEW, not storage. Only tsm_row() reads it, so the parser
     * and the renderer stay unaware the ring exists. */
    tsm_cell_t *sb_cells;    /* sb_max * cols, NULL when disabled */
    int         sb_max;      /* capacity in rows (0 = scrollback off) */
    int         sb_len;      /* rows currently stored (<= sb_max)     */
    int         sb_head;     /* next write slot                       */
    int         sb_off;      /* view offset above live (<= sb_len)    */

    /* Dirty tracking */
    tsm_row_dirty_t *dirty;  /* rows entries */

    /* ?2026 BSU/ESU arrivals since reset. The renderer times each hold
     * from its own BSU and tells a late ESU from a lost one. */
    uint32_t sync_bsu;
    uint32_t sync_esu;

    /* Cursor */
    int  cx;            /* cursor column (0-based) */
    int  cy;            /* cursor row    (0-based) */
    bool pending_wrap;  /* next print triggers newline (auto-wrap pending) */

    uint16_t last_glyph; /* REP source; zero when no graphic is available */
    uint8_t  last_width; /* columns last_glyph took: 1 or 2 */

    /* Current SGR state */
    uint8_t  attrs;
    uint8_t  attrs2;
    uint16_t fg;
    uint16_t bg;

    /* Character sets */
    charset_id_t g[2];   /* G0, G1 */
    int          gl;     /* active: 0=G0, 1=G1 */

    /* Scroll region (row indices, inclusive, 0-based) */
    int scroll_top;
    int scroll_bot;

    /* DECSC/DECRC slots, one per screen. ?1049 saves into the primary one. */
    tsm_cursor_save_t saved;
    tsm_cursor_save_t alt_saved;

    /* Mode flags */
    tsm_mode_t mode;

    /* VT parser */
    vtparse_t vtp;
    bool      dcs_tcap;   /* the open DCS hooked as XTGETTCAP (+q) */

    /* Response callback (DA1, DSR, CPR) */
    tsm_response_fn_t response_cb;
    void             *response_user;

    /* Bell callback */
    tsm_bell_fn_t     bell_cb;
    void             *bell_user;

    /* Host message callback (title, notifications) */
    tsm_msg_fn_t      msg_cb;
    void             *msg_user;

    /* OSC 7501 strings outrun the parser's own buffer (in PSRAM, may be
     * NULL: longer reports then arrive cut and drop). */
    uint8_t          *osc_long;
};

/* ── Internal helpers (used only within termstate.c) ─────────────────────── */

/* Clamp integer value to [lo, hi]. */
static inline int clampi(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}
