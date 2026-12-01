/*
 * saver_fire.c - the wall clock burns.
 *
 * The strokes of the digits are the fuel. A fuse runs along the block
 * and the digits burn white-hot under their flames. Then the fuel runs
 * out and they fade to embers. The next cycle lights the clock at a
 * fresh spot. With no time yet, the fire runs along the bottom row in
 * waves.
 */

#include "app_saver.h"
#include "cyberdeck_ui.h"

#include <string.h>

#define FIRE_FUSE   30      /* frames for the fuse to cross the block */
#define FIRE_DIE    230     /* the fuel starts to run out             */
#define FIRE_OUT    275     /* no fuel left: the flames die down      */
#define FIRE_EMBERS 16

typedef struct { uint8_t x, y, ttl; } ember_t;

typedef struct {
    uint8_t     heat[SAVER_MAX_H][SAVER_MAX_W];
    ember_t     ember[FIRE_EMBERS];
    saver_clk_t ck;
    uint32_t    rng, cycle;
    int         ox, oy, sc;     /* block origin; cells per font pixel */
    bool        clk;            /* this cycle burns the clock         */
} fire_t;

/* Heat to glyph and colour, sixteen steps from a red haze to amber. A
 * flame is never a white cell: white is for the strokes, so the time
 * stays readable under the fire. */
static const struct { uint8_t pen; uint16_t cp; } RAMP[16] = {
    { 0, 0 },
    { OVERLAY_COL_RED,   UI_SHADE1 }, { OVERLAY_COL_RED,   UI_SHADE1 },
    { OVERLAY_COL_RED,   UI_SHADE2 }, { OVERLAY_COL_RED,   UI_SHADE2 },
    { OVERLAY_COL_RED,   UI_SHADE3 }, { OVERLAY_COL_RED,   UI_SHADE3 },
    { OVERLAY_COL_RED,   UI_BLOCK  }, { OVERLAY_COL_RED,   UI_BLOCK  },
    { OVERLAY_COL_AMBER, UI_SHADE2 }, { OVERLAY_COL_AMBER, UI_SHADE2 },
    { OVERLAY_COL_AMBER, UI_SHADE2 }, { OVERLAY_COL_AMBER, UI_SHADE3 },
    { OVERLAY_COL_AMBER, UI_SHADE3 }, { OVERLAY_COL_AMBER, UI_SHADE3 },
    { OVERLAY_COL_AMBER, UI_SHADE3 },
};

static void fire_start(void *st, uint32_t seed)
{
    fire_t *f = st;
    f->rng = seed;
    f->cycle = UINT32_MAX;
}

/* A triangle wave: 0 to 255 and back over 256 steps. */
static int tri(uint32_t a)
{
    a &= 255;
    return a < 128 ? (int)a * 2 : 510 - (int)a * 2;
}

/* Fuel left in the strokes at frame @p t of the cycle, 0 to 255. */
static int fuel_at(uint32_t t)
{
    if (t < FIRE_DIE) return 255;
    if (t >= FIRE_OUT) return 0;
    return 255 - (int)(t - FIRE_DIE) * 255 / (FIRE_OUT - FIRE_DIE);
}

/* Is cell (x,y) a stroke the fuse has reached? */
static bool stroke_at(const fire_t *f, uint32_t t, int x, int y)
{
    const int dx = x - f->ox, dy = y - f->oy;
    if (!f->clk || dx < 0 || dy < 0) return false;
    const int px = dx / f->sc;
    if (px > (int)t * SAVER_CLK_W / FIRE_FUSE) return false;
    return saver_clk_px(&f->ck, px, dy / f->sc);
}

static void fire_render(void *st, uint32_t frame)
{
    fire_t *f = st;
    const int W = ui_cols() > SAVER_MAX_W ? SAVER_MAX_W : ui_cols();
    const int H = ui_rows() > SAVER_MAX_H ? SAVER_MAX_H : ui_rows();
    const uint32_t t = frame % SAVER_CYCLE;
    const bool fresh = frame / SAVER_CYCLE != f->cycle;
    f->cycle = frame / SAVER_CYCLE;

    const bool have = saver_clk_read(&f->ck);
    if (fresh && have) {
        /* The block sits low: the flames need the rows above it. */
        f->sc = (W >= SAVER_CLK_W * 2 + 4 && H >= 24) ? 2 : 1;
        const int cw = SAVER_CLK_W * f->sc, ch = SAVER_CLK_H * f->sc;
        f->ox = 2 + (int)(saver_rand(&f->rng) % (uint32_t)(W - cw - 3));
        f->oy = H - ch - 1 - (int)(saver_rand(&f->rng) % 3);
    }
    if (fresh || !have) f->clk = have;
    const int fuel = f->clk ? fuel_at(t) : 0;

    /* Each cell takes the heat of a cell under it, less a random loss.
     * A taller grid loses less each row, so the flames keep their share
     * of the screen. */
    const uint32_t loss = 1400u / (uint32_t)H;
    for (int y = 0; y < H - 1; y++) {
        for (int x = 0; x < W; x++) {
            const uint32_t r = saver_rand(&f->rng);
            int sx = x + (int)(r % 3) - 1;
            if (sx < 0) sx = 0;
            if (sx >= W) sx = W - 1;
            const int h = f->heat[y + 1][sx] - (int)((r >> 8) % loss);
            f->heat[y][x] = (uint8_t)(h > 0 ? h : 0);
        }
    }
    memset(f->heat[H - 1], 0, (size_t)W);

    if (f->clk) {
        const int cw = SAVER_CLK_W * f->sc, ch = SAVER_CLK_H * f->sc;
        for (int y = f->oy; y < f->oy + ch && y < H; y++) {
            for (int x = f->ox; x < f->ox + cw && x < W; x++) {
                if (!stroke_at(f, t, x, y)) continue;
                const int h = fuel * 3 / 4 - (int)(saver_rand(&f->rng) % 48);
                if (h > f->heat[y][x]) f->heat[y][x] = (uint8_t)h;
            }
        }
    } else {
        /* Two waves cross on the bottom row. A cell burns only while
         * their sum is high, so every cell goes dark between crests. */
        for (int x = 0; x < W; x++) {
            const int v = (tri((uint32_t)x * 6 + frame * 5) +
                           tri((uint32_t)x * 9 - frame * 3)) / 2;
            if (v <= 120) continue;
            int h = (v - 120) * 2 + (int)(saver_rand(&f->rng) % 40);
            f->heat[H - 1][x] = (uint8_t)(h > 255 ? 255 : h);
        }
    }

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const int h = f->heat[y][x];
            if (fuel >= 64 && stroke_at(f, t, x, y)) {
                /* A stroke with fuel is a solid cell: white-hot, then
                 * amber and red as the fuel runs out. */
                ui_pen(fuel >= 190 ? OVERLAY_COL_WHITE
                     : fuel >= 120 ? OVERLAY_COL_AMBER : OVERLAY_COL_RED);
                ui_putch(x, y, UI_BLOCK, 0);
                continue;
            }
            if (h < 16) continue;
            ui_pen(RAMP[h >> 4].pen);
            ui_putch(x, y, RAMP[h >> 4].cp, 0);
        }
    }

    /* Embers: a warm cell now and then lets one dot go. It climbs past
     * the flames and goes out. */
    for (int i = 0; i < FIRE_EMBERS; i++) {
        ember_t *e = &f->ember[i];
        const uint32_t r = saver_rand(&f->rng);
        if (!e->ttl) {
            const int x = (int)(r % (uint32_t)W);
            const int y = (int)((r >> 8) % (uint32_t)H);
            if (f->heat[y][x] < 48 || f->heat[y][x] > 160) continue;
            *e = (ember_t){ (uint8_t)x, (uint8_t)y,
                            (uint8_t)(10 + ((r >> 16) % 16)) };
            continue;
        }
        e->ttl--;
        if (r & 0x100) {
            if (e->y == 0) { e->ttl = 0; continue; }
            e->y--;
            if ((r & 3) == 0 && e->x > 0) e->x--;
            if ((r & 3) == 1 && e->x + 1 < W) e->x++;
        }
        if (f->heat[e->y][e->x] >= 16) continue;
        ui_pen(e->ttl > 6 ? OVERLAY_COL_AMBER : OVERLAY_COL_RED);
        ui_putch(e->x, e->y, saver_quad(1u << ((r >> 4) & 3)), 0);
    }
}

const saver_def_t saver_fire = {
    .name = "fire", .blurb = "burns the clock",
    .state_size = sizeof(fire_t),
    .start = fire_start, .render = fire_render,
};
