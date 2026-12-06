/*
 * mosh_live.c — runs mosh_net against a real mosh-server (Windows host
 * build, through idfsim). Not a ctest: capture/live.sh starts the server.
 *
 *   mosh_live IP PORT KEY [--cols N --rows N] [--keys TEXT] [--at MS]
 *             [--seconds N] [--bye] [--snap FILE]
 *
 * Types TEXT (with \r for Enter) at --at ms, runs --seconds, then prints
 * the screen and the counters. --bye ends with our own shutdown.
 */
#include "mosh_net.h"
#include "mosh_ocb.h"
#include "tsm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <sys/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SemaphoreHandle_t s_lock;
static uint8_t *s_snap;
static size_t   s_snap_size;
static int      s_screens;

static void on_screen(const void *snap, void *user)
{
    (void)user;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_snap, snap, s_snap_size);
    s_screens++;
    xSemaphoreGive(s_lock);
}

static size_t unescape(const char *in, char *out)
{
    size_t n = 0;
    for (; *in; in++) {
        if (*in == '\\' && in[1] == 'r') { out[n++] = '\r'; in++; }
        else if (*in == '\\' && in[1] == 'e') { out[n++] = 0x1b; in++; }
        else out[n++] = *in;
    }
    return n;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: mosh_live IP PORT KEY [options]\n");
        return 2;
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    int cols = 80, rows = 24, seconds = 6, at = 1500;
    bool bye = false;
    const char *keys = NULL, *snap_path = NULL;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--cols") && i + 1 < argc) cols = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--rows") && i + 1 < argc) rows = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--at") && i + 1 < argc) at = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys = argv[++i];
        else if (!strcmp(argv[i], "--bye")) bye = true;
        else if (!strcmp(argv[i], "--snap") && i + 1 < argc) snap_path = argv[++i];
    }

    mosh_net_cfg_t cfg = {
        .port = (uint16_t)atoi(argv[2]),
        .ssp = { .cols = cols, .rows = rows, .ring = MOSH_SSP_DEFAULT_RING,
                 .frag_slots = MOSH_SSP_DEFAULT_FRAG_SLOTS,
                 .inflate_cap = MOSH_SSP_DEFAULT_INFLATE_CAP,
                 .key_cap = MOSH_SSP_DEFAULT_KEY_CAP },
        .on_screen = on_screen, .stack = 16384, .prio = 5, .core = 0,
    };
    inet_pton(AF_INET, argv[1], &cfg.ip);
    if (mosh_ocb_key_from_text(argv[3], strlen(argv[3]), cfg.key) != 0) {
        fprintf(stderr, "bad key\n");
        return 2;
    }
    psa_crypto_init();
    s_lock = xSemaphoreCreateMutex();
    s_snap_size = tsm_snap_size(cols, rows);
    s_snap = calloc(1, s_snap_size);

    mosh_net_t *n = mosh_net_start(&cfg);
    memset(cfg.key, 0, sizeof(cfg.key));
    if (!n) { fprintf(stderr, "start failed\n"); return 1; }

    bool typed = keys == NULL;
    for (int t = 0; t < seconds * 1000 && !mosh_net_done(n); t += 10) {
        if (!typed && t >= at) {
            char buf[512];
            const size_t len = unescape(keys, buf);
            mosh_net_keys(n, (const uint8_t *)buf, len);
            typed = true;
        }
        Sleep(10);
    }
    if (bye && !mosh_net_done(n)) {
        mosh_net_shutdown(n);
        for (int t = 0; t < 12000 && !mosh_net_done(n); t += 10) Sleep(10);
    }

    mosh_net_status_t st;
    mosh_net_status(n, &st);
    tsm_t *view = tsm_new(cols, rows, 0);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool loaded = s_screens && tsm_load(view, s_snap);
    xSemaphoreGive(s_lock);
    printf("--- screen (%d updates)\n", s_screens);
    for (int r = 0; loaded && r < rows; r++) {
        const tsm_cell_t *c = tsm_row(view, r);
        int end = cols;
        while (end > 0 && c[end - 1].cp == ' ') end--;
        for (int i = 0; i < end; i++) putchar(c[i].cp < 128 ? c[i].cp : '?');
        putchar('\n');
    }
    printf("--- state %d err %d srtt %u hops %u\n", st.state, st.err, st.srtt_ms, st.hops);
    printf("in %u out %u auth %u late_pkt %u states %u dup %u late %u missing %u "
           "evicted %u retx %u keys_dropped %u\n",
           st.stats.dg_in, st.stats.dg_out, st.stats.auth_fail, st.stats.late_packets,
           st.stats.states_in, st.stats.dup_states, st.stats.late_states,
           st.stats.missing_base, st.stats.evicted, st.stats.retransmits,
           st.stats.keys_dropped);
    if (snap_path && s_screens) {
        FILE *f = fopen(snap_path, "wb");
        if (f) {
            fwrite(s_snap, 1, s_snap_size, f);
            fclose(f);
        }
    }
    tsm_free(view);
    mosh_net_free(n);
    return 0;
}
