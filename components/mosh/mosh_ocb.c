/*
 * mosh_ocb.c — OCB3 from RFC 7253 section 4, over PSA AES-ECB.
 *
 * Full blocks take one batched ECB call. XOR the offsets in, encipher
 * or decipher the whole run, then XOR the offsets out. Recomputing the
 * offsets is cheap, so nothing stores them.
 */
#include "mosh_ocb.h"
#include <string.h>

static void xor16(uint8_t *d, const uint8_t *s)
{
    for (int i = 0; i < 16; i++) d[i] ^= s[i];
}

/* RFC 7253 double(): a left shift in GF(2^128). */
static void dbl(uint8_t out[16], const uint8_t in[16])
{
    const uint8_t carry = in[0] >> 7;
    for (int i = 0; i < 15; i++)
        out[i] = (uint8_t)((in[i] << 1) | (in[i + 1] >> 7));
    out[15] = (uint8_t)((in[15] << 1) ^ (carry ? 0x87 : 0));
}

static int ntz(size_t i)
{
    int n = 0;
    while (!(i & 1)) { i >>= 1; n++; }
    return n;
}

static int ecb(mosh_ocb_t *ctx, int decrypt, const uint8_t *in, size_t len,
               uint8_t *out)
{
    size_t olen = 0;
    psa_status_t st = decrypt
        ? psa_cipher_decrypt(ctx->key, PSA_ALG_ECB_NO_PADDING, in, len,
                             out, len, &olen)
        : psa_cipher_encrypt(ctx->key, PSA_ALG_ECB_NO_PADDING, in, len,
                             out, len, &olen);
    return (st == PSA_SUCCESS && olen == len) ? MOSH_OCB_OK
                                              : MOSH_OCB_ERR_CRYPTO;
}

static int enc1(mosh_ocb_t *ctx, const uint8_t in[16], uint8_t out[16])
{
    return ecb(ctx, 0, in, 16, out);
}

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int mosh_ocb_key_from_text(const char *text, size_t len,
                           uint8_t key[MOSH_OCB_KEY_LEN])
{
    if (len != 22) return MOSH_OCB_ERR_LEN;
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        const int v = b64_value(text[i]);
        if (v < 0) {
            memset(key, 0, MOSH_OCB_KEY_LEN);
            return MOSH_OCB_ERR_LEN;
        }
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            key[o++] = (uint8_t)(acc >> bits);
        }
    }
    /* 22 x 6 = 132 bits: the 4 left over must be zero */
    if (acc & ((1u << bits) - 1)) {
        memset(key, 0, MOSH_OCB_KEY_LEN);
        return MOSH_OCB_ERR_LEN;
    }
    return MOSH_OCB_OK;
}

int mosh_ocb_init(mosh_ocb_t *ctx, const uint8_t key[MOSH_OCB_KEY_LEN])
{
    memset(ctx, 0, sizeof(*ctx));
    if (psa_crypto_init() != PSA_SUCCESS) return MOSH_OCB_ERR_CRYPTO;

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 128);
    psa_set_key_usage_flags(&attr,
                            PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_ECB_NO_PADDING);
    if (psa_import_key(&attr, key, MOSH_OCB_KEY_LEN, &ctx->key)
            != PSA_SUCCESS) {
        ctx->key = 0;
        return MOSH_OCB_ERR_CRYPTO;
    }

    static const uint8_t zero[16];
    if (enc1(ctx, zero, ctx->l_star) != MOSH_OCB_OK) {
        mosh_ocb_free(ctx);
        return MOSH_OCB_ERR_CRYPTO;
    }
    dbl(ctx->l_dollar, ctx->l_star);
    dbl(ctx->l[0], ctx->l_dollar);
    for (int i = 1; i < MOSH_OCB_L_COUNT; i++) dbl(ctx->l[i], ctx->l[i - 1]);
    return MOSH_OCB_OK;
}

void mosh_ocb_free(mosh_ocb_t *ctx)
{
    if (ctx->key) psa_destroy_key(ctx->key);
    volatile uint8_t *p = (volatile uint8_t *)ctx;
    for (size_t i = 0; i < sizeof(*ctx); i++) p[i] = 0;
}

/* RFC 7253 Appendix A, nonce BBAA9988776655443322110D: 40 bytes of
 * associated data and of plaintext, both 00 01 02 ... 27. */
static const uint8_t ST_CT[56] = {
    0xD5, 0xCA, 0x91, 0x74, 0x84, 0x10, 0xC1, 0x75, 0x1F, 0xF8, 0xA2, 0xF6,
    0x18, 0x25, 0x5B, 0x68, 0xA0, 0xA1, 0x2E, 0x09, 0x3F, 0xF4, 0x54, 0x60,
    0x6E, 0x59, 0xF9, 0xC1, 0xD0, 0xDD, 0xC5, 0x4B, 0x65, 0xE8, 0x62, 0x8E,
    0x56, 0x8B, 0xAD, 0x7A, 0xED, 0x07, 0xBA, 0x06, 0xA4, 0xA6, 0x94, 0x83,
    0xA7, 0x03, 0x54, 0x90, 0xC5, 0x76, 0x9E, 0x60,
};

int mosh_ocb_selftest(mosh_ocb_t *ctx)
{
    uint8_t key[16], text[40], out[56], back[40];
    const uint8_t nonce[12] = { 0xBB, 0xAA, 0x99, 0x88, 0x77, 0x66,
                                0x55, 0x44, 0x33, 0x22, 0x11, 0x0D };
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)i;
    for (int i = 0; i < 40; i++) text[i] = (uint8_t)i;
    int rc = mosh_ocb_init(ctx, key);
    if (rc == MOSH_OCB_OK) rc = mosh_ocb_seal(ctx, nonce, text, 40, text, 40, out);
    if (rc == MOSH_OCB_OK && memcmp(out, ST_CT, sizeof(out)) != 0) rc = MOSH_OCB_ERR_CRYPTO;
    if (rc == MOSH_OCB_OK) rc = mosh_ocb_open(ctx, nonce, text, 40, out, 56, back);
    if (rc == MOSH_OCB_OK && memcmp(back, text, 40) != 0) rc = MOSH_OCB_ERR_CRYPTO;
    mosh_ocb_free(ctx);
    return rc;
}

/* Offset_0 from the nonce, for a 128-bit tag. Nonces from one sender
 * share the top 122 bits for 64 packets in a row, so the context
 * caches Ktop. */
static int offset0(mosh_ocb_t *ctx, const uint8_t nonce[MOSH_OCB_NONCE_LEN],
                   uint8_t off[16])
{
    uint8_t nb[16] = { 0, 0, 0, 1 };
    memcpy(nb + 4, nonce, MOSH_OCB_NONCE_LEN);
    const int bottom = nb[15] & 0x3F;
    nb[15] &= 0xC0;

    if (!ctx->ktop_valid || memcmp(nb, ctx->ktop_nonce, 16) != 0) {
        if (enc1(ctx, nb, ctx->ktop) != MOSH_OCB_OK) return MOSH_OCB_ERR_CRYPTO;
        memcpy(ctx->ktop_nonce, nb, 16);
        ctx->ktop_valid = 1;
    }

    uint8_t stretch[25];
    memcpy(stretch, ctx->ktop, 16);
    for (int i = 0; i < 8; i++) stretch[16 + i] = ctx->ktop[i] ^ ctx->ktop[i + 1];
    stretch[24] = 0;

    const int by = bottom / 8, bi = bottom % 8;
    for (int i = 0; i < 16; i++)
        off[i] = (uint8_t)((stretch[by + i] << bi) |
                           (bi ? stretch[by + i + 1] >> (8 - bi) : 0));
    return MOSH_OCB_OK;
}

/* HASH(K, A) from RFC 7253 section 4.1, batched. The first half of the
 * scratch buffer holds cipher input, the second half the output. */
static int hash_ad(mosh_ocb_t *ctx, const uint8_t *ad, size_t len,
                   uint8_t sum[16])
{
    enum { HALF = MOSH_OCB_MAX_TEXT / 2 };
    uint8_t off[16] = { 0 };
    memset(sum, 0, 16);

    const size_t full = len / 16;
    if (full >= ((size_t)1 << MOSH_OCB_L_COUNT)) return MOSH_OCB_ERR_LEN;

    size_t idx = 0;
    while (idx < full) {
        size_t n = full - idx;
        if (n > HALF / 16) n = HALF / 16;
        for (size_t b = 0; b < n; b++) {
            xor16(off, ctx->l[ntz(idx + b + 1)]);
            memcpy(ctx->scratch + b * 16, ad + (idx + b) * 16, 16);
            xor16(ctx->scratch + b * 16, off);
        }
        int rc = ecb(ctx, 0, ctx->scratch, n * 16, ctx->scratch + HALF);
        if (rc) return rc;
        for (size_t b = 0; b < n; b++) xor16(sum, ctx->scratch + HALF + b * 16);
        idx += n;
    }

    const size_t rem = len % 16;
    if (rem) {
        uint8_t blk[16] = { 0 }, enc[16];
        memcpy(blk, ad + full * 16, rem);
        blk[rem] = 0x80;
        xor16(off, ctx->l_star);
        xor16(blk, off);
        int rc = enc1(ctx, blk, enc);
        if (rc) return rc;
        xor16(sum, enc);
    }
    return MOSH_OCB_OK;
}

/* The full blocks of the text: one batched cipher call. @p off enters
 * as Offset_0 and leaves as Offset_m; @p sum collects the plaintext. */
static int crypt_full(mosh_ocb_t *ctx, int decrypt, const uint8_t *in,
                      size_t nblk, uint8_t *out, uint8_t off[16],
                      uint8_t sum[16])
{
    if (!nblk) return MOSH_OCB_OK;
    uint8_t start[16];
    memcpy(start, off, 16);

    for (size_t b = 0; b < nblk; b++) {
        xor16(off, ctx->l[ntz(b + 1)]);
        memcpy(ctx->scratch + b * 16, in + b * 16, 16);
        if (!decrypt) xor16(sum, in + b * 16);
        xor16(ctx->scratch + b * 16, off);
    }
    int rc = ecb(ctx, decrypt, ctx->scratch, nblk * 16, out);
    if (rc) return rc;
    for (size_t b = 0; b < nblk; b++) {
        xor16(start, ctx->l[ntz(b + 1)]);
        xor16(out + b * 16, start);
        if (decrypt) xor16(sum, out + b * 16);
    }
    return MOSH_OCB_OK;
}

static int finish_tag(mosh_ocb_t *ctx, const uint8_t *ad, size_t ad_len,
                      uint8_t sum[16], const uint8_t off[16],
                      uint8_t tag[16])
{
    uint8_t h[16];
    xor16(sum, off);
    xor16(sum, ctx->l_dollar);
    int rc = enc1(ctx, sum, tag);
    if (!rc) rc = hash_ad(ctx, ad, ad_len, h);
    if (!rc) xor16(tag, h);
    return rc;
}

int mosh_ocb_seal(mosh_ocb_t *ctx, const uint8_t nonce[MOSH_OCB_NONCE_LEN],
                  const uint8_t *ad, size_t ad_len,
                  const uint8_t *pt, size_t len, uint8_t *out)
{
    if (len > MOSH_OCB_MAX_TEXT) return MOSH_OCB_ERR_LEN;
    uint8_t off[16], sum[16] = { 0 }, tag[16];
    int rc = offset0(ctx, nonce, off);
    if (rc) return rc;

    const size_t full = len / 16, rem = len % 16;
    rc = crypt_full(ctx, 0, pt, full, out, off, sum);
    if (rc) return rc;

    if (rem) {
        uint8_t pad[16], blk[16] = { 0 };
        memcpy(blk, pt + full * 16, rem);
        blk[rem] = 0x80;
        xor16(sum, blk);
        xor16(off, ctx->l_star);
        rc = enc1(ctx, off, pad);
        if (rc) return rc;
        for (size_t i = 0; i < rem; i++) out[full * 16 + i] = blk[i] ^ pad[i];
    }

    rc = finish_tag(ctx, ad, ad_len, sum, off, tag);
    if (rc) return rc;
    memcpy(out + len, tag, 16);
    return MOSH_OCB_OK;
}

int mosh_ocb_open(mosh_ocb_t *ctx, const uint8_t nonce[MOSH_OCB_NONCE_LEN],
                  const uint8_t *ad, size_t ad_len,
                  const uint8_t *in, size_t in_len, uint8_t *out)
{
    if (in_len < MOSH_OCB_TAG_LEN) return MOSH_OCB_ERR_AUTH;
    const size_t len = in_len - MOSH_OCB_TAG_LEN;
    if (len > MOSH_OCB_MAX_TEXT) return MOSH_OCB_ERR_LEN;

    uint8_t want[16], off[16], sum[16] = { 0 }, tag[16];
    memcpy(want, in + len, 16);
    int rc = offset0(ctx, nonce, off);
    if (rc) return rc;

    const size_t full = len / 16, rem = len % 16;
    rc = crypt_full(ctx, 1, in, full, out, off, sum);
    if (rc) { memset(out, 0, len); return rc; }

    if (rem) {
        uint8_t pad[16], blk[16] = { 0 };
        xor16(off, ctx->l_star);
        rc = enc1(ctx, off, pad);
        if (rc) { memset(out, 0, len); return rc; }
        for (size_t i = 0; i < rem; i++) {
            blk[i] = in[full * 16 + i] ^ pad[i];
            out[full * 16 + i] = blk[i];
        }
        blk[rem] = 0x80;
        xor16(sum, blk);
    }

    rc = finish_tag(ctx, ad, ad_len, sum, off, tag);
    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= (uint8_t)(tag[i] ^ want[i]);
    if (rc || diff) {
        memset(out, 0, len);
        return rc ? rc : MOSH_OCB_ERR_AUTH;
    }
    return MOSH_OCB_OK;
}
