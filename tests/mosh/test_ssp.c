/*
 * test_ssp.c — host suite for mosh_ssp (stage 2 of docs/mosh.md).
 *
 * A recorded real server drives the receive side. A fake server drives
 * both sides over a link that drops, delays, duplicates and reorders.
 * The fake server picks its base from either rule the real one uses, so
 * it covers both. Its screen oracle is a tsm fed every byte in order.
 */
#include "unity.h"
#include "mosh_ssp.h"
#include "mosh_ocb.h"
#include "mosh_pb.h"
#include "mosh_wire.h"
#include "mosh_zlib.h"
#include "tsm.h"
#include "real_capture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static uint64_t rng_state;
static uint32_t rnd(void)
{
    rng_state = rng_state * 6364136223846793005ull + 1442695040888963407ull;
    return (uint32_t)(rng_state >> 33);
}
static bool chance(unsigned pct) { return rnd() % 100 < pct; }

static mosh_ssp_cfg_t cfg_of(int cols, int rows, int ring)
{
    return (mosh_ssp_cfg_t){ .cols = cols, .rows = rows, .ring = ring,
                             .frag_slots = MOSH_SSP_DEFAULT_FRAG_SLOTS,
                             .inflate_cap = MOSH_SSP_DEFAULT_INFLATE_CAP,
                             .key_cap = MOSH_SSP_DEFAULT_KEY_CAP };
}

static void row_text(const void *snap, int cols, int rows, int row, char *out)
{
    tsm_t *t = tsm_new(cols, rows, 0);
    TEST_ASSERT_TRUE(tsm_load(t, snap));
    const tsm_cell_t *c = tsm_row(t, row);
    for (int i = 0; i < cols; i++) out[i] = c[i].cp < 128 ? (char)c[i].cp : '?';
    out[cols] = 0;
    tsm_free(t);
}

/* ---- the recorded session */

static int count_sent;
static void count_send(const uint8_t *dg, size_t len, void *user)
{
    (void)dg; (void)len; (void)user;
    count_sent++;
}

static void test_real_session_receive(void)
{
    uint8_t key[16];
    TEST_ASSERT_EQUAL_INT(0, mosh_ocb_key_from_text(REAL_KEY_TEXT, 22, key));
    const mosh_ssp_cfg_t cfg = cfg_of(80, 24, 4);
    mosh_ssp_t *s = mosh_ssp_new(&cfg, key, 0);
    TEST_ASSERT_NOT_NULL(s);
    mosh_ssp_set_sender(s, count_send, NULL);

    uint64_t now = 0;
    int to_client = 0;
    for (size_t i = 0; i < sizeof(REAL_DGS) / sizeof(REAL_DGS[0]); i++) {
        now += 5;
        mosh_ssp_recv(s, REAL_DGS[i].dg, REAL_DGS[i].len, now);
        mosh_ssp_tick(s, now);
        to_client += REAL_DGS[i].to_client;
    }
    const mosh_ssp_stats_t *st = mosh_ssp_stats(s);
    TEST_ASSERT_EQUAL_UINT32(sizeof(REAL_DGS) / sizeof(REAL_DGS[0]), st->dg_in);
    TEST_ASSERT_EQUAL_UINT32(sizeof(REAL_DGS) / sizeof(REAL_DGS[0]) - to_client,
                             st->auth_fail);       /* the client's own packets */
    TEST_ASSERT_EQUAL_UINT32(7, st->states_in);
    TEST_ASSERT_EQUAL_UINT32(0, st->missing_base);
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_ERR_NONE, mosh_ssp_error(s));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, mosh_ssp_screen_num(s));

    for (int i = 0; i < 20 && mosh_ssp_state(s) == MOSH_SSP_RUNNING; i++) {
        now += 20;
        mosh_ssp_tick(s, now);
    }
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_REMOTE_CLOSED, mosh_ssp_state(s));

    char row[81];
    row_text(mosh_ssp_screen(s), 80, 24, 0, row);
    TEST_ASSERT_EQUAL_STRING_LEN("red done", row, 8);
    tsm_t *t = tsm_new(80, 24, 0);
    tsm_load(t, mosh_ssp_screen(s));
    TEST_ASSERT_TRUE(tsm_row(t, 0)[0].attrs & CELL_ATTR_BOLD);
    TEST_ASSERT_TRUE(tsm_app_cursor_keys(t));
    tsm_free(t);
    mosh_ssp_free(s);
}

static void test_inflate_cap_fails(void)
{
    uint8_t key[16];
    mosh_ocb_key_from_text(REAL_KEY_TEXT, 22, key);
    mosh_ssp_cfg_t cfg = cfg_of(80, 24, 4);
    cfg.inflate_cap = 4096;                   /* the colour screen is ~45 KB */
    mosh_ssp_t *s = mosh_ssp_new(&cfg, key, 0);
    for (size_t i = 0; i < sizeof(REAL_DGS) / sizeof(REAL_DGS[0]); i++)
        mosh_ssp_recv(s, REAL_DGS[i].dg, REAL_DGS[i].len, (uint64_t)i);
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_ERR_TOO_BIG, mosh_ssp_error(s));
    mosh_ssp_free(s);

    cfg = cfg_of(80, 24, 4);
    cfg.frag_slots = 4;                       /* it spans 9 fragments */
    s = mosh_ssp_new(&cfg, key, 0);
    for (size_t i = 0; i < sizeof(REAL_DGS) / sizeof(REAL_DGS[0]); i++)
        mosh_ssp_recv(s, REAL_DGS[i].dg, REAL_DGS[i].len, (uint64_t)i);
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_ERR_TOO_BIG, mosh_ssp_error(s));
    mosh_ssp_free(s);
}

/* ---- the fake server and the link */

#define COLS 80
#define ROWS 24
#define HOST_MAX (1u << 20)
#define TYPED_MAX (1u << 16)
#define LINK_MAX 4096

typedef struct {
    uint64_t at;
    bool     to_client;
    bool     base_front;        /* the server diffed from its acked state */
    uint64_t base_num, throwaway;
    size_t   len;
    uint8_t  dg[MOSH_RECV_MAX];
} pkt_t;

typedef struct { uint64_t num, ts; size_t end; } sstate_t;
typedef struct { uint64_t num; size_t len; } cstate_t;

typedef struct {
    /* link */
    pkt_t   *q;
    int      nq;
    unsigned drop, dup, jitter, delay;

    /* server */
    mosh_ocb_t ocb;
    uint64_t   seq_out, frag_id;
    uint8_t   *host;            /* everything the program printed */
    size_t     host_len;
    sstate_t   sent[64];
    int        n_sent;
    cstate_t   got[64];
    int        n_got;
    uint64_t   ack_num;         /* newest client state, in order */
    bool       ack_due;
    uint64_t   last_send;
    bool       shutting;
    uint64_t   front_drops;     /* client drops of a base = server front */
    uint64_t   thr_seen;        /* highest throwaway delivered to the client */
    mosh_frag_asm_t fasm;
    uint8_t   *fbuf, *raw, *tinfl;
    uint64_t   last_base;
    bool       last_base_front;
    uint64_t   echo;            /* echo ack each diff carries; 0: none */

    /* client side bookkeeping */
    uint8_t   *typed;
    size_t     typed_len;
    uint64_t   client_seq_next;
    uint64_t   now;
} world_t;

static world_t W;

static void link_put(bool to_client, const uint8_t *dg, size_t len)
{
    int copies = chance(W.dup) ? 2 : 1;
    if (chance(W.drop)) return;
    for (int c = 0; c < copies; c++) {
        TEST_ASSERT_TRUE(W.nq < LINK_MAX);
        pkt_t *p = &W.q[W.nq++];
        p->at = W.now + W.delay + (W.jitter ? rnd() % W.jitter : 0);
        p->to_client = to_client;
        p->base_front = W.last_base_front;
        p->base_num = W.last_base;
        p->throwaway = W.sent[0].num;
        p->len = len;
        memcpy(p->dg, dg, len);
    }
}

static void client_send(const uint8_t *dg, size_t len, void *user)
{
    (void)user;
    uint64_t seq = 0;
    for (int i = 0; i < 8; i++) seq = seq << 8 | dg[i];
    TEST_ASSERT_EQUAL_UINT64(W.client_seq_next, seq);   /* never repeats */
    W.client_seq_next++;
    link_put(false, dg, len);
}

static void server_send_inst(uint64_t old_num, uint64_t new_num,
                             const uint8_t *diff, size_t diff_len)
{
    static uint8_t inst[HOST_MAX + 256], z[HOST_MAX + 1024];
    const mosh_pb_inst_t in = {
        .protocol_version = MOSH_PROTOCOL_VERSION, .old_num = old_num,
        .new_num = new_num, .ack_num = W.ack_num,
        .throwaway_num = W.sent[0].num, .diff = diff, .diff_len = diff_len,
    };
    const size_t il = mosh_pb_inst_encode(&in, inst, sizeof(inst));
    const size_t zl = mosh_zlib_stored(inst, il, z, sizeof(z));
    TEST_ASSERT_TRUE(il && zl);
    const uint64_t id = ++W.frag_id;
    for (size_t off = 0, n = 0; off < zl; n++) {
        const size_t k = zl - off < MOSH_FRAG_SEND ? zl - off : MOSH_FRAG_SEND;
        uint8_t frag[MOSH_FRAG_HDR + MOSH_FRAG_SEND], dg[MOSH_RECV_MAX];
        mosh_frag_header(frag, id, (uint16_t)n, off + k == zl);
        memcpy(frag + MOSH_FRAG_HDR, z + off, k);
        const mosh_packet_t pk = { .seq = W.seq_out++, .ts = (uint16_t)W.now,
                                   .ts_reply = MOSH_TS_NONE, .payload = frag,
                                   .len = MOSH_FRAG_HDR + k };
        size_t dl;
        TEST_ASSERT_EQUAL_INT(0, mosh_wire_seal(&W.ocb, true, &pk, dg, sizeof(dg), &dl));
        link_put(true, dg, dl);
        off += k;
    }
    W.ack_due = false;
    W.last_send = W.now;
}

/* HostMessage diff: the host bytes from @p from on. */
static size_t host_diff(size_t from, uint8_t *out, size_t cap)
{
    size_t n = W.host_len > from
        ? mosh_pb_user_keys(out, cap, W.host + from, W.host_len - from) : 0;
    if (W.echo) {
        /* One instruction: field 7, echoack, holds field 8, its number. */
        uint8_t v[12];
        size_t k = 0;
        v[k++] = 0x40;
        uint64_t x = W.echo;
        do {
            v[k++] = (uint8_t)((x & 0x7F) | (x >> 7 ? 0x80 : 0));
            x >>= 7;
        } while (x);
        TEST_ASSERT_TRUE(n + k + 4 <= cap);
        out[n++] = 0x0A;
        out[n++] = (uint8_t)(k + 2);
        out[n++] = 0x3A;
        out[n++] = (uint8_t)k;
        memcpy(out + n, v, k);
        n += k;
    }
    return n;
}

static void server_tick(void)
{
    static uint8_t diff[HOST_MAX + 64];
    sstate_t *back = &W.sent[W.n_sent - 1];
    const bool fresh = back->end != W.host_len;
    const bool resend = !fresh && back->num != W.sent[0].num &&
                        W.now - back->ts > 250;
    if (W.shutting) {
        if (W.now - W.last_send < 50) return;
        if (back->num != UINT64_MAX) {
            W.sent[W.n_sent++] = (sstate_t){ UINT64_MAX, W.now, W.host_len };
            back = &W.sent[W.n_sent - 1];
        }
        server_send_inst(W.sent[0].num, UINT64_MAX, NULL, 0);
        return;
    }
    if ((fresh || resend) && W.now - W.last_send >= 20) {
        /* either base the real server may pick */
        const int base = chance(50) ? 0 : W.n_sent - 1;
        uint64_t num = back->num;
        if (fresh) {
            TEST_ASSERT_TRUE(W.n_sent < 64);
            num = back->num + 1;
            W.sent[W.n_sent++] = (sstate_t){ num, W.now, W.host_len };
        } else {
            back->ts = W.now;
        }
        const sstate_t *b = &W.sent[base == W.n_sent - 1 && fresh ? W.n_sent - 2 : base];
        W.last_base = b->num;
        W.last_base_front = b == &W.sent[0];
        const size_t dl = host_diff(b->end, diff, sizeof(diff));
        server_send_inst(b->num, num, diff, dl);
        return;
    }
    if (W.ack_due && W.now - W.last_send >= 20) {
        /* a new state that only carries the ack. Its diff is what the
         * base lacks: empty when the client is up to date */
        TEST_ASSERT_TRUE(W.n_sent < 64);
        const sstate_t b = W.sent[chance(50) ? 0 : W.n_sent - 1];
        const uint64_t num = back->num + 1;
        W.sent[W.n_sent++] = (sstate_t){ num, W.now, W.host_len };
        W.last_base = b.num;
        W.last_base_front = b.num == W.sent[0].num;
        const size_t dl = host_diff(b.end, diff, sizeof(diff));
        server_send_inst(b.num, num, diff, dl);
    }
}

static void server_ack(uint64_t ack)
{
    int at = -1;
    for (int i = 0; i < W.n_sent; i++)
        if (W.sent[i].num == ack) at = i;
    if (at <= 0) return;
    memmove(&W.sent[0], &W.sent[at], (size_t)(W.n_sent - at) * sizeof(sstate_t));
    W.n_sent -= at;
}

static void server_recv(const uint8_t *dg, size_t len)
{
    uint8_t plain[MOSH_RECV_MAX];
    mosh_packet_t pk;
    TEST_ASSERT_EQUAL_INT(0, mosh_wire_open(&W.ocb, false, dg, len, plain, &pk));
    mosh_frag_t f;
    const uint8_t *j;
    size_t jl, rl;
    TEST_ASSERT_EQUAL_INT(0, mosh_frag_parse(pk.payload, pk.len, &f));
    const int far = mosh_frag_asm_add(&W.fasm, &f, &j, &jl);
    if (far != MOSH_FRAG_DONE) return;
    TEST_ASSERT_EQUAL_INT(0, mosh_inflate(W.tinfl, j, jl, W.raw, 65536, &rl));
    mosh_pb_inst_t in;
    TEST_ASSERT_EQUAL_INT(0, mosh_pb_inst_decode(W.raw, rl, &in));
    TEST_ASSERT_TRUE(in.chaff_len <= 16);
    server_ack(in.ack_num);

    for (int i = 0; i < W.n_got; i++)
        if (W.got[i].num == in.new_num) return;
    int base = -1;
    for (int i = 0; i < W.n_got; i++)
        if (W.got[i].num == in.old_num) base = i;
    if (base < 0) return;
    for (int i = 0; i < W.n_got && W.n_got > 1;) {
        if (W.got[i].num < in.throwaway_num && i != base) {
            memmove(&W.got[i], &W.got[i + 1], (size_t)(W.n_got - i - 1) * sizeof(cstate_t));
            W.n_got--;
            if (base > i) base--;
        } else {
            i++;
        }
    }

    size_t len_now = W.got[base].len;
    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    int rc;
    mosh_pb_reader(&r, in.diff, in.diff_len, false);
    while ((rc = mosh_pb_next(&r, &op)) == 1) {
        if (op.kind == MOSH_PB_BYTES) {
            TEST_ASSERT_TRUE(len_now + op.len <= W.typed_len);
            TEST_ASSERT_EQUAL_MEMORY(W.typed + len_now, op.bytes, op.len);
            len_now += op.len;
        } else if (op.kind == MOSH_PB_RESIZE) {
            TEST_ASSERT_EQUAL_INT32(COLS, op.width);
            TEST_ASSERT_EQUAL_INT32(ROWS, op.height);
        }
    }
    TEST_ASSERT_EQUAL_INT(0, rc);

    int at = W.n_got;
    for (int i = 0; i < W.n_got; i++)
        if (W.got[i].num > in.new_num) { at = i; break; }
    TEST_ASSERT_TRUE(W.n_got < 64);
    memmove(&W.got[at + 1], &W.got[at], (size_t)(W.n_got - at) * sizeof(cstate_t));
    W.got[at] = (cstate_t){ in.new_num, len_now };
    W.n_got++;
    if (at == W.n_got - 1) {
        W.ack_num = in.new_num;
        W.ack_due = true;
    }
}

static void program_prints(void)
{
    char buf[512];
    int n = 0;
    switch (rnd() % 6) {
    case 0: n = snprintf(buf, sizeof buf, "plain line %u\r\n", rnd()); break;
    case 1: n = snprintf(buf, sizeof buf, "\x1b[%u;%uH\x1b[0;1;3%um*\x1b[0m",
                         rnd() % ROWS + 1, rnd() % COLS + 1, rnd() % 8); break;
    case 2: n = snprintf(buf, sizeof buf, "\x1b[0;48;5;%um%-100s\x1b[0m\r\n",
                         rnd() % 256, "a long row that wraps past the margin"); break;
    case 3: n = snprintf(buf, sizeof buf, "\x1b[3;%ur\x1b[%uH\n\n\x1b[r", ROWS - 2, ROWS - 2); break;
    case 4: n = snprintf(buf, sizeof buf, "\x1b[%uH\x1b[K\xe4\xb8\xad\xe6\x96\x87 wide", rnd() % ROWS + 1); break;
    default: n = snprintf(buf, sizeof buf, "\x1b[?25%c\x1b[%u;%uH", rnd() % 2 ? 'h' : 'l',
                          rnd() % ROWS + 1, COLS); break;
    }
    TEST_ASSERT_TRUE(W.host_len + (size_t)n < HOST_MAX);
    memcpy(W.host + W.host_len, buf, (size_t)n);
    W.host_len += (size_t)n;
}

static void world_init(uint64_t seed, const uint8_t key[16])
{
    free(W.q); free(W.host); free(W.typed); free(W.fbuf); free(W.raw); free(W.tinfl);
    memset(&W, 0, sizeof(W));
    rng_state = seed;
    W.q = calloc(LINK_MAX, sizeof(pkt_t));
    W.host = calloc(1, HOST_MAX);
    W.typed = calloc(1, TYPED_MAX);
    W.fbuf = calloc(64, MOSH_FRAG_SLOT);
    W.raw = calloc(1, 65536);
    W.tinfl = calloc(1, mosh_inflate_state_size());
    TEST_ASSERT_EQUAL_INT(0, mosh_ocb_init(&W.ocb, key));
    mosh_frag_asm_init(&W.fasm, W.fbuf, 64 * MOSH_FRAG_SLOT);
    W.sent[0] = (sstate_t){ 0, 0, 0 };
    W.n_sent = 1;
    W.got[0] = (cstate_t){ 0, 0 };
    W.n_got = 1;
    /* the client's work tsm starts in application cursor mode */
    memcpy(W.host, "\x1b[?1h", 5);
    W.host_len = 5;
    W.sent[0].end = 5;
}

static void deliver(mosh_ssp_t *c)
{
    for (int i = 0; i < W.nq;) {
        if (W.q[i].at > W.now) { i++; continue; }
        pkt_t p = W.q[i];
        W.q[i] = W.q[--W.nq];
        if (p.to_client) {
            const uint32_t before = mosh_ssp_stats(c)->missing_base;
            const uint32_t out = mosh_ssp_stats(c)->dg_out;
            const uint64_t base = W.last_base;
            mosh_ssp_recv(c, p.dg, p.len, W.now);
            const bool dropped = mosh_ssp_stats(c)->missing_base != before;
            if (dropped) {
                (void)base;
                /* legitimate when a newer packet already threw it away */
                if (p.base_front && p.base_num >= W.thr_seen) W.front_drops++;
                mosh_ssp_tick(c, W.now);
                TEST_ASSERT_TRUE(mosh_ssp_stats(c)->dg_out > out);   /* acks at once */
            }
            if (p.throwaway > W.thr_seen) W.thr_seen = p.throwaway;
        } else {
            server_recv(p.dg, p.len);
        }
    }
}

/* A resize to the deck's own size is fine; any other size ends the
 * session, since tsm cannot resize. */
static void resize_case(int w, int h, mosh_ssp_state_t want)
{
    uint8_t key[16] = { 7 };
    world_init(5, key);
    const mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, 4);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    uint8_t diff[64];
    const size_t dl = mosh_pb_user_resize(diff, sizeof(diff), w, h);
    W.sent[W.n_sent++] = (sstate_t){ 1, 0, W.host_len };
    server_send_inst(0, 1, diff, dl);
    W.now = 1000;
    deliver(c);
    TEST_ASSERT_EQUAL_INT(want, mosh_ssp_state(c));
    if (want == MOSH_SSP_FAILED)
        TEST_ASSERT_EQUAL_INT(MOSH_SSP_ERR_RESIZE, mosh_ssp_error(c));
    else
        TEST_ASSERT_EQUAL_UINT64(1, mosh_ssp_screen_num(c));
    mosh_ssp_free(c);
    mosh_ocb_free(&W.ocb);
}

static int bells;
static void count_bells(void *user) { (void)user; bells++; }

static void send_bytes(uint64_t from, uint64_t to, const char *bytes)
{
    uint8_t diff[64];
    const size_t dl = mosh_pb_user_keys(diff, sizeof(diff), (const uint8_t *)bytes,
                                        strlen(bytes));
    server_send_inst(from, to, diff, dl);
    W.now += 10;
    W.delay = 0;
}

/* A diff from an older base repeats a bell the deck already rang; a new
 * bell on such a diff still rings. */
static void test_bell_once(void)
{
    uint8_t key[16] = { 9 };
    world_init(7, key);
    const mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, 4);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    mosh_ssp_set_host_cbs(c, count_bells, NULL, NULL);
    bells = 0;
    send_bytes(0, 1, "\a");          deliver(c);
    TEST_ASSERT_EQUAL_INT(1, bells);
    send_bytes(0, 2, "x\a");         deliver(c);   /* state 1's bell again */
    TEST_ASSERT_EQUAL_INT(1, bells);
    send_bytes(1, 3, "\a");          deliver(c);   /* a new one */
    TEST_ASSERT_EQUAL_INT(2, bells);
    send_bytes(0, 4, "y\a");         deliver(c);   /* count 1 after 2: mosh rings */
    TEST_ASSERT_EQUAL_INT(3, bells);
    TEST_ASSERT_EQUAL_UINT64(4, mosh_ssp_screen_num(c));
    mosh_ssp_free(c);
    mosh_ocb_free(&W.ocb);
}

static void test_resize(void)
{
    resize_case(COLS, ROWS, MOSH_SSP_RUNNING);
    resize_case(100, 30, MOSH_SSP_FAILED);
    resize_case(COLS, ROWS + 1, MOSH_SSP_FAILED);
}

static void run_lossy(uint64_t seed, int ring)
{
    uint8_t key[16];
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(seed * 31 + i);
    world_init(seed, key);
    const mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, ring);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    TEST_ASSERT_NOT_NULL(c);
    mosh_ssp_set_sender(c, client_send, NULL);

    W.drop = 20; W.dup = 5; W.jitter = 120; W.delay = 30;
    size_t offered = 0;
    for (W.now = 0; W.now < 60000; W.now++) {
        if (W.now == 40000) { W.drop = 0; W.dup = 0; W.jitter = 0; }
        if (W.now < 40000 && chance(2)) program_prints();
        if (W.now < 40000 && rnd() % 400 == 0) {
            uint8_t k[24];
            const size_t n = 1 + rnd() % sizeof(k);
            for (size_t i = 0; i < n; i++) k[i] = (uint8_t)('a' + rnd() % 26);
            const size_t took = mosh_ssp_keys(c, k, n);
            memcpy(W.typed + W.typed_len, k, took);
            W.typed_len += took;
            offered += n;
        }
        deliver(c);
        mosh_ssp_tick(c, W.now);
        server_tick();
        TEST_ASSERT_EQUAL_INT(MOSH_SSP_RUNNING, mosh_ssp_state(c));
    }

    /* the screens agree */
    tsm_t *oracle = tsm_new(COLS, ROWS, 0);
    tsm_feed(oracle, W.host, W.host_len);
    const size_t sz = tsm_snap_size(COLS, ROWS);
    void *want = malloc(sz);
    tsm_save(oracle, want);
    TEST_ASSERT_EQUAL_MEMORY(want, mosh_ssp_screen(c), sz);
    /* only ring pressure evicts the server's acked base */
    if (mosh_ssp_stats(c)->evicted_acked == 0) TEST_ASSERT_EQUAL_UINT64(0, W.front_drops);
    free(want);
    tsm_free(oracle);

    /* every key the client took reached the server, in order */
    TEST_ASSERT_EQUAL_size_t(W.typed_len, W.got[W.n_got - 1].len);
    const mosh_ssp_stats_t *st = mosh_ssp_stats(c);
    TEST_ASSERT_EQUAL_size_t(offered, W.typed_len + st->keys_dropped);
    printf("seed %llu ring %d: states %u dup %u late %u missing %u (acked base %llu) "
           "evicted %u (acked %u) retx %u in %u out %u\n", (unsigned long long)seed,
           ring, st->states_in, st->dup_states, st->late_states, st->missing_base,
           (unsigned long long)W.front_drops, st->evicted, st->evicted_acked,
           st->retransmits, st->dg_in, st->dg_out);

    /* the server ends the session */
    W.shutting = true;
    for (int i = 0; i < 3000 && mosh_ssp_state(c) == MOSH_SSP_RUNNING; i++, W.now++) {
        deliver(c);
        mosh_ssp_tick(c, W.now);
        server_tick();
    }
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_REMOTE_CLOSED, mosh_ssp_state(c));
    mosh_ssp_free(c);
    mosh_ocb_free(&W.ocb);
}

static void test_lossy_ring4(void)
{
    for (uint64_t seed = 1; seed <= 6; seed++) run_lossy(seed, 4);
}

static void test_lossy_ring16(void)
{
    for (uint64_t seed = 21; seed <= 23; seed++) run_lossy(seed, 16);
}

static void test_lossy_ring1(void)
{
    for (uint64_t seed = 11; seed <= 13; seed++) run_lossy(seed, 1);
}

/* Our own shutdown: sent until the server acks it. */
static void test_client_shutdown(void)
{
    uint8_t key[16] = { 1 };
    world_init(99, key);
    const mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, 4);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    mosh_ssp_set_sender(c, client_send, NULL);
    W.delay = 10;
    for (W.now = 0; W.now < 1000; W.now++) {
        deliver(c);
        mosh_ssp_tick(c, W.now);
        server_tick();
    }
    mosh_ssp_shutdown(c, W.now);
    TEST_ASSERT_EQUAL_size_t(0, mosh_ssp_keys(c, (const uint8_t *)"x", 1));
    for (int i = 0; i < 2000 && mosh_ssp_state(c) == MOSH_SSP_CLOSING; i++, W.now++) {
        deliver(c);
        mosh_ssp_tick(c, W.now);
        server_tick();
    }
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_CLOSED, mosh_ssp_state(c));
    TEST_ASSERT_TRUE(mosh_ssp_shutdown_acked(c));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, W.got[W.n_got - 1].num);
    mosh_ssp_free(c);
    mosh_ocb_free(&W.ocb);
}

/* The server's echo ack reaches the newest state, and a diff without one
 * keeps its base's. */
static void test_echo_ack(void)
{
    uint8_t key[16] = { 4 };
    world_init(5, key);
    const mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, 4);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    mosh_ssp_set_sender(c, client_send, NULL);
    W.delay = 10;
    W.echo = 300;                       /* two varint bytes */
    memcpy(W.host + W.host_len, "$ ", 2);
    W.host_len += 2;
    for (W.now = 0; W.now < 600; W.now++) {
        deliver(c);
        mosh_ssp_tick(c, W.now);
        server_tick();
    }
    TEST_ASSERT_EQUAL_UINT64(300, mosh_ssp_echo_ack(c));
    TEST_ASSERT_TRUE(mosh_ssp_sent_num(c) > 0);
    W.echo = 0;
    memcpy(W.host + W.host_len, "x", 1);
    W.host_len += 1;
    for (; W.now < 1200; W.now++) {
        deliver(c);
        mosh_ssp_tick(c, W.now);
        server_tick();
    }
    TEST_ASSERT_EQUAL_UINT64(300, mosh_ssp_echo_ack(c));
    mosh_ssp_free(c);
    mosh_ocb_free(&W.ocb);
}

/* With nobody answering, the shutdown gives up after 16 tries or 10 s. */
static void test_client_shutdown_gives_up(void)
{
    uint8_t key[16] = { 2 };
    const mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, 4);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    count_sent = 0;
    mosh_ssp_set_sender(c, count_send, NULL);
    mosh_ssp_shutdown(c, 0);
    uint64_t now = 0;
    for (; now < 20000 && mosh_ssp_state(c) == MOSH_SSP_CLOSING; now++)
        mosh_ssp_tick(c, now);
    TEST_ASSERT_EQUAL_INT(MOSH_SSP_CLOSED, mosh_ssp_state(c));
    TEST_ASSERT_FALSE(mosh_ssp_shutdown_acked(c));
    TEST_ASSERT_TRUE(now <= 10001);
    TEST_ASSERT_TRUE(count_sent <= 16);
    mosh_ssp_free(c);
}

static void test_key_cap(void)
{
    uint8_t key[16] = { 3 };
    mosh_ssp_cfg_t cfg = cfg_of(COLS, ROWS, 4);
    cfg.key_cap = 256;
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, 0);
    uint8_t k[100];
    memset(k, 'k', sizeof(k));
    size_t took = 0;
    for (int i = 0; i < 10; i++) took += mosh_ssp_keys(c, k, sizeof(k));
    TEST_ASSERT_TRUE(took < 256);
    TEST_ASSERT_TRUE(took > 100);
    TEST_ASSERT_EQUAL_UINT32(1000 - took, mosh_ssp_stats(c)->keys_dropped);
    mosh_ssp_free(c);
}

int main(void)
{
    psa_crypto_init();
    UNITY_BEGIN();
    RUN_TEST(test_real_session_receive);
    RUN_TEST(test_inflate_cap_fails);
    RUN_TEST(test_resize);
    RUN_TEST(test_bell_once);
    RUN_TEST(test_key_cap);
    RUN_TEST(test_client_shutdown_gives_up);
    RUN_TEST(test_echo_ack);
    RUN_TEST(test_client_shutdown);
    RUN_TEST(test_lossy_ring4);
    RUN_TEST(test_lossy_ring16);
    RUN_TEST(test_lossy_ring1);
    return UNITY_END();
}
