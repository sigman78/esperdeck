/*
 * bar_comet.h - the progress bar's motion and shading, in integers for
 * the render ISR (internal). Pure: the host suite tests/bar includes it.
 * Look and rules: docs/program-status.md, "The progress bar".
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif

/* Each of two springs, in 1/s. A jump of the full width peaks at 0.17 s.
 * It is near the target by 0.75 s and at rest by 1.05 s. */
#define BAR_SPRING_W    16
#define BAR_SWEEP_MS    1500    /* one pass of the comet with no percent */
#define BAR_REST_MS     350     /* dark between passes */
#define BAR_GLINT_MS    850     /* a glint's run up a percent bar */
#define BAR_GLINT_EVERY 2800    /* how often a glint starts */
#define BAR_GLINT_TRAIL 96      /* px */
#define BAR_GLINT_INV   ((256 << 16) / BAR_GLINT_TRAIL)
#define BAR_TRAIL_MIN   96      /* px of tail at rest */
#define BAR_TRAIL_MAX   480
#define BAR_HEAD_PX     12      /* the white-hot core */
#define BAR_FLOOR       72      /* Q8 brightness of the done part */
#define BAR_DT_MAX      40      /* ms: a stalled frame does not jump */
#define BAR_LITE_MS     220     /* ms an ending bar takes to light up */
#define BAR_DONE_HOLD   600     /* ms a finished bar rests at full */
#define BAR_DONE_FADE   700     /* ms it then takes to fade out */

/* The head: x in Q8 px, v in Q8 px/s; x1, v1 the spring it follows.
 * clock runs the sweep or the glints, in ms. trail follows the speed.
 * lit: anything to draw. */
typedef struct {
    int32_t  x, v, x1, v1;
    uint32_t clock;
    int      trail;
    bool     lit;
} bar_motion_t;

/* Field by field: a struct copy would call memset, outside IRAM on
 * some builds. */
static inline IRAM_ATTR void bar_reset(bar_motion_t *m)
{
    m->x = m->v = m->x1 = m->v1 = 0;
    m->clock = 0;
    m->trail = BAR_TRAIL_MIN;
    m->lit = false;
}

/* Smootherstep: 0..4096 in, 0..4096 out, flat at both ends. */
static inline IRAM_ATTR int bar_ease(int t)
{
    if (t <= 0) return 0;
    if (t >= 4096) return 4096;
    const int32_t t3 = (((t * t) >> 6) * t) >> 12;              /* Q18 */
    const int32_t in = (((t * (6 * t - 15 * 4096)) >> 12) + 10 * 4096) >> 4;
    return (int)((t3 * in) >> 14);
}

static inline IRAM_ATTR int bar_abs(int v) { return v < 0 ? -v : v; }

/* The tail lengthens with forward speed, as a streak does. */
static inline IRAM_ATTR void bar_trail_for(bar_motion_t *m)
{
    const int t = BAR_TRAIL_MIN + (m->v > 0 ? (m->v >> 8) / 8 : 0);
    m->trail = t > BAR_TRAIL_MAX ? BAR_TRAIL_MAX : t;
}

/* One critically damped spring step of @p h ms: x, v towards @p to. */
static inline IRAM_ATTR void bar_spring(int32_t *x, int32_t *v, int32_t to, int h)
{
    const int32_t a = (BAR_SPRING_W * BAR_SPRING_W * (to - *x)) / 1000
                    - (2 * BAR_SPRING_W * *v) / 1000;      /* Q8 px/s per ms */
    *v += a * h;
    *x += (*v * h) / 1000;
}

/* Spring the head to @p target px through two springs in a row. From
 * rest it eases in and out; a moving target bends the motion rather
 * than restarting it; it never passes the target. */
static inline IRAM_ATTR void bar_seek(bar_motion_t *m, int target, int dt)
{
    if (dt > BAR_DT_MAX) dt = BAR_DT_MAX;
    const int32_t to = (int32_t)target << 8, d = to - m->x;
    for (int i = 0; i < 2; i++) {
        bar_spring(&m->x1, &m->v1, to, dt / 2);
        bar_spring(&m->x, &m->v, m->x1, dt / 2);
    }
    const bool passed = (d > 0 && m->x >= to) || (d < 0 && m->x <= to);
    if (passed || (bar_abs(to - m->x) < 64 && bar_abs(m->v) < 512)) {
        m->x = m->x1 = to;                      /* there: stop, never past */
        m->v = m->v1 = 0;
    }
    m->lit = true;
    bar_trail_for(m);
}

/* A percent arrives while the comet flies. A head short of the fill
 * springs on with its speed. For a head past it, the fill starts again
 * from the left. */
static inline IRAM_ATTR void bar_handoff(bar_motion_t *m, int target)
{
    if (m->x < 0 || m->x > ((int32_t)target << 8)) {
        m->x = 0;
        m->v = 0;
    }
    m->x1 = m->x;
    m->v1 = m->v;
    m->lit = true;
    bar_trail_for(m);
}

/* The comet with no percent. It starts off the left edge and runs
 * until its tail has left the right one. Then it rests. */
static inline IRAM_ATTR void bar_sweep(bar_motion_t *m, int width, int dt)
{
    if (dt > BAR_DT_MAX) dt = BAR_DT_MAX;
    m->clock += (uint32_t)dt;
    if (m->clock >= BAR_SWEEP_MS + BAR_REST_MS)
        m->clock -= BAR_SWEEP_MS + BAR_REST_MS;
    if (m->clock >= BAR_SWEEP_MS) {
        m->lit = false;
        m->v = 0;
        m->x = -BAR_HEAD_PX * 256;
        bar_trail_for(m);
        return;
    }
    const int span = width + BAR_TRAIL_MAX + BAR_HEAD_PX;
    const int s = bar_ease((int)(m->clock * 4096u / BAR_SWEEP_MS));
    const int32_t x = -BAR_HEAD_PX * 256 + ((s * span) >> 4);
    m->v = m->lit ? ((x - m->x) * 1000) / dt : 0;
    m->x = x;
    m->lit = true;
    bar_trail_for(m);
}

/* A glint along a percent bar: its head in px from 0 up to @p head, or
 * -1 for none. The clock runs only while the head @p rests, so a glint
 * starts BAR_GLINT_EVERY - BAR_GLINT_MS after it settles, then repeats. */
static inline IRAM_ATTR int bar_glint(bar_motion_t *m, int head, bool rests, int dt)
{
    if (!rests) {
        m->clock = BAR_GLINT_MS;
        return -1;
    }
    if (dt > BAR_DT_MAX) dt = BAR_DT_MAX;
    m->clock += (uint32_t)dt;
    if (m->clock >= BAR_GLINT_EVERY) m->clock -= BAR_GLINT_EVERY;
    if (m->clock >= BAR_GLINT_MS) return -1;
    const int span = head + BAR_GLINT_TRAIL;
    return (bar_ease((int)(m->clock * 4096u / BAR_GLINT_MS)) * span) >> 12;
}

/* An ending bar's progress into a solid line, Q8, @p ms after its head
 * came to rest. */
static inline IRAM_ATTR int bar_lite(uint32_t ms)
{
    if (ms >= BAR_LITE_MS) return 256;
    return (bar_ease((int)(ms * 4096u / BAR_LITE_MS)) * 256) >> 12;
}

/* A finished bar's brightness, Q8, @p ms after it came to rest. */
static inline IRAM_ATTR int bar_fade(uint32_t ms)
{
    if (ms <= BAR_DONE_HOLD) return 256;
    ms -= BAR_DONE_HOLD;
    if (ms >= BAR_DONE_FADE) return 0;
    return 256 - ((bar_ease((int)(ms * 4096u / BAR_DONE_FADE)) * 256) >> 12);
}

/* Brightness, Q8, @p dist px behind a head with @p trail px of tail and
 * @p floor beyond it. It falls off as the square of the distance. inv is
 * (256 << 16) / trail. */
static inline IRAM_ATTR int bar_level(int dist, int trail, int32_t inv, int floor)
{
    if (dist < 0) return 0;
    if (dist >= trail) return floor;
    const int u = (int)(((int32_t)(trail - dist) * inv) >> 16);   /* 0..256 */
    return floor + (((256 - floor) * ((u * u) >> 8)) >> 8);
}

/* White mixed into the head, Q8: @p hot at the tip, 0 BAR_HEAD_PX back. */
static inline IRAM_ATTR int bar_hot(int dist, int hot)
{
    if (dist < 0 || dist >= BAR_HEAD_PX) return 0;
    return hot * (BAR_HEAD_PX - dist) / BAR_HEAD_PX;
}

/* One colour. @p hue blends the tail colour c0 to the head colour c1,
 * Q8, 256 at the head. @p level scales it; @p white lifts it towards
 * white. Channels are 5, 6, 5 bit. */
static inline IRAM_ATTR uint16_t bar_rgb(const int c0[3], const int c1[3],
                                         int hue, int level, int white)
{
    int ch[3];
    if (white > 256) white = 256;
    for (int i = 0; i < 3; i++) {
        const int max = i == 1 ? 63 : 31;      /* no table: the ISR reads it */
        int c = c0[i] + (((c1[i] - c0[i]) * hue) >> 8);
        c = (c * level) >> 8;
        c += ((max - c) * white) >> 8;
        ch[i] = c < 0 ? 0 : c > max ? max : c;
    }
    return (uint16_t)((ch[0] << 11) | (ch[1] << 5) | ch[2]);
}

/* @p fg over @p bg, @p a of 32. The spread fields keep each channel's
 * product apart, so one multiply serves all three. */
static inline IRAM_ATTR uint16_t bar_blend(uint16_t fg, uint16_t bg, int a)
{
    const uint32_t f = (fg | (uint32_t)fg << 16) & 0x07E0F81Fu;
    const uint32_t b = (bg | (uint32_t)bg << 16) & 0x07E0F81Fu;
    const uint32_t r = ((f * (uint32_t)a + b * (uint32_t)(32 - a)) >> 5) & 0x07E0F81Fu;
    return (uint16_t)(r | r >> 16);
}
