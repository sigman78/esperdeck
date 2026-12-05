/*
 * mosh_predict.h — local echo: typed characters shown before the server
 * echoes them (docs/mosh.md, "Local echo").
 *
 * The engine guesses what each key does to the newest server screen.
 * The server's echo ack later says which of our states it has applied.
 * A guess that the screen then confirms stays; a wrong guess clears all
 * guesses. After Enter or any key it cannot model, guesses stay hidden
 * until the server confirms one of them. So a password prompt that does
 * not echo never shows the typed text.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    MOSH_PREDICT_OFF = 0,
    MOSH_PREDICT_ADAPTIVE,      /* only on a slow link or a late echo */
    MOSH_PREDICT_ALWAYS,
} mosh_predict_mode_t;

/* What the transport knows, from mosh_ssp. */
typedef struct {
    uint64_t sent;              /* number of the last state we sent */
    uint64_t echo_ack;          /* the newest screen's echo ack     */
    uint32_t send_interval;     /* ms                               */
} mosh_predict_link_t;

typedef struct mosh_predict mosh_predict_t;

/* Allocates up front, PSRAM first. NULL on failure. */
mosh_predict_t *mosh_predict_new(int cols, int rows, mosh_predict_mode_t mode);
void            mosh_predict_free(mosh_predict_t *p);

/* Keys as sent to the server, against @p screen, the newest server
 * screen (a tsm snapshot). */
void mosh_predict_keys(mosh_predict_t *p, const uint8_t *keys, size_t len,
                       const void *screen, const mosh_predict_link_t *link,
                       uint64_t now);

/* Judge the guesses against a new screen or the clock. */
void mosh_predict_cull(mosh_predict_t *p, const void *screen,
                       const mosh_predict_link_t *link, uint64_t now);

/* Copy @p screen to @p out with the guesses drawn on it. Returns false,
 * and leaves @p out alone, when there is nothing to draw. */
bool mosh_predict_draw(const mosh_predict_t *p, const void *screen, void *out);

/* True while a guess waits for its echo: run mosh_predict_cull() every
 * 50 ms meanwhile, for the timing rules. */
bool mosh_predict_active(const mosh_predict_t *p);

/* Drop every guess. */
void mosh_predict_reset(mosh_predict_t *p);
