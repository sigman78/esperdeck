/*
 * mosh_start.h — the start-up over SSH. It builds the command line the
 * deck runs and scans the lines that command prints. Design:
 * docs/mosh.md, "Start-up over SSH" and "Start-up errors".
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *command;      /* NULL or "": mosh-server              */
    const char *locale;       /* NULL or "": LANG=en_US.UTF-8          */
    uint16_t    port_lo;      /* 0: the server's own range             */
    uint16_t    port_hi;      /* 0: port_lo alone                      */
    uint32_t    orphan_s;     /* MOSH_SERVER_NETWORK_TMOUT, 0 = never  */
    bool        truecolor;    /* COLORTERM=truecolor for the shell     */
    /* The profile's command, run by "$SHELL" -c; NULL or "": a shell. */
    const char *run;
} mosh_start_opts_t;

/* Write the start-up command into @p out. Returns its length, or 0 when
 * it does not fit, the command or locale holds a quote, or any option
 * holds a control character. */
size_t mosh_start_cmd(char *out, size_t cap, const mosh_start_opts_t *o);

/* Bytes the command adds around the command and locale strings at most
 * (orphan timeout, truecolor, a port range). A buffer of
 * strlen(command) + strlen(locale) + MOSH_START_CMD_FIXED +
 * MOSH_START_RUN_BYTES(strlen(run)) + 1 fits. */
#define MOSH_START_CMD_FIXED 96
/* -- "$SHELL" -c '...', each quote in @p n bytes of run taking four. */
#define MOSH_START_RUN_BYTES(n) ((n) ? 18 + 4 * (size_t)(n) : 0)

#define MOSH_START_TAIL   3      /* lines kept for the error page */
#define MOSH_START_LINE  96

typedef struct {
    bool     connect;            /* a good MOSH CONNECT line          */
    bool     malformed;          /* a bad one: a protocol error       */
    bool     not_found;          /* the shell found no mosh-server    */
    bool     locale;             /* no UTF-8 locale on the host       */
    uint16_t port;
    char     key[23];            /* 22 characters and a NUL           */
    int      ntail;
    char     tail[MOSH_START_TAIL][MOSH_START_LINE];
} mosh_start_t;

void mosh_start_init(mosh_start_t *s);

/* Feed one output line, without its line end. Returns true once a good
 * MOSH CONNECT line has arrived. A MOSH CONNECT line, good or bad,
 * never goes into the tail: it holds the key. */
bool mosh_start_line(mosh_start_t *s, const char *line, size_t len);

/* Wipe the key and the tail. */
void mosh_start_wipe(mosh_start_t *s);
