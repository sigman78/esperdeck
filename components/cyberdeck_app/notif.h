/*
 * notif.h — policy for notifications from the remote (internal).
 *
 * Pure logic: no display, no terminal, no clock of its own. It cleans the
 * text, merges repeats, limits the rate, keeps a short history and says
 * which entry the popup shows. The shell feeds it and draws from it.
 * Any program output can carry this text: do not trust it. Rules and
 * reasons: docs/host-messages.md.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NOTIF_TITLE_MAX 48      /* bytes, NUL included */
#define NOTIF_BODY_MAX  160
#define NOTIF_HISTORY   16      /* entries kept, newest win */

/* The same text again within this time joins the newest entry. */
#define NOTIF_MERGE_MS        10000
/* Cards: this many at once, then one per refill period. */
#define NOTIF_POPUP_BURST     3
#define NOTIF_POPUP_REFILL_MS 2000
/* History: a flood may replace half the ring, then one entry per second. */
#define NOTIF_KEEP_BURST      8
#define NOTIF_KEEP_REFILL_MS  1000

typedef enum {
    NOTIF_OFF = 0,   /* ignore the remote's notifications      */
    NOTIF_QUIET,     /* keep history, never draw a card        */
    NOTIF_POPUP,     /* keep history and draw a card           */
} notif_mode_t;

typedef struct {
    char     title[NOTIF_TITLE_MAX];
    char     body[NOTIF_BODY_MAX];
    uint64_t at;         /* ms: the latest arrival of this text */
    uint16_t repeats;    /* arrivals merged here, 1 or more     */
    bool     unread;
} notif_entry_t;

typedef struct {
    uint8_t  tokens;
    uint64_t at;         /* ms: when the open refill period began */
} notif_bucket_t;

/* About 3.6 KB. Keep it off the stack and out of internal RAM. */
typedef struct {
    notif_entry_t  ring[NOTIF_HISTORY];
    uint8_t        head;          /* slot of the oldest entry        */
    uint8_t        count;
    uint16_t       unread;
    uint16_t       away;          /* arrived with the terminal hidden */
    uint32_t       missed;        /* arrivals that were not kept      */
    uint32_t       gen;           /* bumps when a drawn fact changes  */
    uint8_t        mode;          /* notif_mode_t                     */
    uint32_t       popup_ms;      /* card time; 0 = until dismissed   */
    bool           popup_on;
    uint8_t        popup_slot;
    uint16_t       popup_extra;   /* arrivals the card stands in for  */
    uint64_t       popup_until;
    notif_bucket_t popup_rate, keep_rate;
} notif_t;

/** Empty state: Popup mode, 8 s cards, full rate budgets. */
void notif_init(notif_t *n, uint64_t now);

/** Apply the settings. Leaving Popup mode takes the card down. Off keeps
 *  the history it has. */
void notif_config(notif_t *n, notif_mode_t mode, uint32_t popup_ms);

/** Copy @p src to @p dst (@p cap bytes) as display-safe text. It drops
 *  control, zero-width, direction-override and replacement characters,
 *  turns every kind of space into one plain space, and trims. Returns
 *  the length. */
size_t notif_clean(char *dst, size_t cap, const char *src);

/** One notification arrived. @p front says the live terminal is on top;
 *  only then may a card go up. Returns false when notif kept nothing: the
 *  mode is Off, the text cleaned to nothing, or the flood limit hit. */
bool notif_post(notif_t *n, const char *title, const char *body, bool front,
                uint64_t now);

/** @p count notifications never reached notif_post (the terminal's
 *  pending ring overflowed). */
void notif_lost(notif_t *n, uint32_t count);

/** Advance to @p now. The card comes down when its time is up or when
 *  @p front is false. True when the card state changed. */
bool notif_tick(notif_t *n, bool front, uint64_t now);

/** The entry on the card, or NULL when no card is up. */
const notif_entry_t *notif_popup(const notif_t *n);

/** Other notifications that arrived while this card was up. */
int notif_popup_extra(const notif_t *n);

/** Take the card down. @p seen marks its entry as read: the person
 *  tapped it. */
void notif_dismiss(notif_t *n, bool seen);

/** Entries that arrived in Popup mode with the terminal hidden, since
 *  the last call. A repeat of an unread entry adds nothing. Reading
 *  resets the count. */
int notif_take_away(notif_t *n);

int                  notif_count(const notif_t *n);
/** Entry @p i, 0 = newest. NULL when out of range. */
const notif_entry_t *notif_at(const notif_t *n, int i);
int                  notif_unread(const notif_t *n);
uint32_t             notif_missed(const notif_t *n);
void                 notif_mark_read(notif_t *n);

/** Forget every entry and take the card down: the session ended, the
 *  deck locked, or the person cleared the list. Settings stay. */
void notif_clear(notif_t *n);
