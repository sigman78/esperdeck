/*
 * SSH client interface
 */

#ifndef SSH_CLIENT_H
#define SSH_CLIENT_H

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Distinct connect failures the shell can react to (beyond ESP_FAIL). */
#define SSH_ERR_BASE              0x7000
#define SSH_ERR_HOSTKEY_UNKNOWN   (SSH_ERR_BASE + 1)  /* no pinned fp, TOFU prompt needed */
#define SSH_ERR_HOSTKEY_MISMATCH  (SSH_ERR_BASE + 2)  /* pinned fp does not match!        */
#define SSH_ERR_AUTH              (SSH_ERR_BASE + 3)  /* all auth methods failed          */

/*
 * Byte sink — where the read task delivers remote output (the seam
 * that keeps the transport terminal-free; extensibility item 7).
 * data() parses one chunk on the read task with the session lock
 * held. It may call ssh_client_queue_reply(), and nothing else on
 * this API. flush() runs once after each drained batch. closed()
 * fires when the session ends, clean or not.
 */
typedef struct {
    void (*data)(const char *buf, size_t len, void *user);
    void (*flush)(void *user);
    void (*closed)(bool clean_eof, void *user);
    void *user;
} ssh_sink_t;

// SSH configuration
typedef struct {
    const char *host;
    uint16_t port;
    const char *username;
    const char *password;     // Password auth (when private_key_pem is NULL)
    /*
     * Key auth passes PEM CONTENTS, not file paths. The connect worker
     * runs on a PSRAM stack. Any flash I/O there, including littlefs
     * fopen, asserts inside spi_flash_disable_interrupts_caches_and_
     * other_cpu(). The caller — the shell task, on an internal stack —
     * reads the files instead.
     */
    const char *private_key_pem;  // NUL-terminated PEM key → public-key auth
    const char *public_key_pem;   // Optional pubkey contents; needed for ECDSA
                                  // (the mbedTLS backend derives the pubkey
                                  // from priv only for RSA and ed25519 keys)
    const char *passphrase;   // Optional: decrypts an encrypted private key
    /*
     * Pinned host-key fingerprint (lowercase hex SHA256, 64 chars) from a
     * previous session. NULL means an unknown host. The connect then stops
     * after the handshake with SSH_ERR_HOSTKEY_UNKNOWN. This lets the
     * caller show a trust-on-first-use prompt, then retry with the
     * fingerprint set.
     */
    const char *expected_fp;
    /* Key type of that pin ("ssh-ed25519"), offered to the host first so
     * it answers with the pinned key. NULL or "": the default order. */
    const char *expected_type;
    /* Remote-output consumer; required for a shell. Must outlive the
     * session. */
    const ssh_sink_t *sink;
    /* PTY geometry for the remote; 0,0 falls back to 80x24. */
    uint16_t term_cols, term_rows;
    /* NULL or "": a login shell. Else the host runs this on the PTY in
     * its place, as `ssh -t host COMMAND` does; its exit ends the
     * session. Must outlive the connect. */
    const char *command;
    /* Exec mode: run this command instead of a shell. Each output line,
     * without its line end, goes to exec_line on the worker. A true
     * return marks success. The connect returns when the command closes
     * its output, or a short grace after success, and leaves no link
     * open. ssh_client_exec_result() gives the outcome. */
    const char *exec_cmd;
    bool (*exec_line)(const char *line, size_t len, void *user);
    void *exec_user;
} ssh_config_t;

/* The outcome of the last exec-mode connect. The exit status is -1 when
 * the command did not end before the connect closed. The server's IPv4
 * address comes in network byte order. False when no command ran. */
bool ssh_client_exec_result(int *exit_status, uint32_t *peer_ip);

/* Keep the radio out of power saving for a session that ssh_client does
 * not carry (mosh). No-op unless CONFIG_SSH_WIFI_PS_NONE. */
void ssh_client_radio_hold(bool on);

/**
 * Initialize SSH client
 */
esp_err_t ssh_client_init(void);

/**
 * Connect to SSH server (TCP, handshake, host-key check, auth, PTY, shell).
 *
 * @return ESP_OK, SSH_ERR_HOSTKEY_UNKNOWN, SSH_ERR_HOSTKEY_MISMATCH,
 *         SSH_ERR_AUTH, or ESP_FAIL.
 */
esp_err_t ssh_client_connect(const ssh_config_t *config);

/**
 * Runs ssh_client_connect() on a worker task, asynchronously, so the UI
 * stays live during DNS, TCP, handshake, and auth. The caller MUST keep
 * the strings referenced by @p config alive until it takes the result
 * (the struct is shallow-copied). Returns ESP_OK once the worker launches,
 * or ESP_ERR_INVALID_STATE if a connect is already in flight.
 */
esp_err_t ssh_client_connect_start(const ssh_config_t *config);

/** True while an async connect is still running. */
bool ssh_client_connect_pending(void);

/** True once the async connect has finished (result available). */
bool ssh_client_connect_ready(void);

/** Take the async connect result (same codes as ssh_client_connect) and reset
 *  the async state. Call once, after ssh_client_connect_ready() is true. */
esp_err_t ssh_client_connect_take_result(void);

/** Best-effort abort of an in-flight async connect (unblocks a stalled
 *  handshake; the worker still finishes and reports an error). */
void ssh_client_connect_cancel(void);

/**
 * Queue terminal-response bytes (DA1, cursor reports) for the remote.
 * Call ONLY from inside the sink's data() callback — the read loop
 * flushes the shared TX buffer with non-blocking writes. Overflow drops
 * the tail.
 */
void ssh_client_queue_reply(const uint8_t *data, size_t len);

/**
 * Disconnect from SSH server
 */
esp_err_t ssh_client_disconnect(void);

/**
 * Send data to SSH server. Never blocks. The bytes go into the shared TX
 * buffer. The call tries one write, and the read task sends the rest.
 *
 * @param data Data to send
 * @param len Data length
 * @return Number of bytes accepted (short when the buffer is full), or -1
 */
int ssh_client_send(const uint8_t *data, size_t len);

/**
 * Ask the remote foreground program to repaint, after a local terminal
 * reset. Requests a pty-size change one column narrower and then the real
 * size again, so sshd raises SIGWINCH twice. Never blocks. The read task
 * completes the pair if the link is busy.
 *
 * @return 0 when the redraw is pending, -1 when not connected
 */
int ssh_client_request_redraw(void);

/**
 * Check if connected
 *
 * @return true if connected
 */
bool ssh_client_is_connected(void);

#ifdef BUILD_SIMULATOR
/* Simulator test hook: the client reads as connected, or as dropped,
 * with no transport. A send is kept for ssh_client_debug_sent(). */
void ssh_client_debug_fake(bool up);
/* The bytes the shell sent to the fake session since the last call,
 * NUL-terminated and cut to @p cap. Clears them. Returns the byte count. */
size_t ssh_client_debug_sent(char *out, size_t cap);
#endif

/**
 * True when the last session ended because the remote closed the channel
 * cleanly (orderly EOF — e.g. `exit` at the remote shell), as opposed to a
 * transport error. Valid once ssh_client_is_connected() has gone false;
 * reset on the next connect attempt.
 */
bool ssh_client_session_eof(void);

/* The exit status the remote sent before that clean end, read when the
 * link is torn down; -1 when it sent none or the end was not clean. */
int ssh_client_exit_status(void);

/**
 * SHA256 host-key fingerprint (64 hex chars) observed during the most
 * recent connect attempt — valid after ESP_OK, SSH_ERR_HOSTKEY_UNKNOWN
 * and SSH_ERR_HOSTKEY_MISMATCH. Empty string otherwise.
 */
const char *ssh_client_get_fingerprint(void);

/** Key type of that host key ("ssh-ed25519"); "" when unknown. */
const char *ssh_client_get_hostkey_type(void);

/**
 * Human-readable description of the most recent connect failure.
 */
const char *ssh_client_last_error(void);

#endif // SSH_CLIENT_H
