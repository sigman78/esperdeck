/*
 * pbar.h — what the progress bar shows for a program status record
 * (internal). Pure: no display, no clock. Rules: docs/program-status.md.
 */

#pragma once

#include "pstatus.h"
#include <stdbool.h>
#include <stdint.h>

/* "Brief": a result (done, error) keeps the bar this long after it
 * arrives, a blocked record this long. */
#define PBAR_RESULT_MS 4000u
#define PBAR_WAIT_MS   10000u

typedef enum {
    PBAR_RUN,      /* working */
    PBAR_PAUSE,    /* working, paused (OSC 9;4 state 4) */
    PBAR_WAIT,     /* blocked: the program needs you */
    PBAR_FAIL,     /* error */
    PBAR_DONE,
} pbar_tone_t;

typedef struct {
    bool     show;
    bool     moving;      /* working with no percent */
    uint8_t  tone;        /* pbar_tone_t */
    uint16_t permille;    /* filled part, 0..1000 */
    uint8_t  hot;         /* white in the head, 0..255: 0 reads as still */
    bool     glint;       /* a glint runs up the bar now and then */
    bool     solid;       /* an ending: lights up into a solid full line */
    bool     finish;      /* done: rests at full, then fades out */
} pbar_view_t;

/** The bar for record @p r; NULL hides it. */
pbar_view_t pbar_view(const pstatus_record_t *r);

/** Lower-case tone name: "run", "pause", "wait", "fail", "done". */
const char *pbar_tone_name(int tone);

/* The deck's prefix for a record on the status page. Same order as the
 * kit's ui_mark_t. */
typedef enum {
    PBAR_MARK_RUN, PBAR_MARK_SPIN, PBAR_MARK_HOLD,
    PBAR_MARK_ALLOW, PBAR_MARK_ASK, PBAR_MARK_AUTH, PBAR_MARK_WAIT,
    PBAR_MARK_DONE, PBAR_MARK_FAIL, PBAR_MARK_IDLE,
} pbar_mark_t;

/** The prefix of record @p r; IDLE for NULL. */
pbar_mark_t pbar_mark(const pstatus_record_t *r);
