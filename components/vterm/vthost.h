/*
 * vthost -- storage for host messages (private to vterm).
 *
 * Holds the window title and a small ring of pending notifications. It
 * has no lock and no clock: vterm.c serializes every call. Design and
 * sizes: docs/host-messages.md.
 */

#ifndef VTHOST_H
#define VTHOST_H

#include "vterm.h"
#include "tsm.h"

/* Notifications held until the shell takes them. A burst beyond this
 * drops the oldest. */
#define VTHOST_PENDING 4

typedef struct {
    char         title[VTERM_TITLE_MAX];
    uint32_t     title_gen;      /* bumps when the title text changes     */
    uint32_t     seq;            /* notifications received, lost included */
    uint32_t     lost;           /* drops no take has reported yet        */
    uint8_t      head;           /* oldest pending entry                  */
    uint8_t      count;
    vterm_note_t ring[VTHOST_PENDING];
} vthost_t;

/** Store one message from tsm. vthost copies the text; a cut lands
 *  between codepoints. */
void vthost_on_msg(vthost_t *h, const tsm_msg_t *m);

/** Copy the title into @p buf (always NUL-terminated when @p size > 0).
 *  Returns the bytes written, without the NUL. */
size_t vthost_title(const vthost_t *h, char *buf, size_t size);

/** Pop the oldest pending notification. @p lost receives the number
 *  dropped since the previous take. False when nothing is pending. */
bool vthost_take(vthost_t *h, vterm_note_t *out, uint32_t *lost);

/** New session: forget the title and the pending notifications. The
 *  counters stay monotonic, so a cached value never matches by accident. */
void vthost_clear(vthost_t *h);

#endif /* VTHOST_H */
