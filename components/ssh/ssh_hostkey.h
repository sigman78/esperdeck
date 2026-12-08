/*
 * ssh_hostkey.h - internal: host-key method order and key-type naming for
 * the TOFU pin. Pure C, no libssh2 types. docs/ARCHITECTURE.md (Security)
 * tells why the list drops certificates and puts the pinned type first.
 */
#ifndef SSH_HOSTKEY_H
#define SSH_HOSTKEY_H

#include <stdbool.h>
#include <stddef.h>

/* True when host-key method @p alg signs with a key of type @p key_type
 * ("ssh-rsa" covers rsa-sha2-256/512). */
bool ssh_hostkey_alg_fits(const char *alg, const char *key_type);

/* Writes @p algs as a comma list without certificate methods. The
 * methods that fit @p pinned_type (NULL or "" = none) go first.
 * False when no method remains or @p out is too small. */
bool ssh_hostkey_pref(const char *const *algs, int n, const char *pinned_type,
                      char *out, size_t cap);

/* Copies the key type, the leading SSH string of a host-key blob.
 * False on a malformed blob or a name that does not fit. */
bool ssh_hostkey_blob_type(const unsigned char *blob, size_t len,
                           char *out, size_t cap);

#endif /* SSH_HOSTKEY_H */
