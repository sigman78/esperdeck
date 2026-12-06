/* The whole client transport (mosh_ssp) with a fixed key, plus local
 * echo (mosh_predict) on its screens. Byte 0 picks the grid, the ring
 * and the echo mode. Records follow (fuzz_common.h, OP_*). Some carry
 * raw datagrams. Others carry payloads and instructions that the
 * harness seals, so they pass the tag check. Everything the client
 * sends must open and decode. */
#include "fuzz_common.h"
#include "mosh_predict.h"
#include "mosh_ssp.h"
#include "mosh_wire.h"
#include "mosh_zlib.h"
#include "tsm.h"

static const struct { int cols, rows; } GRIDS[] = {
    { 80, 24 }, { 20, 5 }, { 1, 1 }, { 132, 50 },
};

static struct {
    mosh_ocb_t ocb;             /* the server's side of the same key */
    void      *infl;
    uint8_t   *plain, *inst;
    uint64_t   seq, frag_id;
    uint64_t   srv_num;         /* newest state the server sent      */
    uint64_t   cli_num;         /* newest client state it has seen   */
    uint64_t   now;
} S;

#define INST_CAP (64u * 1024u)

static void on_send(const uint8_t *dg, size_t len, void *user)
{
    (void)user;
    CHECK(len <= MOSH_SEND_MAX);
    mosh_packet_t pk;
    CHECK(mosh_wire_open(&S.ocb, false, dg, len, S.plain, &pk) == MOSH_WIRE_OK);
    mosh_frag_t f;
    CHECK(mosh_frag_parse(pk.payload, pk.len, &f) == MOSH_WIRE_OK);
    if (!f.final || f.num != 0) return;         /* keys fit one fragment here */
    size_t n = 0;
    CHECK(mosh_inflate(S.infl, f.data, f.len, S.inst, INST_CAP, &n) == MOSH_ZLIB_OK);
    mosh_pb_inst_t in;
    CHECK(mosh_pb_inst_decode(S.inst, n, &in) == MOSH_PB_OK);
    CHECK(in.protocol_version == MOSH_PROTOCOL_VERSION);
    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    mosh_pb_reader(&r, in.diff, in.diff_len, false);
    int k;
    while ((k = mosh_pb_next(&r, &op)) == 1) {}
    CHECK(k == 0);
    if (in.new_num != UINT64_MAX && in.new_num > S.cli_num) S.cli_num = in.new_num;
}

static void seal_to(mosh_ssp_t *c, const uint8_t *payload, size_t len, uint16_t ts)
{
    uint8_t dg[MOSH_RECV_MAX];
    const mosh_packet_t pk = { .seq = S.seq++, .ts = ts, .ts_reply = MOSH_TS_NONE,
                               .payload = payload, .len = len };
    size_t dl;
    CHECK(mosh_wire_seal(&S.ocb, true, &pk, dg, sizeof dg, &dl) == MOSH_WIRE_OK);
    mosh_ssp_recv(c, dg, dl, S.now);
}

/* Frame one instruction as mosh-server does: zlib, then fragments. */
static void send_inst(mosh_ssp_t *c, const mosh_pb_inst_t *in)
{
    static uint8_t enc[INST_CAP], z[INST_CAP + 64];
    const size_t n = mosh_pb_inst_encode(in, enc, sizeof enc);
    if (!n) return;
    const size_t zl = mosh_zlib_stored(enc, n, z, sizeof z);
    CHECK(zl);
    const uint64_t id = S.frag_id++;
    size_t off = 0;
    uint16_t num = 0;
    do {
        const size_t k = zl - off < MOSH_FRAG_SEND ? zl - off : MOSH_FRAG_SEND;
        uint8_t frag[MOSH_FRAG_HDR + MOSH_FRAG_SEND];
        mosh_frag_header(frag, id, num++, off + k == zl);
        memcpy(frag + MOSH_FRAG_HDR, z + off, k);
        seal_to(c, frag, MOSH_FRAG_HDR + k, (uint16_t)S.now);
        off += k;
    } while (off < zl);
}

static void check_snap(const void *snap, int cols, int rows)
{
    int r, col;
    tsm_snap_cursor(snap, &r, &col);
    CHECK(r >= 0 && r < rows);
    CHECK(col >= 0 && col <= cols);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!S.infl) {
        uint8_t key[16];
        fuzz_key(key);
        CHECK(mosh_ocb_init(&S.ocb, key) == MOSH_OCB_OK);
        S.infl = malloc(mosh_inflate_state_size());
        S.plain = malloc(MOSH_RECV_MAX);
        S.inst = malloc(INST_CAP);
        CHECK(S.infl && S.plain && S.inst);
    }
    if (size < 1 || size > FUZZ_MAX_INPUT) return 0;
    in_t in = { data, size };
    const uint8_t cfg_b = take8(&in);
    const int cols = GRIDS[cfg_b & 3].cols, rows = GRIDS[cfg_b & 3].rows;
    const mosh_ssp_cfg_t cfg = {
        .cols = cols, .rows = rows, .ring = 1 + ((cfg_b >> 2) & 3),
        .frag_slots = cfg_b & 0x10 ? 4 : MOSH_SSP_DEFAULT_FRAG_SLOTS,
        .inflate_cap = INST_CAP, .key_cap = 256,
    };
    S.seq = 1000;
    S.frag_id = 0;
    S.srv_num = 0;
    S.cli_num = 0;
    S.now = 1;

    uint8_t key[16];
    fuzz_key(key);
    mosh_ssp_t *c = mosh_ssp_new(&cfg, key, S.now);
    CHECK(c);
    mosh_ssp_set_sender(c, on_send, NULL);
    const mosh_predict_mode_t mode = (mosh_predict_mode_t)((cfg_b >> 5) % 3);
    mosh_predict_t *p = mosh_predict_new(cols, rows, mode);
    void *view = malloc(tsm_snap_size(cols, rows));
    CHECK(p && view);

    static uint8_t diff[INST_CAP];
    for (int ops = 0; in.n && ops < 512; ops++) {
        const uint8_t op = take8(&in) % OP_COUNT;
        size_t got;
        const uint8_t *b;
        switch (op) {
        case OP_RAW:
            b = take(&in, take16(&in) % (MOSH_RECV_MAX + 16), &got);
            mosh_ssp_recv(c, b, got, S.now);
            break;
        case OP_SEALED:
            b = take(&in, take16(&in) % (MOSH_RECV_MAX - MOSH_WIRE_MIN + 1), &got);
            seal_to(c, b, got, (uint16_t)S.now);
            break;
        case OP_INST: {
            mosh_pb_inst_t i = { .protocol_version = MOSH_PROTOCOL_VERSION };
            i.old_num = take8(&in);
            i.new_num = take8(&in);
            i.ack_num = take8(&in);
            i.throwaway_num = take8(&in);
            i.diff = take(&in, take16(&in), &i.diff_len);
            send_inst(c, &i);
            break;
        }
        case OP_HOST: {
            const uint8_t flags = take8(&in), echo = take8(&in);
            b = take(&in, take16(&in), &got);
            const uint64_t e = echo && S.cli_num >= echo % 4 ? S.cli_num - echo % 4 : 0;
            mosh_pb_inst_t i = { .protocol_version = MOSH_PROTOCOL_VERSION };
            i.old_num = flags & 1 ? S.srv_num : 0;
            i.new_num = ++S.srv_num;
            i.ack_num = S.cli_num;
            i.throwaway_num = flags & 2 ? i.old_num : 0;
            i.diff = diff;
            i.diff_len = host_diff(diff, sizeof diff, b, got, e);
            send_inst(c, &i);
            break;
        }
        case OP_KEYS: {
            b = take(&in, take8(&in), &got);
            const size_t took = mosh_ssp_keys(c, b, got);
            CHECK(took <= got);
            const mosh_predict_link_t l = { mosh_ssp_sent_num(c), mosh_ssp_echo_ack(c),
                                            mosh_ssp_send_interval(c) };
            if (took) mosh_predict_keys(p, b, took, mosh_ssp_screen(c), &l, S.now);
            break;
        }
        case OP_TICK:
            S.now += take8(&in) * 7u;
            break;
        case OP_SHUTDOWN:
            mosh_ssp_shutdown(c, S.now);
            break;
        }
        mosh_ssp_tick(c, S.now);

        const mosh_ssp_state_t st = mosh_ssp_state(c);
        CHECK(st >= MOSH_SSP_RUNNING && st <= MOSH_SSP_FAILED);
        CHECK((st == MOSH_SSP_FAILED) == (mosh_ssp_error(c) != MOSH_SSP_ERR_NONE));
        const void *screen = mosh_ssp_screen(c);
        CHECK(screen);
        check_snap(screen, cols, rows);
        const mosh_predict_link_t l = { mosh_ssp_sent_num(c), mosh_ssp_echo_ack(c),
                                        mosh_ssp_send_interval(c) };
        mosh_predict_cull(p, screen, &l, S.now);
        if (mosh_predict_draw(p, screen, view)) check_snap(view, cols, rows);
        CHECK(mode != MOSH_PREDICT_OFF || !mosh_predict_active(p));
    }
    if (getenv("FUZZ_SSP_STATS")) {
        const mosh_ssp_stats_t *st = mosh_ssp_stats(c);
        fprintf(stderr, "dg_in %u auth_fail %u states_in %u missing_base %u state %d err %d\n",
                (unsigned)st->dg_in, (unsigned)st->auth_fail, (unsigned)st->states_in,
                (unsigned)st->missing_base, (int)mosh_ssp_state(c), (int)mosh_ssp_error(c));
    }
    mosh_predict_free(p);
    free(view);
    mosh_ssp_free(c);
    return 0;
}
