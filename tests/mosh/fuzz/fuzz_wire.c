/* Datagram open and fragment assembly (mosh_wire). The target opens
 * the input as a datagram in both directions. It seals the input and
 * opens it again. Then it reads the input as fragments for the
 * assembler. */
#include "fuzz_common.h"
#include "mosh_wire.h"

static mosh_ocb_t s_ocb;

static void open_raw(const uint8_t *data, size_t size)
{
    uint8_t *plain = malloc(size ? size : 1);
    CHECK(plain);
    for (int dir = 0; dir < 2; dir++) {
        mosh_packet_t pk;
        const int r = mosh_wire_open(&s_ocb, dir, data, size, plain, &pk);
        CHECK(r == MOSH_WIRE_OK || r == MOSH_WIRE_ERR || r == MOSH_WIRE_ERR_AUTH);
        if (r == MOSH_WIRE_OK) {
            CHECK(size >= MOSH_WIRE_MIN);
            CHECK(pk.payload >= plain && pk.payload + pk.len <= plain + size);
            CHECK(pk.len == size - MOSH_WIRE_MIN);
        }
    }
    free(plain);
}

/* Any payload that fits seals and opens back to itself. */
static void round_trip(const uint8_t *data, size_t size)
{
    if (size < 9 || size - 9 > MOSH_RECV_MAX - MOSH_WIRE_MIN) return;
    uint64_t seq = 0;
    memcpy(&seq, data, 8);
    seq &= 0x7FFFFFFFFFFFFFFFull;
    const bool to_client = data[8] & 1;
    const mosh_packet_t pk = { .seq = seq, .ts = (uint16_t)seq, .ts_reply = (uint16_t)(seq >> 16),
                               .payload = data + 9, .len = size - 9 };
    uint8_t dg[MOSH_RECV_MAX], plain[MOSH_RECV_MAX];
    size_t dl = 0;
    CHECK(mosh_wire_seal(&s_ocb, to_client, &pk, dg, sizeof dg, &dl) == MOSH_WIRE_OK);
    CHECK(dl == MOSH_WIRE_MIN + pk.len);
    mosh_packet_t back;
    CHECK(mosh_wire_open(&s_ocb, !to_client, dg, dl, plain, &back) == MOSH_WIRE_ERR);
    CHECK(mosh_wire_open(&s_ocb, to_client, dg, dl, plain, &back) == MOSH_WIRE_OK);
    CHECK(back.seq == pk.seq && back.ts == pk.ts && back.ts_reply == pk.ts_reply);
    CHECK(back.len == pk.len);
    CHECK(!pk.len || memcmp(back.payload, pk.payload, pk.len) == 0);
}

/* Fragments: a slot count, then records. Mode bit 0 set: the record
 * holds raw bytes for mosh_frag_parse. Clear: the harness writes a
 * header from small id and number fields, which reaches the joins. */
static void fragments(const uint8_t *data, size_t size)
{
    in_t in = { data, size };
    const size_t slots = 1 + take8(&in) % 8;
    uint8_t *buf = malloc(slots * MOSH_FRAG_SLOT);
    CHECK(buf);
    mosh_frag_asm_t a;
    mosh_frag_asm_init(&a, buf, slots * MOSH_FRAG_SLOT);
    uint8_t rec[MOSH_FRAG_HDR + 600];
    while (in.n) {
        const uint8_t mode = take8(&in);
        size_t len, got;
        if (mode & 1) {
            len = take16(&in) % sizeof rec;
            memcpy(rec, take(&in, len, &got), got);
            len = got;
        } else {
            const uint64_t id = take8(&in) % 4;
            const uint16_t num = (uint16_t)(take8(&in) % 12);
            mosh_frag_header(rec, id, num, mode & 2);
            len = take8(&in) * 2u;
            memcpy(rec + MOSH_FRAG_HDR, take(&in, len, &got), got);
            len = MOSH_FRAG_HDR + got;
        }
        mosh_frag_t f;
        const int pr = mosh_frag_parse(rec, len, &f);
        if (pr != MOSH_WIRE_OK) continue;
        CHECK(len >= MOSH_FRAG_HDR);
        CHECK(f.data == rec + MOSH_FRAG_HDR && f.len == len - MOSH_FRAG_HDR);
        const uint8_t *out = NULL;
        size_t out_len = 0;
        const int r = mosh_frag_asm_add(&a, &f, &out, &out_len);
        CHECK(r == MOSH_FRAG_PENDING || r == MOSH_FRAG_DONE || r == MOSH_FRAG_TOO_BIG);
        CHECK(a.arrived <= a.slots);
        if (r == MOSH_FRAG_DONE) {
            CHECK(out >= buf && out + out_len <= buf + slots * MOSH_FRAG_SLOT);
            CHECK(out_len <= slots * MOSH_FRAG_SLOT);
        }
    }
    free(buf);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static bool ready;
    if (!ready) {
        uint8_t key[16];
        fuzz_key(key);
        CHECK(mosh_ocb_init(&s_ocb, key) == MOSH_OCB_OK);
        ready = true;
    }
    if (size > FUZZ_MAX_INPUT) return 0;
    open_raw(data, size);
    round_trip(data, size);
    fragments(data, size);
    return 0;
}
