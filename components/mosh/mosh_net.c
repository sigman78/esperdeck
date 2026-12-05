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

#define KEY_POLL_MS        10u      /* how long a queued key may wait */
#define PORT_HOP_MS     10000u
#define OLD_SOCKET_MS    5000u
#define STOP_WAIT_MS     3000u

struct mosh_net {
    mosh_net_cfg_t    cfg;
    mosh_ssp_t       *ssp;
    SemaphoreHandle_t lock;

    /* shared, under lock */
    uint8_t          *keyq;
    size_t            keyq_cap, keyq_len;
    bool              want_shutdown, want_reopen, want_republish, stop;
    volatile bool     done;
    mosh_net_status_t status;

    /* task only */
    int               sock, old_sock;
    uint64_t          old_until, last_hop;
    uint32_t          screen_gen;
    struct sockaddr_in peer;
    uint8_t           rx[MOSH_RECV_MAX + 64];

    /* The stack lives in PSRAM, as ssh_read's does; the TCB stays internal. */
    StaticTask_t     *tcb;
    StackType_t      *stack;
    TaskHandle_t      task;
};

static uint64_t now_ms(void) { return (uint64_t)(esp_timer_get_time() / 1000); }

static void send_dg(const uint8_t *dg, size_t len, void *user)
{
    mosh_net_t *n = user;
    if (n->sock >= 0)
        sendto(n->sock, dg, len, 0, (const struct sockaddr *)&n->peer, sizeof(n->peer));
}

static int open_socket(void)
{
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    int on = 1;
    ioctl(s, FIONBIO, &on);
    return s;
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
        mosh_ssp_recv(n->ssp, n->rx, (size_t)r, now);
    }
}

static void publish(mosh_net_t *n, uint64_t now)
{
    const uint32_t gen = mosh_ssp_screen_gen(n->ssp);
    if (gen != n->screen_gen) {
        n->screen_gen = gen;
        if (n->cfg.on_screen) n->cfg.on_screen(mosh_ssp_screen(n->ssp), n->cfg.user);
    }
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->status.state = mosh_ssp_state(n->ssp);
    n->status.err = mosh_ssp_error(n->ssp);
    n->status.now_ms = now;
    n->status.last_heard_ms = mosh_ssp_last_heard(n->ssp);
    n->status.srtt_ms = mosh_ssp_srtt(n->ssp);
    n->status.stats = *mosh_ssp_stats(n->ssp);
    xSemaphoreGive(n->lock);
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
            mosh_ssp_keys(n->ssp, n->keyq, n->keyq_len);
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

        uint32_t wait = mosh_ssp_wait(n->ssp, now);
        if (wait > KEY_POLL_MS) wait = KEY_POLL_MS;
        fd_set rd;
        FD_ZERO(&rd);
        int maxfd = n->sock;
        if (n->sock >= 0) FD_SET(n->sock, &rd);
        if (n->old_sock >= 0) {
            FD_SET(n->old_sock, &rd);
            if (n->old_sock > maxfd) maxfd = n->old_sock;
        }
        struct timeval tv = { .tv_sec = 0, .tv_usec = (long)wait * 1000 };
        if (maxfd < 0) {
            vTaskDelay(pdMS_TO_TICKS(wait ? wait : 1));
            continue;
        }
        const int ready = select(maxfd + 1, &rd, NULL, NULL, &tv);
        if (ready < 0) {
            vTaskDelay(pdMS_TO_TICKS(wait ? wait : 1));
        } else if (ready > 0) {
            now = now_ms();
            if (n->sock >= 0 && FD_ISSET(n->sock, &rd)) drain(n, n->sock, now);
            if (n->old_sock >= 0 && FD_ISSET(n->old_sock, &rd)) drain(n, n->old_sock, now);
        }
    }
    publish(n, now_ms());
    if (n->sock >= 0) close(n->sock);
    if (n->old_sock >= 0) close(n->old_sock);
    n->sock = n->old_sock = -1;
    n->done = true;
    /* Park: mosh_net_free() deletes the task from outside. A static task
     * that deletes itself leaves its TCB to the idle task. The free could
     * then race that cleanup. */
    for (;;) vTaskDelay(portMAX_DELAY);
}

mosh_net_t *mosh_net_start(const mosh_net_cfg_t *cfg)
{
    mosh_net_t *n = heap_caps_calloc(1, sizeof(*n), MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (!n) n = heap_caps_calloc(1, sizeof(*n), MALLOC_CAP_8BIT);
    if (!n) return NULL;
    n->cfg = *cfg;
    memset(n->cfg.key, 0, sizeof(n->cfg.key));
    n->sock = n->old_sock = -1;
    n->peer.sin_family = AF_INET;
    n->peer.sin_addr.s_addr = cfg->ip;
    n->peer.sin_port = htons(cfg->port);
    n->keyq_cap = cfg->ssp.key_cap;
    n->keyq = heap_caps_calloc(1, n->keyq_cap, MALLOC_CAP_8BIT);
    n->lock = xSemaphoreCreateMutex();
    n->ssp = mosh_ssp_new(&cfg->ssp, cfg->key, now_ms());
    n->sock = open_socket();
    if (!n->keyq || !n->lock || !n->ssp || n->sock < 0) {
        n->status.socket_failed = n->sock < 0;
        n->done = true;
        mosh_net_free(n);
        return NULL;
    }
    mosh_ssp_set_sender(n->ssp, send_dg, n);
    mosh_ssp_set_host_cbs(n->ssp, cfg->on_bell, cfg->on_msg, cfg->user);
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
    memcpy(n->keyq + n->keyq_len, keys, take);
    n->keyq_len += take;
    xSemaphoreGive(n->lock);
    return take;
}

void mosh_net_shutdown(mosh_net_t *n)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->want_shutdown = true;
    xSemaphoreGive(n->lock);
}

void mosh_net_reopen(mosh_net_t *n)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->want_reopen = true;
    xSemaphoreGive(n->lock);
}

void mosh_net_republish(mosh_net_t *n)
{
    xSemaphoreTake(n->lock, portMAX_DELAY);
    n->want_republish = true;
    xSemaphoreGive(n->lock);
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
    if (!n->done && n->lock) {
        xSemaphoreTake(n->lock, portMAX_DELAY);
        n->stop = true;
        xSemaphoreGive(n->lock);
        for (uint32_t t = 0; !n->done && t < STOP_WAIT_MS; t += 5)
            vTaskDelay(pdMS_TO_TICKS(5));
        if (!n->done) return;           /* leak rather than free under it */
    }
    if (n->task) {
        vTaskDelay(pdMS_TO_TICKS(5));   /* the task sets done, then parks */
        vTaskDelete(n->task);
    }
    if (n->sock >= 0) close(n->sock);
    mosh_ssp_free(n->ssp);
    if (n->lock) vSemaphoreDelete(n->lock);
    heap_caps_free(n->keyq);
    heap_caps_free(n->stack);
    heap_caps_free(n->tcb);
    memset(n, 0, sizeof(*n));
    heap_caps_free(n);
}
