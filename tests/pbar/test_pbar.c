#include "unity.h"
#include "pbar.h"

#include <string.h>

static pstatus_t S;

void setUp(void) { pstatus_init(&S); }
void tearDown(void) {}

static pbar_view_t view_of(const char *report)
{
    TEST_ASSERT_TRUE(pstatus_report(&S, report, strlen(report)));
    return pbar_view(pstatus_top(&S, NULL));
}

static pbar_view_t view_of_progress(const char *payload)
{
    pstatus_progress(&S, payload, strlen(payload));
    return pbar_view(pstatus_top(&S, NULL));
}

void test_no_record_hides(void)
{
    TEST_ASSERT_FALSE(pbar_view(NULL).show);
}

void test_idle_hides(void)
{
    TEST_ASSERT_FALSE(view_of("state=idle").show);
}

void test_working_with_percent_fills(void)
{
    const pbar_view_t v = view_of("state=working:progress=42");
    TEST_ASSERT_TRUE(v.show);
    TEST_ASSERT_FALSE(v.moving);
    TEST_ASSERT_EQUAL_INT(PBAR_RUN, v.tone);
    TEST_ASSERT_EQUAL_INT(420, v.permille);
}

void test_working_without_percent_moves(void)
{
    const pbar_view_t v = view_of("state=working");
    TEST_ASSERT_TRUE(v.show);
    TEST_ASSERT_TRUE(v.moving);
    TEST_ASSERT_EQUAL_INT(PBAR_RUN, v.tone);
}

void test_paused_keeps_percent_and_stops(void)
{
    view_of_progress("4;1;30");
    const pbar_view_t v = view_of_progress("4;4");
    TEST_ASSERT_TRUE(v.show);
    TEST_ASSERT_FALSE(v.moving);
    TEST_ASSERT_EQUAL_INT(PBAR_PAUSE, v.tone);
    TEST_ASSERT_EQUAL_INT(300, v.permille);
}

void test_paused_without_percent_fills(void)
{
    const pbar_view_t v = view_of_progress("4;4");
    TEST_ASSERT_EQUAL_INT(PBAR_PAUSE, v.tone);
    TEST_ASSERT_FALSE(v.moving);
    TEST_ASSERT_EQUAL_INT(1000, v.permille);
}

void test_blocked_is_still_and_waits(void)
{
    pbar_view_t v = view_of("state=blocked:kind=auth");
    TEST_ASSERT_EQUAL_INT(PBAR_WAIT, v.tone);
    TEST_ASSERT_FALSE(v.moving);
    TEST_ASSERT_EQUAL_INT(1000, v.permille);
    v = view_of("state=blocked:progress=60");
    TEST_ASSERT_EQUAL_INT(1000, v.permille);    /* a solid line */
    TEST_ASSERT_TRUE(v.solid);
}

void test_endings_light_up_solid(void)
{
    TEST_ASSERT_FALSE(view_of("state=working:progress=40").solid);
    pstatus_init(&S);
    pbar_view_t v = view_of("state=working:progress=100");
    TEST_ASSERT_TRUE(v.solid);
    TEST_ASSERT_FALSE(v.glint);
    pstatus_init(&S);
    TEST_ASSERT_TRUE(view_of("state=done").solid);
    pstatus_init(&S);
    TEST_ASSERT_FALSE(view_of("state=error").solid);
    pstatus_init(&S);
    TEST_ASSERT_FALSE(view_of("state=working").solid);
}

void test_error_keeps_percent_or_fills(void)
{
    pbar_view_t v = view_of("state=error");
    TEST_ASSERT_EQUAL_INT(PBAR_FAIL, v.tone);
    TEST_ASSERT_EQUAL_INT(1000, v.permille);
    view_of_progress("4;1;70");
    pstatus_init(&S);
    view_of_progress("4;1;70");
    v = view_of_progress("4;2");
    TEST_ASSERT_EQUAL_INT(PBAR_FAIL, v.tone);
    TEST_ASSERT_EQUAL_INT(700, v.permille);
}

void test_done_runs_full(void)
{
    const pbar_view_t v = view_of("state=done:progress=40");
    TEST_ASSERT_TRUE(v.show);
    TEST_ASSERT_EQUAL_INT(PBAR_DONE, v.tone);
    TEST_ASSERT_EQUAL_INT(1000, v.permille);
}

void test_head_heat_and_glint_by_state(void)
{
    pbar_view_t v = view_of("state=working:progress=40");
    TEST_ASSERT_GREATER_THAN_UINT8(200, v.hot);
    TEST_ASSERT_TRUE(v.glint);
    pstatus_init(&S);
    v = view_of("state=working");                       /* the comet */
    TEST_ASSERT_GREATER_THAN_UINT8(200, v.hot);
    TEST_ASSERT_FALSE(v.glint);
    pstatus_init(&S);
    view_of_progress("4;1;30");
    v = view_of_progress("4;4");                        /* paused: still */
    TEST_ASSERT_EQUAL_UINT8(0, v.hot);
    TEST_ASSERT_FALSE(v.glint);
    pstatus_init(&S);
    v = view_of("state=blocked");
    TEST_ASSERT_TRUE(v.hot > 0 && v.hot < 200);
    TEST_ASSERT_FALSE(v.glint);
    pstatus_init(&S);
    v = view_of("state=error");
    TEST_ASSERT_TRUE(v.hot > 0 && v.hot < 200);
    TEST_ASSERT_FALSE(v.glint);
    pstatus_init(&S);
    v = view_of("state=done");
    TEST_ASSERT_FALSE(v.glint);
    TEST_ASSERT_TRUE(v.finish);
}

void test_only_done_fades_out(void)
{
    TEST_ASSERT_FALSE(view_of("state=working:progress=40").finish);
    pstatus_init(&S);
    TEST_ASSERT_FALSE(view_of("state=blocked").finish);
    pstatus_init(&S);
    TEST_ASSERT_FALSE(view_of("state=error").finish);
}

void test_tone_names(void)
{
    TEST_ASSERT_EQUAL_STRING("run", pbar_tone_name(PBAR_RUN));
    TEST_ASSERT_EQUAL_STRING("done", pbar_tone_name(PBAR_DONE));
    TEST_ASSERT_EQUAL_STRING("?", pbar_tone_name(99));
}

static pbar_mark_t mark_of(const char *report)
{
    TEST_ASSERT_TRUE(pstatus_report(&S, report, strlen(report)));
    return pbar_mark(pstatus_top(&S, NULL));
}

void test_mark_vocabulary(void)
{
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_RUN, mark_of("state=working:progress=5"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_SPIN, mark_of("state=working"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_ALLOW, mark_of("state=blocked:kind=permission"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_ASK, mark_of("state=blocked:kind=question"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_AUTH, mark_of("state=blocked:kind=auth"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_WAIT, mark_of("state=blocked"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_DONE, mark_of("state=done"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_FAIL, mark_of("state=error"));
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_IDLE, mark_of("state=idle"));
}

void test_mark_paused_is_hold(void)
{
    pstatus_progress(&S, "4;4;30", 6);
    TEST_ASSERT_EQUAL_INT(PBAR_MARK_HOLD, pbar_mark(pstatus_top(&S, NULL)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mark_vocabulary);
    RUN_TEST(test_mark_paused_is_hold);
    RUN_TEST(test_no_record_hides);
    RUN_TEST(test_idle_hides);
    RUN_TEST(test_working_with_percent_fills);
    RUN_TEST(test_working_without_percent_moves);
    RUN_TEST(test_paused_keeps_percent_and_stops);
    RUN_TEST(test_paused_without_percent_fills);
    RUN_TEST(test_blocked_is_still_and_waits);
    RUN_TEST(test_error_keeps_percent_or_fills);
    RUN_TEST(test_done_runs_full);
    RUN_TEST(test_head_heat_and_glint_by_state);
    RUN_TEST(test_only_done_fades_out);
    RUN_TEST(test_endings_light_up_solid);
    RUN_TEST(test_tone_names);
    return UNITY_END();
}
