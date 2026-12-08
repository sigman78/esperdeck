#include "ssh_hostkey.h"

#include <string.h>

static bool is_cert(const char *alg)
{
    return strstr(alg, "-cert-v01@openssh.com") != NULL;
}

bool ssh_hostkey_alg_fits(const char *alg, const char *key_type)
{
    if (!alg || !key_type || !key_type[0]) return false;
    if (strcmp(alg, key_type) == 0) return true;
    return strcmp(key_type, "ssh-rsa") == 0 &&
           (strcmp(alg, "rsa-sha2-512") == 0 || strcmp(alg, "rsa-sha2-256") == 0);
}

static bool append(char *out, size_t cap, size_t *len, const char *alg)
{
    const size_t a = strlen(alg), sep = *len ? 1 : 0;
    if (*len + sep + a + 1 > cap) return false;
    if (sep) out[(*len)++] = ',';
    memcpy(out + *len, alg, a + 1);
    *len += a;
    return true;
}

bool ssh_hostkey_pref(const char *const *algs, int n, const char *pinned_type,
                      char *out, size_t cap)
{
    if (!algs || !out || cap == 0) return false;
    out[0] = '\0';
    size_t len = 0;
    /* Pass 0 takes the pinned type's methods, pass 1 the rest. */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const char *a = algs[i];
            if (!a || is_cert(a)) continue;
            if (ssh_hostkey_alg_fits(a, pinned_type) != (pass == 0)) continue;
            if (!append(out, cap, &len, a)) return false;
        }
    }
    return len > 0;
}

bool ssh_hostkey_blob_type(const unsigned char *blob, size_t len,
                           char *out, size_t cap)
{
    if (!blob || !out || cap == 0 || len < 4) return false;
    const size_t n = ((size_t)blob[0] << 24) | ((size_t)blob[1] << 16) |
                     ((size_t)blob[2] << 8) | blob[3];
    if (n == 0 || n > len - 4 || n >= cap) return false;
    for (size_t i = 0; i < n; i++)
        if (blob[4 + i] < 0x21 || blob[4 + i] > 0x7e) return false;
    memcpy(out, blob + 4, n);
    out[n] = '\0';
    return true;
}
