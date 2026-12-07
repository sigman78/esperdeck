/* mosh start-up: the command line and the output scanner. */
#include "unity.h"
#include "mosh_start.h"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static void feed(mosh_start_t *s, const char *text)
{
    while (*text) {
        const char *nl = strchr(text, '\n');
        const size_t len = nl ? (size_t)(nl - text) : strlen(text);
        mosh_start_line(s, text, len);
        text += len + (nl ? 1 : 0);
    }
}

static void test_cmd_defaults(void)
{
    char out[256];
    const mosh_start_opts_t o = { 0 };
    TEST_ASSERT_TRUE(mosh_start_cmd(out, sizeof(out), &o) > 0);
    TEST_ASSERT_EQUAL_STRING("mosh-server new -c 256 -s -l 'LANG=en_US.UTF-8'", out);
}

static void test_cmd_all_options(void)
{
    char out[256];
    const mosh_start_opts_t o = {
        .command = "/opt/mosh/bin/mosh-server", .locale = "LC_ALL=C.UTF-8",
        .port_lo = 60001, .port_hi = 60010, .orphan_s = 86400, .truecolor = true,
    };
    TEST_ASSERT_TRUE(mosh_start_cmd(out, sizeof(out), &o) > 0);
    TEST_ASSERT_EQUAL_STRING("env MOSH_SERVER_NETWORK_TMOUT=86400 COLORTERM=truecolor "
                             "/opt/mosh/bin/mosh-server new -c 256 -s -l 'LC_ALL=C.UTF-8' "
                             "-p 60001:60010", out);
    const mosh_start_opts_t one = { .port_lo = 60005 };
    TEST_ASSERT_TRUE(mosh_start_cmd(out, sizeof(out), &one) > 0);
    TEST_ASSERT_EQUAL_STRING("mosh-server new -c 256 -s -l 'LANG=en_US.UTF-8' -p 60005", out);
}

static void test_cmd_refuses_quotes_and_overflow(void)
{
    char out[256];
    const mosh_start_opts_t q = { .locale = "LANG=x'; rm -rf ~; '" };
    TEST_ASSERT_EQUAL_UINT(0, mosh_start_cmd(out, sizeof(out), &q));
    const mosh_start_opts_t c = { .command = "mosh-server\nreboot" };
    TEST_ASSERT_EQUAL_UINT(0, mosh_start_cmd(out, sizeof(out), &c));
    const mosh_start_opts_t o = { .orphan_s = 86400 };
    TEST_ASSERT_EQUAL_UINT(0, mosh_start_cmd(out, 20, &o));
    TEST_ASSERT_EQUAL_STRING("", out);
}

/* Every option at its longest fits in the documented size, exactly. */
static void test_cmd_longest_fits(void)
{
    char cmd[96], loc[40], out[sizeof(cmd) + sizeof(loc) - 2 + MOSH_START_CMD_FIXED + 1];
    memset(cmd, 'c', sizeof(cmd) - 1);
    cmd[sizeof(cmd) - 1] = '\0';
    memset(loc, 'l', sizeof(loc) - 1);
    loc[sizeof(loc) - 1] = '\0';
    const mosh_start_opts_t o = {
        .command = cmd, .locale = loc, .port_lo = 65534, .port_hi = 65535,
        .orphan_s = 4294967295u, .truecolor = true,
    };
    TEST_ASSERT_EQUAL_UINT(sizeof(out) - 1, mosh_start_cmd(out, sizeof(out), &o));
    TEST_ASSERT_EQUAL_UINT(0, mosh_start_cmd(out, sizeof(out) - 1, &o));
}

/* The host's command runs under the login shell, quoted once. */
static void test_cmd_run(void)
{
    char out[512];
    const mosh_start_opts_t o = { .run = "tmux new -A -s deck" };
    TEST_ASSERT_TRUE(mosh_start_cmd(out, sizeof(out), &o) > 0);
    TEST_ASSERT_EQUAL_STRING("mosh-server new -c 256 -s -l 'LANG=en_US.UTF-8' "
                             "-- \"$SHELL\" -c 'tmux new -A -s deck'", out);
    const mosh_start_opts_t q = { .run = "echo 'a b'; exec tmux", .port_lo = 60001 };
    TEST_ASSERT_TRUE(mosh_start_cmd(out, sizeof(out), &q) > 0);
    TEST_ASSERT_EQUAL_STRING("mosh-server new -c 256 -s -l 'LANG=en_US.UTF-8' -p 60001 "
                             "-- \"$SHELL\" -c 'echo '\\''a b'\\''; exec tmux'", out);
    const mosh_start_opts_t e = { .run = "" };
    TEST_ASSERT_TRUE(mosh_start_cmd(out, sizeof(out), &e) > 0);
    TEST_ASSERT_EQUAL_STRING("mosh-server new -c 256 -s -l 'LANG=en_US.UTF-8'", out);
    const mosh_start_opts_t c = { .run = "tmux\nreboot" };
    TEST_ASSERT_EQUAL_UINT(0, mosh_start_cmd(out, sizeof(out), &c));
}

/* A command of quotes alone at its longest fits in the documented size. */
static void test_cmd_run_longest_fits(void)
{
    char run[127];
    memset(run, 0x27, sizeof(run) - 1);
    run[sizeof(run) - 1] = 0;
    char out[sizeof("mosh-server new -c 256 -s -l 'LANG=en_US.UTF-8'") - 1 +
             MOSH_START_RUN_BYTES(sizeof(run) - 1) + 1];
    const mosh_start_opts_t o = { .run = run };
    TEST_ASSERT_EQUAL_UINT(sizeof(out) - 1, mosh_start_cmd(out, sizeof(out), &o));
    TEST_ASSERT_EQUAL_UINT(0, mosh_start_cmd(out, sizeof(out) - 1, &o));
}

static void test_scan_real_output(void)
{
    mosh_start_t s;
    mosh_start_init(&s);
    feed(&s, "\r\n\r\nMOSH CONNECT 60001 ThbnZOqGj9pr9LdyhfYD7w\r\n"
             "mosh-server (mosh 1.4.0) [build mosh 1.4.0]\r\n"
             "[mosh-server detached, pid = 4242]\r\n");
    TEST_ASSERT_TRUE(s.connect);
    TEST_ASSERT_FALSE(s.malformed);
    TEST_ASSERT_EQUAL_UINT16(60001, s.port);
    TEST_ASSERT_EQUAL_STRING("ThbnZOqGj9pr9LdyhfYD7w", s.key);
    for (int i = 0; i < s.ntail; i++)
        TEST_ASSERT_NULL(strstr(s.tail[i], "ThbnZ"));
    mosh_start_wipe(&s);
    TEST_ASSERT_EQUAL_CHAR(0, s.key[0]);
}

static void test_scan_noisy_shell(void)
{
    mosh_start_t s;
    mosh_start_init(&s);
    for (int i = 0; i < 200; i++) feed(&s, "welcome to a very chatty .bashrc line\n");
    feed(&s, "MOSH CONNECT 61000 ABCDEFGHIJKLMNOPQRSTUV\n");
    TEST_ASSERT_TRUE(s.connect);
    TEST_ASSERT_EQUAL_UINT16(61000, s.port);
    TEST_ASSERT_EQUAL_INT(MOSH_START_TAIL, s.ntail);
}

static void test_scan_malformed(void)
{
    static const char *const BAD[] = {
        "MOSH CONNECT 60001 short",
        "MOSH CONNECT 60001 ThbnZOqGj9pr9LdyhfYD7wX",
        "MOSH CONNECT 70000 ThbnZOqGj9pr9LdyhfYD7w",
        "MOSH CONNECT 0 ThbnZOqGj9pr9LdyhfYD7w",
        "MOSH CONNECT  60001 ThbnZOqGj9pr9LdyhfYD7w",
        "MOSH CONNECT 60001 ThbnZOqGj9pr9LdyhfYD7w trailing",
        "MOSH CONNECT 60001 Thbn-OqGj9pr9LdyhfYD7w",
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        mosh_start_t s;
        mosh_start_init(&s);
        TEST_ASSERT_FALSE(mosh_start_line(&s, BAD[i], strlen(BAD[i])));
        TEST_ASSERT_TRUE(s.malformed);
        TEST_ASSERT_EQUAL_INT(0, s.ntail);
    }
}

static void test_scan_errors(void)
{
    mosh_start_t s;
    mosh_start_init(&s);
    feed(&s, "bash: mosh-server: command not found\r\n");
    TEST_ASSERT_TRUE(s.not_found);
    TEST_ASSERT_FALSE(s.connect);
    TEST_ASSERT_EQUAL_INT(1, s.ntail);
    TEST_ASSERT_EQUAL_STRING("bash: mosh-server: command not found", s.tail[0]);

    mosh_start_init(&s);
    feed(&s, "mosh-server needs a UTF-8 native locale to run.\r\n"
             "Unfortunately, the local environment ([no charset variables]) specifies\n");
    TEST_ASSERT_TRUE(s.locale);
    TEST_ASSERT_EQUAL_INT(2, s.ntail);
}

static void test_scan_strips_controls(void)
{
    mosh_start_t s;
    mosh_start_init(&s);
    feed(&s, "\x1b[31mred\x1b[0m\tmotd\n");
    TEST_ASSERT_EQUAL_INT(1, s.ntail);
    TEST_ASSERT_NULL(strchr(s.tail[0], 0x1b));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cmd_defaults);
    RUN_TEST(test_cmd_all_options);
    RUN_TEST(test_cmd_refuses_quotes_and_overflow);
    RUN_TEST(test_cmd_longest_fits);
    RUN_TEST(test_cmd_run);
    RUN_TEST(test_cmd_run_longest_fits);
    RUN_TEST(test_scan_real_output);
    RUN_TEST(test_scan_noisy_shell);
    RUN_TEST(test_scan_malformed);
    RUN_TEST(test_scan_errors);
    RUN_TEST(test_scan_strips_controls);
    return UNITY_END();
}
