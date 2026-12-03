/*
 * island.h - where and when the status island shows (internal). Pure: no
 * display, no clock of its own. Rules: docs/program-status.md.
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

/* One step's inputs. top is the record to show, NULL for none. full_w
 * is the cells its content needs. The cursor counts only when shown. */
typedef struct {
    const pstatus_record_t *top;
    int      full_w;
    uint8_t  mode;          /* island_mode_t */
    bool     toast;         /* the deck's toast holds the top row */
    int      cols;
    bool     cursor;
    int      cur_x, cur_y;
    uint64_t now;
} island_in_t;

typedef struct {
    bool     show;
    int      x, w;          /* where to draw, in cells, row 0 */
    uint8_t  slot;          /* island_slot_t */
    uint64_t slot_at;       /* when it took this slot */
    struct {                /* dismissed records: id hash, content hash */
        uint32_t id, key;
    } gone[ISLAND_GONE_N];  /* id 0 = free */
    uint8_t  gone_next;
} island_t;

void island_init(island_t *s);

/** Advance one tick: decide show, slot, x and w. The width eases towards
 *  full_w, capped at half the screen. */
void island_step(island_t *s, const island_in_t *in);

/** A tap dismissed record @p r: hide it until its state, kind or text
 *  changes. */
void island_dismiss(island_t *s, const pstatus_record_t *r);

/** Lower-case slot name: "centre", "right", "left". */
const char *island_slot_name(int slot);
