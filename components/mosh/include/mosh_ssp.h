/*
 * mosh_ssp.h — the client side of mosh's State Synchronization Protocol.
 * No sockets and no clock. The caller passes every datagram in and gives
 * the time in milliseconds. The send callback hands out each datagram.
 * Rules and their sources: docs/mosh.md, "SSP" and "Screens".
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tsm.h"

typedef struct mosh_ssp mosh_ssp_t;

typedef struct {
    int    cols, rows;          /* the deck's grid; the server must match */
    int    ring;                /* screen snapshots kept, at least 1      */
    size_t frag_slots;          /* fragments one instruction may span     */
    size_t inflate_cap;         /* largest instruction after inflate      */
    size_t key_cap;             /* unacked keystroke bytes                */
} mosh_ssp_cfg_t;

#define MOSH_SSP_DEFAULT_RING        4
#define MOSH_SSP_DEFAULT_FRAG_SLOTS  128
#define MOSH_SSP_DEFAULT_INFLATE_CAP (256u * 1024u)
#define MOSH_SSP_DEFAULT_KEY_CAP     4096u

typedef enum {
    MOSH_SSP_RUNNING = 0,
    MOSH_SSP_CLOSING,           /* our shutdown sent, waiting for its ack */
    MOSH_SSP_CLOSED,            /* our shutdown acked or given up         */
    MOSH_SSP_REMOTE_CLOSED,     /* the server shut down and we acked it   */
    MOSH_SSP_FAILED,            /* see mosh_ssp_error()                   */
} mosh_ssp_state_t;

typedef enum {
    MOSH_SSP_ERR_NONE = 0,
    MOSH_SSP_ERR_NOMEM,
    MOSH_SSP_ERR_CRYPTO,
    MOSH_SSP_ERR_VERSION,       /* protocol_version other than 2          */
    MOSH_SSP_ERR_TOO_BIG,       /* over frag_slots or inflate_cap         */
    MOSH_SSP_ERR_PROTOCOL,      /* bad zlib or protobuf                   */
    MOSH_SSP_ERR_RESIZE,        /* the server's size is not the deck's    */
} mosh_ssp_err_t;

typedef struct {
    uint32_t dg_in, dg_out;
    uint32_t auth_fail;         /* bad tag or wrong direction             */
    uint32_t late_packets;      /* sequence below the newest seen         */
    uint32_t states_in;         /* states applied                         */
    uint32_t dup_states;        /* new_num already held                   */
    uint32_t late_states;       /* new_num below the newest               */
    uint32_t missing_base;      /* old_num no longer held                 */
    uint32_t evicted;           /* ring slots reused before throwaway     */
    uint32_t evicted_acked;     /* of those, states we had acked          */
    uint32_t retransmits;       /* our states sent again                  */
    uint32_t keys_dropped;      /* bytes refused over key_cap             */
} mosh_ssp_stats_t;

/* Called for each sealed datagram, inside mosh_ssp_tick(). */
typedef void (*mosh_ssp_send_fn)(const uint8_t *dg, size_t len, void *user);

/* Allocates everything up front, PSRAM first. Returns NULL on failure. */
mosh_ssp_t *mosh_ssp_new(const mosh_ssp_cfg_t *cfg, const uint8_t key[16],
                         uint64_t now);
void        mosh_ssp_free(mosh_ssp_t *s);

void mosh_ssp_set_sender(mosh_ssp_t *s, mosh_ssp_send_fn fn, void *user);

/* Title, bell and other host messages, parsed by the private work tsm.
 * A diff from an older base can repeat a bell. */
void mosh_ssp_set_host_cbs(mosh_ssp_t *s, tsm_bell_fn_t bell,
                           tsm_msg_fn_t msg, void *user);

/* One datagram from the server. Bad datagrams are counted and ignored;
 * only an error that ends the session changes the state. */
void mosh_ssp_recv(mosh_ssp_t *s, const uint8_t *dg, size_t len, uint64_t now);

/* Queue keystrokes. Returns the bytes taken; the rest went over key_cap. */
size_t mosh_ssp_keys(mosh_ssp_t *s, const uint8_t *keys, size_t len);

/* Send whatever is due. */
void mosh_ssp_tick(mosh_ssp_t *s, uint64_t now);

/* Milliseconds until mosh_ssp_tick() has work, UINT32_MAX for none. */
uint32_t mosh_ssp_wait(mosh_ssp_t *s, uint64_t now);

/* Begin our shutdown. From here on, mosh_ssp_keys() takes no keys. */
void mosh_ssp_shutdown(mosh_ssp_t *s, uint64_t now);

mosh_ssp_state_t mosh_ssp_state(const mosh_ssp_t *s);
mosh_ssp_err_t   mosh_ssp_error(const mosh_ssp_t *s);
const mosh_ssp_stats_t *mosh_ssp_stats(const mosh_ssp_t *s);

/* The newest screen as a tsm snapshot (tsm_load()), and a counter that
 * moves each time it changes. */
const void *mosh_ssp_screen(const mosh_ssp_t *s);
uint32_t    mosh_ssp_screen_gen(const mosh_ssp_t *s);
uint64_t    mosh_ssp_screen_num(const mosh_ssp_t *s);

/* The time an in-order state last arrived. The time of the last round
 * trip: when the client sent the newest state that the server acked. */
uint64_t mosh_ssp_last_heard(const mosh_ssp_t *s);
uint64_t mosh_ssp_last_round_trip(const mosh_ssp_t *s);

/* The server acked our shutdown, so it has exited. */
bool mosh_ssp_shutdown_acked(const mosh_ssp_t *s);

/* For local echo. The newest of our states that the server applied at
 * least 50 ms before the newest screen (its echo ack). The number of the
 * last state we sent: keys queued now go in the next one. The pause
 * between our sends, in ms: half the round trip, 20 to 250. */
uint64_t mosh_ssp_echo_ack(const mosh_ssp_t *s);
uint64_t mosh_ssp_sent_num(const mosh_ssp_t *s);
uint32_t mosh_ssp_send_interval(const mosh_ssp_t *s);

/* Smoothed round-trip time and retransmit timeout, in ms. */
uint32_t mosh_ssp_srtt(const mosh_ssp_t *s);
uint32_t mosh_ssp_rto(const mosh_ssp_t *s);
