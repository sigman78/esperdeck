/* Protobuf readers (mosh_pb). The target decodes the input as an
 * Instruction and walks it as a host diff and a user diff. Encoders
 * must round-trip. */
#include "fuzz_common.h"

static bool inside(const uint8_t *p, size_t n, const uint8_t *base, size_t size)
{
    return n == 0 || (p >= base && p + n <= base + size);
}

static void walk(const uint8_t *data, size_t size, bool host)
{
    mosh_pb_reader_t r;
    mosh_pb_reader(&r, data, size, host);
    for (size_t i = 0; i <= size; i++) {
        const uint8_t *before = r.p;
        mosh_pb_op_t op;
        memset(&op, 0, sizeof op);
        const int k = mosh_pb_next(&r, &op);
        CHECK(k == 1 || k == 0 || k == MOSH_PB_ERR);
        if (k != 1) return;
        CHECK(r.p > before && r.p <= data + size);     /* progress, in bounds */
        CHECK(op.kind >= MOSH_PB_NONE && op.kind <= MOSH_PB_ECHOACK);
        CHECK(host || op.kind != MOSH_PB_ECHOACK);
        if (op.kind == MOSH_PB_BYTES) CHECK(inside(op.bytes, op.len, data, size));
    }
    CHECK(!"the reader did not stop");
}

static void inst(const uint8_t *data, size_t size)
{
    mosh_pb_inst_t in;
    if (mosh_pb_inst_decode(data, size, &in) != MOSH_PB_OK) return;
    CHECK(inside(in.diff, in.diff_len, data, size));
    CHECK(inside(in.chaff, in.chaff_len, data, size));

    const size_t cap = in.diff_len + in.chaff_len + 128;
    uint8_t *enc = malloc(cap);
    CHECK(enc);
    const size_t n = mosh_pb_inst_encode(&in, enc, cap);
    CHECK(n > 0 && n <= cap);
    mosh_pb_inst_t back;
    CHECK(mosh_pb_inst_decode(enc, n, &back) == MOSH_PB_OK);
    CHECK(back.protocol_version == in.protocol_version);
    CHECK(back.old_num == in.old_num && back.new_num == in.new_num);
    CHECK(back.ack_num == in.ack_num && back.throwaway_num == in.throwaway_num);
    CHECK(back.diff_len == in.diff_len && back.chaff_len == in.chaff_len);
    CHECK(!in.diff_len || memcmp(back.diff, in.diff, in.diff_len) == 0);
    CHECK(!in.chaff_len || memcmp(back.chaff, in.chaff, in.chaff_len) == 0);
    CHECK(mosh_pb_inst_encode(&in, enc, n - 1) == 0);
    free(enc);
}

/* The input typed as keys, and a resize from its first bytes, read back. */
static void encoders(const uint8_t *data, size_t size)
{
    if (!size) return;
    const size_t cap = size + 32;
    uint8_t *enc = malloc(cap);
    CHECK(enc);
    const size_t n = mosh_pb_user_keys(enc, cap, data, size);
    CHECK(n > size && n <= cap);
    CHECK(mosh_pb_user_keys(enc, n - 1, data, size) == 0);
    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    mosh_pb_reader(&r, enc, n, false);
    CHECK(mosh_pb_next(&r, &op) == 1 && op.kind == MOSH_PB_BYTES);
    CHECK(op.len == size && memcmp(op.bytes, data, size) == 0);
    CHECK(mosh_pb_next(&r, &op) == 0);

    in_t in = { data, size };
    const int32_t w = (int32_t)take16(&in), h = (int32_t)take16(&in);
    const size_t m = mosh_pb_user_resize(enc, cap, w, h);
    if (m) {
        mosh_pb_reader(&r, enc, m, false);
        CHECK(mosh_pb_next(&r, &op) == 1 && op.kind == MOSH_PB_RESIZE);
        CHECK(op.width == w && op.height == h);
    }
    free(enc);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > FUZZ_MAX_INPUT) return 0;
    inst(data, size);
    walk(data, size, true);
    walk(data, size, false);
    encoders(data, size);
    return 0;
}
