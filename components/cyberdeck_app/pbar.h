/*
 * pbar.h — what the progress bar shows for a program status record
 * (internal). Pure: no display, no clock. Rules: docs/program-status.md.
 */

#pragma once

#include "pstatus.h"
#include <stdbool.h>
#include <stdint.h>

/* A result (done, error) keeps the bar this long after it arrives. */
#define PBAR_RESULT_MS 4000u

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
} pbar_view_t;

/** The bar for record @p r; NULL hides it. */
pbar_view_t pbar_view(const pstatus_record_t *r);

/** Lower-case tone name: "run", "pause", "wait", "fail", "done". */
const char *pbar_tone_name(int tone);
