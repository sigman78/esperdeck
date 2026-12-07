/*
 * ssh_session.h — the session controller (extensibility item 7).
 *
 * The policy half of the ssh component. It arms and retries connect
 * attempts, resolves key material, and stops on hostkey decisions.
 * It also wires the transport's byte sink to the terminal. The screen
 * stays thin. It renders controller state and routes events to navigation.
 * The screen drives the controller with one ssh_session_poll() per
 * tick.
 */

#pragma once

#include "esp_err.h"
#include "storage.h"     /* conn_profile_t */
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SSH_SESSION_IDLE = 0,
    SSH_SESSION_ARMED,          /* waiting out not_before        */
    SSH_SESSION_CONNECTING,     /* async worker in flight        */
    SSH_SESSION_CANCELLING,     /* cancel sent, worker finishing */
    SSH_SESSION_UP,             /* live shell                    */
} ssh_session_state_t;

/* One-shot outcomes. ssh_session_poll() returns each exactly once;
 * the screen turns them into toasts and navigation. */
typedef enum {
    SSH_SESSION_EV_NONE = 0,
    SSH_SESSION_EV_CONNECTED,
    SSH_SESSION_EV_NEED_UNLOCK,      /* key profile, store locked   */
    SSH_SESSION_EV_KEY_UNREADABLE,
    SSH_SESSION_EV_HOSTKEY_UNKNOWN,  /* TOFU prompt; fp available   */
    SSH_SESSION_EV_HOSTKEY_MISMATCH,
    SSH_SESSION_EV_AUTH_FAILED,
    SSH_SESSION_EV_BUSY,             /* a connect already in flight */
    SSH_SESSION_EV_RETRYING,         /* connect failed; re-armed    */
    SSH_SESSION_EV_DROP_RETRYING,    /* session dropped; re-armed   */
    SSH_SESSION_EV_DROPPED,          /* ended; clean via _eof()     */
    SSH_SESSION_EV_FAILED,           /* terminal failure, no retry  */
    SSH_SESSION_EV_CANCELLED,
} ssh_session_event_t;

typedef struct {
    uint32_t retry_delay_ms;         /* auto-reconnect backoff      */
    bool     auto_reconnect;
    int      term_cols, term_rows;   /* PTY geometry for the remote */
} ssh_session_policy_t;

/* Snapshot @p profile and arm a connect for not_before. The pinned
 * host fingerprint loads from storage here. */
void ssh_session_begin(const conn_profile_t *profile,
                       const ssh_session_policy_t *policy,
                       uint64_t not_before, uint64_t now);

/* Re-arm the existing snapshot (unlock-screen resume). */
void ssh_session_rearm(uint64_t now);

/* Re-arm with @p fp (key @p type) pre-pinned — the hostkey prompt's
 * trust path. */
void ssh_session_rearm_pinned(const char *fp, const char *type, uint64_t now);

/* Abort. An armed attempt cancels at once. An in-flight worker gets a
 * best-effort unblock and reports through EV_CANCELLED. */
void ssh_session_cancel(uint64_t now);

/* Advance the state machine; call once per screen tick. */
ssh_session_event_t ssh_session_poll(uint64_t now);

/* The live session, whatever carries it: the app calls these, never a
 * transport directly. */

/* Send key bytes. Returns the bytes taken, or -1 with no live session. */
int  ssh_session_send(const uint8_t *data, size_t len);
bool ssh_session_is_connected(void);
/* Ask the remote to repaint after a local terminal reset. 0 when asked,
 * -1 with no live session. */
int  ssh_session_request_redraw(void);
/* End the live session at the user's request. */
void ssh_session_end(uint64_t now);
/* Housekeeping on every app tick, on any screen: frees an ended mosh
 * session once its shutdown is over. */
void ssh_session_service(uint64_t now);
/* True once after the user ends a mosh session and its server never
 * acks the shutdown. That server still runs on @p host. It quits after
 * @p orphan_s seconds without the deck; 0 means never. */
bool ssh_session_left_behind(const char **host, uint32_t *orphan_s);
/* The deck joined a network again: a mosh session takes a new socket. */
void ssh_session_net_changed(void);
/* How long a live mosh session has heard nothing, in ms; 0 while the
 * server answers, and always 0 over SSH. */
uint32_t ssh_session_silent_ms(void);
/* Key bytes the live mosh session refused over its cap; 0 over SSH. */
uint32_t ssh_session_keys_dropped(void);
/* True when the last session ended because the remote side closed it
 * (the remote shell exited), not on an error. */
bool ssh_session_eof(void);
/* The exit status of the profile's command after such an end over SSH;
 * -1 when the session ran a login shell, ran over mosh, or got none. */
int ssh_session_command_exit(void);
/* Why the last try or session failed; "" when it did not. */
const char *ssh_session_last_error(void);
/* The host-key fingerprint the last connect saw (64 hex characters). */
const char *ssh_session_fingerprint(void);
/* Its key type ("ssh-ed25519"); "" when unknown. */
const char *ssh_session_hostkey_type(void);

ssh_session_state_t   ssh_session_state(void);
const conn_profile_t *ssh_session_profile(void);   /* the snapshot     */
uint64_t ssh_session_retry_at(void);               /* countdown target */
uint64_t ssh_session_attempt_started(void);        /* elapsed display  */
int      ssh_session_attempt(void);                /* 0 = user-started */

#ifdef BUILD_SIMULATOR
/* Simulator test hook: a live session to @p profile with no transport.
 * The terminal starts fresh, as on a real connect. */
void ssh_session_debug_fake_up(const conn_profile_t *profile,
                               const ssh_session_policy_t *policy);
/* Simulator test hook: the fake session drops. */
void ssh_session_debug_fake_down(void);
#endif

/* Wipe the snapshot's secret (the app_creds_wipe companion). */
void ssh_session_creds_wipe(void);
