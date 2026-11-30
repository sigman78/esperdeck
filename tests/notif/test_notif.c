/*
 * Unit tests for notif: cleaning, merging, rate limits, history and the
 * card state of notifications from the remote.
 */

#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "notif.h"

static notif_t n;

void setUp(void)    { notif_init(&n, 0); }
void tearDown(void) {}

static const char *clean(const char *src)
{
    static char out[NOTIF_BODY_MAX];
    notif_clean(out, sizeof out, src);
    return out;
}

/* Post @p count distinct bodies, two seconds apart from @p t0: slow
 * enough for both rate limits. Returns the time of the last one. */
static uint64_t post_spaced(int count, bool front, uint64_t t0)
{
    char b[24];
    uint64_t t = t0;
    for (int i = 0; i < count; i++) {
        snprintf(b, sizeof b, "msg %d", i);
        t = t0 + (uint64_t)i * 2000;
        TEST_ASSERT_TRUE(notif_post(&n, "", b, front, t));
    }
    return t;
}

/* Cleaning */

void test_clean_trims_and_joins_spaces(void)
{
    TEST_ASSERT_EQUAL_STRING("build done", clean("   build    done  "));
    /* U+00A0, U+2003 and U+3000 are spaces too. */
    TEST_ASSERT_EQUAL_STRING("a b c d",
        clean("a\xc2\xa0" "b\xe2\x80\x83" "c\xe3\x80\x80" "d"));
    TEST_ASSERT_EQUAL_STRING("", clean(" \xc2\xa0 \xe2\x80\x83 "));
}

void test_clean_keeps_ordinary_text(void)
{
    TEST_ASSERT_EQUAL_STRING("caf\xc3\xa9 \xe2\x9c\x93 \xe6\x97\xa5",
                             clean("caf\xc3\xa9 \xe2\x9c\x93 \xe6\x97\xa5"));
}

void test_clean_drops_invisible_and_direction_characters(void)
{
    /* U+200B zero width space, U+202E right-to-left override, U+2066
     * isolate, U+FEFF, U+00AD soft hyphen, U+FE0F variation selector. */
    TEST_ASSERT_EQUAL_STRING("abcdefg",
        clean("a\xe2\x80\x8b" "b\xe2\x80\xae" "c\xe2\x81\xa6" "d\xef\xbb\xbf"
              "e\xc2\xad" "f\xef\xb8\x8f" "g"));
}

void test_clean_drops_replacement_characters_and_their_gap(void)
{
    /* An emoji arrives as U+FFFD. The deck shows text only. */
    TEST_ASSERT_EQUAL_STRING("done",
        clean("\xef\xbf\xbd\xef\xbf\xbd done \xef\xbf\xbd"));
    TEST_ASSERT_EQUAL_STRING("a b", clean("a \xef\xbf\xbd b"));
    TEST_ASSERT_EQUAL_STRING("", clean("\xef\xbf\xbd \xef\xbf\xbd"));
}

void test_clean_drops_control_and_malformed_bytes(void)
{
    /* vterm never sends these; the cleaner does not rely on that. */
    TEST_ASSERT_EQUAL_STRING("a b c", clean("a\tb\x1b\x7f\nc"));
    TEST_ASSERT_EQUAL_STRING("ab", clean("a\xc2\x9b" "b"));       /* C1 */
    TEST_ASSERT_EQUAL_STRING("ab", clean("a\xff\xfe\x80" "b"));
    TEST_ASSERT_EQUAL_STRING("ab", clean("a\xe2\x9c" "b"));       /* cut short */
    TEST_ASSERT_EQUAL_STRING("ab", clean("a\xf0\x9f\x98\x80" "b"));
}

void test_clean_cuts_between_characters(void)
{
    char out[8];
    /* 7 bytes fit. "abcde" + U+2713 needs 8: the character goes whole. */
    TEST_ASSERT_EQUAL_UINT(5, notif_clean(out, sizeof out, "abcde\xe2\x9c\x93z"));
    TEST_ASSERT_EQUAL_STRING("abcde", out);
    /* A cut never leaves a space at the end. */
    TEST_ASSERT_EQUAL_UINT(6, notif_clean(out, sizeof out, "abcdef  ghi"));
    TEST_ASSERT_EQUAL_STRING("abcdef", out);
    TEST_ASSERT_EQUAL_UINT(0, notif_clean(out, 1, "abc"));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_EQUAL_UINT(0, notif_clean(out, 0, "abc"));
}

/* History */

void test_post_keeps_newest_first(void)
{
    TEST_ASSERT_EQUAL_INT(0, notif_count(&n));
    TEST_ASSERT_NULL(notif_at(&n, 0));
    TEST_ASSERT_TRUE(notif_post(&n, "Build", " done ", false, 1000));
    TEST_ASSERT_TRUE(notif_post(&n, "", "second", false, 2500));
    TEST_ASSERT_EQUAL_INT(2, notif_count(&n));
    TEST_ASSERT_EQUAL_INT(2, notif_unread(&n));
    const notif_entry_t *e = notif_at(&n, 0);
    TEST_ASSERT_EQUAL_STRING("", e->title);
    TEST_ASSERT_EQUAL_STRING("second", e->body);
    TEST_ASSERT_EQUAL_UINT64(2500, e->at);
    TEST_ASSERT_EQUAL_UINT16(1, e->repeats);
    TEST_ASSERT_TRUE(e->unread);
    e = notif_at(&n, 1);
    TEST_ASSERT_EQUAL_STRING("Build", e->title);
    TEST_ASSERT_EQUAL_STRING("done", e->body);            /* no outer spaces */
    TEST_ASSERT_NULL(notif_at(&n, 2));
    TEST_ASSERT_NULL(notif_at(&n, -1));
}

void test_post_with_no_text_is_not_kept(void)
{
    const uint32_t gen = n.gen;
    TEST_ASSERT_FALSE(notif_post(&n, "  ", "\xef\xbf\xbd", true, 0));
    TEST_ASSERT_EQUAL_INT(0, notif_count(&n));
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_UINT32(gen, n.gen);
}

void test_off_mode_ignores_arrivals_and_keeps_history(void)
{
    notif_post(&n, "", "kept", false, 0);
    notif_config(&n, NOTIF_OFF, 8000);
    TEST_ASSERT_FALSE(notif_post(&n, "", "ignored", true, 5000));
    TEST_ASSERT_EQUAL_INT(1, notif_count(&n));
    TEST_ASSERT_EQUAL_STRING("kept", notif_at(&n, 0)->body);
    TEST_ASSERT_EQUAL_UINT32(0, notif_missed(&n));
}

void test_same_text_soon_after_joins_the_newest_entry(void)
{
    notif_post(&n, "T", "same", false, 1000);
    notif_mark_read(&n);
    TEST_ASSERT_TRUE(notif_post(&n, "T", " same ", false, 1000 + NOTIF_MERGE_MS));
    TEST_ASSERT_EQUAL_INT(1, notif_count(&n));
    const notif_entry_t *e = notif_at(&n, 0);
    TEST_ASSERT_EQUAL_UINT16(2, e->repeats);
    TEST_ASSERT_EQUAL_UINT64(1000 + NOTIF_MERGE_MS, e->at);
    TEST_ASSERT_TRUE(e->unread);                  /* it came again: unread */
    TEST_ASSERT_EQUAL_INT(1, notif_unread(&n));

    /* Later than the window: a new entry. */
    notif_post(&n, "T", "same", false, e->at + NOTIF_MERGE_MS + 1);
    TEST_ASSERT_EQUAL_INT(2, notif_count(&n));
    /* A different title or body: a new entry. */
    notif_post(&n, "U", "same", false, e->at + NOTIF_MERGE_MS + 2);
    notif_post(&n, "U", "other", false, e->at + NOTIF_MERGE_MS + 3);
    TEST_ASSERT_EQUAL_INT(4, notif_count(&n));
}

void test_repeats_do_not_use_the_flood_budget(void)
{
    for (int i = 0; i < 500; i++)
        TEST_ASSERT_TRUE(notif_post(&n, "", "tick", false, 100));
    TEST_ASSERT_EQUAL_INT(1, notif_count(&n));
    TEST_ASSERT_EQUAL_UINT16(500, notif_at(&n, 0)->repeats);
    TEST_ASSERT_EQUAL_UINT32(0, notif_missed(&n));
    TEST_ASSERT_TRUE(notif_post(&n, "", "other", false, 100));
    /* Two entries arrived behind the sheet, not 501. */
    TEST_ASSERT_EQUAL_INT(2, notif_take_away(&n));
}

void test_away_counts_entries_not_arrivals(void)
{
    /* Seen on a card and tapped, then the same text behind the sheet. */
    notif_post(&n, "", "done", true, 0);
    notif_dismiss(&n, true);
    notif_post(&n, "", "done", false, 1000);
    notif_post(&n, "", "done", false, 2000);
    TEST_ASSERT_EQUAL_INT(1, notif_take_away(&n));      /* new again, once */

    /* Unread already: a repeat behind the sheet adds nothing. */
    notif_post(&n, "", "other", true, 20000);
    notif_tick(&n, false, 20100);
    notif_post(&n, "", "other", false, 21000);
    TEST_ASSERT_EQUAL_INT(0, notif_take_away(&n));
}

void test_counters_stop_at_their_limit(void)
{
    n.away = UINT16_MAX;
    notif_post(&n, "", "one", false, 0);
    TEST_ASSERT_EQUAL_INT(UINT16_MAX, notif_take_away(&n));

    notif_post(&n, "", "two", true, 5000);
    n.popup_extra = UINT16_MAX;
    notif_post(&n, "", "three", true, 5001);
    notif_post(&n, "", "four", true, 5002);
    notif_post(&n, "", "five", true, 5003);             /* over the card rate */
    TEST_ASSERT_EQUAL_INT(UINT16_MAX, notif_popup_extra(&n));
}

void test_history_keeps_the_newest_entries(void)
{
    post_spaced(NOTIF_HISTORY + 4, false, 0);
    TEST_ASSERT_EQUAL_INT(NOTIF_HISTORY, notif_count(&n));
    TEST_ASSERT_EQUAL_INT(NOTIF_HISTORY, notif_unread(&n));
    char b[24];
    snprintf(b, sizeof b, "msg %d", NOTIF_HISTORY + 3);
    TEST_ASSERT_EQUAL_STRING(b, notif_at(&n, 0)->body);
    TEST_ASSERT_EQUAL_STRING("msg 4", notif_at(&n, NOTIF_HISTORY - 1)->body);
}

void test_unread_count_follows_evictions(void)
{
    uint64_t t = post_spaced(3, false, 0);
    notif_mark_read(&n);
    TEST_ASSERT_EQUAL_INT(0, notif_unread(&n));
    TEST_ASSERT_FALSE(notif_at(&n, 0)->unread);
    post_spaced(NOTIF_HISTORY - 1, false, t + 2000);    /* evicts 2 read ones */
    TEST_ASSERT_EQUAL_INT(NOTIF_HISTORY - 1, notif_unread(&n));
    post_spaced(2, false, t + 100000);                  /* 1 read, 1 unread */
    TEST_ASSERT_EQUAL_INT(NOTIF_HISTORY, notif_unread(&n));
}

void test_a_flood_replaces_only_part_of_the_history(void)
{
    uint64_t t = post_spaced(NOTIF_HISTORY, false, 0) + 60000;
    char b[24];
    int kept = 0;
    for (int i = 0; i < 200; i++) {
        snprintf(b, sizeof b, "flood %d", i);
        if (notif_post(&n, "", b, false, t)) kept++;
    }
    TEST_ASSERT_EQUAL_INT(NOTIF_KEEP_BURST, kept);
    TEST_ASSERT_EQUAL_UINT32(200 - NOTIF_KEEP_BURST, notif_missed(&n));
    /* The older half is still there. */
    TEST_ASSERT_EQUAL_INT(NOTIF_HISTORY, notif_count(&n));
    snprintf(b, sizeof b, "msg %d", NOTIF_HISTORY - 1);
    TEST_ASSERT_EQUAL_STRING(b, notif_at(&n, NOTIF_KEEP_BURST)->body);

    /* The budget returns one entry per period. */
    t += 3 * NOTIF_KEEP_REFILL_MS;
    kept = 0;
    for (int i = 0; i < 10; i++) {
        snprintf(b, sizeof b, "later %d", i);
        if (notif_post(&n, "", b, false, t)) kept++;
    }
    TEST_ASSERT_EQUAL_INT(3, kept);
}

void test_lost_upstream_counts_as_missed(void)
{
    const uint32_t gen = n.gen;
    notif_lost(&n, 5);
    notif_lost(&n, 0);
    TEST_ASSERT_EQUAL_UINT32(5, notif_missed(&n));
    TEST_ASSERT_NOT_EQUAL(gen, n.gen);
}

void test_mark_read_and_clear(void)
{
    post_spaced(3, true, 0);
    notif_lost(&n, 2);
    notif_mark_read(&n);
    TEST_ASSERT_EQUAL_INT(0, notif_unread(&n));
    TEST_ASSERT_EQUAL_INT(3, notif_count(&n));
    TEST_ASSERT_NOT_NULL(notif_popup(&n));

    notif_clear(&n);
    TEST_ASSERT_EQUAL_INT(0, notif_count(&n));
    TEST_ASSERT_EQUAL_INT(0, notif_unread(&n));
    TEST_ASSERT_EQUAL_UINT32(0, notif_missed(&n));
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_INT(0, notif_take_away(&n));
    /* The settings survive a clear. */
    TEST_ASSERT_TRUE(notif_post(&n, "", "after", true, 900000));
    TEST_ASSERT_NOT_NULL(notif_popup(&n));
}

/* The card */

void test_card_goes_up_in_front_and_leaves_on_time(void)
{
    notif_config(&n, NOTIF_POPUP, 4000);
    TEST_ASSERT_NULL(notif_popup(&n));
    notif_post(&n, "Build", "done", true, 1000);
    const notif_entry_t *e = notif_popup(&n);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_STRING("done", e->body);
    TEST_ASSERT_EQUAL_INT(0, notif_popup_extra(&n));
    TEST_ASSERT_FALSE(notif_tick(&n, true, 4999));
    TEST_ASSERT_NOT_NULL(notif_popup(&n));
    TEST_ASSERT_TRUE(notif_tick(&n, true, 5000));
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_FALSE(notif_tick(&n, true, 6000));      /* reported once */
    TEST_ASSERT_TRUE(notif_at(&n, 0)->unread);          /* time is not a tap */
}

void test_card_stays_without_a_timer(void)
{
    notif_config(&n, NOTIF_POPUP, 0);
    notif_post(&n, "", "wait for me", true, 0);
    TEST_ASSERT_FALSE(notif_tick(&n, true, 86400000ull * 30));
    TEST_ASSERT_NOT_NULL(notif_popup(&n));
    notif_dismiss(&n, false);
    TEST_ASSERT_NULL(notif_popup(&n));
}

void test_a_tap_marks_the_entry_read(void)
{
    notif_post(&n, "", "one", true, 0);
    notif_dismiss(&n, true);
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_FALSE(notif_at(&n, 0)->unread);
    TEST_ASSERT_EQUAL_INT(0, notif_unread(&n));

    notif_post(&n, "", "two", true, 3000);
    notif_dismiss(&n, false);                           /* F12, not a tap */
    TEST_ASSERT_TRUE(notif_at(&n, 0)->unread);
    TEST_ASSERT_EQUAL_INT(1, notif_unread(&n));
    notif_dismiss(&n, true);                            /* no card: no-op */
    TEST_ASSERT_EQUAL_INT(1, notif_unread(&n));
}

void test_no_card_while_the_terminal_is_hidden(void)
{
    notif_post(&n, "", "one", false, 0);
    notif_post(&n, "", "two", false, 3000);
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_INT(2, notif_take_away(&n));
    TEST_ASSERT_EQUAL_INT(0, notif_take_away(&n));      /* read once */
    /* Back in front: old ones do not pop up. */
    TEST_ASSERT_FALSE(notif_tick(&n, true, 4000));
    TEST_ASSERT_NULL(notif_popup(&n));
}

void test_card_comes_down_when_the_terminal_hides(void)
{
    notif_post(&n, "", "one", true, 0);
    TEST_ASSERT_TRUE(notif_tick(&n, false, 100));
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_TRUE(notif_at(&n, 0)->unread);
    TEST_ASSERT_EQUAL_INT(0, notif_take_away(&n));      /* its card showed */
}

void test_quiet_mode_keeps_history_and_stays_silent(void)
{
    notif_config(&n, NOTIF_QUIET, 8000);
    notif_post(&n, "", "one", true, 0);
    notif_post(&n, "", "two", false, 3000);
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_INT(2, notif_count(&n));
    TEST_ASSERT_EQUAL_INT(2, notif_unread(&n));
    TEST_ASSERT_EQUAL_INT(0, notif_take_away(&n));
}

void test_leaving_popup_mode_takes_the_card_down(void)
{
    notif_post(&n, "", "one", true, 0);
    notif_config(&n, NOTIF_QUIET, 8000);
    TEST_ASSERT_NULL(notif_popup(&n));
    notif_config(&n, NOTIF_POPUP, 8000);
    notif_post(&n, "", "two", true, 3000);
    notif_config(&n, NOTIF_OFF, 8000);
    TEST_ASSERT_NULL(notif_popup(&n));
}

void test_a_newer_notification_replaces_the_card(void)
{
    notif_config(&n, NOTIF_POPUP, 4000);
    notif_post(&n, "", "one", true, 0);
    notif_post(&n, "", "two", true, 3000);
    TEST_ASSERT_EQUAL_STRING("two", notif_popup(&n)->body);
    TEST_ASSERT_EQUAL_INT(1, notif_popup_extra(&n));
    /* The timer starts again with the new card. */
    TEST_ASSERT_FALSE(notif_tick(&n, true, 6999));
    TEST_ASSERT_TRUE(notif_tick(&n, true, 7000));
    /* A fresh card counts from zero. */
    notif_post(&n, "", "three", true, 20000);
    TEST_ASSERT_EQUAL_INT(0, notif_popup_extra(&n));
}

void test_cards_are_rate_limited_and_the_counter_still_moves(void)
{
    char b[16];
    for (int i = 1; i <= NOTIF_POPUP_BURST + 2; i++) {
        snprintf(b, sizeof b, "n%d", i);
        TEST_ASSERT_TRUE(notif_post(&n, "", b, true, 1000 + (uint64_t)i));
    }
    /* The burst showed; the two after it only count. */
    snprintf(b, sizeof b, "n%d", NOTIF_POPUP_BURST);
    TEST_ASSERT_EQUAL_STRING(b, notif_popup(&n)->body);
    TEST_ASSERT_EQUAL_INT(NOTIF_POPUP_BURST + 1, notif_popup_extra(&n));
    TEST_ASSERT_EQUAL_INT(NOTIF_POPUP_BURST + 2, notif_count(&n));

    /* One refill period later the next one shows. */
    notif_post(&n, "", "later", true, 1100 + NOTIF_POPUP_REFILL_MS);
    TEST_ASSERT_EQUAL_STRING("later", notif_popup(&n)->body);
}

void test_rate_limited_arrival_with_no_card_stays_silent(void)
{
    char b[16];
    for (int i = 0; i < NOTIF_POPUP_BURST; i++) {
        snprintf(b, sizeof b, "n%d", i);
        notif_post(&n, "", b, true, 1000);
    }
    notif_dismiss(&n, true);
    notif_post(&n, "", "quiet one", true, 1001);
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_STRING("quiet one", notif_at(&n, 0)->body);
}

void test_a_repeat_neither_extends_nor_raises_the_card(void)
{
    notif_config(&n, NOTIF_POPUP, 4000);
    notif_post(&n, "", "same", true, 0);
    notif_post(&n, "", "same", true, 3000);
    TEST_ASSERT_EQUAL_UINT16(2, notif_popup(&n)->repeats);
    TEST_ASSERT_EQUAL_INT(0, notif_popup_extra(&n));
    TEST_ASSERT_TRUE(notif_tick(&n, true, 4000));       /* the first timer */
    notif_post(&n, "", "same", true, 5000);
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_UINT16(3, notif_at(&n, 0)->repeats);
}

void test_card_closes_when_its_entry_leaves_the_history(void)
{
    notif_config(&n, NOTIF_POPUP, 0);
    notif_post(&n, "", "pinned", true, 0);
    /* The shell skipped a tick: arrivals with the terminal hidden. */
    post_spaced(NOTIF_HISTORY - 1, false, 2000);
    TEST_ASSERT_EQUAL_STRING("pinned", notif_popup(&n)->body);
    post_spaced(1, false, 200000);
    TEST_ASSERT_NULL(notif_popup(&n));
    TEST_ASSERT_EQUAL_INT(NOTIF_HISTORY, notif_unread(&n));
}

void test_gen_moves_with_every_drawn_change(void)
{
    uint32_t g = n.gen;
    notif_post(&n, "", "a", true, 0);
    TEST_ASSERT_NOT_EQUAL(g, n.gen); g = n.gen;
    notif_post(&n, "", "a", true, 10);                  /* repeat count */
    TEST_ASSERT_NOT_EQUAL(g, n.gen); g = n.gen;
    notif_tick(&n, true, 20);                           /* nothing changed */
    TEST_ASSERT_EQUAL_UINT32(g, n.gen);
    notif_tick(&n, true, 9000);                         /* card left */
    TEST_ASSERT_NOT_EQUAL(g, n.gen); g = n.gen;
    notif_mark_read(&n);
    TEST_ASSERT_NOT_EQUAL(g, n.gen); g = n.gen;
    notif_mark_read(&n);                                /* already read */
    TEST_ASSERT_EQUAL_UINT32(g, n.gen);
    notif_clear(&n);
    TEST_ASSERT_NOT_EQUAL(g, n.gen);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clean_trims_and_joins_spaces);
    RUN_TEST(test_clean_keeps_ordinary_text);
    RUN_TEST(test_clean_drops_invisible_and_direction_characters);
    RUN_TEST(test_clean_drops_replacement_characters_and_their_gap);
    RUN_TEST(test_clean_drops_control_and_malformed_bytes);
    RUN_TEST(test_clean_cuts_between_characters);
    RUN_TEST(test_post_keeps_newest_first);
    RUN_TEST(test_post_with_no_text_is_not_kept);
    RUN_TEST(test_off_mode_ignores_arrivals_and_keeps_history);
    RUN_TEST(test_same_text_soon_after_joins_the_newest_entry);
    RUN_TEST(test_repeats_do_not_use_the_flood_budget);
    RUN_TEST(test_away_counts_entries_not_arrivals);
    RUN_TEST(test_counters_stop_at_their_limit);
    RUN_TEST(test_history_keeps_the_newest_entries);
    RUN_TEST(test_unread_count_follows_evictions);
    RUN_TEST(test_a_flood_replaces_only_part_of_the_history);
    RUN_TEST(test_lost_upstream_counts_as_missed);
    RUN_TEST(test_mark_read_and_clear);
    RUN_TEST(test_card_goes_up_in_front_and_leaves_on_time);
    RUN_TEST(test_card_stays_without_a_timer);
    RUN_TEST(test_a_tap_marks_the_entry_read);
    RUN_TEST(test_no_card_while_the_terminal_is_hidden);
    RUN_TEST(test_card_comes_down_when_the_terminal_hides);
    RUN_TEST(test_quiet_mode_keeps_history_and_stays_silent);
    RUN_TEST(test_leaving_popup_mode_takes_the_card_down);
    RUN_TEST(test_a_newer_notification_replaces_the_card);
    RUN_TEST(test_cards_are_rate_limited_and_the_counter_still_moves);
    RUN_TEST(test_rate_limited_arrival_with_no_card_stays_silent);
    RUN_TEST(test_a_repeat_neither_extends_nor_raises_the_card);
    RUN_TEST(test_card_closes_when_its_entry_leaves_the_history);
    RUN_TEST(test_gen_moves_with_every_drawn_change);
    return UNITY_END();
}
