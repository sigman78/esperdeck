/*
 * storage_cred.h — credential staging for the few hydrate/migrate call
 * sites. Opt-in on purpose: a sharp contract, kept out of storage.h.
 */

#ifndef STORAGE_CRED_H
#define STORAGE_CRED_H

#include "storage.h"

/* One internal-SRAM buffer for transient WiFi credential staging. Users
 * run strictly serially on the app task and finish before returning;
 * wipe after use (keystore_wipe). */
typedef struct {
    wifi_profile_t nets[STORAGE_WIFI_MAX];
    wifi_profile_t one;        /* single-credential staging */
} storage_cred_scratch_t;

storage_cred_scratch_t *storage_cred_scratch(void);

/* A full profile set (STORAGE_MAX_PROFILES rows) is too big for .bss or a
 * task stack. It comes from the internal heap for one job. The alloc gives
 * NULL when the heap is short. The free wipes. */
conn_profile_t *storage_profile_set_alloc(void);
void            storage_profile_set_free(conn_profile_t *set);

#endif /* STORAGE_CRED_H */
