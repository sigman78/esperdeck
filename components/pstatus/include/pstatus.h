/*
 * pstatus -- the program status store: what remote programs report about
 * themselves (OSC 7501, plus OSC 9;4 mapped onto the root record).
 *
 * Pure C: no clock, no OS calls, no allocation. The caller owns the
 * memory and serializes every call. Rules, limits and the reasons for
 * them: docs/program-status.md.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PSTATUS_RECORDS    64
#define PSTATUS_ID_MAX     129   /* bytes, NUL included */
#define PSTATUS_APP_MAX    33
#define PSTATUS_TITLE_MAX  48
#define PSTATUS_MSG_MAX    160

/* A mapped OSC 9;4 record ends after this long without a report. */
#define PSTATUS_LEGACY_MS  60000u
/* A key press marks a result seen only once it is this old. */
#define PSTATUS_SEEN_MS    1500u

/* Order is the urgency order, lowest first. */
typedef enum {
    PSTATUS_IDLE = 0,
    PSTATUS_DONE,
    PSTATUS_WORKING,
    PSTATUS_ERROR,
    PSTATUS_BLOCKED,
} pstatus_state_t;

typedef enum {
    PSTATUS_KIND_NONE = 0,
    PSTATUS_KIND_PERMISSION,
    PSTATUS_KIND_QUESTION,
    PSTATUS_KIND_AUTH,
} pstatus_kind_t;

/* Text fields are NUL-terminated UTF-8 with no control characters,
 * cut between characters. They are still untrusted remote text. */
typedef struct {
    char     id[PSTATUS_ID_MAX];      /* "" is the root record */
    char     app[PSTATUS_APP_MAX];    /* as sent; see pstatus_app() */
    char     title[PSTATUS_TITLE_MAX];
    char     msg[PSTATUS_MSG_MAX];
    uint8_t  state;                   /* pstatus_state_t */
    uint8_t  kind;                    /* pstatus_kind_t, blocked only */
    int8_t   progress;                /* 0..100, -1 = no percent */
    bool     paused;                  /* OSC 9;4 state 4 */
    bool     legacy;                  /* came from OSC 9;4 */
    uint32_t order;                   /* update sequence, newer is larger */
    uint64_t since;                   /* ms of the first tick after update */
} pstatus_record_t;

typedef struct {
    pstatus_record_t rec[PSTATUS_RECORDS];
    int      count;
    uint32_t order;        /* last order handed out */
    uint32_t gen;          /* bumps on every visible change */
    bool     modern;       /* a 7501 report arrived; drop 9;4 until reset */
    bool     stamp;        /* records wait for their first tick */
    uint64_t legacy_at;    /* ms of the last 9;4 report, 0 = none */
    bool     legacy_hit;   /* a 9;4 report since the last tick */
} pstatus_t;

/** Start empty. Also a full reset: RIS, session start. */
void pstatus_init(pstatus_t *s);

/** Apply one OSC 7501 payload (the text after "7501;"). False when the
 *  store refuses the whole report. */
bool pstatus_report(pstatus_t *s, const char *text, size_t len);

/** Apply one OSC 9 payload that starts with "4;" (ConEmu progress). */
void pstatus_progress(pstatus_t *s, const char *text, size_t len);

/** A new shell prompt (OSC 133;A): working, blocked and idle records go. */
void pstatus_prompt(pstatus_t *s);

/** Advance time: stamp new records, expire a silent OSC 9;4 record. */
void pstatus_tick(pstatus_t *s, uint64_t now);

/** A key press in the session: results older than PSTATUS_SEEN_MS go. */
void pstatus_seen(pstatus_t *s, uint64_t now);

/** Bumps whenever what a reader could show changes. */
uint32_t pstatus_gen(const pstatus_t *s);

/** The most urgent record; a tie goes to the newest. NULL when empty.
 *  @p more (may be NULL) receives how many other records exist. */
const pstatus_record_t *pstatus_top(const pstatus_t *s, int *more);

/** Like pstatus_top(), but skip results (done, error) shown for
 *  @p hold_ms or longer, so an old error does not hide live work. A
 *  record not yet stamped by a tick counts as new. */
const pstatus_record_t *pstatus_top_fresh(const pstatus_t *s, uint64_t now,
                                          uint32_t hold_ms);

int pstatus_count(const pstatus_t *s);
const pstatus_record_t *pstatus_at(const pstatus_t *s, int i);

/** The record's app, or the nearest ancestor's when it sent none. */
const char *pstatus_app(const pstatus_t *s, const pstatus_record_t *r);
