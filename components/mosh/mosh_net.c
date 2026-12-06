/*
 * mosh_net.c — the mosh task with one UDP socket. It waits in select()
 * for the next SSP timer or key poll. Then it receives, ticks and
 * publishes the screen.
 *
 * A receive error is never fatal. Windows reports an unreachable port as
 * a reset on the next receive; lwIP may report a dropped route. Both
 * mean "nothing heard", and SSP's timers decide what happens next.
 */
#include "mosh_net.h"
#include "mosh_wire.h"
#include "mosh_ocb.h"
#include "mosh_predict.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>
#include <string.h>
#include "esp_log.h"

static const char *TAG = "mosh";

#define KEY_POLL_MS        10u      /* poll when the wake sockets failed */
#define IDLE_POLL_MS      100u      /* with them: a backstop only        */
#define PREDICT_TICK_MS    50u      /* local echo timing, while it waits */
#define PORT_HOP_MS     10000u
#define OLD_SOCKET_MS    5000u
#define STOP_WAIT_MS     3000u
#define STATS_LOG_MS    10000u

#define RESUME_LOG_MS     500u

static const char *s_start_err = "";

/* Timings over one stats window, in microseconds. */
typedef struct { uint32_t n; uint64_t sum; uint32_t max; } span_t;

static void span_add(span_t *t, int64_t us)
{
    const uint32_t v = us < 0 ? 0 : (uint32_t)us;
    t->n++;
    t->sum += v;
    if (v > t->max) t->max = v;
}

static unsigned span_avg(const span_t *t) { return t->n ? (unsigned)(t->sum / t->n) : 0; }

struct mosh_net {
    mosh_net_cfg_t    cfg;
    mosh_ssp_t       *ssp;
    SemaphoreHandle_t lock;

    /* shared, under lock */
    uint8_t          *keyq;
    size_t            keyq_cap, keyq_len;
    bool              want_shutdown, want_reopen, want_republish, stop;
    int64_t           keyq_since;       /* us: first key now waiting */
    volatile bool     done;
    /* Set by the shutdown or the free: no more call-outs, read at each
     * one. An ending session must not draw over the next one. */
    volatile bool     muted;
    mosh_net_status_t status;

    /* A byte to wake_rx over loopback ends the task's select() at once.
     * So a key or a request does not wait for the poll. */
    int               wake_rx, wake_tx;
    struct sockaddr_in wake_to;

    /* task only */
    int               sock, old_sock;
    uint64_t          old_until, last_hop, next_log;
    uint32_t          send_err;
    int64_t           key_out;          /* us: keys handed to SSP, no screen since */
    int64_t           key_guess;        /* us: keys guessed, no guess shown since  */
    span_t            t_apply, t_show, t_k2s, t_kwait, t_k2g;
    uint32_t          screen_gen;
    mosh_predict_t   *pred;             /* NULL: local echo off            */
    uint8_t          *pview;            /* the screen with guesses drawn   */
    bool              pred_new, pred_shown;
    uint64_t          next_cull;
    struct sockaddr_in peer;
    uint8_t           rx[MOSH_RECV_MAX + 64];

    /* The stack lives in PSRAM, as ssh_read's does; the TCB stays internal. */
    StaticTask_t     *tcb;
    StackType_t      *stack;
    TaskHandle_t      task;
};

static uint64_t now_ms(void) { return (uint64_t)(esp_timer_get_time() / 1000); }

/* Sleep at least one tick. At 100 Hz, pdMS_TO_TICKS() of a few ms is 0.
 * vTaskDelay(0) only yields, so a wait loop on it ends at once. */
static void nap(uint32_t ms)
{
    const TickType_t t = pdMS_TO_TICKS(ms);
    vTaskDelay(t ? t : 1);
}

static void send_dg(const uint8_t *dg, size_t len, void *user)
{
    mosh_net_t *n = user;
    /* No route or no buffer during a Wi-Fi drop: SSP resends on its timer. */
    if (n->sock < 0 ||
        sendto(n->sock, dg, len, 0, (const struct sockaddr *)&n->peer, sizeof(n->peer)) < 0)
        n->send_err++;
}

/* One line for the deck's serial log: link counters, stack and heap. */
static void log_stats(mosh_net_t *n, const char *when)
{
    const mosh_ssp_stats_t *st = mosh_ssp_stats(n->ssp);
    ESP_LOGI(TAG, "%s: us avg/max apply %u/%u (%u) show %u/%u key-to-screen %u/%u (%u) "
             "key-to-echo %u/%u (%u) key wait %u/%u", when,
             span_avg(&n->t_apply), (unsigned)n->t_apply.max, (unsigned)n->t_apply.n,
             span_avg(&n->t_show), (unsigned)n->t_show.max,
             span_avg(&n->t_k2s), (unsigned)n->t_k2s.max, (unsigned)n->t_k2s.n,
             span_avg(&n->t_k2g), (unsigned)n->t_k2g.max, (unsigned)n->t_k2g.n,
             span_avg(&n->t_kwait), (unsigned)n->t_kwait.max);
    n->t_apply = n->t_show = n->t_k2s = n->t_kwait = n->t_k2g = (span_t){ 0 };
    ESP_LOGI(TAG, "%s: states %u missing %u dg in %u out %u auth %u hops %u "
             "send_err %u srtt %u ms stack_free %u heap int %u (min %u) psram %u",
             when, (unsigned)st->states_in, (unsigned)st->missing_base,
             (unsigned)st->dg_in, (unsigned)st->dg_out, (unsigned)st->auth_fail,
             (unsigned)n->status.hops, (unsigned)n->send_err,
             (unsigned)mosh_ssp_srtt(n->ssp),
             (unsigned)uxTaskGetStackHighWaterMark(NULL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static int open_socket(void)
{
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    int on = 1;
    ioctl(s, FIONBIO, &on);
    return s;
}

static void open_wake(mosh_net_t *n)
{
    struct sockaddr_in a = { .sin_family = AF_INET };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t al = sizeof(a);
    n->wake_rx = open_socket();
    n->wake_tx = socket(AF_INET, SOCK_DGRAM, 0);
    if (n->wake_rx < 0 || n->wake_tx < 0 ||
        bind(n->wake_rx, (struct sockaddr *)&a, sizeof(a)) != 0 ||
        getsockname(n->wake_rx, (struct sockaddr *)&a, &al) != 0) {
        if (n->wake_rx >= 0) close(n->wake_rx);
        if (n->wake_tx >= 0) close(n->wake_tx);
        n->wake_rx = n->wake_tx = -1;
        return;
    }
    n->wake_to = a;
}

static void poke(mosh_net_t *n)
{
    if (n->wake_tx >= 0)
        sendto(n->wake_tx, "", 1, 0, (const struct sockaddr *)&n->wake_to, sizeof(n->wake_to));
}

/* A new local port: the old socket stays open a short while for packets
 * already on their way to it. */
static void hop(mosh_net_t *n, uint64_t now)
{
    const int s = open_socket();
    if (s < 0) return;
    if (n->old_sock >= 0) close(n->old_sock);
    n->old_sock = n->sock;
    n->old_until = now + OLD_SOCKET_MS;
    n->sock = s;
    n->last_hop = now;
    n->status.hops++;
}

static void drain(mosh_net_t *n, int s, uint64_t now)
{
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        const int r = recvfrom(s, n->rx, sizeof(n->rx), 0, (struct sockaddr *)&from, &fl);
        if (r <= 0) return;
        if (from.sin_addr.s_addr != n->peer.sin_addr.s_addr ||
            from.sin_port != n->peer.sin_port)
            continue;
        const uint64_t heard = mosh_ssp_last_heard(n->ssp);
        if (heard && now - heard >= RESUME_LOG_MS)
            ESP_LOGI(TAG, "heard again after %u ms", (unsigned)(now - heard));
        const uint32_t gen = mosh_ssp_screen_gen(n->ssp);
        const int64_t t0 = esp_timer_get_time();
        mosh_ssp_recv(n->ssp, n->rx, (size_t)r, now);
        if (mosh_ssp_screen_gen(n->ssp) != gen)
            span_add(&n->t_apply, esp_timer_get_time() - t0);
    }
}

static mosh_predict_link_t link_of(const mosh_net_t *n)
{
    return (mosh_predict_link_t){ .sent = mosh_ssp_sent_num(n->ssp),
                                  .echo_ack = mosh_ssp_echo_ack(n->ssp),
                                  .send_interval = mosh_ssp_send_interval(n->ssp) };
}

/* Show the newest screen, with the local echo guesses drawn on it. A new
 * screen or new keys judge the guesses, and so does the clock meanwhile. */
static void publish(mosh_net_t *n, uint64_t now)
{
    const uint32_t gen = mosh_ssp_screen_gen(n->ssp);
    const bool fresh = gen != n->screen_gen;
    bool redraw = fresh || n->pred_new;
    const void *screen = mosh_ssp_screen(n->ssp);
    if (n->pred && (fresh || n->pred_new || now >= n->next_cull)) {
        const mosh_predict_link_t l = link_of(n);
        mosh_predict_cull(n->pred, screen, &l, now);
        n->next_cull = now + PREDICT_TICK_MS;
        redraw = true;
    }
    n->pred_new = false;
    if (redraw) {
        const void *show = screen;
        if (n->pred && mosh_predict_draw(n->pred, screen, n->pview)) show = n->pview;
        if (fresh || show != screen || n->pred_shown) {
            n->screen_gen = gen;
            n->pred_shown = show != screen;
            const int64_t t0 = esp_timer_get_time();
            if (n->cfg.on_screen && !n->muted) n->cfg.on_screen(show, n->cfg.user);
            const int64_t t1 = esp_timer_get_time();
            span_add(&n->t_show, t1 - t0);
            if (fresh && n->key_out) {
                span_add(&n->t_k2s, t1 - n->key_out);
                n->key_out = 0;
            }
            if (show != screen && n->key_guess) {
                span_add(&n->t_k2g, t1 - n->key_guess);
                n->key_guess = 0;
            } else if (fresh) {
                n->key_guess = 0;           /* the server drew it first */
            }
        }
    }
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->status.state = mosh_ssp_state(n->ssp);
    n->status.err = mosh_ssp_error(n->ssp);
    n->status.shutdown_acked = mosh_ssp_shutdown_acked(n->ssp);
    n->status.now_ms = now;
    n->status.last_heard_ms = mosh_ssp_last_heard(n->ssp);
    n->status.srtt_ms = mosh_ssp_srtt(n->ssp);
    n->status.send_err = n->send_err;
    n->status.stats = *mosh_ssp_stats(n->ssp);
    xSemaphoreGive(n->lock);
}

static void net_bell(void *user)
{
    mosh_net_t *n = user;
    if (n->cfg.on_bell && !n->muted) n->cfg.on_bell(n->cfg.user);
}

static void net_msg(const tsm_msg_t *msg, void *user)
{
    mosh_net_t *n = user;
    if (n->cfg.on_msg && !n->muted) n->cfg.on_msg(msg, n->cfg.user);
}

static bool over(mosh_ssp_state_t st)
{
    return st == MOSH_SSP_CLOSED || st == MOSH_SSP_REMOTE_CLOSED || st == MOSH_SSP_FAILED;
}

static void mosh_task(void *arg)
{
    mosh_net_t *n = arg;
    n->last_hop = now_ms();
    for (;;) {
        uint64_t now = now_ms();

        xSemaphoreTake(n->lock, portMAX_DELAY);
        const bool stop = n->stop, reopen = n->want_reopen, bye = n->want_shutdown;
        if (n->want_republish) n->screen_gen = mosh_ssp_screen_gen(n->ssp) - 1;
        n->want_reopen = n->want_shutdown = n->want_republish = false;
        if (n->keyq_len) {
            const int64_t t = esp_timer_get_time();
            span_add(&n->t_kwait, t - n->keyq_since);
            if (!n->key_out) n->key_out = t;
            /* Guess only the keys the log took: the rest never go out. */
            const mosh_predict_link_t l = link_of(n);
            const size_t took = mosh_ssp_keys(n->ssp, n->keyq, n->keyq_len);
            if (n->pred && took) {
                mosh_predict_keys(n->pred, n->keyq, took, mosh_ssp_screen(n->ssp), &l, now);
                n->pred_new = true;
                n->key_guess = t;
            }
            n->keyq_len = 0;
        }
        xSemaphoreGive(n->lock);
        if (stop) break;
        if (bye) mosh_ssp_shutdown(n->ssp, now);
        if (reopen) ESP_LOGI(TAG, "network changed: new socket");
        if (reopen ||
            (now - n->last_hop >= PORT_HOP_MS &&
             now - mosh_ssp_last_round_trip(n->ssp) >= PORT_HOP_MS))
            hop(n, now);
        if (n->old_sock >= 0 && now >= n->old_until) {
            close(n->old_sock);
            n->old_sock = -1;
        }

        mosh_ssp_tick(n->ssp, now);
        publish(n, now);
        if (over(mosh_ssp_state(n->ssp))) break;
        if (now >= n->next_log) {
            if (n->next_log) log_stats(n, "link");
            n->next_log = now + STATS_LOG_MS;
        }

        uint32_t wait = mosh_ssp_wait(n->ssp, now);
        if (n->pred && mosh_predict_active(n->pred)) {
            const uint32_t due = now >= n->next_cull ? 0 : (uint32_t)(n->next_cull - now);
            if (due < wait) wait = due;
        }
        const uint32_t cap = n->wake_rx >= 0 ? IDLE_POLL_MS : KEY_POLL_MS;
        if (wait > cap) wait = cap;
        fd_set rd;
        FD_ZERO(&rd);
        int maxfd = n->sock;
        if (n->sock >= 0) FD_SET(n->sock, &rd);
        if (n->old_sock >= 0) {
            FD_SET(n->old_sock, &rd);
            if (n->old_sock > maxfd) maxfd = n->old_sock;
        }
        if (n->wake_rx >= 0) {
            FD_SET(n->wake_rx, &rd);
            if (n->wake_rx > maxfd) maxfd = n->wake_rx;
        }
        struct timeval tv = { .tv_sec = 0, .tv_usec = (long)wait * 1000 };
        if (maxfd < 0) {
            nap(wait);
            continue;
        }
        const int ready = select(maxfd + 1, &rd, NULL, NULL, &tv);
        if (ready < 0) {
            nap(wait);
        } else if (ready > 0) {
            now = now_ms();
            if (n->sock >= 0 && FD_ISSET(n->sock, &rd)) drain(n, n->sock, now);
            if (n->old_sock >= 0 && FD_ISSET(n->old_sock, &rd)) drain(n, n->old_sock, now);
            if (n->wake_rx >= 0 && FD_ISSET(n->wake_rx, &rd)) {
                uint8_t b[16];
                while (recvfrom(n->wake_rx, b, sizeof(b), 0, NULL, NULL) > 0) {}
            }
        }
    }
    publish(n, now_ms());
    log_stats(n, "end");
    if (n->sock >= 0) close(n->sock);
    if (n->old_sock >= 0) close(n->old_sock);
    n->sock = n->old_sock = -1;
    n->done = true;
    /* Park: mosh_net_free() deletes the task from outside. A static task
     * that deletes itself leaves its TCB to the idle task. The free could
     * then race that cleanup. */
    for (;;) vTaskDelay(portMAX_DELAY);
}

static void *net_alloc(size_t size)
{
    void *p = heap_caps_calloc(1, size, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    return p ? p : heap_caps_calloc(1, size, MALLOC_CAP_8BIT);
}

/* Once per boot: the AES engine on a context placed as the session's. */
static bool aes_ok(void)
{
    static int s_result = -1;
    if (s_result < 0) {
        mosh_ocb_t *c = net_alloc(sizeof(*c));
        if (!c) return false;
        s_result = mosh_ocb_selftest(c) == MOSH_OCB_OK;
        heap_caps_free(c);
        if (s_result) ESP_LOGI(TAG, "OCB self-test passed");
        else ESP_LOGE(TAG, "OCB self-test FAILED: AES gives wrong output");
    }
    return s_result == 1;
}

const char *mosh_net_start_error(void) { return s_start_err; }

mosh_net_t *mosh_net_start(const mosh_net_cfg_t *cfg)
{
    s_start_err = "out of memory";
    if (psa_crypto_init() != PSA_SUCCESS) {
        s_start_err = "crypto failure";
        return NULL;
    }
    if (!aes_ok()) {
        s_start_err = "AES self-test failed";
        return NULL;
    }
    mosh_net_t *n = net_alloc(sizeof(*n));
    if (!n) return NULL;
    n->cfg = *cfg;
    memset(n->cfg.key, 0, sizeof(n->cfg.key));
    n->sock = n->old_sock = -1;
    n->wake_rx = n->wake_tx = -1;
    n->peer.sin_family = AF_INET;
    n->peer.sin_addr.s_addr = cfg->ip;
    n->peer.sin_port = htons(cfg->port);
    n->keyq_cap = cfg->ssp.key_cap;
    n->keyq = heap_caps_calloc(1, n->keyq_cap, MALLOC_CAP_8BIT);
    n->lock = xSemaphoreCreateMutex();
    n->ssp = mosh_ssp_new(&cfg->ssp, cfg->key, now_ms());
    if (cfg->predict != MOSH_PREDICT_OFF) {
        n->pred = mosh_predict_new(cfg->ssp.cols, cfg->ssp.rows, cfg->predict);
        n->pview = net_alloc(tsm_snap_size(cfg->ssp.cols, cfg->ssp.rows));
        if (!n->pred || !n->pview) {           /* run without local echo */
            mosh_predict_free(n->pred);
            heap_caps_free(n->pview);
            n->pred = NULL;
            n->pview = NULL;
            ESP_LOGW(TAG, "local echo off: out of memory");
        }
    }
    n->sock = open_socket();
    open_wake(n);
    if (!n->keyq || !n->lock || !n->ssp || n->sock < 0) {
        n->status.socket_failed = n->sock < 0;
        if (n->sock < 0 && n->ssp) s_start_err = "no UDP socket";
        n->done = true;
        mosh_net_free(n);
        return NULL;
    }
    mosh_ssp_set_sender(n->ssp, send_dg, n);
    mosh_ssp_set_host_cbs(n->ssp, net_bell, net_msg, n);
    n->tcb = heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    n->stack = heap_caps_malloc(cfg->stack, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!n->stack) n->stack = heap_caps_malloc(cfg->stack, MALLOC_CAP_8BIT);
    if (n->tcb && n->stack)
        n->task = xTaskCreateStaticPinnedToCore(mosh_task, "mosh",
                                                cfg->stack / sizeof(StackType_t),
                                                n, cfg->prio, n->stack, n->tcb, cfg->core);
    if (!n->task) {
        n->done = true;
        mosh_net_free(n);
        return NULL;
    }
    return n;
}

size_t mosh_net_keys(mosh_net_t *n, const uint8_t *keys, size_t len)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    size_t take = n->keyq_cap - n->keyq_len;
    if (take > len) take = len;
    if (!n->keyq_len && take) n->keyq_since = esp_timer_get_time();
    memcpy(n->keyq + n->keyq_len, keys, take);
    n->keyq_len += take;
    xSemaphoreGive(n->lock);
    if (take) poke(n);
    return take;
}

void mosh_net_shutdown(mosh_net_t *n)
{
    n->muted = true;
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->want_shutdown = true;
    xSemaphoreGive(n->lock);
    poke(n);
}

void mosh_net_reopen(mosh_net_t *n)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->want_reopen = true;
    xSemaphoreGive(n->lock);
    poke(n);
}

void mosh_net_republish(mosh_net_t *n)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->want_republish = true;
    xSemaphoreGive(n->lock);
    poke(n);
}

void mosh_net_status(mosh_net_t *n, mosh_net_status_t *out)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    *out = n->status;
    xSemaphoreGive(n->lock);
}

bool mosh_net_done(mosh_net_t *n) { return n->done; }

void mosh_net_free(mosh_net_t *n)
{
    if (!n) return;
    n->muted = true;
    if (!n->done && n->lock) {
        xSemaphoreTake(n->lock, portMAX_DELAY);
        n->stop = true;
        xSemaphoreGive(n->lock);
        poke(n);
        const uint64_t until = now_ms() + STOP_WAIT_MS;
        while (!n->done && now_ms() < until) nap(5);
        if (!n->done) {
            ESP_LOGE(TAG, "task did not stop: session memory kept");
            return;                     /* leak rather than free under it */
        }
    }
    if (n->task) {
        nap(5);                         /* the task sets done, then parks */
        vTaskDelete(n->task);
    }
    if (n->sock >= 0) close(n->sock);
    if (n->wake_rx >= 0) close(n->wake_rx);
    if (n->wake_tx >= 0) close(n->wake_tx);
    mosh_ssp_free(n->ssp);
    mosh_predict_free(n->pred);
    heap_caps_free(n->pview);
    if (n->lock) vSemaphoreDelete(n->lock);
    heap_caps_free(n->keyq);
    heap_caps_free(n->stack);
    heap_caps_free(n->tcb);
    memset(n, 0, sizeof(*n));
    heap_caps_free(n);
}
