/*
 * saver_sparks.c - fireworks that light the wall clock.
 *
 * The clock hangs in the dark and shows nothing by itself. Rockets
 * climb and burst into sparks. A burst lights the strokes near it in
 * its own colour, and the light fades in a few seconds. A new minute
 * gets a salvo. With no time yet, the fireworks play alone.
 */

#include "app_saver.h"
#include "cyberdeck_ui.h"

#include <string.h>

#define SPARKS      384
#define SUB         16      /* position steps to a dot             */
#define LIGHT_R     44      /* dots a burst lights around itself   */
#define LIGHT_FADE  3       /* light lost each frame               */
#define AIM_STOP    245     /* no rocket aims at the clock later   */
#define LIGHT_STOP  260     /* no burst lights the clock later     */

/* The sparks move on a field of square dots: two across a cell, four
 * down. Two dots, one over the other, draw as one quarter of a cell. */
typedef struct {
    int16_t x, y, vx, vy;   /* in 1/SUB of a dot */
    int16_t tx, ty;         /* the dot it left: its tail */
    uint8_t ttl, pen;
    bool    rocket;
} spark_t;

typedef struct {
    spark_t     p[SPARKS];
    uint8_t     lit[SAVER_MAX_H][SAVER_MAX_W];   /* light on a stroke   */
    uint8_t     lpen[SAVER_MAX_H][SAVER_MAX_W];  /* colour of the light */
    uint8_t     quad[SAVER_MAX_H][SAVER_MAX_W];  /* this frame's sparks */
    uint8_t     qpen[SAVER_MAX_H][SAVER_MAX_W];
    saver_clk_t ck;
    uint32_t    rng, cycle;
    int         ox, oy, sc;     /* block origin; cells per font pixel */
    bool        clk;
    bool        late;           /* the hop is near: the clock goes dark */
    uint8_t     wait;           /* frames to the next rocket          */
    uint8_t     minute;         /* last minute digit seen             */
} sparks_t;

static const uint8_t PENS[] = {
    OVERLAY_COL_GREEN, OVERLAY_COL_CYAN, OVERLAY_COL_MAGENTA,
    OVERLAY_COL_AMBER, OVERLAY_COL_RED,  OVERLAY_COL_BLUE,
};

/* Sine of step @p i of 32 around the circle, times 64. */
static int sin32(int i)
{
    static const int8_t Q[9] = { 0, 12, 24, 36, 45, 53, 59, 63, 64 };
    i &= 31;
    const int q = i & 15;
    return (i < 16 ? 1 : -1) * Q[q <= 8 ? q : 16 - q];
}

static void sparks_start(void *st, uint32_t seed)
{
    sparks_t *s = st;
    s->rng = seed;
    s->cycle = UINT32_MAX;
    s->minute = 0xFF;
}

static spark_t *spare(sparks_t *s)
{
    for (int i = 0; i < SPARKS; i++)
        if (!s->p[i].ttl) return &s->p[i];
    return NULL;
}

static uint32_t rnd(sparks_t *s, uint32_t n)
{
    return saver_rand(&s->rng) % n;
}

/* Send a rocket up from the bottom edge to burst at dot (tx,ty). */
static void launch(sparks_t *s, int tx, int ty, int H)
{
    spark_t *p = spare(s);
    if (!p) return;
    const int n = 9 + (int)rnd(s, 6);
    const int x0 = tx + (int)rnd(s, 41) - 20;
    *p = (spark_t){
        .x = (int16_t)(x0 * SUB), .y = (int16_t)((H - 1) * SUB),
        .tx = -1,
        .vx = (int16_t)((tx - x0) * SUB / n),
        .vy = (int16_t)((ty - (H - 1)) * SUB / n),
        .ttl = (uint8_t)n, .pen = PENS[rnd(s, sizeof PENS)], .rocket = true,
    };
}

/* A rocket at dot (x,y) bursts: sparks fly out, and the strokes near it
 * take its light. */
static void burst(sparks_t *s, int x, int y, uint8_t pen, int CW, int CH)
{
    const int n = 64 + (int)rnd(s, 32);
    for (int i = 0; i < n; i++) {
        spark_t *p = spare(s);
        if (!p) break;
        /* A step of the circle, then a nudge: no two sparks in step. */
        const int a = (int)rnd(s, 32), v = 20 + (int)rnd(s, 60);
        *p = (spark_t){
            .x = (int16_t)(x * SUB), .y = (int16_t)(y * SUB),
            .tx = -1,
            .vx = (int16_t)(sin32(a + 8) * v / 64 + (int)rnd(s, 13) - 6),
            .vy = (int16_t)(sin32(a) * v / 64 + (int)rnd(s, 13) - 6),
            .ttl = (uint8_t)(11 + rnd(s, 11)),
            .pen = (i & 3) ? pen : OVERLAY_COL_WHITE,
        };
    }
    if (!s->clk || s->late) return;
    const int cw = SAVER_CLK_W * s->sc, ch = SAVER_CLK_H * s->sc;
    for (int cy = s->oy; cy < s->oy + ch && cy < CH; cy++) {
        for (int cx = s->ox; cx < s->ox + cw && cx < CW; cx++) {
            const int dx = cx * 2 + 1 - x, dy = cy * 4 + 2 - y;
            const int d2 = dx * dx + dy * dy;
            if (d2 >= LIGHT_R * LIGHT_R) continue;
            const int v = 255 - d2 * 255 / (LIGHT_R * LIGHT_R);
            if (v <= s->lit[cy][cx]) continue;
            s->lit[cy][cx]  = (uint8_t)v;
            s->lpen[cy][cx] = pen;
        }
    }
}

/* Put dot (x,y) of the field into this frame's cells. */
static void plot(sparks_t *s, int x, int y, uint8_t pen, int W, int H)
{
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    s->quad[y / 4][x / 2] |= (uint8_t)(1 << ((x & 1) + ((y & 2) ? 2 : 0)));
    s->qpen[y / 4][x / 2] = pen;
}

/* A rocket for the clock: a point on the block, or close to it. */
static void launch_at_clock(sparks_t *s, int H)
{
    const int cw = SAVER_CLK_W * s->sc * 2, ch = SAVER_CLK_H * s->sc * 4;
    launch(s, s->ox * 2 + (int)rnd(s, (uint32_t)cw),
              s->oy * 4 - 4 + (int)rnd(s, (uint32_t)ch + 8), H);
}

static void sparks_render(void *st, uint32_t frame)
{
    sparks_t *s = st;
    const int CW = ui_cols() > SAVER_MAX_W ? SAVER_MAX_W : ui_cols();
    const int CH = ui_rows() > SAVER_MAX_H ? SAVER_MAX_H : ui_rows();
    const int W = CW * 2, H = CH * 4;
    const uint32_t t = frame % SAVER_CYCLE;

    const bool have = saver_clk_read(&s->ck);
    if (have) s->ck.colon_on = true;
    if (frame / SAVER_CYCLE != s->cycle) {
        s->cycle = frame / SAVER_CYCLE;
        /* A fresh spot in the dark, high enough for the bursts. */
        s->clk = have;
        s->sc = (CW >= SAVER_CLK_W * 2 + 4 && CH >= 18) ? 2 : 1;
        const int cw = SAVER_CLK_W * s->sc, ch = SAVER_CLK_H * s->sc;
        s->ox = 2 + (int)rnd(s, (uint32_t)(CW - cw - 3));
        s->oy = 1 + (int)rnd(s, (uint32_t)(CH - ch - 4));
        memset(s->lit, 0, sizeof s->lit);
    }
    if (!have) s->clk = false;
    /* The block must be dark when it hops. Near the hop no burst lights
     * it, and the light left fades four times as fast. */
    s->late = t >= LIGHT_STOP;
    const int fade = s->late ? LIGHT_FADE * 4 : LIGHT_FADE;

    /* The salvo for a new minute. */
    if (have && s->ck.glyph[4] != s->minute) {
        if (s->minute != 0xFF && s->clk && t < AIM_STOP)
            for (int i = 0; i < 4; i++) launch_at_clock(s, H);
        s->minute = s->ck.glyph[4];
    }

    if (s->wait) {
        s->wait--;
    } else {
        s->wait = (uint8_t)(5 + rnd(s, 11));
        if (s->clk && t < AIM_STOP && rnd(s, 10) < 6)
            launch_at_clock(s, H);
        else
            launch(s, W / 10 + (int)rnd(s, (uint32_t)(W * 8 / 10)),
                      H / 10 + (int)rnd(s, (uint32_t)(H * 5 / 10)), H);
    }

    memset(s->quad, 0, sizeof s->quad);
    for (int i = 0; i < SPARKS; i++) {
        spark_t *p = &s->p[i];
        if (!p->ttl) continue;
        p->tx = (int16_t)(p->x / SUB);
        p->ty = (int16_t)(p->y / SUB);
        p->x = (int16_t)(p->x + p->vx);
        p->y = (int16_t)(p->y + p->vy);
        p->ttl--;
        const int x = p->x / SUB, y = p->y / SUB;
        if (p->rocket) {
            if (!p->ttl) {
                p->rocket = false;
                burst(s, x, y, p->pen, CW, CH);
                continue;
            }
        } else {
            /* Air slows a spark, and it starts to fall. */
            p->vx = (int16_t)(p->vx - p->vx / 8);
            p->vy = (int16_t)(p->vy - p->vy / 8 + 2);
            /* A spark near its end twinkles. */
            if (p->ttl < 5 && ((frame + (uint32_t)i) & 1)) continue;
        }
        const uint8_t pen = p->rocket ? OVERLAY_COL_WHITE : p->pen;
        /* Only a fast spark has a tail: the slow ones stay fine. */
        if (p->rocket || p->ttl > 8) plot(s, p->tx, p->ty, pen, W, H);
        if (p->x >= 0 && p->y >= 0) plot(s, x, y, pen, W, H);
    }

    for (int cy = 0; cy < CH; cy++) {
        for (int cx = 0; cx < CW; cx++) {
            uint8_t *lit = &s->lit[cy][cx];
            const uint8_t v = *lit;
            *lit = (uint8_t)(v > fade ? v - fade : 0);
            if (s->quad[cy][cx]) {
                ui_pen(s->qpen[cy][cx]);
                ui_putch(cx, cy, saver_quad(s->quad[cy][cx]), 0);
                continue;
            }
            if (!v || !s->clk || cx < s->ox || cy < s->oy) continue;
            if (!saver_clk_px(&s->ck, (cx - s->ox) / s->sc,
                              (cy - s->oy) / s->sc)) continue;
            ui_pen(s->lpen[cy][cx]);
            ui_putch(cx, cy, v > 170 ? UI_BLOCK : v > 110 ? UI_SHADE3
                           : v > 55  ? UI_SHADE2 : UI_SHADE1, 0);
        }
    }
}

const saver_def_t saver_sparks = {
    .name = "sparks", .blurb = "lights the clock",
    .state_size = sizeof(sparks_t),
    .start = sparks_start, .render = sparks_render,
};
