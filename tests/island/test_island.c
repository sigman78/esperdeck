/*
 * test_island -- where and when the status island shows, and its spring.
 */
#include "unity.h"
#include "island.h"

#include <string.h>

static pstatus_t S;
static island_t I;
static uint64_t T;

void setUp(void)
{
    pstatus_init(&S);
    island_init(&I);
    T = 1000;
}
void tearDown(void) {}

static const pstatus_record_t *rep(const char *t)
{
    TEST_ASSERT_TRUE(pstatus_report(&S, t, strlen(t)));
    return pstatus_top(&S, NULL);
}

static island_in_t in_for(const pstatus_record_t *r)
{
    return (island_in_t){ .top = r, .wide_w = 20, .compact_w = 20,
                          .mode = ISLAND_WORKING, .cols = 80 };
}

/* Run @p ms of 16 ms ticks; returns the widest span seen, in eighths. */
static int run(island_in_t *in, int ms)
{
    int widest = 0;
    for (int t = 0; t < ms; t += 16) {
        T += 16;
        in->now = T;
        island_step(&I, in);
        if (I.show && I.w8 > widest) widest = I.w8;
    }
    return widest;
}

void test_no_record_stays_down(void)
{
    island_in_t in = in_for(NULL);
    run(&in, 100);
    TEST_ASSERT_FALSE(I.show);
}

void test_opens_from_a_seed_and_settles_snappy(void)
{
    island_in_t in = in_for(rep("state=working"));
    in.now = T;
    island_step(&I, &in);
    TEST_ASSERT_TRUE(I.show);
    TEST_ASSERT_EQUAL_INT(ISLAND_SEED_W * 8, I.w8);
    TEST_ASSERT_FALSE(I.content);
    const int widest = run(&in, 500);
    TEST_ASSERT_GREATER_THAN_INT(20 * 8, widest);       /* overshoots */
    TEST_ASSERT_LESS_THAN_INT(22 * 8, widest);
    TEST_ASSERT_FALSE(I.moving);
    TEST_ASSERT_TRUE(I.content);
    TEST_ASSERT_EQUAL_INT(20 * 8, I.w8);
    TEST_ASSERT_EQUAL_INT(30 * 8, I.x8);
}

void test_content_waits_for_the_shape(void)
{
    island_in_t in = in_for(rep("state=working"));
    run(&in, 48);
    TEST_ASSERT_TRUE(I.moving);
    TEST_ASSERT_FALSE(I.content);
}

void test_unfolded_takes_the_line_compact_half(void)
{
    island_in_t in = in_for(rep("state=working"));
    in.wide_w = in.compact_w = 90;
    run(&in, 600);
    TEST_ASSERT_TRUE(I.wide);
    TEST_ASSERT_EQUAL_INT(78, I.tw);
    TEST_ASSERT_EQUAL_INT(8, I.x8);
    run(&in, (int)ISLAND_WIDE_MS);
    TEST_ASSERT_FALSE(I.wide);
    TEST_ASSERT_EQUAL_INT(40, I.tw);
    TEST_ASSERT_EQUAL_INT(40 * 8, I.w8);
}

static island_in_t two_sizes(const char *rec)
{
    island_in_t in = in_for(rep(rec));
    in.wide_w = 60;
    in.compact_w = 12;
    return in;
}

void test_news_unfolds_then_folds_back(void)
{
    island_in_t in = two_sizes("state=working:app=a");
    run(&in, 600);
    TEST_ASSERT_TRUE(I.wide);
    TEST_ASSERT_EQUAL_INT(60 * 8, I.w8);
    run(&in, (int)ISLAND_WIDE_MS);
    TEST_ASSERT_FALSE(I.wide);
    TEST_ASSERT_TRUE(I.show);                   /* compact, not gone */
    TEST_ASSERT_EQUAL_INT(12 * 8, I.w8);
    in.top = rep("state=working:app=a:progress=50");
    run(&in, 600);
    TEST_ASSERT_FALSE(I.wide);                  /* a percent is no news */
    in.top = rep("state=working:app=b");
    run(&in, 600);
    TEST_ASSERT_TRUE(I.wide);
}

void test_attention_stays_unfolded_until_a_key(void)
{
    island_in_t in = two_sizes("state=blocked:kind=permission");
    in.hold = true;
    run(&in, (int)ISLAND_WIDE_MS * 3);
    TEST_ASSERT_TRUE(I.wide);
    island_key(&I);
    run(&in, 600);
    TEST_ASSERT_FALSE(I.wide);
    TEST_ASSERT_EQUAL_INT(12 * 8, I.w8);
}

void test_key_folds_news_early(void)
{
    island_in_t in = two_sizes("state=working");
    run(&in, 300);
    island_key(&I);
    run(&in, 600);
    TEST_ASSERT_FALSE(I.wide);
}

void test_cursor_on_top_row_keeps_it_compact(void)
{
    island_in_t in = two_sizes("state=blocked");
    in.hold = true;
    in.cursor = true;
    in.cur_y = 0;
    in.cur_x = 0;
    run(&in, 600);
    TEST_ASSERT_FALSE(I.wide);
    TEST_ASSERT_EQUAL_INT(12, I.tw);
    in.cur_y = 3;                /* cursor leaves: it unfolds again */
    run(&in, 600);
    TEST_ASSERT_TRUE(I.wide);
}

void test_modes(void)
{
    island_in_t in = in_for(rep("state=idle"));
    run(&in, 600);
    TEST_ASSERT_FALSE(I.show);
    in.mode = ISLAND_ALWAYS;
    run(&in, 600);
    TEST_ASSERT_TRUE(I.show);
    in.mode = ISLAND_OFF;
    run(&in, 600);
    TEST_ASSERT_FALSE(I.show);
}

void test_shuts_under_the_toast(void)
{
    island_in_t in = in_for(rep("state=working"));
    run(&in, 600);
    in.toast = true;
    run(&in, 32);
    TEST_ASSERT_FALSE(I.want);
    TEST_ASSERT_TRUE(I.show);                  /* springing shut */
    run(&in, 400);
    TEST_ASSERT_FALSE(I.show);
}

void test_dismissed_stays_hidden_until_it_changes(void)
{
    const pstatus_record_t *r = rep("state=blocked:kind=auth:id=a");
    island_in_t in = in_for(r);
    run(&in, 600);
    island_dismiss(&I, r);
    run(&in, 600);
    TEST_ASSERT_FALSE(I.show);
    in.top = rep("state=blocked:kind=auth:id=a:progress=50");
    run(&in, 600);
    TEST_ASSERT_FALSE(I.show);   /* the percent is no change */
    in.top = rep("state=blocked:kind=permission:id=a");
    run(&in, 600);
    TEST_ASSERT_TRUE(I.show);
}

void test_dismissed_record_does_not_hide_another(void)
{
    island_dismiss(&I, rep("state=working:id=a"));
    island_in_t in = in_for(rep("state=blocked:id=b"));
    run(&in, 100);
    TEST_ASSERT_TRUE(I.want);
}

void test_remembers_several_dismissals(void)
{
    island_in_t in = in_for(rep("state=blocked:kind=auth:id=a"));
    run(&in, 600);
    island_dismiss(&I, in.top);
    in.top = rep("state=blocked:kind=auth:id=b");
    run(&in, 600);
    TEST_ASSERT_TRUE(I.want);
    island_dismiss(&I, in.top);
    TEST_ASSERT_TRUE(pstatus_report(&S, "state=done:id=b", 15));
    in.top = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_STRING("a", in.top->id);
    run(&in, 600);
    TEST_ASSERT_FALSE(I.show);
}

void test_cursor_slides_it_aside_then_back_after_2s(void)
{
    island_in_t in = in_for(rep("state=working"));
    run(&in, 600);
    in.cursor = true;
    in.cur_x = 35;
    run(&in, 16);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    TEST_ASSERT_TRUE(I.moving);                 /* it slides */
    run(&in, 600);
    TEST_ASSERT_EQUAL_INT(59 * 8, I.x8);
    in.cur_x = 2;                /* cursor leaves centre */
    run(&in, (int)ISLAND_ASIDE_MS - 700);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    run(&in, 200);
    TEST_ASSERT_EQUAL_INT(ISLAND_CENTRE, I.slot);
}

void test_text_up_means_whole_cells_and_full_width(void)
{
    island_in_t in = in_for(rep("state=working"));
    run(&in, 600);
    in.cursor = true;
    in.cur_x = 35;
    for (int t = 0; t < 600; t += 16) {
        run(&in, 16);
        if (!I.content) continue;
        TEST_ASSERT_EQUAL_INT(0, I.x8 & 7);
        TEST_ASSERT_GREATER_OR_EQUAL_INT(20 * 8, I.w8);
    }
}

void test_cursor_on_other_rows_is_ignored(void)
{
    island_in_t in = in_for(rep("state=working"));
    in.cursor = true;
    in.cur_y = 1;
    in.cur_x = 35;
    run(&in, 100);
    TEST_ASSERT_EQUAL_INT(ISLAND_CENTRE, I.slot);
}

void test_aside_holds_centre_for_2s(void)
{
    island_in_t in = in_for(rep("state=working"));
    run(&in, 600);
    in.cursor = true;
    in.cur_x = 35;               /* centre 30..49 */
    run(&in, 16);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
    in.cur_x = 65;               /* right 59..78, centre free */
    run(&in, 400);
    TEST_ASSERT_EQUAL_INT(ISLAND_LEFT, I.slot);
    in.cur_x = 5;                /* left 0..19, centre still held */
    run(&in, 400);
    TEST_ASSERT_EQUAL_INT(ISLAND_RIGHT, I.slot);
}

void test_cells_cover_the_drawn_span(void)
{
    island_in_t in = in_for(rep("state=working"));
    int x = 0, w = 0;
    TEST_ASSERT_FALSE(island_cells(&I, &x, &w));
    run(&in, 600);
    TEST_ASSERT_TRUE(island_cells(&I, &x, &w));
    TEST_ASSERT_EQUAL_INT(30, x);
    TEST_ASSERT_EQUAL_INT(20, w);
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
    RUN_TEST(test_no_record_stays_down);
    RUN_TEST(test_opens_from_a_seed_and_settles_snappy);
    RUN_TEST(test_content_waits_for_the_shape);
    RUN_TEST(test_unfolded_takes_the_line_compact_half);
    RUN_TEST(test_news_unfolds_then_folds_back);
    RUN_TEST(test_attention_stays_unfolded_until_a_key);
    RUN_TEST(test_key_folds_news_early);
    RUN_TEST(test_cursor_on_top_row_keeps_it_compact);
    RUN_TEST(test_modes);
    RUN_TEST(test_shuts_under_the_toast);
    RUN_TEST(test_dismissed_stays_hidden_until_it_changes);
    RUN_TEST(test_dismissed_record_does_not_hide_another);
    RUN_TEST(test_remembers_several_dismissals);
    RUN_TEST(test_cursor_slides_it_aside_then_back_after_2s);
    RUN_TEST(test_text_up_means_whole_cells_and_full_width);
    RUN_TEST(test_cursor_on_other_rows_is_ignored);
    RUN_TEST(test_aside_holds_centre_for_2s);
    RUN_TEST(test_cells_cover_the_drawn_span);
    RUN_TEST(test_slot_names);
    return UNITY_END();
}
