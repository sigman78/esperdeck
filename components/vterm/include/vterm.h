/*
 * vterm -- VT/ANSI terminal emulator.
 *
 * Parses VT100...xterm byte streams and drives the display cell buffer
 * directly.  Use vterm_write() to feed raw SSH/PTY data.
 */

#ifndef VTERM_H
#define VTERM_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
#include "pstatus.h"
#include "tsm.h"         /* tsm_msg_t */

/**
 * Initialize the VT emulator.
 *
 * @param cols  Terminal width in character columns.
 * @param rows  Terminal height in character rows.
 */
esp_err_t vterm_init(int cols, int rows);

/**
 * Feed raw bytes from the remote (SSH/PTY) into the VT parser.
 * vterm_write() refreshes the display cell buffer on return, unless a
 * ?2026 synchronized-output update is in progress.
 *
 * @param data  Byte stream (may contain VT escape sequences).
 * @param len   Number of bytes.
 */
void vterm_write(const char *data, size_t len);

/**
 * Feed raw bytes WITHOUT refreshing the display cell buffer.
 * Used by the SSH drain loop to parse a batch of chunks and present
 * once via vterm_flush() — see docs/performance.md (pass 1).
 */
void vterm_feed(const char *data, size_t len);

/**
 * Copy dirty rows to the display cell buffer and update the cursor.
 * This is a no-op while a ?2026 synchronized-output update is in progress;
 * vterm_flush() presents the frame once the remote sends ESU.
 */
void vterm_flush(void);

/**
 * Show a tsm snapshot (a mosh screen, docs/mosh.md "Screens") and repaint
 * the rows that changed. Returns false when its size is not the grid's.
 */
bool vterm_load(const void *snap);

/**
 * A bell or a host message (title, notification, status) that another
 * parser saw: the mosh work terminal. Same handling as one this
 * terminal parses itself. Any task.
 */
void vterm_host_bell(void);
void vterm_host_msg(const tsm_msg_t *msg);

#ifdef BUILD_SIMULATOR
/* Simulator test hook: true when one screen row holds @p text (ASCII;
 * other characters read as '?'). */
bool vterm_debug_contains(const char *text);
#endif

/**
 * Register a callback for bytes the terminal needs to send to the remote.
 * Examples: cursor-position reports, DA1 responses. Pass NULL to disable.
 *
 * @param cb    Callback function pointer.
 * @param user  Opaque pointer forwarded to the callback.
 */
typedef void (*vterm_response_cb_t)(const char *data, size_t len, void *user);
void vterm_set_response_cb(vterm_response_cb_t cb, void *user);

/**
 * Reset the VT state machine to its initial state.
 */
void vterm_reset(void);

/*
 * Scrollback — history that has scrolled off the top of the screen.
 *
 * Only the primary screen feeds scrollback; alt-screen apps (vim, htop)
 * never contribute, and the user cannot scroll them. Capacity is
 * CONFIG_VTERM_SCROLLBACK_LINES; 0 disables the feature, and these calls
 * become no-ops reporting 0.
 *
 * These calls repaint the screen as needed, so a caller does not follow
 * them with vterm_flush().
 */

/** Move the view @p delta rows (positive = back in time). Returns the new
 *  offset, clamped to the stored history. */
int vterm_scroll(int delta);

/** Half-screen step: @p dir +1 = back in time, -1 = towards live. */
int vterm_scroll_page(int dir);

/** Return to the live view. Returns true if the view actually moved —
 *  callers use this to swallow the keystroke that caused it. */
bool vterm_scroll_reset(void);

/** Current view offset in rows; 0 = live. */
int vterm_scroll_offset(void);

/** Rows of history currently available to scroll back through. */
int vterm_scroll_len(void);

/** Scrollback capacity, 0 when the feature is off. Use this — not
 *  vterm_scroll_len(), which is also 0 on a fresh session — to decide
 *  whether the deck should claim the scrollback key bindings at all. */
int vterm_scroll_capacity(void);

/**
 * Returns true when the remote has enabled application cursor key mode
 * (DECCKM, ESC [ ? 1 h). Use this to decide whether the caller sends arrow
 * keys as ESC O A/B/C/D (application) or ESC [ A/B/C/D (normal).
 */
bool vterm_app_cursor_keys(void);

/** True when the remote has set application keypad mode (DECKPAM, ESC =). */
bool vterm_app_keypad(void);

/** True while a full-screen program holds the alternate screen. */
bool vterm_alt_screen(void);

/** The key reporting the remote asked for: the current screen's kitty
 *  keyboard flags and the xterm modifyOtherKeys level. Read together,
 *  under the terminal lock. */
void vterm_key_report(uint8_t *kitty_flags, uint8_t *mok_level);

/*
 * Host messages — what the remote says to the person: the window title
 * and notifications. vterm stores them; the shell polls. Any program
 * output can carry this text, so treat it as untrusted. Accepted
 * sequences, sizes and the reasons: docs/host-messages.md.
 */

#define VTERM_TITLE_MAX      96   /* bytes, NUL included */
#define VTERM_NOTE_TITLE_MAX 48
#define VTERM_NOTE_BODY_MAX  160

/** One notification. Both fields are NUL-terminated UTF-8 with no control
 *  characters; at most one of them is empty. */
typedef struct {
    char title[VTERM_NOTE_TITLE_MAX];
    char body[VTERM_NOTE_BODY_MAX];
} vterm_note_t;

/** Copy the window title into @p buf. Returns its length; 0 means the
 *  remote set none. A cut lands between characters. */
size_t vterm_title(char *buf, size_t size);

/** Changes whenever the title text changes. One lock-free read: poll it
 *  each tick and call vterm_title() only on a change. */
uint32_t vterm_title_gen(void);

/** Take the oldest pending notification. vterm holds a few; a burst
 *  drops the oldest, and @p lost (may be NULL) receives how many went
 *  since the previous take. False when nothing is pending. */
bool vterm_note_take(vterm_note_t *out, uint32_t *lost);

/** Notifications received since boot. One lock-free read: poll it each
 *  tick and call vterm_note_take() only on a change. */
uint32_t vterm_note_seq(void);

/**
 * Start a new session: vterm_reset(), and forget the title and the
 * pending notifications of the previous host. vterm_reset() alone keeps
 * them, as xterm does on a terminal reset.
 */
void vterm_session_begin(void);

/*
 * Program status -- what remote programs report about their state (OSC
 * 7501, OSC 9;4). The rules live in pstatus; see docs/program-status.md.
 * The remote writes the text: treat it as untrusted.
 */

/** Changes whenever what the status display could show changes. One
 *  lock-free read: poll it each tick. */
uint32_t vterm_status_gen(void);

/** Copy the most urgent record into @p out, with the app it inherits
 *  when it sent none. False when there is none. @p more (may be NULL)
 *  receives how many other records exist. */
bool vterm_status_top(pstatus_record_t *out, int *more);

/** Advance the status clock to @p now (ms). Then copy the most urgent
 *  record still worth showing (pstatus_top_fresh) into @p out; @p got
 *  says whether there was one. Returns how many records exist. Takes
 *  the terminal lock: call it when vterm_status_gen() moves, and now
 *  and then while records exist. */
int vterm_status_poll(uint64_t now, pstatus_hold_t hold,
                      pstatus_record_t *out, bool *got);

/** A key press in the session: results on screen long enough go. */
void vterm_status_seen(uint64_t now);

/** Copy up to @p max records into @p out, in tree order from position
 *  @p first. Each gets the app it inherits. Returns how many it copied.
 *  @p total (may be NULL) receives how many exist. */
int vterm_status_list(int first, pstatus_record_t *out, int max, int *total);

/** Copy up to @p max records in tree order around the one updated last,
 *  as vterm_status_list() does. @p total receives how many exist, @p
 *  first the tree position of the first copied. */
int vterm_status_peek(pstatus_record_t *out, int max, int *total, int *first);

/** pstatus_tree_gen(): moves when the remote adds or removes records. */
uint32_t vterm_status_tree_gen(void);

/** Count the records: all, the blocked ones, and the results (done,
 *  error). */
void vterm_status_counts(int *total, int *blocked, int *results);

/** Drop every result (done, error): the status page's Clear finished. */
void vterm_status_clear_results(void);

/** Drop the record with id @p id: a tap on the island saw it. */
void vterm_status_drop(const char *id);

/* ?2026 watchdog incidents since boot (holds force-closed after the
 * timeout). Nonzero means a frame would have frozen without it. */
uint32_t vterm_sync_timeouts(void);

/**
 * Log a performance summary (flushes, bytes, tsm cycles, draw cycles).
 * No-op when the build disables CONFIG_VTERM_BENCH.
 */
void vterm_bench_report(void);

/**
 * Clear all performance accumulators.
 * No-op when the build disables CONFIG_VTERM_BENCH.
 */
void vterm_bench_reset(void);

#endif /* VTERM_H */
