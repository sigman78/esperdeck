/*
 * vterm -- VT/ANSI terminal emulator backed by tsm.
 *
 * tsm_feed() parses the byte stream into tsm's own cell grid.
 * On flush, vterm_flush() copies dirty rows from tsm's cell grid into
 * s_buffer (terminal_cell_t[]), registered with display_set_text_buffer().
 * The display ISR reads s_buffer on every frame.
 *
 * Two feeding modes:
 *   vterm_write()          — feed + present (legacy, one-shot writes)
 *   vterm_feed()/_flush()  — batch: the SSH drain loop feeds many chunks,
 *                            then presents once per wake (docs/performance.md, pass 1)
 *
 * Two tasks mutate tsm (SSH read task, shell scrollback paging), so every
 * tsm-touching entry point serializes on one module mutex. Race, lock
 * order, and what stays lock-free: docs/ARCHITECTURE.md, "Terminal locking".
 */

#include "vterm.h"
#include "display.h"
#include "display_fx.h"
#include "font.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include "tsm.h"
#include "vthost.h"
#include "pstatus.h"

/* Bench instrumentation */

#ifdef CONFIG_VTERM_BENCH
#include "esp_cpu.h"
typedef struct {
    uint32_t flush_count;
    uint32_t bytes_fed;
    uint64_t tsm_cycles;
    uint64_t draw_cycles;
} vterm_bench_t;
static vterm_bench_t s_bench;
#endif

static const char *TAG = "vterm";

/* Kconfig on device, a -D from sim/CMakeLists.txt on the host. Defaulted so
 * a build that defines neither still compiles — with scrollback off. */
#ifndef CONFIG_VTERM_SCROLLBACK_LINES
#define CONFIG_VTERM_SCROLLBACK_LINES 0
#endif

static int                 s_cols;
static int                 s_rows;
static vterm_response_cb_t s_response_cb;
static void               *s_response_user;
static bool                s_initialized;

static tsm_t              *s_tsm;
static terminal_cell_t    *s_buffer;
static SemaphoreHandle_t   s_lock;
static vthost_t           *s_host;          /* NULL: no memory, feature off */
static pstatus_t          *s_status;        /* NULL: no PSRAM, feature off */

static inline void vt_lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
static inline void vt_unlock(void) { xSemaphoreGive(s_lock); }

/* ?2026 watchdog. A hold whose ESU never arrives would freeze the picture
 * for the rest of the session (observed after ~36 h of btop, 2026-09).
 * Desktop terminals bound the hold; so does this. */
#define VTERM_SYNC_TIMEOUT_MS 500
static TickType_t s_sync_since;      /* tick the current hold was first seen */
static bool       s_sync_open;
static uint32_t   s_sync_gen;        /* BSU count that opened the current hold */
static uint32_t   s_sync_bytes0;     /* bytes fed when the hold opened */
static uint32_t   s_fed_bytes;       /* bytes fed since boot (wraps, fine) */
static uint32_t   s_sync_timeouts;   /* incidents since boot */

static void tsm_response_forward(const char *data, size_t len, void *user)
{
    (void)user;
    if (s_response_cb)
        s_response_cb(data, len, s_response_user);
}

/* OSC terminators never reach this callback. */
static void vterm_bell_cb(void *user)
{
    (void)user;
    display_bell();
    display_fx_static_brief();
}

/* Runs on the SSH read task, inside tsm_feed() and under the vterm lock.
 * It only stores: the shell polls from its own task. */
static void vterm_msg_cb(const tsm_msg_t *msg, void *user)
{
    (void)user;
    switch (msg->kind) {
    case TSM_MSG_TITLE:
    case TSM_MSG_NOTIFY:
        if (s_host) vthost_on_msg(s_host, msg);
        break;
    case TSM_MSG_STATUS:
        if (s_status) pstatus_report(s_status, msg->body, msg->body_len);
        break;
    case TSM_MSG_PROGRESS:
        if (s_status) pstatus_progress(s_status, msg->body, msg->body_len);
        break;
    case TSM_MSG_PROMPT:
        if (s_status) pstatus_prompt(s_status);
        break;
    case TSM_MSG_RESET:
        if (s_status) pstatus_init(s_status);
        break;
    }
}

/* A wide character the font cannot draw shows as a two-cell box
 * (docs/wide-chars.md). tsm never stores these noncharacters. */
#define BOX_LEFT   0xFDD0u
#define BOX_RIGHT  0xFDD1u

/* A glyph the font has, such as U+231B, draws in the left cell. The right
 * cell stays blank. U+FFFD stands for a character tsm could not store, so
 * it takes the box. */
static inline bool wide_drawable(uint16_t cp)
{
    return cp != 0xFFFDu && font_has_glyph(cp);
}

/* Copy one full row of the current view into the display buffer. */
static inline void copy_row(int row, int l, int r)
{
    const tsm_cell_t *src = tsm_row(s_tsm, row) + l;
    terminal_cell_t  *dst = s_buffer          + row * s_cols + l;
    for (int col = l; col <= r; col++, src++, dst++) {
        const uint8_t wide = src->attrs2 & (CELL_ATTR2_WIDE | CELL_ATTR2_WIDE_RIGHT);
        if (!wide)
            dst->cp = src->cp;
        else if (wide & CELL_ATTR2_WIDE)
            dst->cp = wide_drawable(src->cp) ? src->cp : BOX_LEFT;
        else    /* right half: its left half is at col - 1 */
            dst->cp = wide_drawable(src[-1].cp) ? ' ' : BOX_RIGHT;
        dst->fg_color = src->fg;
        dst->bg_color = src->bg;
        dst->attrs    = src->attrs;
    }
}

/* Push tsm's live cursor to the display. Callers hold the vterm lock.
 * On either half of a wide character it covers both cells, from the left
 * one (xterm, VTE). Only called on the live view (sb offset 0). */
static void cursor_refresh(void)
{
    int cx, cy; bool vis;
    tsm_cursor(s_tsm, &cx, &cy, &vis);
    int cells = 1;
    if (cx >= 0 && cx < s_cols && cy >= 0 && cy < s_rows) {
        const tsm_cell_t *row = tsm_row(s_tsm, cy);
        if (cx > 0 && (row[cx].attrs2 & CELL_ATTR2_WIDE_RIGHT)) cx--;
        if (row[cx].attrs2 & CELL_ATTR2_WIDE) cells = 2;
    }
    display_set_cursor(cx, cy, cells, vis ? CURSOR_BLOCK : CURSOR_NONE);
}

/* repaint_all() runs when the view moves, not the content. Dirty spans
 * describe the live grid; they say nothing about history sliding into
 * frame. There is no incremental repaint in that case. */
static void repaint_all(void)
{
    for (int row = 0; row < s_rows; row++)
        copy_row(row, 0, s_cols - 1);

    /* Scrolled back, the cursor is off-screen — drawing it at its live
     * coordinates would plant a block on an unrelated line of history. */
    if (tsm_sb_offset(s_tsm) > 0)
        display_set_cursor(0, 0, 1, CURSOR_NONE);
    else
        cursor_refresh();
}

/* Display refresh */

static inline void refresh_display(void)
{
    const tsm_row_dirty_t *dirty = tsm_dirty(s_tsm);
#ifdef CONFIG_VTERM_BENCH
    uint32_t t0 = esp_cpu_get_cycle_count();
#endif
    /* Scrolled back, what is on screen is not what tsm marked dirty. */
    if (tsm_sb_offset(s_tsm) > 0) {
        repaint_all();
        tsm_clear_dirty(s_tsm);
#ifdef CONFIG_VTERM_BENCH
        s_bench.draw_cycles += (esp_cpu_get_cycle_count() - t0);
#endif
        return;
    }
#if DISPLAY_FX_ROW_GLOW
    /* Row-glow stamping: a bulk repaint (scroll, clear, paging) marks most
     * rows dirty in one flush — stamping those would flash the whole screen
     * instead of highlighting fresh output. Stamp only sparse flushes. */
    int ndirty = 0;
    for (int row = 0; row < s_rows; row++)
        if (dirty[row].l <= dirty[row].r) ndirty++;
    const bool stamp = ndirty <= s_rows / 3;
#endif

    for (int row = 0; row < s_rows; row++) {
        int l = (int)dirty[row].l;
        int r = (int)dirty[row].r;
        if (l > r) continue;
#if DISPLAY_FX_ROW_GLOW
        if (stamp)
            display_fx_touch_row(row);   /* drives the row-recency back glow */
#endif
        copy_row(row, l, r);
    }
#ifdef CONFIG_VTERM_BENCH
    uint32_t t1 = esp_cpu_get_cycle_count();
    s_bench.draw_cycles += (t1 - t0);
#endif
    cursor_refresh();
    tsm_clear_dirty(s_tsm);
}

/* Public API */

esp_err_t vterm_init(int cols, int rows)
{
    ESP_LOGI(TAG, "Initializing vterm (%dx%d)", cols, rows);

    s_cols        = cols;
    s_rows        = rows;
    s_initialized = false;

    /* The display ISR reads this buffer — it must live in internal DRAM,
     * never behind the PSRAM cache. */
    s_buffer = heap_caps_malloc((size_t)cols * (size_t)rows * sizeof(terminal_cell_t),
                                MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_buffer) {
        ESP_LOGE(TAG, "Failed to allocate cell buffer");
        return ESP_ERR_NO_MEM;
    }

    color_t def_fg = display_ansi_to_rgb565(7);
    color_t def_bg = display_ansi_to_rgb565(0);
    for (int i = 0; i < cols * rows; i++) {
        s_buffer[i].cp       = 0x0020;
        s_buffer[i].fg_color = def_fg;
        s_buffer[i].bg_color = def_bg;
        s_buffer[i].attrs    = 0;
    }

    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        ESP_LOGE(TAG, "mutex alloc failed");
        free(s_buffer);
        return ESP_ERR_NO_MEM;
    }

    s_tsm = tsm_new(cols, rows, CONFIG_VTERM_SCROLLBACK_LINES);
    if (!s_tsm) {
        ESP_LOGE(TAG, "tsm_new failed");
        free(s_buffer);
        return ESP_ERR_NO_MEM;
    }
    tsm_set_response_cb(s_tsm, tsm_response_forward, NULL);
    tsm_set_bell_cb(s_tsm, vterm_bell_cb, NULL);

    /* Only tasks read the host messages, so they live in PSRAM. Without
     * the memory the terminal still works; it reports no messages. */
    if (!s_host)
        s_host = heap_caps_calloc(1, sizeof(*s_host), MALLOC_CAP_SPIRAM);
    if (!s_host)
        s_host = heap_caps_calloc(1, sizeof(*s_host), MALLOC_CAP_8BIT);
    if (!s_host)
        ESP_LOGW(TAG, "no memory for host messages");
    /* About 26 KB, and nothing hot reads it: PSRAM or not at all. */
    if (!s_status)
        s_status = heap_caps_calloc(1, sizeof(*s_status), MALLOC_CAP_SPIRAM);
    if (!s_status)
        ESP_LOGW(TAG, "no PSRAM for program status");
    if (s_host || s_status)
        tsm_set_msg_cb(s_tsm, vterm_msg_cb, NULL);

    display_set_text_buffer(s_buffer, cols, rows);
    display_set_cursor(0, 0, 1, CURSOR_BLOCK);
    s_initialized = true;
    ESP_LOGI(TAG, "vterm ready: %dx%d", cols, rows);
    return ESP_OK;
}

void vterm_feed(const char *data, size_t len)
{
    if (!s_initialized) return;

#ifdef CONFIG_VTERM_BENCH
    uint32_t t0 = esp_cpu_get_cycle_count();
#endif
    vt_lock();
    tsm_feed(s_tsm, (const uint8_t *)data, len);
    s_fed_bytes += (uint32_t)len;
    vt_unlock();
#ifdef CONFIG_VTERM_BENCH
    uint32_t t1 = esp_cpu_get_cycle_count();
    s_bench.tsm_cycles += (t1 - t0);
    s_bench.bytes_fed  += len;
#endif
}

void vterm_flush(void)
{
    if (!s_initialized) return;
    vt_lock();
    if (tsm_sync_update(s_tsm)) {
        TickType_t now = xTaskGetTickCount();
        uint32_t bsu, esu;
        tsm_sync_counts(s_tsm, &bsu, &esu);
        /* A new BSU count means a new hold. The previous ESU and this BSU
         * can land in one drain, so flush never sees the mode closed.
         * Time every hold from its own BSU. */
        if (!s_sync_open || bsu != s_sync_gen) {
            s_sync_open   = true;
            s_sync_gen    = bsu;
            s_sync_since  = now;
            s_sync_bytes0 = s_fed_bytes;
        }
        /* Hold the frame until ESU — but not forever. */
        if ((now - s_sync_since) < pdMS_TO_TICKS(VTERM_SYNC_TIMEOUT_MS)) {
            vt_unlock();
            return;
        }
        s_sync_timeouts++;
        /* bsu-esu == 1 with little data fed: the ESU is late. bsu-esu > 1
         * or a frame's worth of bytes: an ESU never came. */
        ESP_LOGW(TAG, "?2026 hold open %u ms, %" PRIu32 " B fed, bsu=%" PRIu32
                 " esu=%" PRIu32 " — forcing present (incident %" PRIu32 ")",
                 (unsigned)((now - s_sync_since) * portTICK_PERIOD_MS),
                 s_fed_bytes - s_sync_bytes0, bsu, esu, s_sync_timeouts);
        tsm_sync_update_end(s_tsm);
    }
    s_sync_open = false;
#ifdef CONFIG_VTERM_BENCH
    s_bench.flush_count++;
#endif
    refresh_display();
    vt_unlock();
}

bool vterm_load(const void *snap)
{
    if (!s_initialized) return false;
    vt_lock();
    const bool ok = tsm_load(s_tsm, snap);
    if (ok) refresh_display();
    vt_unlock();
    return ok;
}

void vterm_host_bell(void)
{
    if (!s_initialized) return;
    vt_lock();
    vterm_bell_cb(NULL);
    vt_unlock();
}

#ifdef BUILD_SIMULATOR
bool vterm_debug_contains(const char *text)
{
    if (!s_initialized || !text || !text[0]) return false;
    char line[512];
    bool hit = false;
    vt_lock();
    for (int r = 0; r < s_rows && !hit; r++) {
        const tsm_cell_t *c = tsm_row(s_tsm, r);
        int n = 0;
        for (; n < s_cols && n < (int)sizeof(line) - 1; n++)
            line[n] = c[n].cp >= 32 && c[n].cp < 127 ? (char)c[n].cp : '?';
        line[n] = '\0';
        hit = strstr(line, text) != NULL;
    }
    vt_unlock();
    return hit;
}
#endif

/* The message callback expects the lock held, as inside tsm_feed(). */
void vterm_host_msg(const tsm_msg_t *msg)
{
    if (!s_initialized || !msg) return;
    vt_lock();
    vterm_msg_cb(msg, NULL);
    vt_unlock();
}

void vterm_write(const char *data, size_t len)
{
    vterm_feed(data, len);
    vterm_flush();
}

void vterm_set_response_cb(vterm_response_cb_t cb, void *user)
{
    s_response_cb   = cb;
    s_response_user = user;
}

/* Callers hold the vterm lock. */
static void reset_locked(void)
{
    s_sync_open = false;         /* new session, new hold */
    tsm_reset(s_tsm);
    if (s_status) pstatus_init(s_status);   /* tsm_reset reports no RIS */
}

void vterm_reset(void)
{
    if (!s_initialized) return;
    vt_lock();
    reset_locked();
    refresh_display();
    vt_unlock();
}

void vterm_session_begin(void)
{
    if (!s_initialized) return;
    vt_lock();
    reset_locked();
    if (s_host) vthost_clear(s_host);
    refresh_display();
    vt_unlock();
}

/* Host messages */

size_t vterm_title(char *buf, size_t size)
{
    if (size) buf[0] = '\0';
    if (!s_host) return 0;
    vt_lock();
    const size_t n = vthost_title(s_host, buf, size);
    vt_unlock();
    return n;
}

bool vterm_note_take(vterm_note_t *out, uint32_t *lost)
{
    if (!s_host) return false;
    vt_lock();
    const bool got = vthost_take(s_host, out, lost);
    vt_unlock();
    return got;
}

uint32_t vterm_title_gen(void) { return s_host ? s_host->title_gen : 0; }
uint32_t vterm_note_seq(void)  { return s_host ? s_host->seq : 0; }

/* Program status */

uint32_t vterm_status_gen(void) { return s_status ? s_status->gen : 0; }

static void copy_record(pstatus_record_t *out, const pstatus_record_t *r)
{
    *out = *r;
    const char *app = pstatus_app(s_status, r);
    memmove(out->app, app, strlen(app) + 1);
}

bool vterm_status_top(pstatus_record_t *out, int *more)
{
    if (more) *more = 0;
    if (!s_status) return false;
    vt_lock();
    const pstatus_record_t *r = pstatus_top(s_status, more);
    if (r) copy_record(out, r);
    vt_unlock();
    return r != NULL;
}

int vterm_status_poll(uint64_t now, pstatus_hold_t hold,
                      pstatus_record_t *out, bool *got)
{
    *got = false;
    if (!s_status) return 0;
    vt_lock();
    pstatus_tick(s_status, now);
    const pstatus_record_t *r = pstatus_top_fresh(s_status, now, hold);
    if (r) {
        copy_record(out, r);
        *got = true;
    }
    const int n = pstatus_count(s_status);
    vt_unlock();
    return n;
}

void vterm_status_seen(uint64_t now)
{
    if (!s_status) return;
    vt_lock();
    pstatus_seen(s_status, now);
    vt_unlock();
}

int vterm_status_list(int first, pstatus_record_t *out, int max, int *total)
{
    if (total) *total = 0;
    if (!s_status) return 0;
    uint8_t order[PSTATUS_RECORDS];
    int got = 0;
    vt_lock();
    const int n = pstatus_tree(s_status, order);
    for (int i = first < 0 ? 0 : first; i < n && got < max; i++)
        copy_record(&out[got++], pstatus_at(s_status, order[i]));
    vt_unlock();
    if (total) *total = n;
    return got;
}

int vterm_status_peek(pstatus_record_t *out, int max, int *total, int *first)
{
    *total = *first = 0;
    if (!s_status) return 0;
    uint8_t order[PSTATUS_RECORDS];
    int got = 0;
    vt_lock();
    const int n = pstatus_tree(s_status, order);
    *first = pstatus_window(s_status, order, n, max);
    for (int i = *first; i < n && got < max; i++)
        copy_record(&out[got++], pstatus_at(s_status, order[i]));
    vt_unlock();
    *total = n;
    return got;
}

uint32_t vterm_status_tree_gen(void)
{
    return s_status ? pstatus_tree_gen(s_status) : 0;
}

void vterm_status_counts(int *total, int *blocked, int *results)
{
    *total = *blocked = *results = 0;
    if (!s_status) return;
    vt_lock();
    *total = pstatus_count(s_status);
    for (int i = 0; i < *total; i++) {
        const uint8_t st = pstatus_at(s_status, i)->state;
        if (st == PSTATUS_BLOCKED) (*blocked)++;
        if (st == PSTATUS_DONE || st == PSTATUS_ERROR) (*results)++;
    }
    vt_unlock();
}

void vterm_status_clear_results(void)
{
    if (!s_status) return;
    vt_lock();
    pstatus_clear_results(s_status);
    vt_unlock();
}

void vterm_status_drop(const char *id)
{
    if (!s_status) return;
    vt_lock();
    pstatus_drop(s_status, id);
    vt_unlock();
}

/* Scrollback */

int vterm_scroll(int delta)
{
    if (!s_initialized) return 0;
    vt_lock();
    int before = tsm_sb_offset(s_tsm);
    int after  = tsm_sb_scroll(s_tsm, delta);
    /* This runs only after an actual move. Holding PageUp at the top of
     * the history would otherwise redraw the same frame on every repeat. */
    if (after != before) repaint_all();
    vt_unlock();
    return after;
}

int vterm_scroll_page(int dir)
{
    int half = s_rows / 2;
    return vterm_scroll(dir * (half > 0 ? half : 1));
}

bool vterm_scroll_reset(void)
{
    if (!s_initialized) return false;
    vt_lock();
    bool moved = tsm_sb_offset(s_tsm) != 0;
    if (moved) {
        tsm_sb_reset(s_tsm);
        repaint_all();
    }
    vt_unlock();
    return moved;
}

/* Getters stay lock-free with single aligned reads. vterm_app_cursor_keys()
 * runs on the BLE host task, which must not block behind a feed. */

int vterm_scroll_offset(void)
{
    return s_initialized ? tsm_sb_offset(s_tsm) : 0;
}

int vterm_scroll_len(void)
{
    return s_initialized ? tsm_sb_len(s_tsm) : 0;
}

int vterm_scroll_capacity(void)
{
    return s_initialized ? tsm_sb_capacity(s_tsm) : 0;
}

uint32_t vterm_sync_timeouts(void) { return s_sync_timeouts; }

bool vterm_app_cursor_keys(void)
{
    if (!s_initialized) return false;
    return tsm_app_cursor_keys(s_tsm);
}

bool vterm_app_keypad(void)
{
    if (!s_initialized) return false;
    return tsm_app_keypad(s_tsm);
}

bool vterm_alt_screen(void)
{
    if (!s_initialized) return false;
    return tsm_alt_screen(s_tsm);
}

void vterm_key_report(uint8_t *kitty_flags, uint8_t *mok_level)
{
    *kitty_flags = *mok_level = 0;
    if (!s_initialized) return;
    vt_lock();
    *kitty_flags = tsm_kitty_flags(s_tsm);
    *mok_level   = tsm_mok_level(s_tsm);
    vt_unlock();
}

void vterm_bench_report(void)
{
#ifdef CONFIG_VTERM_BENCH
    /* vterm_bench_report() stays silent when nothing arrived. The stat
     * block runs every 30 s. Each log line blocks the read task on the
     * UART (~9 ms per 100 chars). */
    if (s_bench.bytes_fed == 0) return;

    /* Parse-vs-state split: tsm_cycles minus the vtable shims left over is
     * the pure vtparse share. */
    tsm_bench_t tb;
    tsm_bench_get(&tb);
    uint32_t bsu, esu;
    tsm_sync_counts(s_tsm, &bsu, &esu);
    uint64_t shim_cycles = tb.print_cycles + tb.csi_cycles + tb.c0_cycles + tb.other_cycles;
    uint64_t parse_cycles = (s_bench.tsm_cycles > shim_cycles)
                           ? (s_bench.tsm_cycles - shim_cycles) : 0;
    ESP_LOGI("vterm_bench",
        "KB=%" PRIu32 " fl=%" PRIu32 " tsm=%" PRIu32 "ms dr=%" PRIu32
        " pr=%" PRIu32 " csi=%" PRIu32 " c0=%" PRIu32 " par=%" PRIu32
        " scr=%" PRIu32 "/%" PRIu32 " rows=%" PRIu32 " st=%" PRIu32
        " sy=%" PRIu32 "/%" PRIu32,
        s_bench.bytes_fed / 1024u,
        s_bench.flush_count,
        (uint32_t)(s_bench.tsm_cycles  / 240000),
        (uint32_t)(s_bench.draw_cycles / 240000),
        (uint32_t)(tb.print_cycles     / 240000),
        (uint32_t)(tb.csi_cycles       / 240000),
        (uint32_t)(tb.c0_cycles        / 240000),
        (uint32_t)(parse_cycles        / 240000),
        tb.scroll_up_calls, tb.scroll_down_calls, (uint32_t)tb.scroll_rows,
        s_sync_timeouts, bsu, esu);
#endif
}

void vterm_bench_reset(void)
{
#ifdef CONFIG_VTERM_BENCH
    memset(&s_bench, 0, sizeof(s_bench));
    tsm_bench_reset();
#endif
}
