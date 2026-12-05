/*
 * mosh_wire.c — datagram seal/open and fragment joining.
 */
#include "mosh_wire.h"
#include <string.h>

#define DIR_TO_CLIENT  (UINT64_C(1) << 63)
#define SEQ_MASK       (DIR_TO_CLIENT - 1)

static void put_be(uint8_t *p, uint64_t v, int n)
{
    for (int i = n - 1; i >= 0; i--) { p[i] = (uint8_t)v; v >>= 8; }
}

static uint64_t get_be(const uint8_t *p, int n)
{
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | p[i];
    return v;
}

static void make_nonce(uint8_t nonce[MOSH_OCB_NONCE_LEN], const uint8_t *wire)
{
    memset(nonce, 0, 4);
    memcpy(nonce + 4, wire, MOSH_NONCE_WIRE);
}

int mosh_wire_seal(mosh_ocb_t *ocb, bool to_client, const mosh_packet_t *pkt,
                   uint8_t *out, size_t cap, size_t *out_len)
{
    const size_t plen = MOSH_TS_LEN + pkt->len;
    if (plen > MOSH_OCB_MAX_TEXT || cap < MOSH_WIRE_MIN + pkt->len)
        return MOSH_WIRE_ERR;

    put_be(out, (to_client ? DIR_TO_CLIENT : 0) | (pkt->seq & SEQ_MASK),
           MOSH_NONCE_WIRE);
    uint8_t *ct = out + MOSH_NONCE_WIRE;
    put_be(ct, pkt->ts, 2);
    put_be(ct + 2, pkt->ts_reply, 2);
    memmove(ct + MOSH_TS_LEN, pkt->payload, pkt->len);

    uint8_t nonce[MOSH_OCB_NONCE_LEN];
    make_nonce(nonce, out);
    if (mosh_ocb_seal(ocb, nonce, NULL, 0, ct, plen, ct) != MOSH_OCB_OK)
        return MOSH_WIRE_ERR;
    *out_len = MOSH_WIRE_MIN + pkt->len;
    return MOSH_WIRE_OK;
}

int mosh_wire_open(mosh_ocb_t *ocb, bool to_client, const uint8_t *dg,
                   size_t len, uint8_t *plain, mosh_packet_t *pkt)
{
    if (len < MOSH_WIRE_MIN || len > MOSH_RECV_MAX) return MOSH_WIRE_ERR;
    const uint64_t n = get_be(dg, MOSH_NONCE_WIRE);
    if (((n & DIR_TO_CLIENT) != 0) != to_client) return MOSH_WIRE_ERR;

    uint8_t nonce[MOSH_OCB_NONCE_LEN];
    make_nonce(nonce, dg);
    const size_t clen = len - MOSH_NONCE_WIRE;
    const int rc = mosh_ocb_open(ocb, nonce, NULL, 0, dg + MOSH_NONCE_WIRE,
                                 clen, plain);
    if (rc == MOSH_OCB_ERR_AUTH) return MOSH_WIRE_ERR_AUTH;
    if (rc != MOSH_OCB_OK) return MOSH_WIRE_ERR;

    pkt->seq = n & SEQ_MASK;
    pkt->ts = (uint16_t)get_be(plain, 2);
    pkt->ts_reply = (uint16_t)get_be(plain + 2, 2);
    pkt->payload = plain + MOSH_TS_LEN;
    pkt->len = clen - MOSH_OCB_TAG_LEN - MOSH_TS_LEN;
    return MOSH_WIRE_OK;
}

void mosh_frag_header(uint8_t out[MOSH_FRAG_HDR], uint64_t id, uint16_t num,
                      bool final)
{
    put_be(out, id, 8);
    put_be(out + 8, (uint16_t)((final ? 0x8000u : 0) | (num & 0x7FFFu)), 2);
}

int mosh_frag_parse(const uint8_t *buf, size_t len, mosh_frag_t *f)
{
    if (len < MOSH_FRAG_HDR) return MOSH_WIRE_ERR;
    const uint16_t w = (uint16_t)get_be(buf + 8, 2);
    f->id = get_be(buf, 8);
    f->num = w & 0x7FFFu;
    f->final = (w & 0x8000u) != 0;
    f->data = buf + MOSH_FRAG_HDR;
    f->len = len - MOSH_FRAG_HDR;
    return MOSH_WIRE_OK;
}

void mosh_frag_asm_init(mosh_frag_asm_t *a, uint8_t *buf, size_t size)
{
    memset(a, 0, sizeof(*a));
    a->buf = buf;
    size_t s = size / MOSH_FRAG_SLOT;
    a->slots = (uint16_t)(s > MOSH_FRAG_MAX ? MOSH_FRAG_MAX : s);
}

static void restart(mosh_frag_asm_t *a, uint64_t id)
{
    a->id = id;
    a->active = true;
    a->done = false;
    a->total = 0;
    a->arrived = 0;
    memset(a->have, 0, sizeof(a->have));
}

int mosh_frag_asm_add(mosh_frag_asm_t *a, const mosh_frag_t *f,
                      const uint8_t **out, size_t *out_len)
{
    if (a->active && f->id < a->id) return MOSH_FRAG_PENDING;
    if (a->active && f->id == a->id && a->done) return MOSH_FRAG_PENDING;
    if (!a->active || f->id > a->id) restart(a, f->id);

    if (f->num >= a->slots || f->len > MOSH_FRAG_SLOT) {
        a->done = true;                 /* ignore the rest of it */
        return MOSH_FRAG_TOO_BIG;
    }
    if (a->have[f->num / 8] & (1u << (f->num % 8))) return MOSH_FRAG_PENDING;
    if (f->final) {
        if (a->total && a->total != f->num + 1) return MOSH_FRAG_PENDING;
        a->total = (uint16_t)(f->num + 1);
    }
    if (a->total && f->num >= a->total) return MOSH_FRAG_PENDING;

    memcpy(a->buf + (size_t)f->num * MOSH_FRAG_SLOT, f->data, f->len);
    a->len[f->num] = (uint16_t)f->len;
    a->have[f->num / 8] |= (uint8_t)(1u << (f->num % 8));
    a->arrived++;
    if (!a->total || a->arrived < a->total) return MOSH_FRAG_PENDING;
    for (uint16_t i = 0; i < a->total; i++)     /* a stray high number */
        if (!(a->have[i / 8] & (1u << (i % 8)))) return MOSH_FRAG_PENDING;

    size_t o = 0;
    for (uint16_t i = 0; i < a->total; i++) {
        memmove(a->buf + o, a->buf + (size_t)i * MOSH_FRAG_SLOT, a->len[i]);
        o += a->len[i];
    }
    a->done = true;
    *out = a->buf;
    *out_len = o;
    return MOSH_FRAG_DONE;
}
