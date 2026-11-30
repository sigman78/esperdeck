/*
 * Unit tests for vthost: the title and the pending notification ring.
 */

#include <string.h>
#include <stdio.h>
#include "unity.h"
#include "vthost.h"

static vthost_t h;

void setUp(void)    { memset(&h, 0, sizeof h); }
void tearDown(void) {}

static void title(const char *s)
{
    const tsm_msg_t m = { .kind = TSM_MSG_TITLE, .title = s,
                          .title_len = strlen(s), .body = s, .body_len = 0 };
    vthost_on_msg(&h, &m);
}

static void note(const char *t, const char *b)
{
    const tsm_msg_t m = { .kind = TSM_MSG_NOTIFY, .title = t,
                          .title_len = strlen(t), .body = b,
                          .body_len = strlen(b) };
    vthost_on_msg(&h, &m);
}

void test_title_is_stored_and_copied_out(void)
{
    char buf[VTERM_TITLE_MAX];
    TEST_ASSERT_EQUAL_UINT(0, vthost_title(&h, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("", buf);
    title("user@box: ~");
    TEST_ASSERT_EQUAL_UINT(11, vthost_title(&h, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("user@box: ~", buf);
}

void test_title_gen_bumps_only_on_a_change(void)
{
    const uint32_t g0 = h.title_gen;
    title("a");
    TEST_ASSERT_EQUAL_UINT32(g0 + 1, h.title_gen);
    title("a");                      /* a program that rewrites it per frame */
    TEST_ASSERT_EQUAL_UINT32(g0 + 1, h.title_gen);
    title("b");
    TEST_ASSERT_EQUAL_UINT32(g0 + 2, h.title_gen);
    title("");
    TEST_ASSERT_EQUAL_UINT32(g0 + 3, h.title_gen);
    TEST_ASSERT_EQUAL_STRING("", h.title);
}

void test_long_title_is_cut_between_codepoints(void)
{
    /* VTERM_TITLE_MAX - 2 ASCII bytes, then U+2713 (3 bytes): one byte of
     * room remains, so the codepoint must go whole. */
    char s[VTERM_TITLE_MAX + 8];
    memset(s, 'x', VTERM_TITLE_MAX - 2);
    strcpy(s + VTERM_TITLE_MAX - 2, "\xe2\x9c\x93yz");
    title(s);
    TEST_ASSERT_EQUAL_UINT(VTERM_TITLE_MAX - 2, strlen(h.title));
    TEST_ASSERT_EQUAL_CHAR('x', h.title[VTERM_TITLE_MAX - 3]);
}

void test_title_copy_into_a_small_buffer_is_cut_between_codepoints(void)
{
    char buf[6];
    title("ab\xe2\x9c\x93" "cd");
    /* 5 bytes fit; "ab" + the 3-byte codepoint is exactly 5. */
    TEST_ASSERT_EQUAL_UINT(5, vthost_title(&h, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("ab\xe2\x9c\x93", buf);
    /* 4 bytes fit: the codepoint does not. */
    TEST_ASSERT_EQUAL_UINT(2, vthost_title(&h, buf, 5));
    TEST_ASSERT_EQUAL_STRING("ab", buf);
    TEST_ASSERT_EQUAL_UINT(0, vthost_title(&h, buf, 1));
    TEST_ASSERT_EQUAL_STRING("", buf);
    TEST_ASSERT_EQUAL_UINT(0, vthost_title(&h, buf, 0));
}

void test_notes_come_out_in_order(void)
{
    vterm_note_t n;
    uint32_t lost = 99;
    TEST_ASSERT_FALSE(vthost_take(&h, &n, &lost));
    note("Build", "done");
    note("", "second");
    TEST_ASSERT_EQUAL_UINT32(2, h.seq);
    TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
    TEST_ASSERT_EQUAL_STRING("Build", n.title);
    TEST_ASSERT_EQUAL_STRING("done", n.body);
    TEST_ASSERT_EQUAL_UINT32(0, lost);
    TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
    TEST_ASSERT_EQUAL_STRING("", n.title);
    TEST_ASSERT_EQUAL_STRING("second", n.body);
    TEST_ASSERT_FALSE(vthost_take(&h, &n, &lost));
}

void test_a_burst_keeps_the_newest_and_counts_the_rest(void)
{
    char b[16];
    for (int i = 1; i <= VTHOST_PENDING + 3; i++) {
        snprintf(b, sizeof b, "n%d", i);
        note("", b);
    }
    TEST_ASSERT_EQUAL_UINT32(VTHOST_PENDING + 3, h.seq);
    vterm_note_t n;
    uint32_t lost = 0;
    TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
    TEST_ASSERT_EQUAL_STRING("n4", n.body);          /* n1..n3 dropped */
    TEST_ASSERT_EQUAL_UINT32(3, lost);
    for (int i = 5; i <= VTHOST_PENDING + 3; i++) {
        TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
        snprintf(b, sizeof b, "n%d", i);
        TEST_ASSERT_EQUAL_STRING(b, n.body);
        TEST_ASSERT_EQUAL_UINT32(0, lost);           /* reported once */
    }
    TEST_ASSERT_FALSE(vthost_take(&h, &n, &lost));
}

void test_the_ring_wraps_cleanly(void)
{
    vterm_note_t n;
    uint32_t lost;
    char b[16];
    for (int i = 0; i < VTHOST_PENDING * 5; i++) {
        snprintf(b, sizeof b, "n%d", i);
        note("t", b);
        TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
        TEST_ASSERT_EQUAL_STRING(b, n.body);
        TEST_ASSERT_EQUAL_UINT32(0, lost);
    }
}

void test_long_note_fields_are_cut_between_codepoints(void)
{
    char t[VTERM_NOTE_TITLE_MAX + 8], b[VTERM_NOTE_BODY_MAX + 8];
    memset(t, 't', VTERM_NOTE_TITLE_MAX - 3);
    strcpy(t + VTERM_NOTE_TITLE_MAX - 3, "\xc3\xa9\xc3\xa9");   /* 2 + 2 */
    memset(b, 'b', VTERM_NOTE_BODY_MAX - 2);
    strcpy(b + VTERM_NOTE_BODY_MAX - 2, "\xe2\x9c\x93");
    note(t, b);
    vterm_note_t n;
    uint32_t lost;
    TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
    /* Title: room for the first 2-byte codepoint, not the second. */
    TEST_ASSERT_EQUAL_UINT(VTERM_NOTE_TITLE_MAX - 1, strlen(n.title));
    TEST_ASSERT_EQUAL_UINT8(0xA9, (uint8_t)n.title[VTERM_NOTE_TITLE_MAX - 2]);
    TEST_ASSERT_EQUAL_UINT(VTERM_NOTE_BODY_MAX - 2, strlen(n.body));
}

void test_title_and_notes_do_not_mix(void)
{
    title("shell");
    note("T", "B");
    TEST_ASSERT_EQUAL_STRING("shell", h.title);
    TEST_ASSERT_EQUAL_UINT8(1, h.count);
    title("other");
    TEST_ASSERT_EQUAL_UINT8(1, h.count);
    TEST_ASSERT_EQUAL_UINT32(1, h.seq);
}

void test_clear_forgets_text_and_keeps_counters_moving(void)
{
    title("old host");
    for (int i = 0; i < VTHOST_PENDING + 2; i++) note("", "x");
    const uint32_t gen = h.title_gen, seq = h.seq;
    vthost_clear(&h);
    char buf[8];
    vterm_note_t n;
    uint32_t lost = 7;
    TEST_ASSERT_EQUAL_UINT(0, vthost_title(&h, buf, sizeof buf));
    TEST_ASSERT_FALSE(vthost_take(&h, &n, &lost));
    TEST_ASSERT_EQUAL_UINT32(gen + 1, h.title_gen);   /* the title changed */
    TEST_ASSERT_EQUAL_UINT32(seq, h.seq);             /* never goes back   */
    note("", "fresh");
    TEST_ASSERT_TRUE(vthost_take(&h, &n, &lost));
    TEST_ASSERT_EQUAL_STRING("fresh", n.body);
    TEST_ASSERT_EQUAL_UINT32(0, lost);                /* old drops forgotten */

    const uint32_t gen2 = h.title_gen;
    vthost_clear(&h);                                 /* nothing to forget  */
    TEST_ASSERT_EQUAL_UINT32(gen2, h.title_gen);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_title_is_stored_and_copied_out);
    RUN_TEST(test_title_gen_bumps_only_on_a_change);
    RUN_TEST(test_long_title_is_cut_between_codepoints);
    RUN_TEST(test_title_copy_into_a_small_buffer_is_cut_between_codepoints);
    RUN_TEST(test_notes_come_out_in_order);
    RUN_TEST(test_a_burst_keeps_the_newest_and_counts_the_rest);
    RUN_TEST(test_the_ring_wraps_cleanly);
    RUN_TEST(test_long_note_fields_are_cut_between_codepoints);
    RUN_TEST(test_title_and_notes_do_not_mix);
    RUN_TEST(test_clear_forgets_text_and_keeps_counters_moving);
    return UNITY_END();
}
