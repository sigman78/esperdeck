/*
 * mosh_ocb.h — AES-128-OCB3 (RFC 7253) with a 128-bit tag, on PSA
 * AES-ECB. Mbed TLS has no OCB mode; mosh needs it for every packet.
 * Design notes: docs/mosh.md, "New: the mosh component".
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "psa/crypto.h"

#define MOSH_OCB_KEY_LEN    16
#define MOSH_OCB_NONCE_LEN  12
#define MOSH_OCB_TAG_LEN    16
/* Largest plaintext one call takes. mosh receives at most 2048 bytes. */
#define MOSH_OCB_MAX_TEXT   2048

#define MOSH_OCB_OK          0
#define MOSH_OCB_ERR_CRYPTO (-1)   /* PSA refused a call            */
#define MOSH_OCB_ERR_AUTH   (-2)   /* tag mismatch; output wiped    */
#define MOSH_OCB_ERR_LEN    (-3)   /* text over MOSH_OCB_MAX_TEXT   */

/* L_i covers 2^16 blocks of associated data; text stays far below. */
#define MOSH_OCB_L_COUNT    16

typedef struct {
    psa_key_id_t key;
    uint8_t l_star[16];
    uint8_t l_dollar[16];
    uint8_t l[MOSH_OCB_L_COUNT][16];
    uint8_t ktop_nonce[16];     /* nonce block of the cached Ktop  */
    uint8_t ktop[16];
    int     ktop_valid;
    uint8_t scratch[MOSH_OCB_MAX_TEXT];
} mosh_ocb_t;

/* The key from a "MOSH CONNECT <port> <key>" line: exactly 22 base64
 * characters for 16 bytes. Like mosh, the call refuses text that does
 * not re-encode to itself (spare bits set in the last character).
 * Returns MOSH_OCB_OK or MOSH_OCB_ERR_LEN. */
int mosh_ocb_key_from_text(const char *text, size_t len,
                           uint8_t key[MOSH_OCB_KEY_LEN]);

/* Import @p key as a volatile PSA key and derive the L table. The
 * caller wipes its own copy of the key. */
int mosh_ocb_init(mosh_ocb_t *ctx, const uint8_t key[MOSH_OCB_KEY_LEN]);

/* Destroy the PSA key and wipe the context. Safe on a failed init. */
void mosh_ocb_free(mosh_ocb_t *ctx);

/* Encrypt @p len bytes of @p pt into @p out, followed by the tag:
 * @p out holds len + MOSH_OCB_TAG_LEN bytes. @p out may equal @p pt. */
int mosh_ocb_seal(mosh_ocb_t *ctx, const uint8_t nonce[MOSH_OCB_NONCE_LEN],
                  const uint8_t *ad, size_t ad_len,
                  const uint8_t *pt, size_t len, uint8_t *out);

/* Check and decrypt @p in_len bytes (ciphertext, then the tag) into
 * @p out, which holds in_len - MOSH_OCB_TAG_LEN bytes. On a bad tag
 * the call zeroes @p out. @p out may equal @p in. */
int mosh_ocb_open(mosh_ocb_t *ctx, const uint8_t nonce[MOSH_OCB_NONCE_LEN],
                  const uint8_t *ad, size_t ad_len,
                  const uint8_t *in, size_t in_len, uint8_t *out);

/* Seal and open one RFC 7253 sample (several blocks per ECB call) in
 * @p ctx, then free it. Checks the AES engine before a session.
 * Returns MOSH_OCB_OK on a match. */
int mosh_ocb_selftest(mosh_ocb_t *ctx);
