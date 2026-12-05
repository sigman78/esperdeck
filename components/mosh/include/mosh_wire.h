/*
 * mosh_wire.h — one mosh datagram, and the fragments inside it.
 * Layouts: docs/mosh.md, "A packet on the wire" and "Fragments and
 * instructions".
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mosh_ocb.h"

#define MOSH_NONCE_WIRE   8      /* low 8 bytes of the OCB nonce       */
#define MOSH_TS_LEN       4      /* timestamp + timestamp reply        */
#define MOSH_FRAG_HDR    10      /* instruction id + fragment number   */
#define MOSH_RECV_MAX  2048      /* largest datagram mosh accepts      */
#define MOSH_SEND_MAX  1252      /* 1280-byte IPv4 MTU less IP and UDP */
#define MOSH_WIRE_MIN  (MOSH_NONCE_WIRE + MOSH_OCB_TAG_LEN + MOSH_TS_LEN)
/* Fragment body that fits one datagram we send. */
#define MOSH_FRAG_SEND (MOSH_SEND_MAX - MOSH_NONCE_WIRE - MOSH_OCB_TAG_LEN - \
                        MOSH_TS_LEN - MOSH_FRAG_HDR)
/* Largest fragment body one received datagram can carry. */
#define MOSH_FRAG_SLOT (MOSH_RECV_MAX - MOSH_NONCE_WIRE - MOSH_OCB_TAG_LEN - \
                        MOSH_TS_LEN - MOSH_FRAG_HDR)
#define MOSH_TS_NONE   0xFFFFu

#define MOSH_WIRE_OK          0
#define MOSH_WIRE_ERR       (-1)  /* malformed, wrong direction, too big */
#define MOSH_WIRE_ERR_AUTH  (-2)  /* tag mismatch                        */

typedef struct {
    uint64_t seq;               /* 63-bit per-direction counter */
    uint16_t ts, ts_reply;
    const uint8_t *payload;     /* one fragment                  */
    size_t   len;
} mosh_packet_t;

/* Seal @p pkt into @p out, sent towards the client when @p to_client.
 * @p out holds MOSH_WIRE_MIN + pkt->len bytes. */
int mosh_wire_seal(mosh_ocb_t *ocb, bool to_client, const mosh_packet_t *pkt,
                   uint8_t *out, size_t cap, size_t *out_len);

/* Open datagram @p dg. A direction bit other than @p to_client marks our
 * own packet, reflected back: the call refuses it before decryption.
 * @p plain holds @p len bytes; @p pkt points into it. */
int mosh_wire_open(mosh_ocb_t *ocb, bool to_client, const uint8_t *dg,
                   size_t len, uint8_t *plain, mosh_packet_t *pkt);

typedef struct {
    uint64_t id;
    uint16_t num;               /* 0..32767 */
    bool     final;
    const uint8_t *data;
    size_t   len;
} mosh_frag_t;

void mosh_frag_header(uint8_t out[MOSH_FRAG_HDR], uint64_t id, uint16_t num,
                      bool final);
int  mosh_frag_parse(const uint8_t *buf, size_t len, mosh_frag_t *f);

/*
 * Joins the fragments of one instruction. Each fragment number has a
 * MOSH_FRAG_SLOT slot in the caller's buffer, so fragments may arrive
 * in any order; the slots close up when the last one lands.
 *
 * A newer instruction id replaces an unfinished one, as in mosh. The
 * assembler ignores an older id, a duplicate, and a repeat of the
 * instruction it just finished.
 */
#define MOSH_FRAG_MAX 256

typedef struct {
    uint8_t *buf;
    uint16_t slots;             /* fragments the buffer can hold   */
    uint64_t id;
    bool     active, done;
    uint16_t total;             /* 0 until the final one arrives   */
    uint16_t arrived;
    uint16_t len[MOSH_FRAG_MAX];
    uint8_t  have[MOSH_FRAG_MAX / 8];
} mosh_frag_asm_t;

#define MOSH_FRAG_PENDING   0
#define MOSH_FRAG_DONE      1
#define MOSH_FRAG_TOO_BIG (-1)  /* instruction needs more slots */

void mosh_frag_asm_init(mosh_frag_asm_t *a, uint8_t *buf, size_t size);

/* Add one fragment. On MOSH_FRAG_DONE, @p out and @p out_len give the
 * joined instruction, valid until the next call. */
int mosh_frag_asm_add(mosh_frag_asm_t *a, const mosh_frag_t *f,
                      const uint8_t **out, size_t *out_len);
