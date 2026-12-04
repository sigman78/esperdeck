/*
 * vtparse — VT byte-stream parser
 *
 * Pure C state machine: consumes raw bytes, emits typed events.
 * No screen state, no allocations, no ESP-IDF dependency.
 *
 * Based on the Paul Williams DEC/ANSI state diagram:
 *   https://vt100.net/emu/dec_ansi_parser
 *
 * UTF-8 is decoded below the state machine: printed in GROUND, discarded in
 * every other state. A continuation byte of 0x9C therefore never acts as ST;
 * a standalone 0x9C keeps its ST behavior. Other C1 shortcuts are unsupported.
 * C0 controls inside ESC/CSI/DCS parameter states execute (per the diagram);
 * string states ignore them, except BEL ending an OSC.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Maximum number of CSI/DCS parameters (sub-params via ':' share slots). */
#define VTP_PARAMS_MAX  16

/* Maximum bytes collected into the OSC string buffer. A longer string is
 * cut on a codepoint boundary. The string is UTF-8 with no C0, DEL or C1. */
#define VTP_OSC_MAX     256

/* Maximum DCS data bytes the parser keeps for the closing event. It drops
 * a longer string whole. */
#define VTP_DCS_MAX     128

/* Maximum codepoints the parser buffers before it flushes a VT_EV_PRINT span. */
#define VTP_PRINT_BUF   64

typedef struct {
    /* Printable span: cps[0..ncp-1] are codepoints (valid only during cb). */
    void (*print)(const uint32_t *cps, int ncp, void *user);
    /* C0 control byte. */
    void (*c0)   (uint8_t byte, void *user);
    /* ESC sequence. */
    void (*esc)  (uint8_t intermediate, uint8_t final, void *user);
    /* CSI sequence.  params/nparams point directly into the parser buffer —
     * no copy; valid only during the callback. */
    void (*csi)  (uint8_t prefix, uint8_t intermediate, uint8_t final,
                  const int32_t *params, int nparams, void *user);
    /* OSC string: UTF-8, null-terminated; len excludes the terminator. */
    void (*osc)  (const uint8_t *data, int len, void *user);
    /* DCS: once at the hook (its final byte), once more at ST with final
     * 0x5C. vtparse_dcs_end() tells the two apart and gives the data. */
    void (*dcs)  (uint8_t prefix, uint8_t intermediate, uint8_t final,
                  const int32_t *params, int nparams, void *user);
} vt_callbacks_t;
/* All slots MUST be non-NULL.  Use a silent no-op for unused event types. */

typedef enum {
    VTP_ST_GROUND = 0,
    VTP_ST_ESC,
    VTP_ST_ESC_INT,
    VTP_ST_CSI_ENTRY,
    VTP_ST_CSI_PARAM,
    VTP_ST_CSI_INT,
    VTP_ST_CSI_IGNORE,
    VTP_ST_DCS_ENTRY,
    VTP_ST_DCS_PARAM,
    VTP_ST_DCS_INT,
    VTP_ST_DCS_PASS,
    VTP_ST_DCS_IGNORE,
    VTP_ST_OSC_STRING,
    VTP_ST_SOS_PM_APC,
} vtp_state_t;

/* prev_string: context saved when ESC interrupts a string-collecting state */
#define VTP_STR_NONE    0
#define VTP_STR_OSC     1
#define VTP_STR_DCS     2
#define VTP_STR_SOS     3   /* SOS / PM / APC — ESC \ terminates silently */

typedef struct {
    vtp_state_t    state;
    uint8_t        prev_string;     /* VTP_STR_* saved context for ESC \     */

    /* UTF-8 decoder */
    uint32_t       utf8_cp;         /* accumulator                           */
    uint32_t       utf8_min;        /* lowest cp this length may encode      */
    int            utf8_remain;     /* continuation bytes still expected     */

    /* Sequence parameters */
    uint8_t        intermediate;    /* first collected intermediate byte     */
    uint8_t        prefix;          /* first private-use parameter marker    */
    int32_t        params[VTP_PARAMS_MAX];
    int            nparams;         /* slots used so far                     */
    int            param_cur;       /* index of the currently open slot      */
    uint32_t       colon;           /* bit i: ':' opened slot i              */

    /* DCS data, collected from the hook to ST */
    uint8_t        dcs_buf[VTP_DCS_MAX];
    int            dcs_len;
    bool           dcs_full;        /* overflow: the parser drops the data   */
    bool           dcs_end;         /* set while the ST event runs           */

    /* OSC string buffer (+1 for a null terminator written on emit) */
    uint8_t        osc_buf[VTP_OSC_MAX + 1];
    int            osc_len;
    bool           osc_full;        /* cut: the rest of the string drops     */
    uint8_t       *osc_dst;         /* osc_buf, or long_buf once it matches  */
    int            osc_cap;

    /* Optional larger buffer for strings that start with long_prefix. */
    uint8_t       *long_buf;        /* long_cap + 1 bytes, caller-owned      */
    int            long_cap;
    char           long_prefix[8];
    int            long_prefix_len;

    /* Print span buffer */
    uint32_t       print_buf[VTP_PRINT_BUF];
    int            print_len;

    /* Dispatch vtable (copied in by vtparse_init) */
    vt_callbacks_t cb;
    void          *user;
} vtparse_t;

/* Initialise (or re-initialise) a parser.  The caller need not zero the
 * struct beforehand; vtparse_init does a full memset internally.
 * vtparse_init copies the vtable; the caller's vt_callbacks_t need not
 * remain live. */
void vtparse_init(vtparse_t *p, const vt_callbacks_t *cb, void *user);

/* Collect OSC strings that start with @p prefix (at most 7 bytes) into
 * @p buf, which holds @p cap bytes plus a terminator, instead of the
 * VTP_OSC_MAX buffer. The buffer stays the caller's. vtparse_init forgets
 * it, so call this again after every init. */
void vtparse_set_long_osc(vtparse_t *p, uint8_t *buf, int cap,
                          const char *prefix);

/* True inside the osc callback when the string was longer than its
 * buffer and arrives cut. */
bool vtparse_osc_cut(const vtparse_t *p);

/* True inside the csi callback when ':' opened slot @p i. The slot is
 * then a sub-parameter of the slot before it (ITU T.416 colon form). */
bool vtparse_param_colon(const vtparse_t *p, int i);

/* True inside the dcs callback for the event at ST. @p data and @p len then
 * hold the bytes between the hook and ST; data is NULL when they did not
 * fit in VTP_DCS_MAX. */
bool vtparse_dcs_end(const vtparse_t *p, const uint8_t **data, int *len);

/* Feed raw bytes.  May call dispatch zero or more times per byte. */
void vtparse_feed(vtparse_t *p, const uint8_t *data, size_t len);
