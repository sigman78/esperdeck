/*
 * test_bar -- the progress bar's motion and shading (bar_comet.h).
 */
#include "unity.h"
#include "bar_comet.h"

#include <string.h>

#define W   800
#define DT  26          /* the deck's frame, ms */

static bar_motion_t M;

void setUp(void) { memset(&M, 0, sizeof M); }
void tearDown(void) {}

void test_reset_clears_the_motion(void)
{
    M.x = M.v = M.x1 = M.v1 = 1234;
    M.clock = 99;
    M.lit = true;
    bar_reset(&M);
    TEST_ASSERT_EQUAL_INT32(0, M.x + M.v + M.x1 + M.v1);
    TEST_ASSERT_EQUAL_UINT32(0, M.clock);
    TEST_ASSERT_EQUAL_INT(BAR_TRAIL_MIN, M.trail);
    TEST_ASSERT_FALSE(M.lit);
}

void test_ease_ends_middle_and_order(void)
{
    TEST_ASSERT_EQUAL_INT(0, bar_ease(0));
    TEST_ASSERT_EQUAL_INT(4096, bar_ease(4096));
    TEST_ASSERT_INT_WITHIN(2, 2048, bar_ease(2048));
    int last = -1;
    for (int t = 0; t <= 4096; t += 64) {
        TEST_ASSERT_GREATER_OR_EQUAL_INT(last, bar_ease(t));
        last = bar_ease(t);
    }
    TEST_ASSERT_LESS_THAN_INT(60, bar_ease(410));   /* flat at the start */
}

/* A jump eases in, peaks mid-way, eases out, and never passes. */
void test_seek_jump_eases_in_and_out_without_overshoot(void)
{
    int first = -1, peak = 0, peak_at = 0, settled = -1;
    for (int f = 0; f < 60; f++) {
        bar_seek(&M, W, DT);
        TEST_ASSERT_LESS_OR_EQUAL_INT32(W << 8, M.x);
        const int v = M.v >> 8;
        if (first < 0) first = v;
        if (v > peak) { peak = v; peak_at = f; }
        if (settled < 0 && M.x >= (W - 4) << 8) settled = f;   /* in sight */
    }
    TEST_ASSERT_LESS_THAN_INT(peak / 2, first);
    TEST_ASSERT_GREATER_THAN_INT(0, peak_at);
    TEST_ASSERT_GREATER_THAN_INT(2500, peak);         /* px/s: it zips */
    TEST_ASSERT_TRUE(settled >= 0 && settled * DT <= 800);
    TEST_ASSERT_EQUAL_INT32(W << 8, M.x);
    TEST_ASSERT_EQUAL_INT32(0, M.v);
}

/* A percent a step at a time: the head keeps up and never passes it. */
void test_seek_keeps_up_with_small_steps(void)
{
    int target = 0;
    for (int ms = 0; ms < 4000; ms += DT) {
        if (ms % 100 < DT) target += 8;           /* 1 % every 100 ms */
        bar_seek(&M, target, DT);
        TEST_ASSERT_LESS_OR_EQUAL_INT32(target << 8, M.x);
    }
    TEST_ASSERT_INT_WITHIN(40 << 8, target << 8, M.x);
    TEST_ASSERT_GREATER_THAN_INT(40, M.v >> 8);       /* moving, not stuck */
}

void test_seek_down_does_not_undershoot(void)
{
    for (int f = 0; f < 40; f++) bar_seek(&M, 600, DT);
    for (int f = 0; f < 40; f++) {
        bar_seek(&M, 200, DT);
        TEST_ASSERT_GREATER_OR_EQUAL_INT32(200 << 8, M.x);
    }
    TEST_ASSERT_EQUAL_INT32(200 << 8, M.x);
}

void test_retarget_keeps_its_speed(void)
{
    for (int f = 0; f < 4; f++) bar_seek(&M, 400, DT);
    const int32_t v = M.v;
    bar_seek(&M, 800, DT);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(v, M.v);       /* bends, no restart */
}

/* The comet: off the left edge, past the right one with its tail, then a
 * dark rest. Slow at both ends, fast in the middle. */
void test_sweep_crosses_the_screen_then_rests(void)
{
    int lo = 1 << 30, hi = -(1 << 30), dark = 0, peak = 0;
    int v_first = -1, v_last = 0;
    for (int ms = 0; ms < BAR_SWEEP_MS + BAR_REST_MS; ms += DT) {
        bar_sweep(&M, W, DT);
        if (!M.lit) { dark++; continue; }
        const int x = M.x >> 8, v = M.v >> 8;
        if (x < lo) lo = x;
        if (x > hi) hi = x;
        if (v > peak) peak = v;
        if (v_first < 0 && v > 0) v_first = v;
        v_last = v;
    }
    TEST_ASSERT_LESS_THAN_INT(0, lo);
    TEST_ASSERT_GREATER_THAN_INT(W + BAR_TRAIL_MIN, hi - 40);
    TEST_ASSERT_GREATER_THAN_INT(BAR_REST_MS / DT - 2, dark);
    TEST_ASSERT_LESS_THAN_INT(peak / 3, v_first);
    TEST_ASSERT_LESS_THAN_INT(peak / 3, v_last);
}

/* At top speed the tail is longer than a frame's jump: no gaps. */
void test_trail_covers_a_frames_jump(void)
{
    int32_t last = 0;
    bool seen = false;
    for (int ms = 0; ms < BAR_SWEEP_MS; ms += DT) {
        bar_sweep(&M, W, DT);
        if (seen) TEST_ASSERT_GREATER_THAN_INT((M.x - last) >> 8, M.trail);
        last = M.x;
        seen = true;
    }
}

void test_trail_grows_with_speed(void)
{
    bar_trail_for(&M);
    TEST_ASSERT_EQUAL_INT(BAR_TRAIL_MIN, M.trail);
    M.v = 3000 << 8;
    bar_trail_for(&M);
    TEST_ASSERT_GREATER_THAN_INT(BAR_TRAIL_MIN + 150, M.trail);
    M.v = 1 << 30;
    bar_trail_for(&M);
    TEST_ASSERT_EQUAL_INT(BAR_TRAIL_MAX, M.trail);
}

void test_glint_runs_up_then_waits(void)
{
    int last = -1, runs = 0;
    M.clock = 0;
    for (int ms = 0; ms < BAR_GLINT_EVERY * 2 - 100; ms += DT) {
        const int g = bar_glint(&M, 500, true, DT);
        if (g >= 0 && last < 0) runs++;
        if (g >= 0 && last >= 0) TEST_ASSERT_GREATER_OR_EQUAL_INT(last, g);
        TEST_ASSERT_LESS_OR_EQUAL_INT(500 + BAR_GLINT_TRAIL, g);
        last = g;
    }
    TEST_ASSERT_EQUAL_INT(2, runs);
}

/* No glint while the head moves; the first one waits after it settles. */
void test_glint_waits_for_the_head_to_rest(void)
{
    TEST_ASSERT_EQUAL_INT(-1, bar_glint(&M, 500, false, DT));
    int first = -1;
    for (int ms = 0; ms < BAR_GLINT_EVERY; ms += DT)
        if (bar_glint(&M, 500, true, DT) >= 0 && first < 0) first = ms;
    TEST_ASSERT_INT_WITHIN(DT, BAR_GLINT_EVERY - BAR_GLINT_MS - DT, first);
}

void test_handoff_keeps_a_head_short_of_the_fill(void)
{
    M.x = 100 << 8;
    M.v = 2000 << 8;
    bar_handoff(&M, 400);
    TEST_ASSERT_EQUAL_INT32(100 << 8, M.x);
    TEST_ASSERT_EQUAL_INT32(2000 << 8, M.v);
    for (int f = 0; f < 60; f++) {
        bar_seek(&M, 400, DT);
        TEST_ASSERT_LESS_OR_EQUAL_INT32(400 << 8, M.x);
    }
    TEST_ASSERT_EQUAL_INT32(400 << 8, M.x);
}

void test_handoff_drops_a_head_past_the_fill(void)
{
    M.x = 700 << 8;
    M.v = 2000 << 8;
    bar_handoff(&M, 80);
    TEST_ASSERT_EQUAL_INT32(0, M.x);
    TEST_ASSERT_EQUAL_INT32(0, M.v);
    M.x = -30 << 8;
    bar_handoff(&M, 80);
    TEST_ASSERT_EQUAL_INT32(0, M.x);
}

void test_no_streak_backwards(void)
{
    M.v = -3000 << 8;
    bar_trail_for(&M);
    TEST_ASSERT_EQUAL_INT(BAR_TRAIL_MIN, M.trail);
}

void test_level_is_bright_at_the_head_and_floor_behind(void)
{
    const int trail = 100;
    const int32_t inv = (256 << 16) / trail;
    TEST_ASSERT_EQUAL_INT(0, bar_level(-1, trail, inv, BAR_FLOOR));
    TEST_ASSERT_INT_WITHIN(2, 256, bar_level(0, trail, inv, BAR_FLOOR));
    TEST_ASSERT_EQUAL_INT(BAR_FLOOR, bar_level(trail, trail, inv, BAR_FLOOR));
    TEST_ASSERT_EQUAL_INT(0, bar_level(500, trail, inv, 0));
    int last = 1000;
    for (int d = 0; d < trail; d++) {
        const int l = bar_level(d, trail, inv, 0);
        TEST_ASSERT_LESS_OR_EQUAL_INT(last, l);
        last = l;
    }
    TEST_ASSERT_LESS_THAN_INT(80, bar_level(trail / 2, trail, inv, 0));  /* square */
}

void test_hot_core_and_colour(void)
{
    TEST_ASSERT_EQUAL_INT(200, bar_hot(0, 200));
    TEST_ASSERT_EQUAL_INT(0, bar_hot(BAR_HEAD_PX, 200));
    const int c0[3] = { 0, 10, 20 }, c1[3] = { 31, 63, 0 };
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, bar_rgb(c0, c1, 256, 256, 256));
    TEST_ASSERT_EQUAL_HEX16(0x0000, bar_rgb(c0, c1, 0, 0, 0));
    TEST_ASSERT_EQUAL_HEX16((31 << 11) | (63 << 5), bar_rgb(c0, c1, 256, 256, 0));
    TEST_ASSERT_EQUAL_HEX16((10 << 5) | 20, bar_rgb(c0, c1, 0, 256, 0));
}

void test_blend_ends_and_middle(void)
{
    TEST_ASSERT_EQUAL_HEX16(0xF81F, bar_blend(0xF81F, 0x07E0, 32));
    TEST_ASSERT_EQUAL_HEX16(0x07E0, bar_blend(0xF81F, 0x07E0, 0));
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, bar_blend(0xFFFF, 0xFFFF, 17));
    const uint16_t h = bar_blend(0xFFFF, 0x0000, 16);
    TEST_ASSERT_EQUAL_INT(15, h >> 11);
    TEST_ASSERT_EQUAL_INT(31, (h >> 5) & 0x3F);
    TEST_ASSERT_EQUAL_INT(15, h & 0x1F);
}

/* The sim steps 16 ms: the same jump still eases, lands and rests. */
void test_seek_at_the_sims_frame(void)
{
    int rest = -1;
    for (int f = 0; f < 120 && rest < 0; f++) {
        bar_seek(&M, W, 16);
        TEST_ASSERT_LESS_OR_EQUAL_INT32(W << 8, M.x);
        if (M.v == 0 && M.x == W << 8) rest = f;
    }
    TEST_ASSERT_TRUE(rest > 0 && rest * 16 <= 1200);
}

/* A finished bar holds, then fades smoothly to nothing. */
void test_fade_holds_then_falls_to_zero(void)
{
    TEST_ASSERT_EQUAL_INT(256, bar_fade(0));
    TEST_ASSERT_EQUAL_INT(256, bar_fade(BAR_DONE_HOLD));
    int prev = 256;
    for (uint32_t ms = BAR_DONE_HOLD; ms <= BAR_DONE_HOLD + BAR_DONE_FADE; ms += DT) {
        const int f = bar_fade(ms);
        TEST_ASSERT_LESS_OR_EQUAL_INT(prev, f);
        TEST_ASSERT_GREATER_OR_EQUAL_INT(0, f);
        prev = f;
    }
    TEST_ASSERT_INT_WITHIN(16, 128, bar_fade(BAR_DONE_HOLD + BAR_DONE_FADE / 2));
    TEST_ASSERT_EQUAL_INT(0, bar_fade(BAR_DONE_HOLD + BAR_DONE_FADE));
    TEST_ASSERT_EQUAL_INT(0, bar_fade(60000));
}

/* An ending lights up from the comet into a solid line. */
void test_lite_ramps_up_then_holds(void)
{
    TEST_ASSERT_EQUAL_INT(0, bar_lite(0));
    int prev = 0;
    for (uint32_t ms = 0; ms <= BAR_LITE_MS; ms += DT) {
        TEST_ASSERT_GREATER_OR_EQUAL_INT(prev, bar_lite(ms));
        prev = bar_lite(ms);
    }
    TEST_ASSERT_EQUAL_INT(256, bar_lite(BAR_LITE_MS));
    TEST_ASSERT_EQUAL_INT(256, bar_lite(60000));
    TEST_ASSERT_TRUE(BAR_LITE_MS < BAR_DONE_HOLD);    /* lit before it fades */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_reset_clears_the_motion);
    RUN_TEST(test_ease_ends_middle_and_order);
    RUN_TEST(test_seek_jump_eases_in_and_out_without_overshoot);
    RUN_TEST(test_seek_keeps_up_with_small_steps);
    RUN_TEST(test_seek_down_does_not_undershoot);
    RUN_TEST(test_retarget_keeps_its_speed);
    RUN_TEST(test_sweep_crosses_the_screen_then_rests);
    RUN_TEST(test_trail_covers_a_frames_jump);
    RUN_TEST(test_trail_grows_with_speed);
    RUN_TEST(test_glint_runs_up_then_waits);
    RUN_TEST(test_glint_waits_for_the_head_to_rest);
    RUN_TEST(test_handoff_keeps_a_head_short_of_the_fill);
    RUN_TEST(test_handoff_drops_a_head_past_the_fill);
    RUN_TEST(test_no_streak_backwards);
    RUN_TEST(test_level_is_bright_at_the_head_and_floor_behind);
    RUN_TEST(test_hot_core_and_colour);
    RUN_TEST(test_blend_ends_and_middle);
    RUN_TEST(test_seek_at_the_sims_frame);
    RUN_TEST(test_fade_holds_then_falls_to_zero);
    RUN_TEST(test_lite_ramps_up_then_holds);
    return UNITY_END();
}
