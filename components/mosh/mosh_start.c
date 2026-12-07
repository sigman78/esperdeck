/*
 * mosh_start.c — the start-up command and its output scanner. The match
 * follows mosh.pl: ^MOSH CONNECT (\d+?) ([A-Za-z0-9/+]{22})\s*$.
 */
#include "mosh_start.h"
#include <stdio.h>
#include <string.h>

static bool control(const char *s)
{
    for (; s && *s; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7f) return true;
    return false;
}

static bool unsafe(const char *s)
{
    return control(s) || (s && strchr(s, '\''));
}

size_t mosh_start_cmd(char *out, size_t cap, const mosh_start_opts_t *o)
{
    const char *cmd = o->command && o->command[0] ? o->command : "mosh-server";
    const char *loc = o->locale && o->locale[0] ? o->locale : "LANG=en_US.UTF-8";
    const char *run = o->run && o->run[0] ? o->run : NULL;
    if (!cap || unsafe(cmd) || unsafe(loc) || control(run)) return 0;
    size_t n = 0;
    int r;
#define PUT(...) do { r = snprintf(out + n, cap - n, __VA_ARGS__); \
                      if (r < 0 || (size_t)r >= cap - n) goto full; \
                      n += (size_t)r; } while (0)
    if (o->orphan_s || o->truecolor) {
        PUT("env");
        if (o->orphan_s) PUT(" MOSH_SERVER_NETWORK_TMOUT=%lu", (unsigned long)o->orphan_s);
        if (o->truecolor) PUT(" COLORTERM=truecolor");
        PUT(" ");
    }
    PUT("%s new -c 256 -s -l '%s'", cmd, loc);
    if (o->port_lo) {
        if (o->port_hi > o->port_lo) PUT(" -p %u:%u", o->port_lo, o->port_hi);
        else                         PUT(" -p %u", o->port_lo);
    }
    if (run) {                  /* mosh-server execs it: a shell parses it */
        PUT(" -- \"$SHELL\" -c '");
        for (const char *s = run; *s; s++) {
            if (*s == '\'') PUT("'\\''");
            else            PUT("%c", *s);
        }
        PUT("'");
    }
#undef PUT
    return n;
full:
    out[0] = '\0';
    return 0;
}

void mosh_start_init(mosh_start_t *s)
{
    memset(s, 0, sizeof(*s));
}

void mosh_start_wipe(mosh_start_t *s)
{
    volatile unsigned char *p = (volatile unsigned char *)s;
    for (size_t i = 0; i < sizeof(*s); i++) p[i] = 0;
}

static bool b64(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '/' || c == '+';
}

static bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

/* The port and key of a MOSH CONNECT line, after its prefix. */
static bool parse_connect(mosh_start_t *s, const char *p, size_t len)
{
    size_t i = 0;
    unsigned long port = 0;
    while (i < len && p[i] >= '0' && p[i] <= '9') {
        port = port * 10 + (unsigned long)(p[i] - '0');
        if (port > 65535) return false;
        i++;
    }
    if (i == 0 || port == 0 || i >= len || p[i] != ' ') return false;
    i++;
    const size_t k = i;
    while (i < len && b64(p[i])) i++;
    if (i - k != 22) return false;
    for (size_t j = i; j < len; j++)
        if (!space(p[j])) return false;
    s->port = (uint16_t)port;
    memcpy(s->key, p + k, 22);
    s->key[22] = '\0';
    return true;
}

static bool has(const char *line, size_t len, const char *what)
{
    const size_t w = strlen(what);
    for (size_t i = 0; i + w <= len; i++)
        if (!memcmp(line + i, what, w)) return true;
    return false;
}

bool mosh_start_line(mosh_start_t *s, const char *line, size_t len)
{
    static const char PREFIX[] = "MOSH CONNECT ";
    const size_t pl = sizeof(PREFIX) - 1;
    if (len >= pl && !memcmp(line, PREFIX, pl)) {
        if (!s->connect) {
            if (parse_connect(s, line + pl, len - pl)) s->connect = true;
            else s->malformed = true;
        }
        return s->connect;
    }
    if (has(line, len, "mosh-server needs a UTF-8 native locale")) s->locale = true;
    if (has(line, len, "not found") || has(line, len, "No such file"))
        s->not_found = true;

    while (len && space(line[len - 1])) len--;
    if (!len) return s->connect;
    if (s->ntail == MOSH_START_TAIL) {
        memmove(s->tail[0], s->tail[1], sizeof(s->tail[0]) * (MOSH_START_TAIL - 1));
        s->ntail--;
    }
    char *t = s->tail[s->ntail++];
    size_t n = 0;
    for (size_t i = 0; i < len && n < MOSH_START_LINE - 1; i++)
        t[n++] = (unsigned char)line[i] < 0x20 ? ' ' : line[i];
    t[n] = '\0';
    return s->connect;
}
