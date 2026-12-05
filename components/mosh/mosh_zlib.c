/*
 * mosh_zlib.c — zlib framing (RFC 1950) around stored deflate blocks
 * (RFC 1951 section 3.2.4), and a one-shot tinfl inflate.
 */
#include "mosh_zlib.h"
#include "miniz.h"
#include <string.h>

#define STORED_MAX 65535u

size_t mosh_zlib_stored_bound(size_t len)
{
    const size_t blocks = len ? (len + STORED_MAX - 1) / STORED_MAX : 1;
    return 2 + blocks * 5 + len + 4;
}

static uint32_t adler_sum(const uint8_t *p, size_t len)
{
    uint32_t a = 1, b = 0;
    while (len) {
        size_t n = len < 5552 ? len : 5552;   /* no uint32 overflow */
        len -= n;
        while (n--) { a += *p++; b += a; }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

size_t mosh_zlib_stored(const uint8_t *in, size_t len, uint8_t *out,
                        size_t cap)
{
    if (cap < mosh_zlib_stored_bound(len)) return 0;
    size_t o = 0;
    out[o++] = 0x78;    /* deflate, 32 KB window          */
    out[o++] = 0x01;    /* no dictionary, check bits only */

    size_t done = 0;
    do {
        const size_t n = len - done > STORED_MAX ? STORED_MAX : len - done;
        const int last = done + n == len;
        out[o++] = (uint8_t)last;          /* BFINAL, BTYPE 00 */
        out[o++] = (uint8_t)(n & 0xFF);
        out[o++] = (uint8_t)(n >> 8);
        out[o++] = (uint8_t)(~n & 0xFF);
        out[o++] = (uint8_t)((~n >> 8) & 0xFF);
        if (n) memcpy(out + o, in + done, n);
        o += n;
        done += n;
    } while (done < len);

    const uint32_t ad = adler_sum(in, len);
    out[o++] = (uint8_t)(ad >> 24);
    out[o++] = (uint8_t)(ad >> 16);
    out[o++] = (uint8_t)(ad >> 8);
    out[o++] = (uint8_t)ad;
    return o;
}

size_t mosh_inflate_state_size(void)
{
    return sizeof(tinfl_decompressor);
}

int mosh_inflate(void *state, const uint8_t *in, size_t in_len,
                 uint8_t *out, size_t cap, size_t *out_len)
{
    tinfl_decompressor *r = (tinfl_decompressor *)state;
    tinfl_init(r);
    size_t in_n = in_len, out_n = cap;
    const tinfl_status st = tinfl_decompress(
        r, in, &in_n, out, out, &out_n,
        TINFL_FLAG_PARSE_ZLIB_HEADER |
        TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    *out_len = 0;
    if (st == TINFL_STATUS_HAS_MORE_OUTPUT) return MOSH_ZLIB_ERR_OVERFLOW;
    if (st != TINFL_STATUS_DONE || in_n != in_len) return MOSH_ZLIB_ERR_DATA;
    *out_len = out_n;
    return MOSH_ZLIB_OK;
}
