/* The start-up output scanner and command builder (mosh_start). The
 * input is the server's output, line by line. Its bytes also serve as
 * the server program, the locale and the profile's command for the
 * builder. */
#include "fuzz_common.h"
#include "mosh_start.h"

static void check_state(const mosh_start_t *s)
{
    CHECK(s->ntail >= 0 && s->ntail <= MOSH_START_TAIL);
    for (int i = 0; i < s->ntail; i++) {
        const char *t = s->tail[i];
        const size_t n = strnlen(t, MOSH_START_LINE);
        CHECK(n > 0 && n < MOSH_START_LINE);
        for (size_t j = 0; j < n; j++) CHECK((unsigned char)t[j] >= 0x20);
    }
    if (s->connect) {
        CHECK(s->port != 0);
        CHECK(strnlen(s->key, sizeof s->key) == 22);
    }
}

static void scan(const uint8_t *data, size_t size)
{
    mosh_start_t s;
    mosh_start_init(&s);
    size_t at = 0;
    bool was = false;
    while (at <= size) {
        const uint8_t *nl = memchr(data + at, '\n', size - at);
        const size_t len = nl ? (size_t)(nl - data) - at : size - at;
        /* Exact-size copy: ASan sees a read past the line. */
        char *line = malloc(len ? len : 1);
        CHECK(line);
        if (len) memcpy(line, data + at, len);
        const bool now = mosh_start_line(&s, line, len);
        free(line);
        CHECK(now == s.connect);
        CHECK(!was || now);                     /* a connect stays */
        was = now;
        check_state(&s);
        if (!nl) break;
        at += len + 1;
    }
    mosh_start_wipe(&s);
    const uint8_t *p = (const uint8_t *)&s;
    for (size_t i = 0; i < sizeof s; i++) CHECK(p[i] == 0);
}

static void build(const uint8_t *data, size_t size)
{
    in_t in = { data, size };
    const uint8_t flags = take8(&in);
    const uint16_t lo = take16(&in), hi = take16(&in);
    const size_t cap = take8(&in) * 2u;
    char cmd[64], loc[64];
    size_t got;
    const uint8_t *c = take(&in, take8(&in) % sizeof cmd, &got);
    memcpy(cmd, c, got);
    cmd[got] = '\0';
    c = take(&in, take8(&in) % sizeof loc, &got);
    memcpy(loc, c, got);
    loc[got] = '\0';
    char run[64];
    c = take(&in, take8(&in) % sizeof run, &got);
    memcpy(run, c, got);
    run[got] = '\0';
    size_t run_quotes = 0;
    for (const char *s = run; *s; s++) run_quotes += *s == '\'';

    const mosh_start_opts_t o = {
        .command = flags & 1 ? cmd : NULL, .locale = flags & 2 ? loc : NULL,
        .port_lo = lo, .port_hi = hi,
        .orphan_s = flags & 4 ? lo * 1000u : 0, .truecolor = flags & 8,
        .run = flags & 16 ? run : NULL,
    };
    char *out = malloc(cap ? cap : 1);
    CHECK(out);
    const size_t n = mosh_start_cmd(out, cap, &o);
    if (n) {
        CHECK(n < cap && out[n] == '\0' && strlen(out) == n);
        for (size_t i = 0; i < n; i++)
            CHECK((unsigned char)out[i] >= 0x20 && out[i] != 0x7f);
        /* the locale sits between the only two quotes; a command adds
         * its own pair, and each of its quotes becomes '\'' */
        size_t quotes = 0;
        for (size_t i = 0; i < n; i++) quotes += out[i] == '\'';
        const bool ran = (flags & 16) && run[0];
        CHECK(quotes == 2 + (ran ? 2 + 3 * run_quotes : 0));
        CHECK(!ran || out[n - 1] == '\'');
    }
    free(out);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > FUZZ_MAX_INPUT) return 0;
    scan(data, size);
    build(data, size);
    return 0;
}
