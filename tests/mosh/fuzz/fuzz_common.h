/* Shared by the mosh fuzz targets and the seed generator (README.md). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mosh_ocb.h"
#include "mosh_pb.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)
#define FUZZ_MAX_INPUT 65536u

/* The throwaway key of the recorded session (tests/mosh/real_capture.h),
 * so its datagrams open in every target. */
#define FUZZ_KEY_TEXT "ThbnZOqGj9pr9LdyhfYD7w"

static void fuzz_key(uint8_t key[16])
{
    CHECK(mosh_ocb_key_from_text(FUZZ_KEY_TEXT, 22, key) == MOSH_OCB_OK);
}

/* Input reader: past the end, it reads zeros and empty spans. */
typedef struct {
    const uint8_t *p;
    size_t n;
} in_t;

static uint8_t take8(in_t *in)
{
    if (!in->n) return 0;
    in->n--;
    return *in->p++;
}

static uint16_t take16(in_t *in)
{
    const uint16_t lo = take8(in);
    return (uint16_t)(lo | (uint16_t)take8(in) << 8);
}

static const uint8_t *take(in_t *in, size_t want, size_t *got)
{
    const uint8_t *p = in->p;
    *got = want < in->n ? want : in->n;
    in->p += *got;
    in->n -= *got;
    return p;
}

/* fuzz_ssp records: an op byte, then its fields. */
enum {
    OP_RAW = 0,      /* u16 len, bytes: a datagram as it came          */
    OP_SEALED,       /* u16 len, bytes: one sealed packet's payload    */
    OP_INST,         /* u8 old, new, ack, throwaway; u16 len, diff     */
    OP_HOST,         /* u8 flags, u8 echo; u16 len, terminal bytes     */
    OP_KEYS,         /* u8 len, bytes typed                            */
    OP_TICK,         /* u8: time passes, x 7 ms                        */
    OP_SHUTDOWN,
    OP_COUNT
};

/* A HostMessage diff: @p vt as host bytes, then an echo ack when
 * @p echo is not 0. Host bytes share the keystroke encoding. */
static size_t host_diff(uint8_t *out, size_t cap, const uint8_t *vt, size_t len,
                        uint64_t echo)
{
    size_t n = len ? mosh_pb_user_keys(out, cap, vt, len) : 0;
    if (len && !n) return 0;
    if (echo) {
        uint8_t v[12];
        size_t k = 0;
        v[k++] = 0x40;                          /* echo_ack_num, field 8 */
        do {
            v[k++] = (uint8_t)((echo & 0x7F) | (echo >> 7 ? 0x80 : 0));
            echo >>= 7;
        } while (echo && k < sizeof v);
        if (n + k + 4 > cap) return n;
        out[n++] = 0x0A;                        /* one instruction       */
        out[n++] = (uint8_t)(k + 2);
        out[n++] = 0x3A;                        /* echoack, field 7      */
        out[n++] = (uint8_t)k;
        memcpy(out + n, v, k);
        n += k;
    }
    return n;
}
