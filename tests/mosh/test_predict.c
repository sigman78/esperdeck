/* Local echo (mosh_predict) against hand-made server screens. */

#include "unity.h"
#include "mosh_predict.h"
#include "tsm.h"
#include <stdlib.h>
#include <string.h>

#define COLS 20
#define ROWS 8

void setUp(void) {}
void tearDown(void) {}

static uint8_t *s_screen, *s_out;
static mosh_predict_t *P;
static mosh_predict_link_t L;
static uint64_t T;

/* The server's screen: @p text fed to a fresh terminal. */
static void screen(const char *text)
{
    tsm_t *t = tsm_new(COLS, ROWS, 0);
    tsm_feed(t, (const uint8_t *)text, strlen(text));
    tsm_save(t, s_screen);
    tsm_free(t);
}

static void start(mosh_predict_mode_t mode, uint32_t interval)
{
    const size_t sz = tsm_snap_size(COLS, ROWS);
    s_screen = calloc(1, sz);
    s_out = calloc(1, sz);
    P = mosh_predict_new(COLS, ROWS, mode);
    L = (mosh_predict_link_t){ .sent = 0, .echo_ack = 0, .send_interval = interval };
    T = 1000;
}

static void stop(void)
{
    mosh_predict_free(P);
    free(s_screen);
    free(s_out);
}

static void type(const char *keys)
{
    mosh_predict_keys(P, (const uint8_t *)keys, strlen(keys), s_screen, &L, T);
    L.sent++;                           /* the keys go out in the next state */
}

/* The server echoed everything sent, 50 ms ago, onto @p text. */
static void echo(const char *text)
{
    T += 60;
    screen(text);
    L.echo_ack = L.sent;
    mosh_predict_cull(P, s_screen, &L, T);
}

static const char *row_text(const void *snap, int row)
{
    static char buf[COLS + 1];
    const tsm_cell_t *c = tsm_snap_cells_ro(snap) + row * COLS;
    for (int i = 0; i < COLS; i++) buf[i] = c[i].cp ? (char)c[i].cp : ' ';
    buf[COLS] = 0;
    for (int i = COLS - 1; i >= 0 && buf[i] == ' '; i--) buf[i] = 0;
    return buf;
}

static int cursor_col(const void *snap)
{
    int r, c;
    tsm_snap_cursor(snap, &r, &c);
    return c;
}

/* Prove the first epoch: one key the server echoes. */
static void proven(void)
{
    screen("$ ");
    type("a");
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));   /* unproven */
    echo("$ a");
}

static void test_shows_after_one_echo(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    proven();
    type("bc");
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_STRING("$ abc", row_text(s_out, 0));
    TEST_ASSERT_EQUAL_INT(5, cursor_col(s_out));
    TEST_ASSERT_EQUAL_STRING("$ a", row_text(s_screen, 0));    /* screen untouched */
    echo("$ abc");                                             /* confirmed */
    TEST_ASSERT_FALSE(mosh_predict_active(P));
    stop();
}

static void test_wrong_guess_clears(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    proven();
    type("b");
    echo("$ aX");                       /* the program drew something else */
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_FALSE(mosh_predict_active(P));
    stop();
}

static void test_no_echo_stays_hidden(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    proven();
    type("\r");                         /* Enter: a new epoch */
    echo("$ a\r\nPassword: ");
    type("secret");
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    echo("$ a\r\nPassword: ");          /* applied, not echoed */
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    type("more");
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    stop();
}

static void test_backspace_and_arrows(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    proven();
    type("bc");
    echo("$ abc");
    type("\x7f");
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_STRING("$ ab", row_text(s_out, 0));
    TEST_ASSERT_EQUAL_INT(4, cursor_col(s_out));
    echo("$ ab");
    type("\x1b[D\x1bOD");               /* left, in both cursor modes */
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_INT(2, cursor_col(s_out));
    type("\x1b[1;5D");                  /* ctrl+left: not modelled, */
    type("Z");                          /* so what follows stays hidden */
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_STRING("$ ab", row_text(s_out, 0));
    TEST_ASSERT_EQUAL_INT(2, cursor_col(s_out));
    stop();
}

static void test_insert_shifts_right(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    proven();
    type("bc");
    echo("$ abc");
    type("\x1b[D\x1b[D");
    echo("$ abc\x1b[4G");               /* cursor back on b */
    type("X");
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_STRING("$ aXbc", row_text(s_out, 0));
    TEST_ASSERT_EQUAL_INT(4, cursor_col(s_out));
    stop();
}

static void test_adaptive(void)
{
    start(MOSH_PREDICT_ADAPTIVE, 20);   /* a fast link: hidden */
    proven();
    type("b");
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    T += 300;                           /* late echo: shown */
    mosh_predict_cull(P, s_screen, &L, T);
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    stop();

    start(MOSH_PREDICT_ADAPTIVE, 40);   /* a slow link: shown */
    proven();
    type("b");
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    const tsm_cell_t *c = tsm_snap_cells_ro(s_out) + 3;
    TEST_ASSERT_EQUAL_HEX8(0, c->attrs & CELL_ATTR_UNDERLINE);
    stop();
}

static void test_very_slow_link_underlines(void)
{
    start(MOSH_PREDICT_ADAPTIVE, 100);
    proven();
    type("b");
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    const tsm_cell_t *c = tsm_snap_cells_ro(s_out) + 3;
    TEST_ASSERT_EQUAL_UINT16('b', c->cp);
    TEST_ASSERT_NOT_EQUAL(0, c->attrs & CELL_ATTR_UNDERLINE);
    stop();
}

static void test_off_draws_nothing(void)
{
    start(MOSH_PREDICT_OFF, 100);
    screen("$ ");
    type("a");
    echo("$ a");
    type("b");
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_FALSE(mosh_predict_active(P));
    stop();
}

static void test_utf8_and_wide(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    proven();
    type("\xc3\xa9");                   /* e acute: one column */
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_UINT16(0xE9, (tsm_snap_cells_ro(s_out) + 3)->cp);
    echo("$ a\xc3\xa9");
    type("\xe4\xb8\xad");               /* a wide character: not modelled */
    TEST_ASSERT_FALSE(mosh_predict_draw(P, s_screen, s_out));
    stop();
}

/* Lines typed into cat: every Enter lands at column 0 and every guess
 * comes true. More rows than the engine has slots for. */
static void test_more_lines_than_slots(void)
{
    start(MOSH_PREDICT_ALWAYS, 20);
    char text[128] = "";
    screen(text);
    for (int i = 0; i < 6; i++) {
        type("x");
        strcat(text, "x");
        echo(text);
        type("\r");
        strcat(text, "\r\n");
        echo(text);
    }
    type("y");
    echo(text);                         /* not echoed: wrong, all cleared */
    type("z");                          /* the next line still guesses */
    TEST_ASSERT_TRUE(mosh_predict_active(P));
    strcat(text, "z");
    echo(text);
    type("w");
    TEST_ASSERT_TRUE(mosh_predict_draw(P, s_screen, s_out));
    TEST_ASSERT_EQUAL_STRING("zw", row_text(s_out, 6));
    stop();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shows_after_one_echo);
    RUN_TEST(test_wrong_guess_clears);
    RUN_TEST(test_no_echo_stays_hidden);
    RUN_TEST(test_backspace_and_arrows);
    RUN_TEST(test_insert_shifts_right);
    RUN_TEST(test_adaptive);
    RUN_TEST(test_very_slow_link_underlines);
    RUN_TEST(test_off_draws_nothing);
    RUN_TEST(test_utf8_and_wide);
    RUN_TEST(test_more_lines_than_slots);
    return UNITY_END();
}
