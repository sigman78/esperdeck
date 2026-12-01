/*
 * saver_snow.c - snow that settles on the wall clock.
 *
 * Flakes fall and drift with the wind. They pile up on the strokes of
 * the clock and on the ground. Before the clock moves, its strokes
 * melt, their caps drop, and the ground sinks out of sight. With no
 * time yet, the snow falls on the ground alone.
 */

#include "app_saver.h"
#include "cyberdeck_ui.h"

#include <string.h>

#define FLAKES      300
#define SUB         16      /* position steps to a dot              */
#define MELT        248     /* the strokes thin out                 */
#define DROP        254     /* the strokes go and their caps fall   */
#define SINK        268     /* the ground sinks, one dot a frame    */
#define STEPS_MAX   4       /* steps that make up for lost frames   */

/* The snow lies on a field of dots, two across a cell and two down.
 * A dot draws as one quarter of a cell. */
#define PW (SAVER_MAX_W * 2)
#define PH (SAVER_MAX_H * 2)

typedef struct {
    int16_t x, y, vy;       /* in 1/SUB of a dot                    */
    uint8_t phase;          /* of its sway                          */
    bool    back;           /* far off: slow, dim, never settles    */
} flake_t;

typedef struct {
    flake_t     f[FLAKES];
    uint8_t     snow[PH][PW];                    /* settled dots       */
    bool        ice[SAVER_MAX_H][SAVER_MAX_W];   /* cells of a stroke  */
    uint8_t     fq[SAVER_MAX_H][SAVER_MAX_W];    /* this frame's near flakes */
    uint8_t     bq[SAVER_MAX_H][SAVER_MAX_W];    /* and the far ones   */
    saver_clk_t ck;
    uint8_t     seen[5];        /* the glyphs the ice shows           */
    uint32_t    rng, cycle, last;
    int         n;              /* flakes in use                      */
    int         W, H;           /* the field, in dots                 */
    int         ox, oy, sc;     /* block origin; cells per font pixel */
    int         sunk;           /* dots the ground went down          */
    bool        clk, iced;
} snow_t;

static uint32_t rnd(snow_t *s, uint32_t n)
{
    return n ? saver_rand(&s->rng) % n : 0;
}

/* A triangle wave: -16 to 16 over 64 steps of @p v. */
static int tri(uint32_t v)
{
    const int p = (int)(v & 63);
    return (p < 32 ? p : 64 - p) - 16;
}

static void snow_start(void *st, uint32_t seed)
{
    snow_t *s = st;
    s->rng = seed;
    s->cycle = UINT32_MAX;
}

static bool open_at(const snow_t *s, int x, int y)
{
    if (x < 0 || x >= s->W || y >= s->H) return false;
    if (y < 0) return true;
    return !s->snow[y][x] && !s->ice[y >> 1][x >> 1];
}

static void respawn(snow_t *s, flake_t *f, bool anywhere)
{
    f->x = (int16_t)rnd(s, (uint32_t)(s->W * SUB));
    f->y = anywhere ? (int16_t)rnd(s, (uint32_t)(s->H * SUB))
                    : (int16_t)(-1 - (int)rnd(s, SUB * 6));
    f->vy = (int16_t)(f->back ? 5 + rnd(s, 6) : 11 + rnd(s, 16));
    f->phase = (uint8_t)rnd(s, 256);
}

/* Make the ice from the glyphs. Snow inside a new stroke goes. Snow a
 * lost stroke held up falls in the next steps. */
static void freeze(snow_t *s, bool on, int CW, int CH)
{
    memset(s->ice, 0, sizeof s->ice);
    s->iced = on;
    memcpy(s->seen, s->ck.glyph, sizeof s->seen);
    if (!on) return;
    const int cw = SAVER_CLK_W * s->sc, ch = SAVER_CLK_H * s->sc;
    for (int cy = 0; cy < ch; cy++) {
        for (int cx = 0; cx < cw; cx++) {
            const int x = s->ox + cx, y = s->oy + cy;
            if (x >= CW || y >= CH) continue;
            if (!saver_clk_px(&s->ck, cx / s->sc, cy / s->sc)) continue;
            s->ice[y][x] = true;
            s->snow[y * 2][x * 2] = s->snow[y * 2][x * 2 + 1] = 0;
            s->snow[y * 2 + 1][x * 2] = s->snow[y * 2 + 1][x * 2 + 1] = 0;
        }
    }
}

/* The column step a dot at rest takes on side @p d, or 0 for none.
 * The dot steps down beside itself, or across a ledge one dot wide.
 * So a pile rises one dot for two across. */
static int slide(const snow_t *s, int x, int y, int d)
{
    if (!open_at(s, x + d, y)) return 0;
    if (open_at(s, x + d, y + 1)) return d;
    if (open_at(s, x + 2 * d, y) && open_at(s, x + 2 * d, y + 1))
        return 2 * d;
    return 0;
}

/* One pass of the settled snow, from the ground up. A dot with nothing
 * under it falls. A dot on a slope slides down it. */
static void settle(snow_t *s, bool flip)
{
    for (int y = s->H - 2; y >= 0; y--) {
        for (int i = 0; i < s->W; i++) {
            const int x = flip ? s->W - 1 - i : i;
            if (!s->snow[y][x]) continue;
            int nx = x;
            if (!open_at(s, x, y + 1)) {
                const int d = ((x ^ y) & 1) ^ (int)flip ? 1 : -1;
                int go = slide(s, x, y, d);
                if (!go) go = slide(s, x, y, -d);
                if (!go) continue;
                nx = x + go;
            }
            s->snow[y][x] = 0;
            s->snow[y + 1][nx] = 1;
        }
    }
}

static void step(snow_t *s, uint32_t frame, bool land)
{
    settle(s, frame & 1);
    settle(s, !(frame & 1));

    const int wind = tri(frame / 3);
    const int span = s->W * SUB;
    for (int i = 0; i < s->n; i++) {
        flake_t *f = &s->f[i];
        const int px = f->x / SUB, py = f->y < 0 ? -1 : f->y / SUB;
        const int push = wind + tri(frame * 4 + f->phase) / 2;
        int x = f->x + (f->back ? push / 2 : push);
        if (x < 0) x += span;
        if (x >= span) x -= span;
        f->x = (int16_t)x;
        f->y = (int16_t)(f->y + f->vy);
        if (f->y < 0) continue;
        const int nx = f->x / SUB, ny = f->y / SUB;
        if (f->back) {
            if (ny >= s->H) respawn(s, f, false);
            continue;
        }
        if (ny < s->H && open_at(s, nx, ny)) continue;
        /* Fewer flakes stay on a short field, so the ground takes the
         * same share of every grid. */
        if (land && py >= 0 && open_at(s, px, py) &&
            rnd(s, 100) < (uint32_t)(s->H * 4 / 3))
            s->snow[py][px] = 1;
        respawn(s, f, false);
    }
}

static void snow_render(void *st, uint32_t frame)
{
    snow_t *s = st;
    const int CW = ui_cols() > SAVER_MAX_W ? SAVER_MAX_W : ui_cols();
    const int CH = ui_rows() > SAVER_MAX_H ? SAVER_MAX_H : ui_rows();
    const uint32_t t = frame % SAVER_CYCLE;
    s->W = CW * 2;
    s->H = CH * 2;

    const bool have = saver_clk_read(&s->ck);
    if (have) s->ck.colon_on = true;    /* a blink would drop its cap */
    bool fresh = false;
    if (frame / SAVER_CYCLE != s->cycle) {
        s->cycle = frame / SAVER_CYCLE;
        fresh = true;
        /* A fresh spot, with air above for the caps and under it for
         * their fall. */
        s->clk = have;
        s->sc = (CW >= SAVER_CLK_W * 2 + 4 && CH >= 18) ? 2 : 1;
        const int cw = SAVER_CLK_W * s->sc, ch = SAVER_CLK_H * s->sc;
        s->ox = 2 + (int)rnd(s, (uint32_t)(CW - cw - 3));
        s->oy = 2 + (int)rnd(s, (uint32_t)(CH - ch - 6));
        memset(s->snow, 0, sizeof s->snow);
        s->sunk = 0;
        if (!s->n) {
            s->n = CW * CH / 10;
            if (s->n > FLAKES) s->n = FLAKES;
            for (int i = 0; i < s->n; i++) {
                s->f[i].back = i % 3 == 0;
                respawn(s, &s->f[i], true);
            }
            s->last = frame - 1;
        }
    }
    if (!have) s->clk = false;

    const bool ice = s->clk && t < DROP;
    if (fresh || ice != s->iced ||
        (ice && memcmp(s->seen, s->ck.glyph, sizeof s->seen)))
        freeze(s, ice, CW, CH);

    uint32_t dt = frame - s->last;
    if (dt < 1) dt = 1;
    if (dt > STEPS_MAX) dt = STEPS_MAX;
    s->last = frame;
    for (uint32_t k = dt; k-- > 0;) step(s, frame - k, t < SINK);

    /* The ground goes down by the frame number, so lost frames leave
     * no snow for the next cycle. */
    const int deep = t >= SINK ? (int)(t - SINK) + 1 : 0;
    for (; s->sunk < deep; s->sunk++) {
        memmove(s->snow[1], s->snow[0], (size_t)(s->H - 1) * PW);
        memset(s->snow[0], 0, PW);
    }

    memset(s->fq, 0, sizeof s->fq);
    memset(s->bq, 0, sizeof s->bq);
    for (int i = 0; i < s->n; i++) {
        const flake_t *f = &s->f[i];
        if (f->y < 0) continue;
        const int x = f->x / SUB, y = f->y / SUB;
        if (x >= s->W || y >= s->H) continue;
        const uint8_t bit = (uint8_t)(1u << ((y & 1) * 2 + (x & 1)));
        if (f->back) s->bq[y >> 1][x >> 1] |= bit;
        else         s->fq[y >> 1][x >> 1] |= bit;
    }

    const uint16_t stroke = (t < 6 || t >= MELT) ? UI_SHADE1 : UI_SHADE2;
    for (int cy = 0; cy < CH; cy++) {
        for (int cx = 0; cx < CW; cx++) {
            if (s->ice[cy][cx]) {
                ui_pen(OVERLAY_COL_BLUE);
                ui_putch(cx, cy, stroke, 0);
                continue;
            }
            const uint8_t *r0 = &s->snow[cy * 2][cx * 2];
            const uint8_t *r1 = &s->snow[cy * 2 + 1][cx * 2];
            const unsigned lying = (r0[0] ? 1u : 0) | (r0[1] ? 2u : 0) |
                                   (r1[0] ? 4u : 0) | (r1[1] ? 8u : 0);
            if (lying | s->fq[cy][cx]) {
                ui_pen(OVERLAY_COL_WHITE);
                ui_putch(cx, cy, saver_quad(lying | s->fq[cy][cx]), 0);
            } else if (s->bq[cy][cx]) {
                ui_pen(OVERLAY_COL_BLUE);
                ui_putch(cx, cy, saver_quad(s->bq[cy][cx]), 0);
            }
        }
    }
}

const saver_def_t saver_snow = {
    .name = "snow", .blurb = "caps the clock",
    .state_size = sizeof(snow_t),
    .start = snow_start, .render = snow_render,
};
