/*
 * ssh_session.c — the session controller (extensibility item 7).
 *
 * Policy over the terminal-free transport. It owns arm/retry
 * scheduling, key and secret resolution, hostkey stops, and the vterm
 * wiring (sink + reply queue). One poll per screen tick drives
 * everything. UI — toasts, navigation, prompts — stays in the screen.
 */

#include "ssh_session.h"
#include "ssh_client.h"
#include "vterm.h"
#include "keystore.h"
#include "storage_kv.h"
#include "mosh_net.h"
#include "mosh_ocb.h"
#include "mosh_start.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "ssh_session";

static struct {
    conn_profile_t       active;    /* connect/session snapshot        */
    ssh_session_policy_t pol;
    storage_host_pin_t pin;         /* expected key, fp "" = none      */
    uint64_t connect_at;            /* not before                      */
    uint64_t attempt_started;
    int      attempt;               /* counts auto-retries             */
    uint8_t  state;                 /* ssh_session_state_t             */
    uint8_t  pending;               /* ssh_session_event_t, one slot   */
} s_ss;

/* The shell task reads key PEMs, not the connect worker. The worker's
 * stack lives in PSRAM and must not touch littlefs, since flash I/O
 * asserts there. The PEMs must outlive the async connect: the worker
 * reads the cfg strings during the handshake. The PRIVATE key buffer
 * lives in INTERNAL SRAM, never PSRAM, since the external bus is
 * probeable (docs/storage_auth.md RAM hygiene). This controller wipes
 * it the moment the handshake finishes. The .pub buffer stays public. */
enum { KEY_PEM_MAX = 8192, PUB_PEM_MAX = 2048 };
static char *s_key_pem = NULL;
static char *s_pub_pem = NULL;

/* Connect-time credential (password or key passphrase). The profile
 * snapshot may predate the unlock (lazy gate) and so miss its diverted
 * secret — resolve from the bundle here, .bss (internal SRAM), wiped
 * with the key PEM once the handshake is over. */
static char s_secret[sizeof(((conn_profile_t *)0)->password)];

static const char *resolve_secret(const conn_profile_t *p)
{
    /* A real value in the snapshot wins; the @bundle marker (a snapshot
     * taken while locked) must NEVER reach libssh2 as a literal. */
    if (p->password[0] && strcmp(p->password, STORAGE_PW_BUNDLED) != 0)
        return p->password;
    if (keystore_state() == KEYSTORE_UNLOCKED) {
        char skey[48];
        snprintf(skey, sizeof(skey), "profile:%s", p->name);
        if (keystore_secret_get(skey, s_secret, sizeof(s_secret)) == ESP_OK)
            return s_secret;
    }
    return "";
}

static void wipe_key_pem(void)
{
    if (s_key_pem) keystore_wipe(s_key_pem, KEY_PEM_MAX);
    keystore_wipe(s_secret, sizeof(s_secret));
}

/* ---- the terminal wiring (the one vterm consumer in this component) */

static void sink_data(const char *buf, size_t len, void *user)
{
    (void)user;
    vterm_feed(buf, len);               /* parse only; present on flush */
}

static void sink_flush(void *user)
{
    (void)user;
    vterm_flush();

    /* vterm parse-split bench, 30 s cadence (rode the read task before
     * the split). Flush only runs amid traffic, which is when the
     * numbers mean anything. */
    static TickType_t s_last;
    TickType_t now = xTaskGetTickCount();
    if ((now - s_last) >= pdMS_TO_TICKS(30000)) {
        s_last = now;
        vterm_bench_report();
        vterm_bench_reset();
    }
}

static void sink_closed(bool clean_eof, void *user)
{
    (void)clean_eof; (void)user;        /* the screen polls state */
}

static const ssh_sink_t s_sink = {
    .data = sink_data, .flush = sink_flush, .closed = sink_closed,
};

static void response_cb(const char *data, size_t len, void *user)
{
    (void)user;
    ssh_client_queue_reply((const uint8_t *)data, len);
}

static void set_pending(ssh_session_event_t ev)
{
    s_ss.pending = (uint8_t)ev;
}

/* ---- mosh (docs/mosh.md): SSH starts mosh-server, then UDP carries
 * the session. The options sit in the profile's own profiles.ini
 * section, so only the active profile's copy is ever in RAM. */

#define MOSH_FIRST_STATE_MS  5000    /* no state by then: a firewall      */
#define MOSH_SILENT_MS       4000    /* a missed 3 s heartbeat and margin */
#define MOSH_TASK_STACK     16384

typedef struct {
    char     command[96];
    char     locale[40];
    uint16_t port_lo, port_hi;
    uint32_t orphan_s;
    bool     truecolor;
} mosh_opts_t;

#define MOSH_STR(k, m) { k, offsetof(mosh_opts_t, m), STORAGE_KV_STR, \
                         sizeof(((mosh_opts_t *)0)->m), 0, 0 }
static const storage_kv_field_t MOSH_FIELDS[] = {
    MOSH_STR("mosh_command", command),
    MOSH_STR("mosh_locale", locale),
    { "mosh_port_lo",   offsetof(mosh_opts_t, port_lo),   STORAGE_KV_U16,  0, 0, 0 },
    { "mosh_port_hi",   offsetof(mosh_opts_t, port_hi),   STORAGE_KV_U16,  0, 0, 0 },
    { "mosh_orphan_s",  offsetof(mosh_opts_t, orphan_s),  STORAGE_KV_U32,  0, 0, 0 },
    { "mosh_truecolor", offsetof(mosh_opts_t, truecolor), STORAGE_KV_BOOL, 0, 0, 0 },
    { NULL },
};

static struct {
    mosh_start_t *scan;        /* start-up output, while the exec runs  */
    mosh_net_t   *net;         /* the live or starting session          */
    mosh_net_t   *drain;       /* a session told to shut down           */
    uint64_t      first_by;    /* the first state is due by then        */
    bool          waiting;     /* CONNECTING: UDP up, no state yet      */
    bool          last;        /* the last session ran over mosh        */
    bool          exec_done;   /* the SSH stage is over: errors are ours */
    bool          ended_clean; /* the server ended it                   */
    bool          left;        /* a shutdown went unacked: not told yet */
    uint16_t      port;
    uint32_t      orphan_s;    /* the server's own timeout, 0 = none    */
    uint8_t       predict;     /* mosh_predict_mode_t                   */
    char          host[sizeof(((conn_profile_t *)0)->name)];
} s_mosh;

static char s_err[128];        /* a mosh failure; "" defers to ssh_client */
/* The profile's command and the mosh start-up line: both outlive launch.
 * PSRAM, allocated at the first connect. */
#define MOSH_CMD_CAP (sizeof(((mosh_opts_t *)0)->command) +                 \
                      sizeof(((mosh_opts_t *)0)->locale) +                  \
                      MOSH_START_CMD_FIXED +                                \
                      MOSH_START_RUN_BYTES(STORAGE_COMMAND_MAX - 1))
static char *s_run;            /* STORAGE_COMMAND_MAX */
static char *s_cmd;            /* MOSH_CMD_CAP        */

static bool is_mosh(void)
{
    return s_ss.active.transport == STORAGE_TRANSPORT_MOSH;
}

/* Free heap at a mosh step, for the serial log. */
static void heap_log(const char *when)
{
    ESP_LOGI(TAG, "mosh %s: heap int %u (min %u) psram %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* Free a session told to end once its task is over; @p force stops it. */
static void reap_drain(bool force)
{
    if (s_mosh.drain && (force || mosh_net_done(s_mosh.drain))) {
        mosh_net_status_t st;
        mosh_net_status(s_mosh.drain, &st);
        s_mosh.left = !st.shutdown_acked && st.state != MOSH_SSP_REMOTE_CLOSED;
        mosh_net_free(s_mosh.drain);
        s_mosh.drain = NULL;
        heap_log("ended");
    }
}

/* Runs on the connect worker: one line of the start-up output. */
static bool scan_line(const char *line, size_t len, void *user)
{
    (void)user;
    return mosh_start_line(s_mosh.scan, line, len);
}

static void mosh_screen(const void *snap, void *user)
{
    (void)user;
    vterm_load(snap);
}

static void mosh_bell(void *user)
{
    (void)user;
    vterm_host_bell();
}

static void mosh_msg(const tsm_msg_t *msg, void *user)
{
    (void)user;
    vterm_host_msg(msg);
}

static ssh_session_event_t mosh_fail(const char *why)
{
    snprintf(s_err, sizeof(s_err), "%s", why);
    if (s_mosh.scan) mosh_start_wipe(s_mosh.scan);
    s_ss.state = SSH_SESSION_IDLE;
    return SSH_SESSION_EV_FAILED;     /* never retried: retrying cannot help */
}

static const char *mosh_err_text(const mosh_net_status_t *st)
{
    if (st->socket_failed) return "mosh: no UDP socket";
    switch (st->err) {
    case MOSH_SSP_ERR_NOMEM:   return "mosh: out of memory";
    case MOSH_SSP_ERR_CRYPTO:  return "mosh: crypto failure";
    case MOSH_SSP_ERR_VERSION: return "mosh: unknown protocol version";
    case MOSH_SSP_ERR_TOO_BIG: return "mosh: update too big";
    case MOSH_SSP_ERR_RESIZE:  return "mosh: the server changed the size";
    default:                   return "mosh: protocol error";
    }
}

/* The exec finished: read its output, then start the UDP session. */
static ssh_session_event_t mosh_after_exec(uint64_t now)
{
    mosh_start_t *sc = s_mosh.scan;
    int status = -1;
    uint32_t ip = 0;
    s_mosh.exec_done = true;
    ssh_client_exec_result(&status, &ip);
    heap_log("after SSH");

    if (!sc->connect) {
        char why[sizeof(s_err)];
        if (sc->malformed)
            snprintf(why, sizeof(why), "The server sent a bad MOSH CONNECT line");
        else if (sc->locale)
            snprintf(why, sizeof(why), "mosh-server needs a UTF-8 locale on the host");
        else if (status == 127 || sc->not_found)
            snprintf(why, sizeof(why), "mosh-server was not found on the host");
        else if (sc->ntail)
            snprintf(why, sizeof(why), "mosh-server did not start: %.90s",
                     sc->tail[sc->ntail - 1]);
        else
            snprintf(why, sizeof(why), "mosh-server did not start (exit %d)", status);
        return mosh_fail(why);
    }

    mosh_net_cfg_t nc = {
        .ip = ip, .port = sc->port,
        .ssp = { .cols = s_ss.pol.term_cols, .rows = s_ss.pol.term_rows,
                 .ring = MOSH_SSP_DEFAULT_RING,
                 .frag_slots = MOSH_SSP_DEFAULT_FRAG_SLOTS,
                 .inflate_cap = MOSH_SSP_DEFAULT_INFLATE_CAP,
                 .key_cap = MOSH_SSP_DEFAULT_KEY_CAP },
        .on_screen = mosh_screen, .on_bell = mosh_bell, .on_msg = mosh_msg,
        .stack = MOSH_TASK_STACK, .prio = 6, .core = 0,
        .predict = (mosh_predict_mode_t)s_mosh.predict,
    };
    const bool key_ok = mosh_ocb_key_from_text(sc->key, strlen(sc->key), nc.key)
                        == MOSH_OCB_OK;
    mosh_start_wipe(sc);
    if (!key_ok) return mosh_fail("The server sent a bad MOSH CONNECT line");
    s_mosh.net = mosh_net_start(&nc);
    keystore_wipe(nc.key, sizeof(nc.key));
    if (!s_mosh.net) {
        char why[sizeof(s_err)];
        snprintf(why, sizeof(why), "mosh: %s", mosh_net_start_error());
        return mosh_fail(why);
    }

    s_mosh.port     = nc.port;
    s_mosh.waiting  = true;
    s_mosh.first_by = now + MOSH_FIRST_STATE_MS;
    return SSH_SESSION_EV_NONE;       /* still CONNECTING */
}

/* CONNECTING after the exec: wait for the first state over UDP. */
static ssh_session_event_t mosh_wait_first(uint64_t now)
{
    mosh_net_status_t st;
    mosh_net_status(s_mosh.net, &st);
    if (st.stats.states_in > 0) {
        s_mosh.waiting = false;
        s_ss.state = SSH_SESSION_UP;
        ssh_client_radio_hold(true);
        heap_log("up");
        return SSH_SESSION_EV_CONNECTED;
    }
    const bool done = mosh_net_done(s_mosh.net);
    if (!done && now < s_mosh.first_by)
        return SSH_SESSION_EV_NONE;
    if (done) mosh_net_status(s_mosh.net, &st);    /* the task's last word */
    /* Nothing in: a firewall. Datagrams in but all failing: the keys or AES.
     * A failed task says why itself. */
    ESP_LOGW(TAG, "mosh: no first state: dg in %u auth_fail %u out %u send_err %u",
             (unsigned)st.stats.dg_in, (unsigned)st.stats.auth_fail,
             (unsigned)st.stats.dg_out, (unsigned)st.send_err);
    mosh_net_free(s_mosh.net);
    s_mosh.net = NULL;
    s_mosh.waiting = false;
    char why[sizeof(s_err)];
    if (st.state == MOSH_SSP_FAILED || st.socket_failed)
        snprintf(why, sizeof(why), "%s", mosh_err_text(&st));
    else
        snprintf(why, sizeof(why), "No reply over UDP port %u. A firewall may "
                 "block it; plain SSH still works.", (unsigned)s_mosh.port);
    return mosh_fail(why);
}

/* UP: the session ends when the server ends it or on an error. A silent
 * server is not an end: mosh keeps trying. */
static ssh_session_event_t mosh_poll_up(void)
{
    if (!mosh_net_done(s_mosh.net)) return SSH_SESSION_EV_NONE;
    mosh_net_status_t st;
    mosh_net_status(s_mosh.net, &st);
    s_mosh.ended_clean = st.state == MOSH_SSP_REMOTE_CLOSED;
    if (!s_mosh.ended_clean) snprintf(s_err, sizeof(s_err), "%s", mosh_err_text(&st));
    mosh_net_free(s_mosh.net);
    s_mosh.net = NULL;
    heap_log("ended");
    ssh_client_radio_hold(false);
    s_ss.state = SSH_SESSION_IDLE;
    return SSH_SESSION_EV_DROPPED;
}

/* The start-up command from the profile's options. */
static bool mosh_prepare(const conn_profile_t *p)
{
    mosh_opts_t o = { .orphan_s = 86400 };
    storage_kv_load("profiles.ini", p->name, MOSH_FIELDS, &o);
    s_mosh.orphan_s = o.orphan_s;
    s_mosh.predict = p->mosh_echo == STORAGE_ECHO_ALWAYS   ? MOSH_PREDICT_ALWAYS
                   : p->mosh_echo == STORAGE_ECHO_ADAPTIVE ? MOSH_PREDICT_ADAPTIVE
                   : MOSH_PREDICT_OFF;
    snprintf(s_mosh.host, sizeof(s_mosh.host), "%s", p->name);
    const mosh_start_opts_t so = {
        .command = o.command, .locale = o.locale,
        .port_lo = o.port_lo, .port_hi = o.port_hi,
        .orphan_s = o.orphan_s, .truecolor = o.truecolor, .run = s_run,
    };
    if (!s_cmd) s_cmd = heap_caps_malloc(MOSH_CMD_CAP, MALLOC_CAP_SPIRAM);
    if (!s_cmd || !mosh_start_cmd(s_cmd, MOSH_CMD_CAP, &so)) return false;
    if (!s_mosh.scan)
        s_mosh.scan = heap_caps_calloc(1, sizeof(*s_mosh.scan),
                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_mosh.scan) return false;
    mosh_start_init(s_mosh.scan);
    return true;
}

/* Resolve credentials and launch the async connect (shell task: flash
 * I/O is safe here, the worker's PSRAM stack is not). */
static void launch(uint64_t now)
{
    const conn_profile_t *p = &s_ss.active;

    ssh_config_t cfg = {
        .host        = p->host,
        .port        = p->port,
        .username    = p->user,
        .expected_fp = s_ss.pin.fp[0] ? s_ss.pin.fp : NULL,
        .expected_type = s_ss.pin.type,
        .sink        = &s_sink,
        .term_cols   = (uint16_t)s_ss.pol.term_cols,
        .term_rows   = (uint16_t)s_ss.pol.term_rows,
    };
    if (p->auth == STORAGE_AUTH_KEY) {
        /* A locked store can slip past the screen's gate (reconnect,
         * re-arm, or a lock trigger fired since): bounce to unlock. */
        if (keystore_state() == KEYSTORE_LOCKED) {
            s_ss.state = SSH_SESSION_IDLE;
            set_pending(SSH_SESSION_EV_NEED_UNLOCK);
            return;
        }
        if (!s_key_pem) s_key_pem = heap_caps_malloc(KEY_PEM_MAX,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!s_pub_pem) s_pub_pem = heap_caps_malloc(PUB_PEM_MAX,
                                        MALLOC_CAP_SPIRAM);
        size_t klen = 0;
        esp_err_t ge = (!s_key_pem || !s_pub_pem) ? ESP_ERR_NO_MEM
                     : storage_get_key(p->key_id, s_key_pem, KEY_PEM_MAX, &klen);
        if (ge == ESP_ERR_INVALID_STATE) {
            s_ss.state = SSH_SESSION_IDLE;
            set_pending(SSH_SESSION_EV_NEED_UNLOCK);
            return;
        }
        if (ge != ESP_OK) {
            ESP_LOGE(TAG, "key '%s' unreadable", p->key_id);
            s_ss.state = SSH_SESSION_IDLE;
            set_pending(SSH_SESSION_EV_KEY_UNREADABLE);
            return;
        }
        cfg.private_key_pem = s_key_pem;
        const char *pw = resolve_secret(p);      /* key passphrase */
        cfg.passphrase = pw[0] ? pw : NULL;

        char pub_path[STORAGE_PATH_CAPACITY(160)];   /* optional .pub beside the key */
        snprintf(pub_path, sizeof(pub_path), "%s/keys/%s.pub",
                 storage_platform_mount_point(), p->key_id);
        FILE *pf = fopen(pub_path, "r");
        if (pf) {
            size_t n = fread(s_pub_pem, 1, PUB_PEM_MAX - 1, pf);
            fclose(pf);
            if (n > 0) { s_pub_pem[n] = '\0'; cfg.public_key_pem = s_pub_pem; }
        }
    } else {
        cfg.password = resolve_secret(p);
    }

    /* The read task is not up yet and the worker never touches vterm.
     * The reset below cannot race a feed. A fresh session must not
     * inherit SGR colors, the alt screen, DECCKM, charsets, or the old
     * host's scrollback, title and notifications. That takes a full
     * reset, not an ED clear — ED fills with the CURRENT colors. */
    s_err[0] = '\0';
    /* Read on every try: a reconnect re-runs it (tmux new -A). */
    if (!s_run) s_run = heap_caps_malloc(STORAGE_COMMAND_MAX, MALLOC_CAP_SPIRAM);
    if (!s_run) {
        wipe_key_pem();
        s_ss.state = SSH_SESSION_IDLE;
        set_pending(SSH_SESSION_EV_BUSY);
        return;
    }
    storage_profile_command(p->name, s_run, STORAGE_COMMAND_MAX);
    s_mosh.last = is_mosh();
    s_mosh.exec_done = false;
    s_mosh.ended_clean = false;
    if (s_mosh.last) {
        reap_drain(true);           /* one mosh task at a time */
        heap_log("before SSH");
        if (!mosh_prepare(p)) {
            wipe_key_pem();
            set_pending(mosh_fail("The mosh options in profiles.ini are not valid"));
            return;
        }
        cfg.exec_cmd  = s_cmd;
        cfg.exec_line = scan_line;
    } else {
        cfg.command = s_run;
    }

    vterm_session_begin();
    vterm_bench_reset();
    /* Under mosh the server's own terminal answers queries. */
    vterm_set_response_cb(s_mosh.last ? NULL : response_cb, NULL);

    if (ssh_client_connect_start(&cfg) != ESP_OK) {
        wipe_key_pem();
        s_ss.state = SSH_SESSION_IDLE;
        set_pending(SSH_SESSION_EV_BUSY);
        return;
    }
    s_ss.state           = SSH_SESSION_CONNECTING;
    s_ss.attempt_started = now;
}

/* A pin from before key types matched. Add the type: the next connect
 * then asks the host for that key first. */
static void type_the_pin(void)
{
    const char *type = ssh_client_get_hostkey_type();
    if (!s_ss.pin.fp[0] || s_ss.pin.type[0] || !type[0]) return;
    if (storage_known_host_set(s_ss.active.host, s_ss.active.port,
                               s_ss.pin.fp, type) == ESP_OK)
        snprintf(s_ss.pin.type, sizeof(s_ss.pin.type), "%s", type);
}

/* Classify the async connect result. */
static ssh_session_event_t finish(uint64_t now, esp_err_t err)
{
    /* Handshake over either way — libssh2 has derived what it needs, so
     * the plaintext key must not linger for the session's lifetime. */
    wipe_key_pem();
    if (s_mosh.scan) {
        mosh_start_t *sc = s_mosh.scan;
        if (s_ss.state == SSH_SESSION_CANCELLING || err != ESP_OK) mosh_start_wipe(sc);
    }
    if (s_ss.state == SSH_SESSION_CANCELLING) {
        if (err == ESP_OK)
            ssh_client_disconnect();   /* it connected as we cancelled */
        s_ss.state = SSH_SESSION_IDLE;
        return SSH_SESSION_EV_CANCELLED;
    }
    if (err == ESP_OK || err == SSH_ERR_AUTH) type_the_pin();   /* key matched */
    if (s_mosh.last && err == ESP_OK) return mosh_after_exec(now);
    switch (err) {
    case ESP_OK:
        s_ss.state = SSH_SESSION_UP;
        return SSH_SESSION_EV_CONNECTED;
    case SSH_ERR_HOSTKEY_UNKNOWN:
        s_ss.state = SSH_SESSION_IDLE;
        return SSH_SESSION_EV_HOSTKEY_UNKNOWN;
    case SSH_ERR_HOSTKEY_MISMATCH:
        s_ss.state = SSH_SESSION_IDLE;
        return SSH_SESSION_EV_HOSTKEY_MISMATCH;
    case SSH_ERR_AUTH:
        s_ss.state = SSH_SESSION_IDLE;
        return SSH_SESSION_EV_AUTH_FAILED;
    default:
        if (s_ss.pol.auto_reconnect) {
            s_ss.attempt++;
            s_ss.connect_at = now + s_ss.pol.retry_delay_ms;
            s_ss.state = SSH_SESSION_ARMED;
            return SSH_SESSION_EV_RETRYING;
        }
        s_ss.state = SSH_SESSION_IDLE;
        return SSH_SESSION_EV_FAILED;
    }
}

static void load_pinned_fp(void)
{
    if (storage_known_host_get(s_ss.active.host, s_ss.active.port,
                               &s_ss.pin) != ESP_OK)
        s_ss.pin.fp[0] = s_ss.pin.type[0] = '\0';
}

void ssh_session_begin(const conn_profile_t *profile,
                       const ssh_session_policy_t *policy,
                       uint64_t not_before, uint64_t now)
{
    if (s_mosh.net) ssh_session_end(now);   /* a host switch ends it */
    s_ss.active  = *profile;
    s_ss.pol     = *policy;
    s_ss.attempt = 0;
    load_pinned_fp();
    s_ss.connect_at = not_before;
    s_ss.state      = SSH_SESSION_ARMED;
}

#ifdef BUILD_SIMULATOR
void ssh_session_debug_fake_up(const conn_profile_t *profile,
                               const ssh_session_policy_t *policy)
{
    s_ss.active  = *profile;
    s_ss.pol     = *policy;
    s_ss.attempt = 0;
    s_ss.pending = 0;
    vterm_session_begin();
    vterm_set_response_cb(response_cb, NULL);
    ssh_client_debug_fake(true);
    s_ss.state = SSH_SESSION_UP;
}

void ssh_session_debug_fake_down(void)
{
    ssh_client_debug_fake(false);
}
#endif

void ssh_session_rearm(uint64_t now)
{
    s_ss.attempt = 0;
    load_pinned_fp();
    s_ss.connect_at = now;
    s_ss.state      = SSH_SESSION_ARMED;
}

void ssh_session_rearm_pinned(const char *fp, const char *type, uint64_t now)
{
    snprintf(s_ss.pin.fp, sizeof(s_ss.pin.fp), "%s", fp);
    snprintf(s_ss.pin.type, sizeof(s_ss.pin.type), "%s", type ? type : "");
    s_ss.attempt    = 0;
    s_ss.connect_at = now;
    s_ss.state      = SSH_SESSION_ARMED;
}

void ssh_session_cancel(uint64_t now)
{
    (void)now;
    if (s_ss.state == SSH_SESSION_ARMED) {
        s_ss.state = SSH_SESSION_IDLE;
        set_pending(SSH_SESSION_EV_CANCELLED);
    } else if (s_ss.state == SSH_SESSION_CONNECTING && s_mosh.waiting) {
        mosh_net_free(s_mosh.net);          /* no state yet: nothing to end */
        s_mosh.net = NULL;
        s_mosh.waiting = false;
        s_ss.state = SSH_SESSION_IDLE;
        set_pending(SSH_SESSION_EV_CANCELLED);
    } else if (s_ss.state == SSH_SESSION_CONNECTING) {
        s_ss.state = SSH_SESSION_CANCELLING;
        ssh_client_connect_cancel();        /* best-effort unblock */
    }
}

ssh_session_event_t ssh_session_poll(uint64_t now)
{
    if (s_ss.pending) {
        ssh_session_event_t ev = (ssh_session_event_t)s_ss.pending;
        s_ss.pending = 0;
        return ev;
    }
    switch (s_ss.state) {
    case SSH_SESSION_ARMED:
        if (now >= s_ss.connect_at) {
            launch(now);                     /* may set a pending event */
            if (s_ss.pending) {
                ssh_session_event_t ev = (ssh_session_event_t)s_ss.pending;
                s_ss.pending = 0;
                return ev;
            }
        }
        break;
    case SSH_SESSION_CONNECTING:
        if (s_mosh.waiting) return mosh_wait_first(now);
        /* fall through */
    case SSH_SESSION_CANCELLING:
        if (ssh_client_connect_ready())
            return finish(now, ssh_client_connect_take_result());
        break;
    case SSH_SESSION_UP:
        if (s_mosh.net) return mosh_poll_up();
        if (!ssh_client_is_connected()) {
            if (!ssh_client_session_eof() && s_ss.pol.auto_reconnect) {
                s_ss.attempt++;
                s_ss.connect_at = now + s_ss.pol.retry_delay_ms;
                s_ss.state = SSH_SESSION_ARMED;
                return SSH_SESSION_EV_DROP_RETRYING;
            }
            s_ss.state = SSH_SESSION_IDLE;
            return SSH_SESSION_EV_DROPPED;
        }
        break;
    default:
        break;
    }
    return SSH_SESSION_EV_NONE;
}

ssh_session_state_t ssh_session_state(void)
{
    return (ssh_session_state_t)s_ss.state;
}

const conn_profile_t *ssh_session_profile(void)  { return &s_ss.active; }
uint64_t ssh_session_retry_at(void)              { return s_ss.connect_at; }
uint64_t ssh_session_attempt_started(void)       { return s_ss.attempt_started; }
int      ssh_session_attempt(void)               { return s_ss.attempt; }

int ssh_session_send(const uint8_t *data, size_t len)
{
    if (s_mosh.net && !s_mosh.waiting) {
        if (!len) return -1;
        const size_t took = mosh_net_keys(s_mosh.net, data, len);
        return took ? (int)took : -1;
    }
    return ssh_client_send(data, len);
}

bool ssh_session_is_connected(void)
{
    if (s_mosh.net) return !s_mosh.waiting && !mosh_net_done(s_mosh.net);
    return ssh_client_is_connected();
}

/* Under mosh the server holds the screen: show its newest state again. */
int ssh_session_request_redraw(void)
{
    if (s_mosh.net) {
        mosh_net_republish(s_mosh.net);
        return 0;
    }
    return ssh_client_request_redraw();
}

/* A mosh session ends with a shutdown that the server acks, after up
 * to 16 tries. The task drains in the background; the app tick frees it. */
void ssh_session_end(uint64_t now)
{
    (void)now;
    if (s_mosh.net) {
        reap_drain(true);
        mosh_net_shutdown(s_mosh.net);
        s_mosh.drain = s_mosh.net;
        s_mosh.net = NULL;
        s_mosh.waiting = false;
        ssh_client_radio_hold(false);
    } else {
        ssh_client_disconnect();
    }
    s_ss.state = SSH_SESSION_IDLE;
}

void ssh_session_service(uint64_t now)
{
    (void)now;
    reap_drain(false);
    /* An end seen with the session off screen (a menu on top): free it
     * now. The screen's poll still gets the event. */
    if (s_ss.state == SSH_SESSION_UP && s_mosh.net && !s_mosh.waiting &&
        mosh_net_done(s_mosh.net))
        set_pending(mosh_poll_up());
}

bool ssh_session_left_behind(const char **host, uint32_t *orphan_s)
{
    if (!s_mosh.left) return false;
    s_mosh.left = false;
    *host = s_mosh.host;
    *orphan_s = s_mosh.orphan_s;
    return true;
}

void ssh_session_net_changed(void)
{
    if (s_mosh.net) mosh_net_reopen(s_mosh.net);
}

uint32_t ssh_session_silent_ms(void)
{
    if (!s_mosh.net || s_mosh.waiting || s_ss.state != SSH_SESSION_UP) return 0;
    mosh_net_status_t st;
    mosh_net_status(s_mosh.net, &st);
    const uint64_t quiet = st.now_ms - st.last_heard_ms;
    return st.last_heard_ms && quiet > MOSH_SILENT_MS ? (uint32_t)quiet : 0;
}

uint32_t ssh_session_keys_dropped(void)
{
    if (!s_mosh.net || s_mosh.waiting) return 0;
    mosh_net_status_t st;
    mosh_net_status(s_mosh.net, &st);
    return st.stats.keys_dropped;
}

bool ssh_session_eof(void)
{
    return s_mosh.last ? s_mosh.ended_clean : ssh_client_session_eof();
}

int ssh_session_command_exit(void)
{
    if (s_mosh.last || !s_run || !s_run[0] || !ssh_client_session_eof()) return -1;
    return ssh_client_exit_status();
}

const char *ssh_session_last_error(void)
{
    /* Once the exec is over, the exec channel's error is stale. Before,
     * an SSH failure (sign-in, refused host) speaks for itself. */
    return s_err[0] || (s_mosh.last && s_mosh.exec_done) ? s_err
                                                         : ssh_client_last_error();
}

const char *ssh_session_fingerprint(void)
{
    return ssh_client_get_fingerprint();
}

const char *ssh_session_hostkey_type(void)
{
    return ssh_client_get_hostkey_type();
}

void ssh_session_creds_wipe(void)
{
    keystore_wipe(s_ss.active.password, sizeof(s_ss.active.password));
}
