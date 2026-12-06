/*
 * mosh_net.h — one mosh session on a UDP socket, run by its own task.
 * The task owns the SSP state and the socket; other tasks queue keys and
 * read a status copy. Design: docs/mosh.md, "Memory and tasks".
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mosh_ssp.h"
#include "mosh_predict.h"

typedef struct mosh_net mosh_net_t;

/* Runs on the mosh task with the newest screen (a tsm snapshot). The
 * snapshot is valid only during the call: copy it. */
typedef void (*mosh_net_screen_fn)(const void *snap, void *user);

typedef struct {
    uint32_t           ip;          /* server IPv4, network byte order */
    uint16_t           port;        /* server UDP port                 */
    uint8_t            key[16];
    mosh_ssp_cfg_t     ssp;
    mosh_net_screen_fn on_screen;
    tsm_bell_fn_t      on_bell;     /* mosh task, may be NULL          */
    tsm_msg_fn_t       on_msg;      /* mosh task, may be NULL          */
    void              *user;
    uint32_t           stack;       /* task stack bytes, PSRAM first   */
    unsigned           prio;
    int                core;
    mosh_predict_mode_t predict;    /* local echo                      */
} mosh_net_cfg_t;

typedef struct {
    mosh_ssp_state_t state;
    mosh_ssp_err_t   err;
    bool             socket_failed;
    uint64_t         now_ms;
    uint64_t         last_heard_ms;     /* 0: nothing heard yet */
    uint32_t         srtt_ms;
    uint32_t         hops;              /* new local ports taken */
    uint32_t         send_err;          /* sendto() failures     */
    bool             shutdown_acked;    /* the server has exited */
    mosh_ssp_stats_t stats;
} mosh_net_status_t;

/* Allocates the session and starts its task. The caller wipes its own
 * copy of the key. Returns NULL on failure. */
mosh_net_t *mosh_net_start(const mosh_net_cfg_t *cfg);

/* Why the last mosh_net_start() returned NULL, as a short phrase. */
const char *mosh_net_start_error(void);

/* Queue keystrokes for the task. Returns the bytes taken. */
size_t mosh_net_keys(mosh_net_t *n, const uint8_t *keys, size_t len);

/* Start a clean shutdown; the task ends once the server acks it. The
 * callbacks stop at once. */
void mosh_net_shutdown(mosh_net_t *n);

/* Hand the newest screen to on_screen again, as after a local reset. */
void mosh_net_republish(mosh_net_t *n);

/* Take a fresh local socket now, as after a Wi-Fi reconnect. */
void mosh_net_reopen(mosh_net_t *n);

void mosh_net_status(mosh_net_t *n, mosh_net_status_t *out);

/* True once the task has ended: the session is over. */
bool mosh_net_done(mosh_net_t *n);

/* Stop the task if it still runs, and free everything. */
void mosh_net_free(mosh_net_t *n);
