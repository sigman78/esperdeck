/*
 * test_mosh.c — host suite for components/mosh, stage 1 of docs/mosh.md.
 * Oracles: RFC 7253 and OpenSSL for OCB, Python's zlib, and Google's
 * protobuf runtime (vectors.h). A real mosh session (real_capture.h)
 * checks the whole receive path.
 */
#include "unity.h"
#include "mosh_ocb.h"
#include "mosh_pb.h"
#include "mosh_wire.h"
#include "mosh_zlib.h"
#include "vectors.h"
#include "real_capture.h"
#include <stdlib.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    int hi = -1;
    for (; *s; s++) {
        int v;
        if (*s >= '0' && *s <= '9') v = *s - '0';
        else if (*s >= 'A' && *s <= 'F') v = *s - 'A' + 10;
        else if (*s >= 'a' && *s <= 'f') v = *s - 'a' + 10;
        else continue;
        if (hi < 0) hi = v;
        else { out[n++] = (uint8_t)(hi << 4 | v); hi = -1; }
    }
    return n;
}

static mosh_ocb_t *ocb_new(const uint8_t key[16])
{
    mosh_ocb_t *c = malloc(sizeof(*c));
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_OK, mosh_ocb_init(c, key));
    return c;
}

static void ocb_del(mosh_ocb_t *c)
{
    mosh_ocb_free(c);
    free(c);
}

static void fill(uint8_t *p, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 7 + seed);
}

/* ---- OCB */

static const uint8_t RFC_KEY[16] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
};

/* RFC 7253 Appendix A: N, A, P, C. */
static const char *const RFC_SAMPLES[][4] = {
    { "BBAA99887766554433221100", "", "", "785407BFFFC8AD9EDCC5520AC9111EE6" },
    { "BBAA99887766554433221101", "0001020304050607", "0001020304050607",
      "6820B3657B6F615A5725BDA0D3B4EB3A257C9AF1F8F03009" },
    { "BBAA99887766554433221102", "0001020304050607", "",
      "81017F8203F081277152FADE694A0A00" },
    { "BBAA99887766554433221103", "", "0001020304050607",
      "45DD69F8F5AAE72414054CD1F35D82760B2CD00D2F99BFA9" },
    { "BBAA99887766554433221104", "000102030405060708090A0B0C0D0E0F",
      "000102030405060708090A0B0C0D0E0F",
      "571D535B60B277188BE5147170A9A22C3AD7A4FF3835B8C5701C1CCEC8FC3358" },
    { "BBAA99887766554433221105", "000102030405060708090A0B0C0D0E0F", "",
      "8CF761B6902EF764462AD86498CA6B97" },
    { "BBAA99887766554433221106", "", "000102030405060708090A0B0C0D0E0F",
      "5CE88EC2E0692706A915C00AEB8B2396F40E1C743F52436BDF06D8FA1ECA343D" },
    { "BBAA99887766554433221107",
      "000102030405060708090A0B0C0D0E0F1011121314151617",
      "000102030405060708090A0B0C0D0E0F1011121314151617",
      "1CA2207308C87C010756104D8840CE1952F09673A448A122"
      "C92C62241051F57356D7F3C90BB0E07F" },
    { "BBAA99887766554433221108",
      "000102030405060708090A0B0C0D0E0F1011121314151617", "",
      "6DC225A071FC1B9F7C69F93B0F1E10DE" },
    { "BBAA99887766554433221109", "",
      "000102030405060708090A0B0C0D0E0F1011121314151617",
      "221BD0DE7FA6FE993ECCD769460A0AF2D6CDED0C395B1C3C"
      "E725F32494B9F914D85C0B1EB38357FF" },
    { "BBAA9988776655443322110A",
      "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
      "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
      "BD6F6C496201C69296C11EFD138A467ABD3C707924B964DE"
      "AFFC40319AF5A48540FBBA186C5553C68AD9F592A79A4240" },
    { "BBAA9988776655443322110B",
      "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F", "",
      "FE80690BEE8A485D11F32965BC9D2A32" },
    { "BBAA9988776655443322110C", "",
      "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
      "2942BFC773BDA23CABC6ACFD9BFD5835BD300F0973792EF4"
      "6040C53F1432BCDFB5E1DDE3BC18A5F840B52E653444D5DF" },
    { "BBAA9988776655443322110D",
      "000102030405060708090A0B0C0D0E0F1011121314151617"
      "18191A1B1C1D1E1F2021222324252627",
      "000102030405060708090A0B0C0D0E0F1011121314151617"
      "18191A1B1C1D1E1F2021222324252627",
      "D5CA91748410C1751FF8A2F618255B68A0A12E093FF45460"
      "6E59F9C1D0DDC54B65E8628E568BAD7AED07BA06A4A69483"
      "A7035490C5769E60" },
    { "BBAA9988776655443322110E",
      "000102030405060708090A0B0C0D0E0F1011121314151617"
      "18191A1B1C1D1E1F2021222324252627", "",
      "C5CD9D1850C141E358649994EE701B68" },
    { "BBAA9988776655443322110F", "",
      "000102030405060708090A0B0C0D0E0F1011121314151617"
      "18191A1B1C1D1E1F2021222324252627",
      "4412923493C57D5DE0D700F753CCE0D1D2D95060122E9F15"
      "A5DDBFC5787E50B5CC55EE507BCB084E479AD363AC366B95"
      "A98CA5F3000B1479" },
};

static void test_ocb_rfc_samples(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    for (size_t i = 0; i < sizeof(RFC_SAMPLES) / sizeof(RFC_SAMPLES[0]); i++) {
        uint8_t n[12], a[64], p[64], want[96], got[96], back[64];
        unhex(RFC_SAMPLES[i][0], n);
        const size_t al = unhex(RFC_SAMPLES[i][1], a);
        const size_t pl = unhex(RFC_SAMPLES[i][2], p);
        const size_t cl = unhex(RFC_SAMPLES[i][3], want);
        TEST_ASSERT_EQUAL_size_t(pl + 16, cl);
        TEST_ASSERT_EQUAL_INT(MOSH_OCB_OK, mosh_ocb_seal(c, n, a, al, p, pl, got));
        TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(want, got, cl, RFC_SAMPLES[i][0]);
        TEST_ASSERT_EQUAL_INT(MOSH_OCB_OK, mosh_ocb_open(c, n, a, al, got, cl, back));
        if (pl) TEST_ASSERT_EQUAL_HEX8_ARRAY(p, back, pl);
    }
    ocb_del(c);
}

/* The device's AES check before a session: one RFC sample, both ways. */
static void test_ocb_selftest(void)
{
    mosh_ocb_t *c = calloc(1, sizeof(*c));
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_OK, mosh_ocb_selftest(c));
    free(c);
}

static void test_ocb_rfc_internals(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    uint8_t w[16];
    unhex("C6A13B37878F5B826F4F8162A1C8D879", w);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, c->l_star, 16);
    unhex("8D42766F0F1EB704DE9F02C54391B075", w);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, c->l_dollar, 16);
    unhex("1A84ECDE1E3D6E09BD3E058A8723606D", w);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, c->l[0], 16);
    unhex("3509D9BC3C7ADC137A7C0B150E46C0DA", w);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(w, c->l[1], 16);
    ocb_del(c);
}

/* RFC 7253 Appendix A, the iterative test for AEAD_AES_128_OCB_TAGLEN128:
 * associated data up to 22,400 bytes runs the batched HASH path. */
static void test_ocb_rfc_iterative(void)
{
    uint8_t key[16] = { 0 };
    key[15] = 128;
    mosh_ocb_t *c = ocb_new(key);
    uint8_t *acc = calloc(1, 22400);
    uint8_t s[128] = { 0 }, n[12], out[160];
    size_t at = 0;

    for (unsigned i = 0; i < 128; i++) {
        memset(n, 0, 12);
        n[10] = (uint8_t)((3 * i + 1) >> 8); n[11] = (uint8_t)(3 * i + 1);
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, s, i, s, i, out));
        memcpy(acc + at, out, i + 16); at += i + 16;
        n[10] = (uint8_t)((3 * i + 2) >> 8); n[11] = (uint8_t)(3 * i + 2);
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, NULL, 0, s, i, out));
        memcpy(acc + at, out, i + 16); at += i + 16;
        n[10] = (uint8_t)((3 * i + 3) >> 8); n[11] = (uint8_t)(3 * i + 3);
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, s, i, NULL, 0, out));
        memcpy(acc + at, out, 16); at += 16;
    }
    TEST_ASSERT_EQUAL_size_t(22400, at);
    memset(n, 0, 12);
    n[10] = 385 >> 8; n[11] = 385 & 0xFF;
    TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, acc, at, NULL, 0, out));
    uint8_t want[16];
    unhex("67E944D23256C5E0B6C61FA22FDF1EA2", want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, out, 16);
    free(acc);
    ocb_del(c);
}

/* Packet-sized texts, which the RFC samples never reach, against
 * OpenSSL's OCB (OCB_LONG in vectors.h). */
static void test_ocb_long_vs_openssl(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    static uint8_t p[2048], ct[2048 + 16];
    for (size_t i = 0; i < sizeof(OCB_LONG) / sizeof(OCB_LONG[0]); i++) {
        uint8_t n[12] = { 0 }, sha[32];
        size_t sl = 0;
        n[11] = (uint8_t)(1 + i);
        fill(p, OCB_LONG[i].len, 3);
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, NULL, 0, p,
                                               OCB_LONG[i].len, ct));
        TEST_ASSERT_EQUAL_INT(PSA_SUCCESS,
            psa_hash_compute(PSA_ALG_SHA_256, ct, OCB_LONG[i].len + 16,
                             sha, sizeof(sha), &sl));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(OCB_LONG[i].sha, sha, 32);
    }
    ocb_del(c);
}

static void test_ocb_every_length_and_tamper(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    static uint8_t p[2048], ct[2048 + 16], back[2048 + 16];
    uint8_t n[12] = { 0x80, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
    for (size_t len = 0; len <= MOSH_OCB_MAX_TEXT; len++) {
        fill(p, len, (unsigned)len);
        n[11] = (uint8_t)len;
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, NULL, 0, p, len, ct));
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_open(c, n, NULL, 0, ct, len + 16, back));
        if (len) TEST_ASSERT_EQUAL_MEMORY(p, back, len);

        /* in place, both directions */
        memcpy(back, p, len);
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_seal(c, n, NULL, 0, back, len, back));
        TEST_ASSERT_EQUAL_MEMORY(ct, back, len + 16);
        TEST_ASSERT_EQUAL_INT(0, mosh_ocb_open(c, n, NULL, 0, back, len + 16, back));
        if (len) TEST_ASSERT_EQUAL_MEMORY(p, back, len);

        /* one flipped bit anywhere fails, and open zeroes the output */
        const size_t at = (len * 31) % (len + 16);
        ct[at] ^= 0x10;
        memset(back, 0x5A, len);
        TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_AUTH,
                              mosh_ocb_open(c, n, NULL, 0, ct, len + 16, back));
        for (size_t i = 0; i < len; i++) TEST_ASSERT_EQUAL_UINT8(0, back[i]);
    }
    ocb_del(c);
}

static void test_ocb_limits(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    static uint8_t buf[2049 + 16];
    uint8_t n[12] = { 0 };
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_LEN,
                          mosh_ocb_seal(c, n, NULL, 0, buf, 2049, buf));
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_LEN,
                          mosh_ocb_open(c, n, NULL, 0, buf, 2049 + 16, buf));
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_AUTH,
                          mosh_ocb_open(c, n, NULL, 0, buf, 15, buf));
    ocb_del(c);
}

/* ---- zlib */

static void *inflate_state(void)
{
    void *s = malloc(mosh_inflate_state_size());
    TEST_ASSERT_NOT_NULL(s);
    return s;
}

static void test_zlib_python_stream(void)
{
    void *st = inflate_state();
    static uint8_t out[4096];
    size_t n = 0;
    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_OK,
        mosh_inflate(st, ZLIB_PACKED, sizeof(ZLIB_PACKED), out, sizeof(out), &n));
    TEST_ASSERT_EQUAL_size_t(sizeof(ZLIB_PLAIN), n);
    TEST_ASSERT_EQUAL_MEMORY(ZLIB_PLAIN, out, n);

    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_OK,
        mosh_inflate(st, ZLIB_EMPTY_PACKED, sizeof(ZLIB_EMPTY_PACKED),
                     out, sizeof(out), &n));
    TEST_ASSERT_EQUAL_size_t(0, n);
    free(st);
}

static void test_zlib_bad_streams(void)
{
    void *st = inflate_state();
    static uint8_t out[4096], bad[sizeof(ZLIB_PACKED) + 1];
    size_t n = 1;

    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_ERR_OVERFLOW,
        mosh_inflate(st, ZLIB_PACKED, sizeof(ZLIB_PACKED), out,
                     sizeof(ZLIB_PLAIN) - 1, &n));
    TEST_ASSERT_EQUAL_size_t(0, n);

    memcpy(bad, ZLIB_PACKED, sizeof(ZLIB_PACKED));
    bad[sizeof(ZLIB_PACKED) - 1] ^= 1;                  /* Adler-32 */
    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_ERR_DATA,
        mosh_inflate(st, bad, sizeof(ZLIB_PACKED), out, sizeof(out), &n));

    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_ERR_DATA,           /* truncated */
        mosh_inflate(st, ZLIB_PACKED, sizeof(ZLIB_PACKED) - 5, out,
                     sizeof(out), &n));

    memcpy(bad, ZLIB_PACKED, sizeof(ZLIB_PACKED));
    bad[sizeof(ZLIB_PACKED)] = 0;                       /* trailing byte */
    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_ERR_DATA,
        mosh_inflate(st, bad, sizeof(ZLIB_PACKED) + 1, out, sizeof(out), &n));

    const uint8_t junk[] = { 0x78, 0x9C, 0xFF, 0xFF, 0xFF, 0xFF };
    TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_ERR_DATA,
        mosh_inflate(st, junk, sizeof(junk), out, sizeof(out), &n));
    free(st);
}

static void test_zlib_stored_bytes(void)
{
    uint8_t out[32];
    const uint8_t want[] = { 0x78, 0x01, 0x01, 0x03, 0x00, 0xFC, 0xFF,
                             'a', 'b', 'c', 0x02, 0x4D, 0x01, 0x27 };
    TEST_ASSERT_EQUAL_size_t(sizeof(want),
        mosh_zlib_stored((const uint8_t *)"abc", 3, out, sizeof(out)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, out, sizeof(want));
    TEST_ASSERT_EQUAL_size_t(0, mosh_zlib_stored((const uint8_t *)"abc", 3,
                                                 out, sizeof(want) - 1));
}

static void test_zlib_stored_roundtrip(void)
{
    void *st = inflate_state();
    const size_t lens[] = { 0, 1, 65535, 65536, 140000 };
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        const size_t len = lens[i];
        const size_t cap = mosh_zlib_stored_bound(len);
        uint8_t *in = malloc(len + 1), *z = malloc(cap), *back = malloc(len + 1);
        fill(in, len, 11);
        const size_t zn = mosh_zlib_stored(in, len, z, cap);
        TEST_ASSERT_EQUAL_size_t(cap, zn);
        size_t n = 0;
        TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_OK,
                              mosh_inflate(st, z, zn, back, len + 1, &n));
        TEST_ASSERT_EQUAL_size_t(len, n);
        if (len) TEST_ASSERT_EQUAL_MEMORY(in, back, len);
        free(in); free(z); free(back);
    }
    free(st);
}

/* ---- protobuf */

static void test_pb_instruction(void)
{
    mosh_pb_inst_t in;
    TEST_ASSERT_EQUAL_INT(MOSH_PB_OK, mosh_pb_inst_decode(PB_INST, sizeof(PB_INST), &in));
    TEST_ASSERT_EQUAL_UINT32(2, in.protocol_version);
    TEST_ASSERT_EQUAL_UINT64(7, in.old_num);
    TEST_ASSERT_EQUAL_UINT64(300, in.new_num);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)1 << 40, in.ack_num);
    TEST_ASSERT_EQUAL_UINT64(5, in.throwaway_num);
    TEST_ASSERT_EQUAL_size_t(6, in.diff_len);
    TEST_ASSERT_EQUAL_MEMORY("\x01\x02" "diff", in.diff, 6);
    TEST_ASSERT_EQUAL_size_t(3, in.chaff_len);

    uint8_t out[128];
    TEST_ASSERT_EQUAL_size_t(sizeof(PB_INST), mosh_pb_inst_encode(&in, out, sizeof(out)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(PB_INST, out, sizeof(PB_INST));
    TEST_ASSERT_EQUAL_size_t(0, mosh_pb_inst_encode(&in, out, sizeof(PB_INST) - 1));
}

static void test_pb_shutdown_number(void)
{
    mosh_pb_inst_t in;
    TEST_ASSERT_EQUAL_INT(0, mosh_pb_inst_decode(PB_SHUTDOWN, sizeof(PB_SHUTDOWN), &in));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, in.new_num);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, in.ack_num);
    TEST_ASSERT_EQUAL_size_t(0, in.diff_len);
    uint8_t out[64];
    TEST_ASSERT_EQUAL_size_t(sizeof(PB_SHUTDOWN), mosh_pb_inst_encode(&in, out, sizeof(out)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(PB_SHUTDOWN, out, sizeof(PB_SHUTDOWN));
}

static void test_pb_host_message(void)
{
    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    mosh_pb_reader(&r, PB_HOST, sizeof(PB_HOST), true);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT(MOSH_PB_RESIZE, op.kind);
    TEST_ASSERT_EQUAL_INT32(100, op.width);
    TEST_ASSERT_EQUAL_INT32(30, op.height);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT(MOSH_PB_BYTES, op.kind);
    TEST_ASSERT_EQUAL_size_t(12, op.len);
    TEST_ASSERT_EQUAL_MEMORY("\x1b[H\x1b[2Jhello", op.bytes, 12);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ECHOACK, op.kind);
    TEST_ASSERT_EQUAL_UINT64(99, op.echo_ack);
    TEST_ASSERT_EQUAL_INT(0, mosh_pb_next(&r, &op));
}

static void test_pb_user_message(void)
{
    uint8_t out[64];
    size_t n = mosh_pb_user_resize(out, sizeof(out), 100, 30);
    n += mosh_pb_user_keys(out + n, sizeof(out) - n, (const uint8_t *)"ls -l\r", 6);
    TEST_ASSERT_EQUAL_size_t(sizeof(PB_USER), n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(PB_USER, out, n);
    TEST_ASSERT_EQUAL_size_t(0, mosh_pb_user_keys(out, 5, (const uint8_t *)"ls", 2));

    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    mosh_pb_reader(&r, PB_USER, sizeof(PB_USER), false);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT(MOSH_PB_RESIZE, op.kind);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT(MOSH_PB_BYTES, op.kind);
    TEST_ASSERT_EQUAL_MEMORY("ls -l\r", op.bytes, 6);
    TEST_ASSERT_EQUAL_INT(0, mosh_pb_next(&r, &op));

    /* a negative size takes the 10-byte int32 form and comes back */
    n = mosh_pb_user_resize(out, sizeof(out), -1, 24);
    mosh_pb_reader(&r, out, n, false);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT32(-1, op.width);
    TEST_ASSERT_EQUAL_INT32(24, op.height);
}

static bool inside(const uint8_t *p, size_t n, const uint8_t *buf, size_t len)
{
    return !n || (p >= buf && p + n <= buf + len);
}

/* Every cut of a message parses or fails cleanly, and nothing it
 * returns points past the cut. */
static void test_pb_truncation(void)
{
    for (size_t cut = 0; cut < sizeof(PB_INST); cut++) {
        uint8_t *b = malloc(cut ? cut : 1);
        memcpy(b, PB_INST, cut);
        mosh_pb_inst_t in;
        if (mosh_pb_inst_decode(b, cut, &in) == MOSH_PB_OK) {
            TEST_ASSERT_TRUE(inside(in.diff, in.diff_len, b, cut));
            TEST_ASSERT_TRUE(inside(in.chaff, in.chaff_len, b, cut));
        }
        free(b);
    }
    for (size_t cut = 0; cut < sizeof(PB_HOST); cut++) {
        uint8_t *b = malloc(cut ? cut : 1);
        memcpy(b, PB_HOST, cut);
        mosh_pb_reader_t r;
        mosh_pb_op_t op;
        int rc;
        mosh_pb_reader(&r, b, cut, true);
        while ((rc = mosh_pb_next(&r, &op)) == 1)
            TEST_ASSERT_TRUE(inside(op.bytes, op.len, b, cut));
        TEST_ASSERT_TRUE(rc == 0 || rc == MOSH_PB_ERR);
        free(b);
    }
}

static void test_pb_malformed(void)
{
    mosh_pb_inst_t in;
    const uint8_t overlong[] = { 0x10, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 11 bytes */
                                 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 };
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ERR, mosh_pb_inst_decode(overlong, sizeof(overlong), &in));
    const uint8_t tenth_big[] = { 0x10, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                  0xFF, 0xFF, 0xFF, 0xFF, 0x02 };
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ERR, mosh_pb_inst_decode(tenth_big, sizeof(tenth_big), &in));
    const uint8_t group[] = { 0x0B, 0x0C };
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ERR, mosh_pb_inst_decode(group, sizeof(group), &in));
    const uint8_t field0[] = { 0x00, 0x01 };
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ERR, mosh_pb_inst_decode(field0, sizeof(field0), &in));
    const uint8_t short_len[] = { 0x32, 0x01 };       /* diff: LEN 1, no byte */
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ERR, mosh_pb_inst_decode(short_len, sizeof(short_len), &in));
    const uint8_t diff_varint[] = { 0x30, 0x01 };
    TEST_ASSERT_EQUAL_INT(MOSH_PB_ERR, mosh_pb_inst_decode(diff_varint, sizeof(diff_varint), &in));
    const uint8_t unknown[] = { 0x08, 0x02, 0x45, 1, 2, 3, 4, 0x49, 1, 2, 3, 4, 5, 6, 7, 8 };
    TEST_ASSERT_EQUAL_INT(MOSH_PB_OK, mosh_pb_inst_decode(unknown, sizeof(unknown), &in));
    TEST_ASSERT_EQUAL_UINT32(2, in.protocol_version);
}

/* ---- datagrams and fragments */

static void test_wire_seal_open(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    uint8_t frag[300], dg[400], plain[400];
    fill(frag, sizeof(frag), 5);
    mosh_packet_t pk = { .seq = 0x123456789ULL, .ts = 1000, .ts_reply = MOSH_TS_NONE,
                         .payload = frag, .len = sizeof(frag) };
    size_t n = 0;
    TEST_ASSERT_EQUAL_INT(0, mosh_wire_seal(c, true, &pk, dg, sizeof(dg), &n));
    TEST_ASSERT_EQUAL_size_t(MOSH_WIRE_MIN + sizeof(frag), n);
    TEST_ASSERT_EQUAL_HEX8(0x80, dg[0]);                  /* to the client */

    mosh_packet_t got;
    TEST_ASSERT_EQUAL_INT(0, mosh_wire_open(c, true, dg, n, plain, &got));
    TEST_ASSERT_EQUAL_UINT64(0x123456789ULL, got.seq);
    TEST_ASSERT_EQUAL_UINT16(1000, got.ts);
    TEST_ASSERT_EQUAL_UINT16(MOSH_TS_NONE, got.ts_reply);
    TEST_ASSERT_EQUAL_size_t(sizeof(frag), got.len);
    TEST_ASSERT_EQUAL_MEMORY(frag, got.payload, sizeof(frag));

    /* open refuses our own direction, reflected back */
    TEST_ASSERT_EQUAL_INT(MOSH_WIRE_ERR, mosh_wire_open(c, false, dg, n, plain, &got));
    dg[20] ^= 1;
    TEST_ASSERT_EQUAL_INT(MOSH_WIRE_ERR_AUTH, mosh_wire_open(c, true, dg, n, plain, &got));
    TEST_ASSERT_EQUAL_INT(MOSH_WIRE_ERR, mosh_wire_open(c, true, dg, MOSH_WIRE_MIN - 1, plain, &got));
    TEST_ASSERT_EQUAL_INT(MOSH_WIRE_ERR, mosh_wire_open(c, true, dg, MOSH_RECV_MAX + 1, plain, &got));

    /* the client direction leaves the top bit clear, the counter masked */
    pk.seq = UINT64_MAX;
    TEST_ASSERT_EQUAL_INT(0, mosh_wire_seal(c, false, &pk, dg, sizeof(dg), &n));
    TEST_ASSERT_EQUAL_HEX8(0x7F, dg[0]);
    TEST_ASSERT_EQUAL_INT(0, mosh_wire_open(c, false, dg, n, plain, &got));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX >> 1, got.seq);
    ocb_del(c);
}

static void test_frag_header(void)
{
    uint8_t h[MOSH_FRAG_HDR];
    mosh_frag_header(h, 0x0102030405060708ULL, 3, true);
    const uint8_t want[] = { 1, 2, 3, 4, 5, 6, 7, 8, 0x80, 0x03 };
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, h, sizeof(want));
    mosh_frag_t f;
    TEST_ASSERT_EQUAL_INT(0, mosh_frag_parse(h, sizeof(h), &f));
    TEST_ASSERT_EQUAL_UINT64(0x0102030405060708ULL, f.id);
    TEST_ASSERT_EQUAL_UINT16(3, f.num);
    TEST_ASSERT_TRUE(f.final);
    TEST_ASSERT_EQUAL_size_t(0, f.len);
    TEST_ASSERT_EQUAL_INT(MOSH_WIRE_ERR, mosh_frag_parse(h, 9, &f));
}

static mosh_frag_t frag_of(uint64_t id, uint16_t num, bool final,
                           const uint8_t *data, size_t len)
{
    mosh_frag_t f = { id, num, final, data, len };
    return f;
}

static void test_frag_assembly(void)
{
    enum { SLOTS = 8, BODY = 1214 };
    uint8_t *buf = malloc(SLOTS * MOSH_FRAG_SLOT);
    static uint8_t whole[3 * BODY];
    fill(whole, sizeof(whole), 9);
    mosh_frag_asm_t a;
    mosh_frag_asm_init(&a, buf, SLOTS * MOSH_FRAG_SLOT);
    const uint8_t *out;
    size_t n;

    /* final first, then the rest out of order, with a duplicate */
    mosh_frag_t f2 = frag_of(1, 2, true, whole + 2 * BODY, 100);
    mosh_frag_t f0 = frag_of(1, 0, false, whole, BODY);
    mosh_frag_t f1 = frag_of(1, 1, false, whole + BODY, BODY);
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &f2, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &f0, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &f0, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_DONE, mosh_frag_asm_add(&a, &f1, &out, &n));
    TEST_ASSERT_EQUAL_size_t(2 * BODY + 100, n);
    TEST_ASSERT_EQUAL_MEMORY(whole, out, n);

    /* the assembler ignores a repeat of the finished instruction */
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &f1, &out, &n));

    /* a newer id replaces an unfinished one; the older id is then stale */
    mosh_frag_t g0 = frag_of(5, 0, false, whole, BODY);
    mosh_frag_t h0 = frag_of(6, 0, true, whole, 10);
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &g0, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_DONE, mosh_frag_asm_add(&a, &h0, &out, &n));
    TEST_ASSERT_EQUAL_size_t(10, n);
    mosh_frag_t g1 = frag_of(5, 1, true, whole, 10);
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &g1, &out, &n));

    /* more fragments than slots: refused once, the rest ignored */
    mosh_frag_t big = frag_of(7, SLOTS, false, whole, 10);
    mosh_frag_t big0 = frag_of(7, 0, true, whole, 10);
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_TOO_BIG, mosh_frag_asm_add(&a, &big, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &big0, &out, &n));

    /* a stray number above the final one never completes it early */
    mosh_frag_t s5 = frag_of(8, 5, false, whole, 10);
    mosh_frag_t s1 = frag_of(8, 1, true, whole, 10);
    mosh_frag_t s0 = frag_of(8, 0, false, whole, 10);
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &s5, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_PENDING, mosh_frag_asm_add(&a, &s1, &out, &n));
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_DONE, mosh_frag_asm_add(&a, &s0, &out, &n));
    TEST_ASSERT_EQUAL_size_t(20, n);
    free(buf);
}

/* One instruction out and back. Out: protobuf, zlib, fragments of
 * MOSH_FRAG_SEND, sealed datagrams. Back, in reverse order: open, join,
 * inflate, decode. */
static void test_end_to_end(void)
{
    mosh_ocb_t *c = ocb_new(RFC_KEY);
    static uint8_t screen[6000], diff[7000], inst[8000], z[9000];
    fill(screen, sizeof(screen), 1);

    /* HostMessage { Instruction { hostbytes { hoststring } } }, by hand */
    size_t d = 0;
    diff[d++] = 0x0A; diff[d++] = 0xF6; diff[d++] = 0x2E;          /* 1: 6006 */
    diff[d++] = 0x12; diff[d++] = 0xF3; diff[d++] = 0x2E;          /* 2: 6003 */
    diff[d++] = 0x22; diff[d++] = 0xF0; diff[d++] = 0x2E;          /* 4: 6000 */
    memcpy(diff + d, screen, sizeof(screen)); d += sizeof(screen);

    mosh_pb_inst_t in = { .protocol_version = MOSH_PROTOCOL_VERSION,
                          .old_num = 3, .new_num = 4, .ack_num = 2,
                          .throwaway_num = 3, .diff = diff, .diff_len = d };
    const size_t il = mosh_pb_inst_encode(&in, inst, sizeof(inst));
    const size_t zl = mosh_zlib_stored(inst, il, z, sizeof(z));
    TEST_ASSERT_TRUE(il && zl);

    const size_t nfrag = (zl + MOSH_FRAG_SEND - 1) / MOSH_FRAG_SEND;
    static uint8_t dgs[16][MOSH_SEND_MAX];
    size_t dlen[16];
    for (size_t i = 0; i < nfrag; i++) {
        uint8_t body[MOSH_FRAG_HDR + MOSH_FRAG_SEND];
        const size_t take = i + 1 < nfrag ? MOSH_FRAG_SEND : zl - i * MOSH_FRAG_SEND;
        mosh_frag_header(body, 42, (uint16_t)i, i + 1 == nfrag);
        memcpy(body + MOSH_FRAG_HDR, z + i * MOSH_FRAG_SEND, take);
        mosh_packet_t pk = { .seq = i, .ts = 7, .ts_reply = MOSH_TS_NONE,
                             .payload = body, .len = MOSH_FRAG_HDR + take };
        TEST_ASSERT_EQUAL_INT(0, mosh_wire_seal(c, true, &pk, dgs[i],
                                                MOSH_SEND_MAX, &dlen[i]));
        TEST_ASSERT_TRUE(dlen[i] <= MOSH_SEND_MAX);
    }

    uint8_t *slots = malloc(16 * MOSH_FRAG_SLOT);
    mosh_frag_asm_t a;
    mosh_frag_asm_init(&a, slots, 16 * MOSH_FRAG_SLOT);
    const uint8_t *joined = NULL;
    size_t jl = 0;
    int rc = MOSH_FRAG_PENDING;
    for (size_t k = nfrag; k-- > 0;) {
        uint8_t plain[MOSH_RECV_MAX];
        mosh_packet_t pk;
        mosh_frag_t f;
        TEST_ASSERT_EQUAL_INT(0, mosh_wire_open(c, true, dgs[k], dlen[k], plain, &pk));
        TEST_ASSERT_EQUAL_INT(0, mosh_frag_parse(pk.payload, pk.len, &f));
        rc = mosh_frag_asm_add(&a, &f, &joined, &jl);
    }
    TEST_ASSERT_EQUAL_INT(MOSH_FRAG_DONE, rc);
    TEST_ASSERT_EQUAL_size_t(zl, jl);

    void *st = inflate_state();
    static uint8_t raw[9000];
    size_t rl = 0;
    TEST_ASSERT_EQUAL_INT(0, mosh_inflate(st, joined, jl, raw, sizeof(raw), &rl));
    mosh_pb_inst_t back;
    TEST_ASSERT_EQUAL_INT(0, mosh_pb_inst_decode(raw, rl, &back));
    TEST_ASSERT_EQUAL_UINT64(4, back.new_num);
    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    mosh_pb_reader(&r, back.diff, back.diff_len, true);
    TEST_ASSERT_EQUAL_INT(1, mosh_pb_next(&r, &op));
    TEST_ASSERT_EQUAL_INT(MOSH_PB_BYTES, op.kind);
    TEST_ASSERT_EQUAL_size_t(sizeof(screen), op.len);
    TEST_ASSERT_EQUAL_MEMORY(screen, op.bytes, op.len);
    free(st);
    free(slots);
    ocb_del(c);
}

/* ---- a real session (real_capture.h): mosh 1.3.2 server and client */

static bool contains(const uint8_t *hay, size_t n, const char *needle)
{
    const size_t k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(hay + i, needle, k) == 0) return true;
    return false;
}

static void test_key_from_text(void)
{
    uint8_t key[16];
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_OK,
        mosh_ocb_key_from_text(REAL_KEY_TEXT, strlen(REAL_KEY_TEXT), key));
    char bad[23];
    memcpy(bad, REAL_KEY_TEXT, 23);
    bad[21] = (char)(bad[21] + 1);                  /* spare bits set */
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_LEN, mosh_ocb_key_from_text(bad, 22, key));
    memcpy(bad, REAL_KEY_TEXT, 23);
    bad[3] = '=';
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_LEN, mosh_ocb_key_from_text(bad, 22, key));
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_LEN, mosh_ocb_key_from_text(REAL_KEY_TEXT, 21, key));
    TEST_ASSERT_EQUAL_INT(MOSH_OCB_ERR_LEN, mosh_ocb_key_from_text("AAAAAAAAAAAAAAAAAAAAAAA", 23, key));
}

/* Every datagram of the session opens with the key from the text, in
 * its own direction only. Every instruction inflates (server streams
 * come from real zlib), decodes, and re-encodes to the same bytes. */
static void test_real_session(void)
{
    uint8_t key[16];
    TEST_ASSERT_EQUAL_INT(0, mosh_ocb_key_from_text(REAL_KEY_TEXT, 22, key));
    mosh_ocb_t *c = ocb_new(key);
    void *st = inflate_state();
    enum { SLOTS = 16, RAW_CAP = 128 * 1024 };
    uint8_t *slots[2] = { malloc(SLOTS * MOSH_FRAG_SLOT), malloc(SLOTS * MOSH_FRAG_SLOT) };
    mosh_frag_asm_t asm_[2];
    mosh_frag_asm_init(&asm_[0], slots[0], SLOTS * MOSH_FRAG_SLOT);
    mosh_frag_asm_init(&asm_[1], slots[1], SLOTS * MOSH_FRAG_SLOT);
    uint8_t *raw = malloc(RAW_CAP), *again = malloc(RAW_CAP), *screen = malloc(RAW_CAP);
    TEST_ASSERT_NOT_NULL(raw);
    TEST_ASSERT_NOT_NULL(again);
    TEST_ASSERT_NOT_NULL(screen);
    size_t screen_len = 0;
    unsigned max_num = 0;
    bool saw_resize = false, saw_key = false, saw_echo = false;
    uint64_t last_seq[2] = { 0, 0 }, server_last_new = 0, client_last_ack = 0;
    int insts = 0, finals = 0;

    for (size_t i = 0; i < sizeof(REAL_DGS) / sizeof(REAL_DGS[0]); i++) {
        const real_dg_t *d = &REAL_DGS[i];
        const int side = d->to_client ? 1 : 0;
        uint8_t plain[MOSH_RECV_MAX];
        mosh_packet_t pk;
        TEST_ASSERT_EQUAL_INT(MOSH_WIRE_ERR,
                              mosh_wire_open(c, !d->to_client, d->dg, d->len, plain, &pk));
        TEST_ASSERT_EQUAL_INT(MOSH_WIRE_OK,
                              mosh_wire_open(c, d->to_client, d->dg, d->len, plain, &pk));
        if (last_seq[side]) TEST_ASSERT_TRUE(pk.seq > last_seq[side] - 1);
        last_seq[side] = pk.seq + 1;

        uint8_t resealed[MOSH_RECV_MAX];
        size_t rs = 0;
        TEST_ASSERT_EQUAL_INT(MOSH_WIRE_OK, mosh_wire_seal(c, d->to_client, &pk,
                                                           resealed, sizeof(resealed), &rs));
        TEST_ASSERT_EQUAL_size_t(d->len, rs);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(d->dg, resealed, rs);

        mosh_frag_t f;
        const uint8_t *joined;
        size_t jl;
        TEST_ASSERT_EQUAL_INT(0, mosh_frag_parse(pk.payload, pk.len, &f));
        finals += f.final;
        if (f.num > max_num) max_num = f.num;
        if (mosh_frag_asm_add(&asm_[side], &f, &joined, &jl) != MOSH_FRAG_DONE)
            continue;

        size_t rl = 0;
        TEST_ASSERT_EQUAL_INT(MOSH_ZLIB_OK, mosh_inflate(st, joined, jl, raw, RAW_CAP, &rl));
        mosh_pb_inst_t in;
        TEST_ASSERT_EQUAL_INT(MOSH_PB_OK, mosh_pb_inst_decode(raw, rl, &in));
        TEST_ASSERT_EQUAL_UINT32(MOSH_PROTOCOL_VERSION, in.protocol_version);
        TEST_ASSERT_EQUAL_size_t(rl, mosh_pb_inst_encode(&in, again, RAW_CAP));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(raw, again, rl);
        insts++;

        mosh_pb_reader_t r;
        mosh_pb_op_t op;
        int rc;
        mosh_pb_reader(&r, in.diff, in.diff_len, d->to_client);
        while ((rc = mosh_pb_next(&r, &op)) == 1) {
            if (d->to_client && op.kind == MOSH_PB_BYTES) {
                TEST_ASSERT_TRUE(screen_len + op.len <= RAW_CAP);
                memcpy(screen + screen_len, op.bytes, op.len);
                screen_len += op.len;
            }
            if (d->to_client && op.kind == MOSH_PB_ECHOACK) saw_echo = true;
            if (!d->to_client && op.kind == MOSH_PB_RESIZE) {
                TEST_ASSERT_EQUAL_INT32(80, op.width);
                TEST_ASSERT_EQUAL_INT32(24, op.height);
                saw_resize = true;
            }
            if (!d->to_client && op.kind == MOSH_PB_BYTES &&
                op.len == 1 && op.bytes[0] == 'x')
                saw_key = true;
        }
        TEST_ASSERT_EQUAL_INT(0, rc);
        if (d->to_client) server_last_new = in.new_num;
        else              client_last_ack = in.ack_num;
    }

    TEST_ASSERT_TRUE(insts >= 12);
    TEST_ASSERT_EQUAL_INT(finals, insts);
    TEST_ASSERT_TRUE(saw_resize);
    TEST_ASSERT_TRUE(saw_key);
    TEST_ASSERT_TRUE(saw_echo);
    TEST_ASSERT_TRUE(max_num >= 2);                  /* a multi-fragment one */
    TEST_ASSERT_TRUE(contains(screen, screen_len, "hello from mosh"));
    TEST_ASSERT_TRUE(contains(screen, screen_len, "\x1b[48;5;"));
    TEST_ASSERT_TRUE(contains(screen, screen_len, "[0;1;31mred[0m done"));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, server_last_new);      /* shutdown  */
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, client_last_ack);

    free(slots[0]);
    free(slots[1]);
    free(raw);
    free(again);
    free(screen);
    free(st);
    ocb_del(c);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ocb_rfc_samples);
    RUN_TEST(test_ocb_selftest);
    RUN_TEST(test_ocb_rfc_internals);
    RUN_TEST(test_ocb_rfc_iterative);
    RUN_TEST(test_ocb_long_vs_openssl);
    RUN_TEST(test_ocb_every_length_and_tamper);
    RUN_TEST(test_ocb_limits);
    RUN_TEST(test_zlib_python_stream);
    RUN_TEST(test_zlib_bad_streams);
    RUN_TEST(test_zlib_stored_bytes);
    RUN_TEST(test_zlib_stored_roundtrip);
    RUN_TEST(test_pb_instruction);
    RUN_TEST(test_pb_shutdown_number);
    RUN_TEST(test_pb_host_message);
    RUN_TEST(test_pb_user_message);
    RUN_TEST(test_pb_truncation);
    RUN_TEST(test_pb_malformed);
    RUN_TEST(test_wire_seal_open);
    RUN_TEST(test_frag_header);
    RUN_TEST(test_frag_assembly);
    RUN_TEST(test_end_to_end);
    RUN_TEST(test_key_from_text);
    RUN_TEST(test_real_session);
    return UNITY_END();
}
