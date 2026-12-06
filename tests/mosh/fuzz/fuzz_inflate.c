/* Inflate (mosh_zlib). Byte 0 picks the output cap; the rest is the
 * stream. The input also goes through the stored-block writer and must
 * inflate back to itself. */
#include "fuzz_common.h"
#include "mosh_zlib.h"

static const size_t CAPS[] = { 0, 1, 16, 4096, 65536, 256u * 1024u };

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static void *state;
    if (!state) {
        state = malloc(mosh_inflate_state_size());
        CHECK(state);
    }
    if (size < 1 || size > FUZZ_MAX_INPUT) return 0;

    /* Exact-size buffers: ASan sees a write one past the cap. */
    const size_t cap = CAPS[data[0] % (sizeof CAPS / sizeof CAPS[0])];
    uint8_t *out = malloc(cap ? cap : 1);
    CHECK(out);
    size_t out_len = (size_t)-1;
    int r = mosh_inflate(state, data + 1, size - 1, out, cap, &out_len);
    CHECK(r == MOSH_ZLIB_OK || r == MOSH_ZLIB_ERR_DATA || r == MOSH_ZLIB_ERR_OVERFLOW);
    if (r == MOSH_ZLIB_OK) CHECK(out_len <= cap);
    free(out);

    const size_t zcap = mosh_zlib_stored_bound(size);
    uint8_t *z = malloc(zcap);
    uint8_t *back = malloc(size);
    CHECK(z && back);
    CHECK(mosh_zlib_stored(data, size, z, zcap - 1) == 0);
    const size_t zl = mosh_zlib_stored(data, size, z, zcap);
    CHECK(zl > 0 && zl <= zcap);
    r = mosh_inflate(state, z, zl, back, size, &out_len);
    CHECK(r == MOSH_ZLIB_OK && out_len == size);
    CHECK(memcmp(back, data, size) == 0);
    r = mosh_inflate(state, z, zl, back, size - 1, &out_len);
    CHECK(r == MOSH_ZLIB_ERR_OVERFLOW);
    free(z);
    free(back);
    return 0;
}
