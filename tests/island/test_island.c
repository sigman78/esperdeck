/*
 * test_island -- where and when the status island shows.
 */
#include "unity.h"
#include "island.h"

#include <string.h>

static pstatus_t S;
static island_t I;

void setUp(void)
{
    pstatus_init(&S);
    island_init(&I);
}
void tearDown(void) {}

static const pstatus_record_t *rep(const char *t)
{
    TEST_ASSERT_TRUE(pstatus_report(&S, t, strlen(t)));
    return pstatus_top(&S, NULL);
}

static island_in_t in_for(const pstatus_record_t *r, uint64_t now)
{
    return (island_in_t){ .top = r, .full_w = 20, .mode = ISLAND_WORKING,
                          .cols = 80, .now = now };
}

static void step(island_in_t in) { island_step(&I, &in); }

void test_no_record_hides(void)
{
    step(in_for(NULL, 0));
    TEST_ASSERT_FALSE(I.show);
}

void test_appears_whole_at_top_centre(void)
{
    step(in_for(rep("state=working"), 0));
    TEST_ASSERT_TRUE(I.show);
    TEST_ASSERT_EQUAL_INT(20, I.w);
    TEST_ASSERT_EQUAL_INT(30, I.x);
    TEST_ASSERT_EQUAL_INT(ISLAND_CENTRE, I.slot);
}

void test_width_capped_at_half_and_eases(void)
{
    island_in_t in = in_for(rep("state=working"), 0);
    in.full_w = 70;
    step(in);
    TEST_ASSERT_EQUAL_INT(40, I.w);
    in.full_w = 10;
    step(in);
    TEST_ASSERT_EQUAL_INT(30, I.w);
    for (int i = 0; i < 20; i++) step(in);
    TEST_ASSERT_EQUAL_INT(10, I.w);
}

void test_modes(void)
{
    island_in_t in = in_for(rep("state=idle"), 0);
    step(in);
    TEST_ASSERT_FALSE(I.show);
    in.mode = ISLAND_ALWAYS;
    step(in);
    TEST_ASSERT_TRUE(I.show);
    in.mode = ISLAND_OFF;
    step(in);
    TEST_ASSERT_FALSE(I.show);
}

void test_toast_hides(void)
{
    island_in_t in = in_for(rep("state=working"), 0);
    in.toast = true;
    step(in);
    TEST_ASSERT_FALSE(I.show);
}

void test_dismissed_stays_hidden_until_it_changes(void)
{
    const pstatus_record_t *r = rep("state=blocked:kind=auth:id=a");
    step(in_for(r, 0));
    island_dismiss(&I, r);
    step(in_for(r, 10));
    TEST_ASSERT_FALSE(I.show);
    r = rep("state=blocked:kind=auth:id=a:progress=50");
    step(in_for(r, 20));
    TEST_ASSERT_FALSE(I.show);   /* the percent is no change */
    r = rep("state=blocked:kind=permission:id=a");
    step(in_for(r, 30));
    TEST_ASSERT_TRUE(I.show);
}

void test_dismissed_record_does_not_hide_another(void)
{
    const pstatus_record_t *a = rep("state=working:id=a");
    island_dismiss(&I, a);
    const pstatus_record_t *b = rep("state=blocked:id=b");
    step(in_for(b, 0));
    TEST_ASSERT_TRUE(I.show);
}

void test_cursor_moves_it_aside_then_back_after_2s(void)
{
    island_in_t in = in_for(rep("state=working"), 0);
    step(in);
    in.cursor = true;
    in.cur_y = 0;
    in.cur_x = 35;
    in.now = 100;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    TEST_ASSERT_EQUAL_INT(59, I.x);
    in.cur_x = 2;                /* cursor leaves centre */
    in.now = 100 + ISLAND_ASIDE_MS - 1;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    in.now = 100 + ISLAND_ASIDE_MS;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_CENTRE, I.slot);
}

void test_cursor_on_other_rows_is_ignored(void)
{
    island_in_t in = in_for(rep("state=working"), 0);
    in.cursor = true;
    in.cur_y = 1;
    in.cur_x = 35;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_CENTRE, I.slot);
}

void test_right_covered_goes_left(void)
{
    island_in_t in = in_for(rep("state=working"), 0);
    in.cursor = true;
    in.cur_x = 35;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    in.full_w = 50;              /* capped at 40: centre 20..59 */
    in.cur_x = 45;               /* in centre and right (39..78) */
    for (int i = 0; i < 20; i++) step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_LEFT, I.slot);
    TEST_ASSERT_EQUAL_INT(0, I.x);
}

void test_remembers_several_dismissals(void)
{
    const pstatus_record_t *a = rep("state=blocked:kind=auth:id=a");
    step(in_for(a, 0));
    island_dismiss(&I, a);
    const pstatus_record_t *b = rep("state=blocked:kind=auth:id=b");
    step(in_for(b, 10));
    TEST_ASSERT_TRUE(I.show);
    island_dismiss(&I, b);
    TEST_ASSERT_TRUE(pstatus_report(&S, "state=done:id=b", 15));
    const pstatus_record_t *top = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_STRING("a", top->id);
    step(in_for(top, 20));
    TEST_ASSERT_FALSE(I.show);
}

void test_aside_holds_centre_for_2s(void)
{
    island_in_t in = in_for(rep("state=working"), 0);
    step(in);
    in.cursor = true;
    in.cur_x = 35;               /* centre 30..49 */
    in.now = 100;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    in.cur_x = 65;               /* right 59..78, centre free */
    in.now = 500;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_LEFT, I.slot);
    in.cur_x = 5;                /* left 0..19, centre still held */
    in.now = 900;
    step(in);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
}

void test_slot_names(void)
{
    TEST_ASSERT_EQUAL_STRING("centre", island_slot_name(ISLAND_CENTRE));
    TEST_ASSERT_EQUAL_STRING("left", island_slot_name(ISLAND_LEFT));
    TEST_ASSERT_EQUAL_STRING("?", island_slot_name(9));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_record_hides);
    RUN_TEST(test_appears_whole_at_top_centre);
    RUN_TEST(test_width_capped_at_half_and_eases);
    RUN_TEST(test_modes);
    RUN_TEST(test_toast_hides);
    RUN_TEST(test_dismissed_stays_hidden_until_it_changes);
    RUN_TEST(test_dismissed_record_does_not_hide_another);
    RUN_TEST(test_cursor_moves_it_aside_then_back_after_2s);
    RUN_TEST(test_cursor_on_other_rows_is_ignored);
    RUN_TEST(test_right_covered_goes_left);
    RUN_TEST(test_remembers_several_dismissals);
    RUN_TEST(test_aside_holds_centre_for_2s);
    RUN_TEST(test_slot_names);
    return UNITY_END();
}
