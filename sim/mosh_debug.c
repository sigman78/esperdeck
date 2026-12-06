/*
 * mosh_debug.c — the sim's --mosh path: a bare terminal on a mosh session
 * started by hand, without the shell. Options: docs/DEVELOPMENT.md.
 */
#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "display.h"
#include "display_fx.h"
#include "font.h"
#include "keys.h"
#include "mosh_debug.h"
#include "mosh_net.h"
#include "mosh_ocb.h"
#include "tsm.h"
#include "vterm.h"
#include "wifi_manager.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t s_lock;
static uint8_t *s_last;
static size_t   s_last_size;

/* mosh task: show the screen, keep a copy for --dump */
static void on_screen(const void *snap, void *user)
{
    (void)user;
    vterm_load(snap);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_last, snap, s_last_size);
    xSemaphoreGive(s_lock);
}

static uint8_t hid_mods(SDL_Keymod m)
{
    return (uint8_t)(((m & KMOD_LCTRL) ? 0x01u : 0u) | ((m & KMOD_LSHIFT) ? 0x02u : 0u) |
                     ((m & KMOD_LALT)  ? 0x04u : 0u) | ((m & KMOD_LGUI)   ? 0x08u : 0u) |
                     ((m & KMOD_RCTRL) ? 0x10u : 0u) | ((m & KMOD_RSHIFT) ? 0x20u : 0u) |
                     ((m & KMOD_RALT)  ? 0x40u : 0u) | ((m & KMOD_RGUI)   ? 0x80u : 0u));
}

static void send_key(mosh_net_t *n, const SDL_KeyboardEvent *k)
{
    if (k->keysym.scancode >= 256) return;
    const keys_event_t ev = {
        .usage = (uint8_t)k->keysym.scancode,
        .hid_mods = hid_mods(k->keysym.mod),
        .locks = (uint8_t)(((k->keysym.mod & KMOD_CAPS) ? KEYS_LOCK_CAPS : 0u) |
                           ((k->keysym.mod & KMOD_NUM) ? KEYS_LOCK_NUM : 0u)),
        .act = k->repeat ? KEYS_REPEAT : KEYS_PRESS,
    };
    const keys_mode_t mode = { .app_cursor = vterm_app_cursor_keys() };
    uint8_t buf[KEYS_MAX_LEN];
    const size_t len = keys_encode(&ev, &mode, buf, sizeof(buf));
    if (len) mosh_net_keys(n, buf, len);
}

static size_t unescape(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; *in && n < cap; in++) {
        if (in[0] == '\\' && in[1] == 'r')      { out[n++] = '\r'; in++; }
        else if (in[0] == '\\' && in[1] == 'e') { out[n++] = 0x1b; in++; }
        else                                    out[n++] = *in;
    }
    return n;
}

static void dump(int cols, int rows, const mosh_net_status_t *st)
{
    tsm_t *t = tsm_new(cols, rows, 0);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool ok = t && tsm_load(t, s_last);
    xSemaphoreGive(s_lock);
    printf("--- screen %dx%d\n", cols, rows);
    for (int r = 0; ok && r < rows; r++) {
        const tsm_cell_t *c = tsm_row(t, r);
        int end = cols;
        while (end > 0 && c[end - 1].cp == ' ') end--;
        for (int i = 0; i < end; i++) putchar(c[i].cp < 128 ? c[i].cp : '?');
        putchar('\n');
    }
    printf("--- state %d err %d srtt %u hops %u states %u missing %u in %u out %u\n",
           st->state, st->err, st->srtt_ms, st->hops, st->stats.states_in,
           st->stats.missing_base, st->stats.dg_in, st->stats.dg_out);
    tsm_free(t);
}

int sim_mosh_main(int argc, char **argv, font_size_t font, bool headless, bool no_fx)
{
    if (argc < 5) {
        fprintf(stderr, "--mosh needs IP PORT KEY\n");
        return 2;
    }
    const char *type = NULL, *shot = NULL;
    int at = 1500, seconds = 0;
    bool bye = false, want_dump = false;
    for (int i = 5; i < argc; i++) {
        if (!strcmp(argv[i], "--type") && i + 1 < argc)         type = argv[++i];
        else if (!strcmp(argv[i], "--at") && i + 1 < argc)      at = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bye"))                     bye = true;
        else if (!strcmp(argv[i], "--dump"))                    want_dump = true;
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc)    shot = argv[++i];
    }
    if (headless && seconds <= 0) {
        fprintf(stderr, "--headless needs --seconds\n");
        return 2;
    }

    if (headless) {
        SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
        display_sim_headless();
    }
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    font_init(font);
    display_render_set_font(font_width(), font_height());
    display_init();
    const int cols = display_text_cols(), rows = display_text_rows();
    vterm_init(cols, rows);
    if (no_fx) {
        const display_fx_cfg_t off = { 0 };
        display_fx_set(&off);
    }
    wifi_manager_init();
    psa_crypto_init();

    s_lock = xSemaphoreCreateMutex();
    s_last_size = tsm_snap_size(cols, rows);
    s_last = calloc(1, s_last_size);

    mosh_net_cfg_t cfg = {
        .port = (uint16_t)atoi(argv[3]),
        .ssp = { .cols = cols, .rows = rows, .ring = MOSH_SSP_DEFAULT_RING,
                 .frag_slots = MOSH_SSP_DEFAULT_FRAG_SLOTS,
                 .inflate_cap = MOSH_SSP_DEFAULT_INFLATE_CAP,
                 .key_cap = MOSH_SSP_DEFAULT_KEY_CAP },
        .on_screen = on_screen, .stack = 16384, .prio = 5, .core = 0,
    };
    if (inet_pton(AF_INET, argv[2], &cfg.ip) != 1 ||
        mosh_ocb_key_from_text(argv[4], strlen(argv[4]), cfg.key) != MOSH_OCB_OK) {
        fprintf(stderr, "--mosh: bad IP or key\n");
        return 2;
    }
    mosh_net_t *n = mosh_net_start(&cfg);
    memset(cfg.key, 0, sizeof(cfg.key));
    if (!n) {
        fprintf(stderr, "mosh_net_start failed\n");
        return 1;
    }

    const uint64_t t0 = SDL_GetTicks64();
    bool typed = type == NULL, running = true, closing = false;
    while (running && !mosh_net_done(n)) {
        const uint64_t t = SDL_GetTicks64() - t0;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT && !closing) {
                mosh_net_shutdown(n);
                closing = true;
            } else if (ev.type == SDL_KEYDOWN) {
                send_key(n, &ev.key);
            }
        }
        if (!typed && t >= (uint64_t)at) {
            char buf[1024];
            mosh_net_keys(n, (const uint8_t *)buf, unescape(type, buf, sizeof(buf)));
            typed = true;
        }
        if (seconds > 0 && t >= (uint64_t)seconds * 1000) {
            if (bye && !closing) {
                mosh_net_shutdown(n);
                closing = true;
            } else if (!bye || t >= (uint64_t)seconds * 1000 + 12000) {
                running = false;
            }
        }
        display_render_frame();
        SDL_Delay(16);
    }

    mosh_net_status_t st;
    mosh_net_status(n, &st);
    if (want_dump) dump(cols, rows, &st);
    if (shot && display_screenshot_bmp(shot) != ESP_OK)
        fprintf(stderr, "--shot: cannot write %s\n", shot);
    mosh_net_free(n);
    SDL_Quit();
    return st.state == MOSH_SSP_FAILED ? 1 : 0;
}
