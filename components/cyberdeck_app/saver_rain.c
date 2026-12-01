/*
 * saver_rain.c - braille digital rain that paints the wall clock.
 *
 * Digits start as black holes in the rain. Each head that strikes a
 * stroke settles as a wet blue cell, about 10 s to paint. In the last
 * 10 s of a cycle the rain scrubs the paint off. The block then hops to
 * a fresh spot. A grid too small for the block shows the time as a chip.
 */

#include "app_internal.h"
#include "app_saver.h"
#include "app_widgets.h"

#include <string.h>

/* One font pixel = 2x2 cells: "HH:MM" spans 544x224 px on the panel. */
#define CLK_SX   2
#define CLK_SY   2
#define CLK_W    (SAVER_CLK_W * CLK_SX)      /* 68 cells wide */
#define CLK_H    (SAVER_CLK_H * CLK_SY)      /* 14 cells tall */
#define CLK_WASH 100                         /* frames of wash-off */

typedef struct {
    uint8_t     head[SAVER_MAX_W];      /* head row of each column    */
    uint8_t     sp_ttl[SAVER_MAX_W];    /* splash frames left         */
    uint8_t     sp_row[SAVER_MAX_W];    /* row the splash plays on    */
    uint8_t     glow[CLK_H][CLK_W];     /* afterglow of a struck cell */
    saver_clk_t ck;
    int         ox, oy;                 /* top-left cell of the block */
    uint32_t    hop_seen;
} rain_t;

/* Is cell (x,y) inside a lit font pixel of the big clock? */
static bool clk_mask(const rain_t *r, int x, int y)
{
    const int dx = x - r->ox, dy = y - r->oy;
    if (dx < 0 || dy < 0) return false;
    return saver_clk_px(&r->ck, dx / CLK_SX, dy / CLK_SY);
}

static void rain_start(void *st, uint32_t seed)
{
    (void)seed;
    rain_t *r = st;
    const int H = ui_rows();
    for (int c = 0; c < SAVER_MAX_W; c++)
        r->head[c] = (uint8_t)((c * 37u + 11u) % (unsigned)H);
    r->hop_seen = UINT32_MAX;
}

static void rain_render(void *st, uint32_t frame)
{
    (void)frame;
    rain_t *r = st;
    const int W = ui_cols() > SAVER_MAX_W ? SAVER_MAX_W : ui_cols();
    const int H = ui_rows();

    const bool have_clk = saver_clk_read(&r->ck);
    const bool big = have_clk && ui_cols() >= CLK_W + 4 && H >= CLK_H + 4;
    if (big) {
        /* A fresh spot every cycle. */
        const uint32_t hop = app.anim_frame / SAVER_CYCLE;
        if (hop != r->hop_seen) {
            r->hop_seen = hop;
            saver_spot(hop, CLK_W, CLK_H, &r->ox, &r->oy);
            /* The splashes and the wet spots end with the move. */
            memset(r->sp_ttl, 0, sizeof r->sp_ttl);
            memset(r->glow, 0, sizeof r->glow);
        }
    }

    /* Ten seconds are enough for every head to visit every row: the
     * slowest columns wrap in 9 s. The block is bare by the hop. */
    const bool washing = big &&
        app.anim_frame % SAVER_CYCLE >= SAVER_CYCLE - CLK_WASH;

    for (int c = 0; c < W; c++) {
        if (app.anim_frame % ((c % 3) + 1) == 0) {     /* three fall speeds */
            r->head[c] = (uint8_t)((r->head[c] + 1) % (unsigned)H);
            /* A head that lands on the top edge of a stroke throws up a
             * splash. Rain falls through a stroke scrubbed bare. */
            if (big && r->head[c] > 0 && r->sp_ttl[c] == 0
                && clk_mask(r, c, r->head[c])
                && !clk_mask(r, c, r->head[c] - 1)
                && (!washing || r->glow[r->head[c] - r->oy][c - r->ox])) {
                r->sp_ttl[c] = 3;
                r->sp_row[c] = (uint8_t)(r->head[c] - 1);
            }
        }
        for (int k = 0; k < 6; k++) {                /* head + 5-cell trail */
            const int y = (r->head[c] - k + H) % H;
            if (big && clk_mask(r, c, y)) {
                uint8_t *gl = &r->glow[y - r->oy][c - r->ox];
                if (!washing) {          /* the rain paints the numerals */
                    if (k == 0) *gl = 4; /* a head glints, then stays wet */
                    continue;
                }
                if (k == 0) *gl = 0;     /* a washing head clears the cell */
                if (*gl) continue;       /* the paint left hides the rain */
            }
            ui_pen(k == 0 ? OVERLAY_COL_WHITE
                 : k <= 2 ? OVERLAY_COL_GREEN : OVERLAY_COL_BLUE);
            ui_putch(c, y, braille_noise((uint32_t)c * 31u
                                         + (uint32_t)y * 17u
                                         + (app.anim_frame >> 1)), 0);
        }
    }

    /* A struck cell glints (glow 4 to 2), then settles at 1: a wet blue
     * pixel that stays until a washing head scrubs it. */
    for (int y = 0; big && y < CLK_H; y++) {
        for (int x = 0; x < CLK_W; x++) {
            const uint8_t g = r->glow[y][x];
            if (!g || !clk_mask(r, r->ox + x, r->oy + y)) continue;
            if (g > 1) r->glow[y][x]--;
            ui_pen(OVERLAY_COL_BLUE);
            ui_putch(r->ox + x, r->oy + y,
                     g >= 3 ? UI_SHADE2 : UI_SHADE1, 0);
        }
    }

    /* Splashes draw over the rain: impact, bounce, sideways droplets. */
    for (int c = 0; big && c < W; c++) {
        if (!r->sp_ttl[c]) continue;
        const int row = r->sp_row[c];
        switch (r->sp_ttl[c]--) {
        /* A colon blink or a new minute can move a stroke under the
         * cell. Check the mask again and skip the frame then. */
        case 3:
            ui_pen(OVERLAY_COL_WHITE);
            if (!clk_mask(r, c, row)) ui_putch(c, row, 0x28C0, 0);
            break;
        case 2:
            ui_pen(OVERLAY_COL_GREEN);
            if (!clk_mask(r, c, row)) ui_putch(c, row, 0x2812, 0);
            break;
        default:
            ui_pen(OVERLAY_COL_BLUE);
            if (c > 0 && !clk_mask(r, c - 1, row))
                ui_putch(c - 1, row, 0x2840, 0);
            if (c + 1 < W && !clk_mask(r, c + 1, row))
                ui_putch(c + 1, row, 0x2880, 0);
            break;
        }
    }

    /* Too small for the block: the time floats through the rain as a
     * chip and hops every 10 s. */
    if (have_clk && !big) {
        char clk[8];
        if (clock_str(clk, sizeof clk)) {
            const uint32_t h = (app.anim_frame / 100) * 2654435761u;
            const int cx = 2 + (int)(h % (uint32_t)(ui_cols() - 12));
            const int cy = 1 + (int)((h >> 10) % (uint32_t)(ui_rows() - 2));
            ui_pen(OVERLAY_COL_WHITE);
            ui_chip(cx, cy, 0, clk, 0, 0);
        }
    }
}

const saver_def_t saver_rain = {
    .name = "rain", .blurb = "paints the clock",
    .state_size = sizeof(rain_t),
    .start = rain_start, .render = rain_render,
};
