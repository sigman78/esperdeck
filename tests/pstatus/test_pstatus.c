/*
 * test_pstatus -- the program status store (OSC 7501 and mapped OSC 9;4).
 */
#include "unity.h"
#include "pstatus.h"
#include <stdio.h>
#include <string.h>

static pstatus_t S;
static const pstatus_hold_t BRIEF = { 4000, PSTATUS_HOLD_STAY };

void setUp(void)    { pstatus_init(&S); }
void tearDown(void) {}

static bool rep(const char *t) { return pstatus_report(&S, t, strlen(t)); }
static void prog(const char *t) { pstatus_progress(&S, t, strlen(t)); }

static void b64(const char *src, size_t n, char *out, bool pad)
{
    static const char A[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned char *s = (const unsigned char *)src;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        const unsigned v = (unsigned)s[i] << 16
                         | (i + 1 < n ? (unsigned)s[i + 1] << 8 : 0)
                         | (i + 2 < n ? s[i + 2] : 0);
        out[o++] = A[(v >> 18) & 63];
        out[o++] = A[(v >> 12) & 63];
        if (i + 1 < n) out[o++] = A[(v >> 6) & 63]; else if (pad) out[o++] = '=';
        if (i + 2 < n) out[o++] = A[v & 63];        else if (pad) out[o++] = '=';
    }
    out[o] = '\0';
}

static const pstatus_record_t *find(const char *id)
{
    for (int i = 0; i < pstatus_count(&S); i++)
        if (strcmp(pstatus_at(&S, i)->id, id) == 0) return pstatus_at(&S, i);
    return NULL;
}

/* Reports */

void test_empty_store_has_no_top(void)
{
    int more = 7;
    TEST_ASSERT_NULL(pstatus_top(&S, &more));
    TEST_ASSERT_EQUAL_INT(0, more);
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_working_report_with_progress(void)
{
    TEST_ASSERT_TRUE(rep("state=working:app=rsync:progress=40"));
    const pstatus_record_t *r = pstatus_top(&S, NULL);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_STRING("", r->id);
    TEST_ASSERT_EQUAL_INT(PSTATUS_WORKING, r->state);
    TEST_ASSERT_EQUAL_INT(40, r->progress);
    TEST_ASSERT_EQUAL_STRING("rsync", r->app);
    TEST_ASSERT_FALSE(r->legacy);
}

void test_missing_or_unknown_state_refuses(void)
{
    TEST_ASSERT_FALSE(rep("app=rsync:progress=40"));
    TEST_ASSERT_FALSE(rep("state=running"));
    TEST_ASSERT_FALSE(rep(""));
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_whitespace_around_keys_and_values_is_removed(void)
{
    TEST_ASSERT_TRUE(rep("  state = blocked : kind= auth :app =ssh-agent "));
    const pstatus_record_t *r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_INT(PSTATUS_BLOCKED, r->state);
    TEST_ASSERT_EQUAL_INT(PSTATUS_KIND_AUTH, r->kind);
    TEST_ASSERT_EQUAL_STRING("ssh-agent", r->app);
}

void test_malformed_pair_is_skipped_not_fatal(void)
{
    /* No '=', an empty key, a key with capitals, a byte outside the set. */
    TEST_ASSERT_TRUE(rep("junk:=x:App=y:app=a b:state=working:progress=5"));
    const pstatus_record_t *r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_INT(PSTATUS_WORKING, r->state);
    TEST_ASSERT_EQUAL_INT(5, r->progress);
    TEST_ASSERT_EQUAL_STRING("", r->app);
}

void test_repeated_key_last_wins(void)
{
    TEST_ASSERT_TRUE(rep("state=idle:state=done"));
    TEST_ASSERT_EQUAL_INT(PSTATUS_DONE, pstatus_top(&S, NULL)->state);
}

void test_unknown_keys_are_ignored(void)
{
    TEST_ASSERT_TRUE(rep("state=working:future=1:zz=abc"));
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
}

void test_overlong_key_is_skipped(void)
{
    TEST_ASSERT_TRUE(rep("state=working:abcdefghijklmnopq=1"));
    TEST_ASSERT_FALSE(rep("abcdefghijklmnopq=1:x=2"));
}

void test_report_replaces_whole_record(void)
{
    TEST_ASSERT_TRUE(rep("state=working:app=make:progress=10"));
    TEST_ASSERT_TRUE(rep("state=working"));
    const pstatus_record_t *r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_STRING("", r->app);
    TEST_ASSERT_EQUAL_INT(-1, r->progress);
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
}

void test_progress_rules(void)
{
    const char *bad[] = { "101", "-1", "4a", "", "1000" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        char t[64];
        snprintf(t, sizeof t, "state=working:progress=%s", bad[i]);
        TEST_ASSERT_TRUE(rep(t));
        TEST_ASSERT_EQUAL_INT_MESSAGE(-1, pstatus_top(&S, NULL)->progress, bad[i]);
    }
    TEST_ASSERT_TRUE(rep("state=working:progress=0"));
    TEST_ASSERT_EQUAL_INT(0, pstatus_top(&S, NULL)->progress);
    TEST_ASSERT_TRUE(rep("state=working:progress=100"));
    TEST_ASSERT_EQUAL_INT(100, pstatus_top(&S, NULL)->progress);
    TEST_ASSERT_TRUE(rep("state=blocked:progress=30"));
    TEST_ASSERT_EQUAL_INT(30, pstatus_top(&S, NULL)->progress);
    /* Only working and blocked carry a percent. */
    TEST_ASSERT_TRUE(rep("state=done:progress=30"));
    TEST_ASSERT_EQUAL_INT(-1, pstatus_top(&S, NULL)->progress);
}

void test_kind_only_with_blocked(void)
{
    TEST_ASSERT_TRUE(rep("state=blocked:kind=permission"));
    TEST_ASSERT_EQUAL_INT(PSTATUS_KIND_PERMISSION, pstatus_top(&S, NULL)->kind);
    TEST_ASSERT_TRUE(rep("state=blocked:kind=question"));
    TEST_ASSERT_EQUAL_INT(PSTATUS_KIND_QUESTION, pstatus_top(&S, NULL)->kind);
    TEST_ASSERT_TRUE(rep("state=blocked:kind=coffee"));
    TEST_ASSERT_EQUAL_INT(PSTATUS_KIND_NONE, pstatus_top(&S, NULL)->kind);
    TEST_ASSERT_TRUE(rep("state=working:kind=auth"));
    TEST_ASSERT_EQUAL_INT(PSTATUS_KIND_NONE, pstatus_top(&S, NULL)->kind);
}

void test_app_outside_its_set_is_absent(void)
{
    TEST_ASSERT_TRUE(rep("state=working:app=a/b"));
    TEST_ASSERT_EQUAL_STRING("", pstatus_top(&S, NULL)->app);
    TEST_ASSERT_TRUE(rep("state=working:app=abcdefghijklmnopqrstuvwxyz0123456"));
    TEST_ASSERT_EQUAL_STRING("", pstatus_top(&S, NULL)->app);
    TEST_ASSERT_TRUE(rep("state=working:app=abcdefghijklmnopqrstuvwxyz012345"));
    TEST_ASSERT_EQUAL_STRING("abcdefghijklmnopqrstuvwxyz012345",
                             pstatus_top(&S, NULL)->app);
}

/* Ids */

void test_malformed_id_refuses_whole_report(void)
{
    const char *bad[] = {
        "state=done:id=",                       /* empty            */
        "state=done:id=a//b",                   /* empty segment    */
        "state=done:id=/a",
        "state=done:id=a/",
        "state=done:id=a,b",                    /* ',' not in a segment */
        "state=done:id=a b",                    /* outside the value set */
        "state=done:id=abcdefghijklmnopqrstuvwxyz0123456",   /* 33 */
        "state=done:id=a/b/c/d/e/f/g/h/i",      /* 9 levels         */
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        TEST_ASSERT_FALSE_MESSAGE(rep(bad[i]), bad[i]);
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
    TEST_ASSERT_TRUE(rep("state=done:id=a/b/c/d/e/f/g/h"));
}

void test_id_over_128_bytes_refuses(void)
{
    char id[160] = "", t[200];
    for (int i = 0; i < 4; i++) {          /* 4 x 32 + 3 slashes = 131 */
        if (i) strcat(id, "/");
        strcat(id, "abcdefghijklmnopqrstuvwxyz012345");
    }
    snprintf(t, sizeof t, "state=done:id=%s", id);
    TEST_ASSERT_FALSE(rep(t));
    id[strlen(id) - 3] = '\0';             /* 128 */
    snprintf(t, sizeof t, "state=done:id=%s", id);
    TEST_ASSERT_TRUE(rep(t));
}

void test_records_keyed_by_id(void)
{
    TEST_ASSERT_TRUE(rep("state=working:id=a"));
    TEST_ASSERT_TRUE(rep("state=working:id=b"));
    TEST_ASSERT_TRUE(rep("state=done:id=a"));
    TEST_ASSERT_EQUAL_INT(2, pstatus_count(&S));
    TEST_ASSERT_EQUAL_INT(PSTATUS_DONE, find("a")->state);
}

void test_clear_without_id_removes_all(void)
{
    rep("state=working");
    rep("state=working:id=a");
    rep("state=working:id=a/b");
    TEST_ASSERT_TRUE(rep("state=clear"));
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_clear_removes_subtree_on_segment_boundary(void)
{
    rep("state=working:id=a");
    rep("state=working:id=a/b");
    rep("state=working:id=a/b/c");
    rep("state=working:id=a/bc");
    TEST_ASSERT_TRUE(rep("state=clear:id=a/b"));
    TEST_ASSERT_EQUAL_INT(2, pstatus_count(&S));
    TEST_ASSERT_NOT_NULL(find("a"));
    TEST_ASSERT_NOT_NULL(find("a/bc"));
}

void test_full_store_drops_least_recently_updated(void)
{
    char t[64];
    for (int i = 0; i < PSTATUS_RECORDS; i++) {
        snprintf(t, sizeof t, "state=working:id=r%d", i);
        TEST_ASSERT_TRUE(rep(t));
    }
    TEST_ASSERT_TRUE(rep("state=working:id=r0"));      /* r1 is now oldest */
    TEST_ASSERT_TRUE(rep("state=working:id=new"));
    TEST_ASSERT_EQUAL_INT(PSTATUS_RECORDS, pstatus_count(&S));
    TEST_ASSERT_NOT_NULL(find("r0"));
    TEST_ASSERT_NULL(find("r1"));
    TEST_ASSERT_NOT_NULL(find("new"));
}

void test_app_inherits_from_nearest_ancestor(void)
{
    rep("state=working:app=deploy");
    rep("state=working:id=web:app=nginx");
    rep("state=working:id=web/a");
    rep("state=working:id=db/x");
    TEST_ASSERT_EQUAL_STRING("nginx", pstatus_app(&S, find("web/a")));
    TEST_ASSERT_EQUAL_STRING("deploy", pstatus_app(&S, find("db/x")));
    TEST_ASSERT_EQUAL_STRING("nginx", pstatus_app(&S, find("web")));
}

/* Text */

void test_title_and_msg_decode_base64(void)
{
    char t[256], tb[64], mb[64];
    b64("Deploy", 6, tb, true);
    b64("caf\xc3\xa9 ready", 11, mb, false);  /* no padding accepted too */
    snprintf(t, sizeof t, "state=done:title=%s:msg=%s", tb, mb);
    TEST_ASSERT_TRUE(rep(t));
    const pstatus_record_t *r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_STRING("Deploy", r->title);
    TEST_ASSERT_EQUAL_STRING("caf\xc3\xa9 ready", r->msg);
}

void test_bad_base64_refuses(void)
{
    TEST_ASSERT_FALSE(rep("state=done:msg=QUJDR"));
    TEST_ASSERT_FALSE(rep("state=done:msg=QU=D"));
    TEST_ASSERT_FALSE(rep("state=done:msg=Q,JD"));
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_value_outside_set_skips_pair(void)
{
    TEST_ASSERT_TRUE(rep("state=done:msg=QUJD*"));
    TEST_ASSERT_EQUAL_STRING("", pstatus_top(&S, NULL)->msg);
}

void test_control_characters_refuse(void)
{
    const char *bad[] = { "a\nb", "a\tb", "\x7f", "\xc2\x85", "\x1b[2J" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        char e[32], t[64];
        b64(bad[i], strlen(bad[i]), e, true);
        snprintf(t, sizeof t, "state=done:msg=%s", e);
        TEST_ASSERT_FALSE(rep(t));
        snprintf(t, sizeof t, "state=done:title=%s", e);
        TEST_ASSERT_FALSE(rep(t));
    }
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_invalid_utf8_refuses(void)
{
    const char *bad[] = { "\xff", "\xc3", "\xc0\xaf", "\xed\xa0\x80" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        char e[32], t[64];
        b64(bad[i], strlen(bad[i]), e, true);
        snprintf(t, sizeof t, "state=done:msg=%s", e);
        TEST_ASSERT_FALSE_MESSAGE(rep(t), t);
    }
}

void test_long_msg_is_cut_between_characters(void)
{
    char m[400], e[600], t[700];
    size_t n = 0;
    while (n + 2 <= 300) { m[n++] = '\xc3'; m[n++] = '\xa9'; }  /* 150 x e-acute */
    b64(m, n, e, true);
    snprintf(t, sizeof t, "state=done:msg=%s", e);
    TEST_ASSERT_TRUE(rep(t));
    const char *got = pstatus_top(&S, NULL)->msg;
    TEST_ASSERT_EQUAL_size_t(PSTATUS_MSG_MAX - 2, strlen(got));   /* 158 */
    TEST_ASSERT_EQUAL_HEX8(0xA9, (uint8_t)got[strlen(got) - 1]);
}

/* Base64 that decodes to "abc" repeated, then a raw tail. */
static void abc_b64(char *out, int groups, const char *tail)
{
    out[0] = '\0';
    for (int i = 0; i < groups; i++) strcat(out, "YWJj");
    strcat(out, tail);
}

void test_text_limits_refuse(void)
{
    static char e[3000], t[3100];
    abc_b64(e, 682, "YWI=");               /* 2732 chars, 2048 bytes */
    snprintf(t, sizeof t, "state=done:msg=%s", e);
    TEST_ASSERT_TRUE(rep(t));
    abc_b64(e, 683, "");                   /* 2732 chars, 2049 bytes */
    snprintf(t, sizeof t, "state=done:msg=%s", e);
    TEST_ASSERT_FALSE(rep(t));
    abc_b64(e, 684, "");                   /* 2736 chars */
    snprintf(t, sizeof t, "state=done:msg=%s", e);
    TEST_ASSERT_FALSE(rep(t));

    abc_b64(e, 64, "");                    /* 256 chars, 192 bytes */
    snprintf(t, sizeof t, "state=done:title=%s", e);
    TEST_ASSERT_TRUE(rep(t));
    abc_b64(e, 64, "YQ");                  /* 258 chars */
    snprintf(t, sizeof t, "state=done:title=%s", e);
    TEST_ASSERT_FALSE(rep(t));
}

/* Urgency */

void test_top_is_most_urgent_then_newest(void)
{
    int more = 0;
    rep("state=done:id=a");
    rep("state=working:id=b");
    TEST_ASSERT_EQUAL_STRING("b", pstatus_top(&S, &more)->id);
    TEST_ASSERT_EQUAL_INT(1, more);
    rep("state=error:id=c");
    TEST_ASSERT_EQUAL_STRING("c", pstatus_top(&S, NULL)->id);
    rep("state=blocked:id=d");
    TEST_ASSERT_EQUAL_STRING("d", pstatus_top(&S, NULL)->id);
    rep("state=blocked:id=e");
    TEST_ASSERT_EQUAL_STRING("e", pstatus_top(&S, &more)->id);
    TEST_ASSERT_EQUAL_INT(4, more);
    rep("state=working:id=a");
    TEST_ASSERT_EQUAL_STRING("e", pstatus_top(&S, NULL)->id);
}

/* Lifetimes */

void test_prompt_drops_running_states_keeps_results(void)
{
    rep("state=working:id=w");
    rep("state=blocked:id=b");
    rep("state=idle:id=i");
    rep("state=done:id=d");
    rep("state=error:id=e");
    pstatus_prompt(&S);
    TEST_ASSERT_EQUAL_INT(2, pstatus_count(&S));
    TEST_ASSERT_NOT_NULL(find("d"));
    TEST_ASSERT_NOT_NULL(find("e"));
}

void test_key_press_sees_results_after_grace(void)
{
    rep("state=done:id=d");
    rep("state=working:id=w");
    pstatus_seen(&S, 50000);                   /* not stamped yet */
    TEST_ASSERT_EQUAL_INT(2, pstatus_count(&S));
    pstatus_tick(&S, 10000);
    pstatus_seen(&S, 10000 + PSTATUS_SEEN_MS - 1);
    TEST_ASSERT_EQUAL_INT(2, pstatus_count(&S));
    pstatus_seen(&S, 10000 + PSTATUS_SEEN_MS);
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
    TEST_ASSERT_NOT_NULL(find("w"));
}

void test_init_clears_and_bumps_gen(void)
{
    rep("state=working");
    const uint32_t g = pstatus_gen(&S);
    pstatus_init(&S);
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
    TEST_ASSERT_NOT_EQUAL(g, pstatus_gen(&S));
}

/* Generation */

void test_gen_bumps_on_change_only(void)
{
    uint32_t g = pstatus_gen(&S);
    rep("state=working:progress=10");
    TEST_ASSERT_NOT_EQUAL(g, pstatus_gen(&S));
    g = pstatus_gen(&S);
    rep("state=working:progress=10");
    TEST_ASSERT_EQUAL_UINT32(g, pstatus_gen(&S));
    rep("state=working:progress=11");
    TEST_ASSERT_NOT_EQUAL(g, pstatus_gen(&S));
    g = pstatus_gen(&S);
    TEST_ASSERT_FALSE(rep("state=nope"));
    TEST_ASSERT_EQUAL_UINT32(g, pstatus_gen(&S));
    pstatus_prompt(&S);
    TEST_ASSERT_NOT_EQUAL(g, pstatus_gen(&S));
    g = pstatus_gen(&S);
    pstatus_prompt(&S);
    TEST_ASSERT_EQUAL_UINT32(g, pstatus_gen(&S));
}

/* OSC 9;4 */

void test_conemu_states_map_onto_root(void)
{
    prog("4;1;50");
    const pstatus_record_t *r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_INT(PSTATUS_WORKING, r->state);
    TEST_ASSERT_EQUAL_INT(50, r->progress);
    TEST_ASSERT_TRUE(r->legacy);
    TEST_ASSERT_FALSE(r->paused);

    prog("4;4");
    r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_INT(PSTATUS_WORKING, r->state);
    TEST_ASSERT_TRUE(r->paused);
    TEST_ASSERT_EQUAL_INT(50, r->progress);       /* kept */

    prog("4;2");
    r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_INT(PSTATUS_ERROR, r->state);
    TEST_ASSERT_EQUAL_INT(50, r->progress);
    TEST_ASSERT_FALSE(r->paused);

    prog("4;3;70");
    r = pstatus_top(&S, NULL);
    TEST_ASSERT_EQUAL_INT(PSTATUS_WORKING, r->state);
    TEST_ASSERT_EQUAL_INT(-1, r->progress);

    prog("4;1");
    TEST_ASSERT_EQUAL_INT(0, pstatus_top(&S, NULL)->progress);
    prog("4;1;250");
    TEST_ASSERT_EQUAL_INT(100, pstatus_top(&S, NULL)->progress);

    prog("4;0");
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_conemu_unknown_forms_are_ignored(void)
{
    const char *quiet[] = { "4;9;10", "4;x", "4;1;5x", "5;1;10", "4", "44;1;1" };
    for (size_t i = 0; i < sizeof quiet / sizeof *quiet; i++) {
        prog(quiet[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, pstatus_count(&S), quiet[i]);
    }
}

void test_modern_report_stops_conemu_until_reset(void)
{
    prog("4;1;20");
    rep("state=working:id=job");
    prog("4;1;90");
    TEST_ASSERT_EQUAL_INT(20, find("")->progress);
    prog("4;0");
    TEST_ASSERT_NOT_NULL(find(""));
    pstatus_init(&S);
    prog("4;1;90");
    TEST_ASSERT_EQUAL_INT(90, find("")->progress);
}

void test_modern_root_replaces_conemu_root(void)
{
    prog("4;1;20");
    rep("state=blocked:kind=permission");
    const pstatus_record_t *r = find("");
    TEST_ASSERT_FALSE(r->legacy);
    TEST_ASSERT_EQUAL_INT(PSTATUS_BLOCKED, r->state);
}

void test_conemu_expires_after_silence(void)
{
    prog("4;1;10");
    pstatus_tick(&S, 1000);
    pstatus_tick(&S, 1000 + PSTATUS_LEGACY_MS - 1);
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
    pstatus_tick(&S, 1000 + PSTATUS_LEGACY_MS);
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_identical_conemu_refreshes_timer_without_gen(void)
{
    prog("4;1;10");
    pstatus_tick(&S, 1000);
    const uint32_t g = pstatus_gen(&S);
    prog("4;1;10");
    TEST_ASSERT_EQUAL_UINT32(g, pstatus_gen(&S));
    pstatus_tick(&S, 50000);
    pstatus_tick(&S, 1000 + PSTATUS_LEGACY_MS + 10);
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
    pstatus_tick(&S, 50000 + PSTATUS_LEGACY_MS);
    TEST_ASSERT_EQUAL_INT(0, pstatus_count(&S));
}

void test_conemu_expiry_spares_modern_records(void)
{
    prog("4;1;10");
    rep("state=working:id=job");
    pstatus_tick(&S, 1000);
    pstatus_tick(&S, 1000 + PSTATUS_LEGACY_MS);
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
    TEST_ASSERT_NOT_NULL(find("job"));
}

void test_fresh_top_skips_old_results(void)
{
    rep("state=working:id=job:progress=30");
    rep("state=error:id=bad");
    pstatus_tick(&S, 1000);
    TEST_ASSERT_EQUAL_STRING("bad", pstatus_top_fresh(&S, 4999, BRIEF)->id);
    TEST_ASSERT_EQUAL_STRING("job", pstatus_top_fresh(&S, 5000, BRIEF)->id);
    TEST_ASSERT_EQUAL_STRING("bad", pstatus_top(&S, NULL)->id);
}

void test_fresh_top_counts_unstamped_results_as_new(void)
{
    rep("state=done");
    TEST_ASSERT_NOT_NULL(pstatus_top_fresh(&S, 99999, BRIEF));
    pstatus_tick(&S, 99999);
    TEST_ASSERT_NULL(pstatus_top_fresh(&S, 99999 + 4000, BRIEF));
}

void test_fresh_top_keeps_old_blocked(void)
{
    rep("state=blocked:kind=auth");
    pstatus_tick(&S, 1000);
    TEST_ASSERT_NOT_NULL(pstatus_top_fresh(&S, 600000, BRIEF));
}

void test_fresh_top_silent_skips_even_unstamped(void)
{
    rep("state=working:id=job");
    rep("state=blocked:id=ask");
    rep("state=error:id=bad");
    const pstatus_hold_t silent = { 0, 0 };
    TEST_ASSERT_EQUAL_STRING("job", pstatus_top_fresh(&S, 0, silent)->id);
}

void test_fresh_top_brief_wait_ages_blocked(void)
{
    rep("state=working:id=job");
    rep("state=blocked:id=ask");
    pstatus_tick(&S, 1000);
    const pstatus_hold_t h = { 4000, 10000 };
    TEST_ASSERT_EQUAL_STRING("ask", pstatus_top_fresh(&S, 10999, h)->id);
    TEST_ASSERT_EQUAL_STRING("job", pstatus_top_fresh(&S, 11000, h)->id);
}

void test_fresh_top_stay_never_ages(void)
{
    rep("state=error:id=bad");
    pstatus_tick(&S, 1000);
    const pstatus_hold_t stay = { PSTATUS_HOLD_STAY, PSTATUS_HOLD_STAY };
    TEST_ASSERT_NOT_NULL(pstatus_top_fresh(&S, UINT32_MAX * 2ull, stay));
}

void test_clear_results_keeps_live_records(void)
{
    rep("state=done:id=a");
    rep("state=error:id=b");
    rep("state=working:id=c");
    rep("state=blocked:id=d");
    const uint32_t g = pstatus_gen(&S);
    pstatus_clear_results(&S);
    TEST_ASSERT_EQUAL_INT(2, pstatus_count(&S));
    TEST_ASSERT_NOT_EQUAL(g, pstatus_gen(&S));
    for (int i = 0; i < pstatus_count(&S); i++)
        TEST_ASSERT_TRUE(pstatus_at(&S, i)->state >= PSTATUS_WORKING);
}

void test_tree_order_keeps_subtrees_together(void)
{
    rep("state=working:id=deploy-old");
    rep("state=working:id=deploy/web/assets");
    rep("state=working:id=deploy");
    rep("state=working");
    rep("state=working:id=deploy/db");
    rep("state=working:id=deploy/web");
    rep("state=working:id=build");
    static const char *const want[] = {
        "", "build", "deploy", "deploy/db", "deploy/web", "deploy/web/assets",
        "deploy-old",
    };
    uint8_t order[PSTATUS_RECORDS];
    TEST_ASSERT_EQUAL_INT(7, pstatus_tree(&S, order));
    for (int i = 0; i < 7; i++)
        TEST_ASSERT_EQUAL_STRING(want[i], pstatus_at(&S, order[i])->id);
}

void test_tree_gen_moves_only_on_remote_membership(void)
{
    uint32_t t = pstatus_tree_gen(&S);
    rep("state=working:id=a");
    TEST_ASSERT_NOT_EQUAL(t, pstatus_tree_gen(&S));       /* a new id */
    t = pstatus_tree_gen(&S);
    rep("state=working:id=a:progress=50");
    rep("state=done:id=a");
    TEST_ASSERT_EQUAL_UINT32(t, pstatus_tree_gen(&S));    /* same id */
    rep("state=working:id=b");
    t = pstatus_tree_gen(&S);
    pstatus_drop(&S, "a");
    pstatus_seen(&S, 100000);
    pstatus_clear_results(&S);
    TEST_ASSERT_EQUAL_UINT32(t, pstatus_tree_gen(&S));    /* the deck's own */
    rep("state=clear:id=b");
    TEST_ASSERT_NOT_EQUAL(t, pstatus_tree_gen(&S));       /* a clear */
    rep("state=working:id=c");
    t = pstatus_tree_gen(&S);
    pstatus_prompt(&S);
    TEST_ASSERT_NOT_EQUAL(t, pstatus_tree_gen(&S));       /* a prompt mark */
    t = pstatus_tree_gen(&S);
    pstatus_prompt(&S);
    TEST_ASSERT_EQUAL_UINT32(t, pstatus_tree_gen(&S));    /* nothing to drop */
}

void test_window_keeps_the_latest_record_in_view(void)
{
    char buf[48];
    for (int i = 0; i < 9; i++) {
        snprintf(buf, sizeof buf, "state=working:id=r%d", i);
        rep(buf);
    }
    uint8_t order[PSTATUS_RECORDS];
    const int n = pstatus_tree(&S, order);
    TEST_ASSERT_EQUAL_INT(4, pstatus_window(&S, order, n, 5));   /* r8: last */
    rep("state=working:id=r4:progress=10");
    TEST_ASSERT_EQUAL_INT(2, pstatus_window(&S, order, n, 5));   /* centred */
    rep("state=working:id=r0:progress=10");
    TEST_ASSERT_EQUAL_INT(0, pstatus_window(&S, order, n, 5));
    TEST_ASSERT_EQUAL_INT(0, pstatus_window(&S, order, 3, 5));   /* all fit */
}

void test_drop_removes_one_record(void)
{
    rep("state=done:id=a");
    rep("state=done:id=a/b");
    const uint32_t g = pstatus_gen(&S);
    pstatus_drop(&S, "a");
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
    TEST_ASSERT_EQUAL_STRING("a/b", pstatus_at(&S, 0)->id);
    TEST_ASSERT_NOT_EQUAL(g, pstatus_gen(&S));
    pstatus_drop(&S, "missing");
    TEST_ASSERT_EQUAL_INT(1, pstatus_count(&S));
}

void test_depth_counts_segments(void)
{
    TEST_ASSERT_EQUAL_INT(0, pstatus_depth(""));
    TEST_ASSERT_EQUAL_INT(1, pstatus_depth("deploy"));
    TEST_ASSERT_EQUAL_INT(3, pstatus_depth("deploy/web/assets"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_empty_store_has_no_top);
    RUN_TEST(test_working_report_with_progress);
    RUN_TEST(test_missing_or_unknown_state_refuses);
    RUN_TEST(test_whitespace_around_keys_and_values_is_removed);
    RUN_TEST(test_malformed_pair_is_skipped_not_fatal);
    RUN_TEST(test_repeated_key_last_wins);
    RUN_TEST(test_unknown_keys_are_ignored);
    RUN_TEST(test_overlong_key_is_skipped);
    RUN_TEST(test_report_replaces_whole_record);
    RUN_TEST(test_progress_rules);
    RUN_TEST(test_kind_only_with_blocked);
    RUN_TEST(test_app_outside_its_set_is_absent);
    RUN_TEST(test_malformed_id_refuses_whole_report);
    RUN_TEST(test_id_over_128_bytes_refuses);
    RUN_TEST(test_records_keyed_by_id);
    RUN_TEST(test_clear_without_id_removes_all);
    RUN_TEST(test_clear_removes_subtree_on_segment_boundary);
    RUN_TEST(test_full_store_drops_least_recently_updated);
    RUN_TEST(test_app_inherits_from_nearest_ancestor);
    RUN_TEST(test_title_and_msg_decode_base64);
    RUN_TEST(test_bad_base64_refuses);
    RUN_TEST(test_value_outside_set_skips_pair);
    RUN_TEST(test_control_characters_refuse);
    RUN_TEST(test_invalid_utf8_refuses);
    RUN_TEST(test_long_msg_is_cut_between_characters);
    RUN_TEST(test_text_limits_refuse);
    RUN_TEST(test_top_is_most_urgent_then_newest);
    RUN_TEST(test_prompt_drops_running_states_keeps_results);
    RUN_TEST(test_key_press_sees_results_after_grace);
    RUN_TEST(test_init_clears_and_bumps_gen);
    RUN_TEST(test_gen_bumps_on_change_only);
    RUN_TEST(test_conemu_states_map_onto_root);
    RUN_TEST(test_conemu_unknown_forms_are_ignored);
    RUN_TEST(test_modern_report_stops_conemu_until_reset);
    RUN_TEST(test_modern_root_replaces_conemu_root);
    RUN_TEST(test_conemu_expires_after_silence);
    RUN_TEST(test_identical_conemu_refreshes_timer_without_gen);
    RUN_TEST(test_conemu_expiry_spares_modern_records);
    RUN_TEST(test_fresh_top_skips_old_results);
    RUN_TEST(test_fresh_top_counts_unstamped_results_as_new);
    RUN_TEST(test_fresh_top_keeps_old_blocked);
    RUN_TEST(test_fresh_top_silent_skips_even_unstamped);
    RUN_TEST(test_fresh_top_brief_wait_ages_blocked);
    RUN_TEST(test_fresh_top_stay_never_ages);
    RUN_TEST(test_clear_results_keeps_live_records);
    RUN_TEST(test_tree_order_keeps_subtrees_together);
    RUN_TEST(test_tree_gen_moves_only_on_remote_membership);
    RUN_TEST(test_window_keeps_the_latest_record_in_view);
    RUN_TEST(test_drop_removes_one_record);
    RUN_TEST(test_depth_counts_segments);
    return UNITY_END();
}
