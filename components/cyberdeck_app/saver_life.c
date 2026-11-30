/*
 * saver_life.c - Conway's Life, seeded by the wall clock.
 *
 * The field has two square pixels to a cell, drawn with half blocks.
 * Every ten seconds the time lands on it as a block of live pixels. It
 * holds still long enough to read. Then the rules take it, and the
 * digits boil away into gliders and ash. With no time yet, a patch of
 * random pixels lands in its place.
 *
 * A pixel dies of old age: a still pattern must not stay lit.
 */

#include "app_saver.h"
#include "cyberdeck_ui.h"

#define LW SAVER_MAX_W              /* pixels across: one a cell */
#define LH (SAVER_MAX_H * 2)        /* pixels down: two a cell   */

#define LIFE_TURN 100       /* frames between two stamps        */
#define LIFE_HOLD 35        /* frames a stamp stays whole       */
#define LIFE_OLD  120       /* generations one pixel may live   */

typedef struct {
    uint8_t     a[LH][LW];  /* age of a live pixel; 0 is a dead one */
    uint8_t     b[LH][LW];
    saver_clk_t ck;
    uint32_t    rng, turn;
    int         hx, hy, hw, hh;     /* the held box, in pixels */
    bool        held;
    bool        flip;               /* the live field is b */
} life_t;

static uint8_t (*field(life_t *l))[LW]
{
    return l->flip ? l->b : l->a;
}

static void life_start(void *st, uint32_t seed)
{
    life_t *l = st;
    l->rng = seed;
    l->turn = UINT32_MAX;
    /* The first stamp lands among life, not on an empty field. */
    for (int y = 0; y < LH; y++)
        for (int x = 0; x < LW; x++)
            l->a[y][x] = (saver_rand(&l->rng) & 3) == 0;
}

/* Land the time on a field of @p W by @p H pixels, or a patch of soup. */
static void stamp(life_t *l, int W, int H)
{
    uint8_t (*g)[LW] = field(l);
    l->held = false;
    if (!saver_clk_read(&l->ck)) {
        const int w = W / 3, h = H / 3;
        const int x0 = (int)(saver_rand(&l->rng) % (uint32_t)(W - w));
        const int y0 = (int)(saver_rand(&l->rng) % (uint32_t)(H - h));
        for (int y = y0; y < y0 + h; y++)
            for (int x = x0; x < x0 + w; x++)
                g[y][x] = (saver_rand(&l->rng) & 7) < 3;
        return;
    }
    l->ck.colon_on = true;

    /* k pixels to a font pixel, and a moat of one dead pixel around. */
    const int k = W >= SAVER_CLK_W * 2 + 4 ? 2 : 1;
    const int box_w = SAVER_CLK_W * k + 2, box_h = SAVER_CLK_H * k + 2;
    if (box_w > W || box_h > H) return;
    l->hx = (int)(saver_rand(&l->rng) % (uint32_t)(W - box_w + 1));
    l->hy = (int)(saver_rand(&l->rng) % (uint32_t)(H - box_h + 1));
    l->hw = box_w;
    l->hh = box_h;
    l->held = true;
    for (int y = 0; y < box_h; y++)
        for (int x = 0; x < box_w; x++)
            g[l->hy + y][l->hx + x] = x >= 1 && y >= 1 &&
                saver_clk_px(&l->ck, (x - 1) / k, (y - 1) / k);
}

/* One generation on a field that wraps at its edges. The held box does
 * not change. */
static void step(life_t *l, int W, int H)
{
    uint8_t (*src)[LW] = field(l);
    uint8_t (*dst)[LW] = l->flip ? l->a : l->b;
    for (int y = 0; y < H; y++) {
        const uint8_t *up = src[y ? y - 1 : H - 1];
        const uint8_t *me = src[y];
        const uint8_t *dn = src[y + 1 < H ? y + 1 : 0];
        const bool row_held = l->held && y >= l->hy && y < l->hy + l->hh;
        for (int x = 0; x < W; x++) {
            const uint8_t age = me[x];
            if (row_held && x >= l->hx && x < l->hx + l->hw) {
                dst[y][x] = age;
                continue;
            }
            const int xl = x ? x - 1 : W - 1, xr = x + 1 < W ? x + 1 : 0;
            const int n = !!up[xl] + !!up[x] + !!up[xr] + !!me[xl] +
                          !!me[xr] + !!dn[xl] + !!dn[x] + !!dn[xr];
            if (age)
                dst[y][x] = ((n == 2 || n == 3) && age < LIFE_OLD)
                            ? (uint8_t)(age + 1) : 0;
            else
                dst[y][x] = n == 3;
        }
    }
    l->flip = !l->flip;
}

static void life_render(void *st, uint32_t frame)
{
    life_t *l = st;
    const int W = ui_cols() > SAVER_MAX_W ? SAVER_MAX_W : ui_cols();
    const int CH = ui_rows() > SAVER_MAX_H ? SAVER_MAX_H : ui_rows();
    const int H = CH * 2;
    if (frame / LIFE_TURN != l->turn) {
        l->turn = frame / LIFE_TURN;
        stamp(l, W, H);
    }
    if (l->held && frame % LIFE_TURN >= LIFE_HOLD) {
        /* Let go, and half of the pixels die first. A solid block is
         * gone in a few generations. This soup boils for long. */
        l->held = false;
        uint8_t (*g)[LW] = field(l);
        for (int y = l->hy; y < l->hy + l->hh; y++)
            for (int x = l->hx; x < l->hx + l->hw; x++)
                if (saver_rand(&l->rng) & 1) g[y][x] = 0;
    }
    step(l, W, H);

    uint8_t (*g)[LW] = field(l);
    for (int cy = 0; cy < CH; cy++) {
        for (int x = 0; x < W; x++) {
            const uint8_t top = g[cy * 2][x], low = g[cy * 2 + 1][x];
            if (!top && !low) continue;
            const uint8_t old = top > low ? top : low;
            const bool in_box = l->held &&
                x >= l->hx && x < l->hx + l->hw &&
                cy * 2 + 1 >= l->hy && cy * 2 < l->hy + l->hh;
            /* The time is amber. A cell cools from white as it ages, so
             * the busy parts are the bright ones. */
            ui_pen(in_box    ? OVERLAY_COL_AMBER
                 : old <= 2  ? OVERLAY_COL_WHITE
                 : old <= 8  ? OVERLAY_COL_CYAN
                 : old <= 30 ? OVERLAY_COL_GREEN
                 : old <= 80 ? OVERLAY_COL_BLUE
                             : OVERLAY_COL_MAGENTA);
            ui_putch(x, cy, saver_quad((top ? 3 : 0) | (low ? 12 : 0)), 0);
        }
    }
}

const saver_def_t saver_life = {
    .name = "life", .blurb = "eats the clock",
    .state_size = sizeof(life_t),
    .start = life_start, .render = life_render,
};
