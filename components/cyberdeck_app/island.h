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

/* One step's inputs. top is the record to show, NULL for none. wide_w
 * and compact_w are the cells its unfolded and compact content need.
 * hold: the record needs attention, so it stays unfolded until a key
 * press. The cursor counts only when shown. */
typedef struct {
    const pstatus_record_t *top;
    int      wide_w, compact_w;
    bool     hold;
    uint8_t  mode;          /* island_mode_t */
    bool     toast;         /* the deck's toast holds the top row */
    int      cols;
    bool     cursor;
    int      cur_x, cur_y;
    uint64_t now;
} island_in_t;

typedef struct {
    /* Outputs. show: on screen, also while it springs shut. x8, w8: the
     * drawn span in eighths of a cell, row 0. content: near its target
     * width, so the text may draw. moving: the spring still runs. wide:
     * the target is the unfolded island, so the text belongs in it. */
    bool     show, content, moving, wide;
    int      x8, w8;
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
} island_t;

void island_init(island_t *s);

/** Advance to in->now: decide the target, then run the spring. */
void island_step(island_t *s, const island_in_t *in);

/** A tap dismissed record @p r: hide it until its state, kind or text
 *  changes. The island springs shut. */
void island_dismiss(island_t *s, const pstatus_record_t *r);

/** A key press in the session: an unfolded island folds to compact. */
void island_key(island_t *s);

/** The cells the island covers now, for touch. False while it is down. */
bool island_cells(const island_t *s, int *x, int *w);

/** Lower-case slot name: "centre", "right", "left". */
const char *island_slot_name(int slot);
