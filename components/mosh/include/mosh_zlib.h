/*
 * mosh_zlib.h — the zlib streams mosh puts around every instruction.
 * Receive: tinfl (ESP32-S3 ROM on the device, miniz on the host).
 * Send: "stored" blocks only, since keystrokes are tiny and a real
 * compressor costs ~300 KB. Notes: docs/mosh.md.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define MOSH_ZLIB_OK            0
#define MOSH_ZLIB_ERR_DATA    (-1)  /* bad stream or checksum   */
#define MOSH_ZLIB_ERR_OVERFLOW (-2) /* output over the cap      */

/* Bytes mosh_zlib_stored() needs for @p len bytes of input. */
size_t mosh_zlib_stored_bound(size_t len);

/* Wrap @p len bytes as a zlib stream of stored blocks. Returns the
 * stream length, or 0 when @p cap is too small. */
size_t mosh_zlib_stored(const uint8_t *in, size_t len, uint8_t *out,
                        size_t cap);

/* Size of the inflate state; the caller allocates it (about 11 KB). */
size_t mosh_inflate_state_size(void);

/* Inflate one whole zlib stream into @p out. A stream that would
 * write more than @p cap bytes fails with MOSH_ZLIB_ERR_OVERFLOW. */
int mosh_inflate(void *state, const uint8_t *in, size_t in_len,
                 uint8_t *out, size_t cap, size_t *out_len);
