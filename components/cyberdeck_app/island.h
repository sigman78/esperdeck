/*
 * island.h - where and when the status island shows, and its motion
 * (internal). Pure: no display, no clock of its own. Rules and motion:
 * docs/program-status.md.
 */

#pragma once

#include "pstatus.h"
#include <stdbool.h>
#include <stdint.h>

/* Status line setting: [status] line. */
typedef enum { ISLAND_OFF, ISLAND_WORKING, ISLAND_ALWAYS, ISLAND_MODE_N } island_mode_t;

typedef enum { ISLAND_CENTRE, ISLAND_RIGHT, ISLAND_LEFT, ISLAND_SLOTS } island_slot_t;

/* After the island moved aside, it tries top centre again this late. */
#define ISLAND_ASIDE_MS 2000u

/* Dismissed records it remembers; the oldest is forgotten first. */
#define ISLAND_GONE_N   4

/* A new island starts this wide, in cells, and springs open. */
#define ISLAND_SEED_W   2

/* News unfolds the island to the full line for this long. A record
 * that holds keeps it open until a key press. */
#define ISLAND_WIDE_MS  4000u

/* The tree peek: rows of the record tree that unfold under the island
 * when the remote adds or removes records. */
#define ISLAND_PEEK_ROWS  5
#define ISLAND_PEEK_MS    3000u     /* it folds back this late */
#define ISLAND_PEEK_EVERY 5000u     /* it opens at most this often */

/* One step's inputs. top is the record to show, NULL for none. wide_w
 * and compact_w are the cells its unfolded and compact content need.
 * hold: the record needs attention, so it stays unfolded until a key
 * press. The cursor counts only when shown. tree is the store's
 * pstatus_tree_gen(); peek_n the records the peek could list, peek_w the
 * cells its rows need. */
typedef struct {
    const pstatus_record_t *top;
    int      wide_w, compact_w;
    bool     hold;
    uint8_t  mode;          /* island_mode_t */
    bool     toast;         /* the deck's toast holds the top row */
    int      cols;
    bool     cursor;
    int      cur_x, cur_y;
    int      cur_cells;     /* 2 on a wide character; 0 reads as 1 */
    bool     peek_on;       /* the Tree peek setting */
    bool     card;          /* a notification card is up */
    uint32_t tree;
    int      peek_n, peek_w;
    uint64_t now;
} island_in_t;

typedef struct {
    /* Outputs. show: on screen, also while it springs shut. x8, w8: the
     * drawn span in eighths of a cell, row 0. content: near its target
     * width, so the text may draw. moving: the spring still runs. wide:
     * the target is the unfolded island, so the text belongs in it. */
    bool     show, content, moving, wide;
    int      x8, w8;
    /* The peek under it, from row 1: h2 is its drawn height in half
     * rows, rows its target rows. peek_content: the rows may draw. */
    int      h2, rows;
    bool     peek_content;
    /* The target: wanted, its slot and its width in cells. */
    bool     want;
    uint8_t  slot;          /* island_slot_t */
    int      tw;
    /* Spring state: width and centre in cells, speeds in cells/s. */
    float    w, vw, c, vc;
    uint64_t last;
    uint64_t slot_at;       /* when it took this slot */
    uint32_t news;          /* content hash of the last news */
    bool     unfolded;
    uint64_t fold_at;
    struct {                /* dismissed records: id hash, content hash */
        uint32_t id, key;
    } gone[ISLAND_GONE_N];  /* id 0 = free */
    uint8_t  gone_next;
    /* Peek state: open, waiting for the rate limit, its rows drawn once
     * (a refresh keeps them up), its height spring. */
    bool     peek, peek_due, peek_shown;
    bool     peek_asked;    /* a tap opened it: the cursor does not shut it */
    uint32_t tree;
    uint64_t peek_until, peek_next;
    float    h, vh;
} island_t;

void island_init(island_t *s);

/** Advance to in->now: decide the target, then run the spring. */
void island_step(island_t *s, const island_in_t *in);

/** Off the session: drop the island and the peek at once. @p tree is
 *  the store's tree generation, so a change made meanwhile is no news. */
void island_hide(island_t *s, uint32_t tree);

/** A tap dismissed record @p r: hide it until its state, kind or text
 *  changes. The island springs shut. */
void island_dismiss(island_t *s, const pstatus_record_t *r);

/** A tap on the folded island: it unfolds for ISLAND_WIDE_MS, with the
 *  peek when @p peek. The rate limit and the cursor do not hold it back. */
void island_unfold(island_t *s, uint64_t now, bool peek);

/** A key press in the session: an unfolded island folds to compact,
 *  and the peek folds away. */
void island_key(island_t *s);

/** The cells the island covers now, for touch. False while it is down. */
bool island_cells(const island_t *s, int *x, int *w);

/** The cells the peek covers now, from row 1: @p h rows. False while it
 *  is down. */
bool island_peek_cells(const island_t *s, int *x, int *w, int *h);

/** Lower-case slot name: "centre", "right", "left". */
const char *island_slot_name(int slot);
