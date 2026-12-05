/*
 * Unit tests for vtparse — VT byte-stream parser.
 *
 * Build & run:
 *   cd tests/tsm
 *   cmake -B build && cmake --build build
 *   ./build/test_vtparse
 *
 * Coverage:
 *   - C0 controls.
 *   - ESC sequences (with and without intermediates).
 *   - CSI: params, defaults, prefix markers, sub-params, intermediates.
 *   - OSC: BEL-terminated, ESC \-terminated, truncation.
 *   - DCS: entry and ESC \-termination stub.
 *   - UTF-8: 2-byte, 3-byte, 4-byte (printed whole; U+FFFD in OSC), split feeds,
 *             stray continuation, interrupted by ESC, invalid lead.
 *   - GROUND fast-path run scanner: multi-flush, exact-64 boundary, runs
 *             interrupted by ESC/UTF-8/DEL/C1, CR/LF-separated runs.
 *   - State recovery: ESC interrupts CSI, 0x18/0x1A reset to ground.
 */

#include "unity.h"
#include "vtparse.h"
#include <string.h>
#include <stdio.h>
#include <stdint.h>

#define MAX_EVENTS  64

/* Local event type enum (mirrors the vtable slot names). */
typedef enum {
    VT_EV_PRINT, VT_EV_C0, VT_EV_ESC, VT_EV_CSI, VT_EV_OSC, VT_EV_DCS
} rec_ev_type_t;

/* Discriminated-union recorded event — only the fields each type carries. */
typedef struct {
    rec_ev_type_t type;
    union {
        struct { const uint32_t *cps; int ncp; }                    as_print;
        struct { uint8_t byte; }                                    as_c0;
        struct { uint8_t intermediate; uint8_t final; }             as_esc;
        struct { uint8_t prefix; uint8_t intermediate; uint8_t final;
                 int32_t params[VTP_PARAMS_MAX]; int nparams;
                 uint32_t colon; }                                   as_csi;
        struct { const uint8_t *osc; int osc_len; }                 as_osc;
        struct { uint8_t prefix; uint8_t intermediate; uint8_t final;
                 int32_t params[VTP_PARAMS_MAX]; int nparams;
                 bool end; bool has_data;
                 char data[VTP_DCS_MAX + 1]; }                       as_dcs;
    };
} recorded_event_t;

static vtparse_t      g_parser;
static recorded_event_t g_events[MAX_EVENTS];
static int            g_event_count;

/* Separate storage for OSC data: the parser reuses its buffer. */
static uint8_t        g_osc_store[MAX_EVENTS][VTP_OSC_MAX + 1];
static int            g_osc_idx;

/* Separate storage for PRINT span data: the parser reuses its print_buf. */
static uint32_t       g_print_store[MAX_EVENTS][VTP_PRINT_BUF];
static int            g_print_idx;

static void rec_print(const uint32_t *cps, int ncp, void *user)
{
    (void)user;
    if (g_event_count >= MAX_EVENTS) return;
    recorded_event_t *e = &g_events[g_event_count++];
    e->type = VT_EV_PRINT;
    memcpy(g_print_store[g_print_idx], cps, (size_t)ncp * sizeof(uint32_t));
    e->as_print.cps = g_print_store[g_print_idx++];
    e->as_print.ncp = ncp;
}
static void rec_c0(uint8_t byte, void *user)
{
    (void)user;
    if (g_event_count >= MAX_EVENTS) return;
    recorded_event_t *e = &g_events[g_event_count++];
    e->type = VT_EV_C0;
    e->as_c0.byte = byte;
}
static void rec_esc(uint8_t intermediate, uint8_t final, void *user)
{
    (void)user;
    if (g_event_count >= MAX_EVENTS) return;
    recorded_event_t *e = &g_events[g_event_count++];
    e->type = VT_EV_ESC;
    e->as_esc.intermediate = intermediate;
    e->as_esc.final = final;
}
static void rec_csi(uint8_t prefix, uint8_t intermediate, uint8_t final,
                    const int32_t *params, int nparams, void *user)
{
    (void)user;
    if (g_event_count >= MAX_EVENTS) return;
    recorded_event_t *e = &g_events[g_event_count++];
    e->type = VT_EV_CSI;
    e->as_csi.prefix = prefix;
    e->as_csi.intermediate = intermediate;
    e->as_csi.final = final;
    e->as_csi.nparams = nparams;
    for (int i = 0; i < nparams && i < VTP_PARAMS_MAX; i++)
        e->as_csi.params[i] = params[i];
    e->as_csi.colon = 0;
    for (int i = 0; i < VTP_PARAMS_MAX; i++)
        if (vtparse_param_colon(&g_parser, i)) e->as_csi.colon |= 1u << i;
}
static void rec_osc(const uint8_t *data, int len, void *user)
{
    (void)user;
    if (g_event_count >= MAX_EVENTS) return;
    recorded_event_t *e = &g_events[g_event_count++];
    e->type = VT_EV_OSC;
    memcpy(g_osc_store[g_osc_idx], data, (size_t)len + 1);
    e->as_osc.osc = g_osc_store[g_osc_idx++];
    e->as_osc.osc_len = len;
}
static void rec_dcs(uint8_t prefix, uint8_t intermediate, uint8_t final,
                    const int32_t *params, int nparams, void *user)
{
    (void)user;
    if (g_event_count >= MAX_EVENTS) return;
    recorded_event_t *e = &g_events[g_event_count++];
    e->type = VT_EV_DCS;
    e->as_dcs.prefix = prefix;
    e->as_dcs.intermediate = intermediate;
    e->as_dcs.final = final;
    e->as_dcs.nparams = nparams;
    for (int i = 0; i < nparams && i < VTP_PARAMS_MAX; i++)
        e->as_dcs.params[i] = params[i];
    const uint8_t *data = NULL;
    int len = 0;
    e->as_dcs.end = vtparse_dcs_end(&g_parser, &data, &len);
    e->as_dcs.has_data = data != NULL;
    e->as_dcs.data[0] = 0;
    if (data) {
        memcpy(e->as_dcs.data, data, (size_t)len);
        e->as_dcs.data[len] = 0;
    }
}

static const vt_callbacks_t g_rec_cb = {
    .print = rec_print, .c0 = rec_c0, .esc = rec_esc,
    .csi   = rec_csi,   .osc = rec_osc, .dcs = rec_dcs,
};

/* Convenience: feed a C string (without null terminator). */
static void feed_str(const char *s)
{
    vtparse_feed(&g_parser, (const uint8_t *)s, strlen(s));
}

/* Convenience: feed a raw byte array. */
static void feed_bytes(const uint8_t *b, size_t n)
{
    vtparse_feed(&g_parser, b, n);
}

void setUp(void)
{
    memset(g_events,      0, sizeof(g_events));
    memset(g_osc_store,   0, sizeof(g_osc_store));
    memset(g_print_store, 0, sizeof(g_print_store));
    g_event_count = 0;
    g_osc_idx     = 0;
    g_print_idx   = 0;
    vtparse_init(&g_parser, &g_rec_cb, NULL);
}

void tearDown(void) {}


void test_c0_bel(void)
{
    uint8_t b = 0x07;
    feed_bytes(&b, 1);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8(0x07, g_events[0].as_c0.byte);
}

void test_c0_bs(void)
{
    uint8_t b = 0x08;
    feed_bytes(&b, 1);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8(0x08, g_events[0].as_c0.byte);
}

void test_c0_lf_cr(void)
{
    uint8_t bs[] = { 0x0A, 0x0D };
    feed_bytes(bs, 2);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8(0x0A, g_events[0].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[1].type);
    TEST_ASSERT_EQUAL_UINT8(0x0D, g_events[1].as_c0.byte);
}

void test_c0_so_si(void)
{
    uint8_t bs[] = { 0x0E, 0x0F };
    feed_bytes(bs, 2);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_UINT8(0x0E, g_events[0].as_c0.byte);
    TEST_ASSERT_EQUAL_UINT8(0x0F, g_events[1].as_c0.byte);
}

void test_del_ignored(void)
{
    /* DEL (0x7F) must produce no event. */
    uint8_t b = 0x7F;
    feed_bytes(&b, 1);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
}

void test_printable_ascii(void)
{
    feed_str("Hi");
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(2, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('H', g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32('i', g_events[0].as_print.cps[1]);
}

void test_esc_D(void)
{
    /* ESC D = IND (index) */
    uint8_t bs[] = { 0x1B, 'D' };
    feed_bytes(bs, 2);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_ESC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('D', g_events[0].as_esc.final);
    TEST_ASSERT_EQUAL_UINT8(0,   g_events[0].as_esc.intermediate);
}

void test_esc_M(void)
{
    /* ESC M = RI (reverse index) */
    uint8_t bs[] = { 0x1B, 'M' };
    feed_bytes(bs, 2);
    TEST_ASSERT_EQUAL_INT(VT_EV_ESC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('M', g_events[0].as_esc.final);
}

void test_esc_7_8(void)
{
    /* ESC 7 = DECSC, ESC 8 = DECRC */
    uint8_t bs[] = { 0x1B, '7', 0x1B, '8' };
    feed_bytes(bs, 4);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('7', g_events[0].as_esc.final);
    TEST_ASSERT_EQUAL_UINT8('8', g_events[1].as_esc.final);
}

void test_esc_eq_gt(void)
{
    /* ESC '=' selects DECKPAM (application keypad); ESC '>' selects DECKPNM
     * (numeric keypad). */
    uint8_t bs[] = { 0x1B, '=', 0x1B, '>' };
    feed_bytes(bs, 4);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('=', g_events[0].as_esc.final);
    TEST_ASSERT_EQUAL_UINT8('>', g_events[1].as_esc.final);
}

void test_esc_with_intermediate(void)
{
    /* ESC ( B = designate G0 as ASCII */
    uint8_t bs[] = { 0x1B, '(', 'B' };
    feed_bytes(bs, 3);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_ESC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('(', g_events[0].as_esc.intermediate);
    TEST_ASSERT_EQUAL_UINT8('B', g_events[0].as_esc.final);
}

void test_esc_charset_dec_special(void)
{
    /* ESC ( 0 = designate G0 as DEC Special Graphics */
    uint8_t bs[] = { 0x1B, '(', '0' };
    feed_bytes(bs, 3);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('(', g_events[0].as_esc.intermediate);
    TEST_ASSERT_EQUAL_UINT8('0', g_events[0].as_esc.final);
}

void test_csi_no_params(void)
{
    /* ESC [ H — cursor home, no params */
    uint8_t bs[] = { 0x1B, '[', 'H' };
    feed_bytes(bs, 3);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('H', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_UINT8(0,   g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_UINT8(0,   g_events[0].as_csi.prefix);
}

void test_csi_one_param(void)
{
    /* ESC [ 5 H — cursor to row 5 */
    uint8_t bs[] = { 0x1B, '[', '5', 'H' };
    feed_bytes(bs, 4);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT8(1, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT32(5, g_events[0].as_csi.params[0]);
}

void test_csi_two_params(void)
{
    /* ESC [ 2 ; 5 H — cursor to row 2, col 5 */
    uint8_t bs[] = { 0x1B, '[', '2', ';', '5', 'H' };
    feed_bytes(bs, 6);
    TEST_ASSERT_EQUAL_UINT8(2, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT32(2, g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(5, g_events[0].as_csi.params[1]);
}

void test_csi_default_first_param(void)
{
    /* ESC [ ; 5 H — first param omitted (default), col = 5 */
    uint8_t bs[] = { 0x1B, '[', ';', '5', 'H' };
    feed_bytes(bs, 5);
    TEST_ASSERT_EQUAL_UINT8(2, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT32(-1, g_events[0].as_csi.params[0]);  /* default */
    TEST_ASSERT_EQUAL_INT32(5,  g_events[0].as_csi.params[1]);
}

void test_csi_default_only(void)
{
    /* ESC [ m — SGR reset, no params at all */
    uint8_t bs[] = { 0x1B, '[', 'm' };
    feed_bytes(bs, 3);
    TEST_ASSERT_EQUAL_UINT8(0, g_events[0].as_csi.nparams);
}

void test_csi_private_question_mark(void)
{
    /* ESC [ ? 2 5 h — DECTCEM set */
    uint8_t bs[] = { 0x1B, '[', '?', '2', '5', 'h' };
    feed_bytes(bs, 6);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('?', g_events[0].as_csi.prefix);
    TEST_ASSERT_EQUAL_UINT8('h', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_INT32(25,  g_events[0].as_csi.params[0]);
}

void test_csi_private_gt(void)
{
    /* ESC [ > 1 m — secondary DA response modifier */
    uint8_t bs[] = { 0x1B, '[', '>', '1', 'm' };
    feed_bytes(bs, 5);
    TEST_ASSERT_EQUAL_UINT8('>', g_events[0].as_csi.prefix);
    TEST_ASSERT_EQUAL_UINT8('m', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_INT32(1,   g_events[0].as_csi.params[0]);
}

void test_csi_intermediate_bang(void)
{
    /* ESC [ ! p — DECSTR (soft terminal reset) */
    uint8_t bs[] = { 0x1B, '[', '!', 'p' };
    feed_bytes(bs, 4);
    TEST_ASSERT_EQUAL_UINT8('!', g_events[0].as_csi.intermediate);
    TEST_ASSERT_EQUAL_UINT8('p', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_UINT8(0,   g_events[0].as_csi.prefix);
}

void test_csi_sub_params_colon(void)
{
    /* ESC [ 3 8 : 2 : 2 5 5 : 0 : 0 m — truecolor fg via sub-params */
    uint8_t bs[] = { 0x1B, '[', '3','8', ':', '2', ':', '2','5','5',
                     ':', '0', ':', '0', 'm' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('m', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_INT32(38,  g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(2,   g_events[0].as_csi.params[1]);
    TEST_ASSERT_EQUAL_INT32(255, g_events[0].as_csi.params[2]);
    TEST_ASSERT_EQUAL_INT32(0,   g_events[0].as_csi.params[3]);
    TEST_ASSERT_EQUAL_INT32(0,   g_events[0].as_csi.params[4]);
}

void test_csi_truecolor_semicolons(void)
{
    /* ESC [ 3 8 ; 2 ; 1 ; 2 ; 3 m — truecolor fg via standard semicolons */
    uint8_t bs[] = { 0x1B, '[', '3','8', ';', '2', ';', '1', ';', '2', ';', '3', 'm' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT32(38, g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(2,  g_events[0].as_csi.params[1]);
    TEST_ASSERT_EQUAL_INT32(1,  g_events[0].as_csi.params[2]);
    TEST_ASSERT_EQUAL_INT32(2,  g_events[0].as_csi.params[3]);
    TEST_ASSERT_EQUAL_INT32(3,  g_events[0].as_csi.params[4]);
    TEST_ASSERT_EQUAL_UINT8(5,  g_events[0].as_csi.nparams);
}

void test_csi_max_params(void)
{
    /* The parser must capture all 16 params. */
    uint8_t bs[] = { 0x1B, '[',
        '1',';','2',';','3',';','4',';','5',';','6',';','7',';','8',';',
        '9',';','1','0',';','1','1',';','1','2',';','1','3',';','1','4',
        ';','1','5',';','1','6', 'm' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_UINT8(16, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT32(1,  g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(16, g_events[0].as_csi.params[15]);
}

void test_csi_malformed_second_private_marker(void)
{
    /* ESC [ ? 2 ? h: a second '?' after digits breaks the sequence, so the
     * parser does not dispatch. */
    uint8_t bs[] = { 0x1B, '[', '?', '2', '?', 'h' };
    feed_bytes(bs, 6);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
}

void test_csi_multiple_sequences(void)
{
    /* Two CSI sequences back-to-back */
    uint8_t bs[] = { 0x1B,'[','1','m', 0x1B,'[','0','m' };
    feed_bytes(bs, 8);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT32(1, g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(0, g_events[1].as_csi.params[0]);
}

void test_osc_bel_terminated(void)
{
    /* ESC ] 0 ; t i t l e BEL */
    uint8_t bs[] = { 0x1B, ']', '0', ';', 't','i','t','l','e', 0x07 };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT16(7, g_events[0].as_osc.osc_len);  /* "0;title" = 7 bytes */
    TEST_ASSERT_EQUAL_UINT8('0', g_events[0].as_osc.osc[0]);
    TEST_ASSERT_EQUAL_UINT8(';', g_events[0].as_osc.osc[1]);
    TEST_ASSERT_EQUAL_UINT8('t', g_events[0].as_osc.osc[2]);
}

void test_osc_st_terminated(void)
{
    /* ESC ] 0 ; H i ESC \ */
    uint8_t bs[] = { 0x1B, ']', '0', ';', 'H','i', 0x1B, '\\' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT16(4, g_events[0].as_osc.osc_len);  /* "0;Hi" */
    TEST_ASSERT_EQUAL_UINT8('H', g_events[0].as_osc.osc[2]);
    TEST_ASSERT_EQUAL_UINT8('i', g_events[0].as_osc.osc[3]);
}

void test_osc_null_terminated(void)
{
    /* OSC buffer is always null-terminated; consumer can use osc as C string */
    uint8_t bs[] = { 0x1B, ']', '2', ';', 'A', 0x07 };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_UINT8(0, g_events[0].as_osc.osc[g_events[0].as_osc.osc_len]);
}

void test_osc_truncation(void)
{
    /* Feed VTP_OSC_MAX + 10 bytes into an OSC string — must not overflow. */
    uint8_t buf[VTP_OSC_MAX + 12];
    buf[0] = 0x1B;
    buf[1] = ']';
    for (int i = 2; i < (int)sizeof(buf) - 1; i++)
        buf[i] = 'X';
    buf[sizeof(buf) - 1] = 0x07;   /* BEL terminator */
    feed_bytes(buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT16(VTP_OSC_MAX, g_events[0].as_osc.osc_len);  /* capped */
}

void test_osc_8bit_st(void)
{
    /* OSC terminated by a STANDALONE 8-bit ST (0x9C) */
    uint8_t bs[] = { 0x1B, ']', '0', ';', 'Z', 0x9C };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT16(3, g_events[0].as_osc.osc_len);  /* "0;Z" */
}

void test_osc_utf8_0x9c_continuation_is_not_st(void)
{
    /* U+2713 contains 0x9C as a continuation byte. */
    uint8_t bs[] = { 0x1B, ']', '2', ';', 0xE2, 0x9C, 0x93, 'A', 0x07 };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    /* The string keeps the codepoint: "2;" + E2 9C 93 + "A". */
    TEST_ASSERT_EQUAL_UINT16(6, g_events[0].as_osc.osc_len);
    TEST_ASSERT_EQUAL_STRING("2;\xe2\x9c\x93" "A",
                             (const char *)g_events[0].as_osc.osc);
}

void test_osc_keeps_utf8_at_every_feed_split(void)
{
    /* U+00E9 (2 bytes), U+2713 (3 bytes) and ASCII around them. */
    static const char s[] = "\x1b]9;caf\xc3\xa9 \xe2\x9c\x93 ok\x07";
    const size_t len = sizeof(s) - 1;
    for (size_t split = 0; split <= len; split++) {
        setUp();
        vtparse_feed(&g_parser, (const uint8_t *)s, split);
        vtparse_feed(&g_parser, (const uint8_t *)s + split, len - split);
        TEST_ASSERT_EQUAL_INT(1, g_event_count);
        TEST_ASSERT_EQUAL_STRING("9;caf\xc3\xa9 \xe2\x9c\x93 ok",
                                 (const char *)g_events[0].as_osc.osc);
    }
}

void test_osc_astral_codepoint_becomes_replacement(void)
{
    /* U+1F600 is beyond the BMP: the string carries U+FFFD instead. */
    feed_str("\x1b]9;a\xf0\x9f\x98\x80" "b\x07");
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_STRING("9;a\xef\xbf\xbd" "b",
                             (const char *)g_events[0].as_osc.osc);
}

void test_osc_drops_c1_codepoints(void)
{
    /* U+009B (CSI as a C1 control) must not survive into the string. */
    feed_str("\x1b]9;a\xc2\x9b" "b\x07");
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_STRING("9;ab", (const char *)g_events[0].as_osc.osc);
}

void test_osc_truncates_on_a_codepoint_boundary(void)
{
    /* Two bytes of room remain when a 3-byte codepoint arrives. It does
     * not fit, and nothing after it may slip into the gap. */
    uint8_t buf[VTP_OSC_MAX + 16];
    size_t n = 0;
    buf[n++] = 0x1B; buf[n++] = ']';
    for (int i = 0; i < VTP_OSC_MAX - 2; i++) buf[n++] = 'X';
    buf[n++] = 0xE2; buf[n++] = 0x9C; buf[n++] = 0x93;
    buf[n++] = 'Y'; buf[n++] = 'Z';
    buf[n++] = 0x07;
    feed_bytes(buf, n);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT16(VTP_OSC_MAX - 2, g_events[0].as_osc.osc_len);
    TEST_ASSERT_EQUAL_UINT8('X',
        g_events[0].as_osc.osc[g_events[0].as_osc.osc_len - 1]);
}

void test_osc_truncation_does_not_carry_into_the_next_string(void)
{
    uint8_t buf[VTP_OSC_MAX + 12];
    buf[0] = 0x1B; buf[1] = ']';
    for (int i = 2; i < (int)sizeof(buf) - 1; i++) buf[i] = 'X';
    buf[sizeof(buf) - 1] = 0x07;
    feed_bytes(buf, sizeof(buf));
    feed_str("\x1b]2;next\x07");
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_STRING("2;next", (const char *)g_events[1].as_osc.osc);
}

void test_osc_utf8_then_standalone_0x9c_still_terminates(void)
{
    /* A standalone 0x9C after a COMPLETE UTF-8 sequence is still an ST. */
    uint8_t bs[] = { 0x1B, ']', '2', ';', 0xE2, 0x9C, 0x93, 0x9C };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    TEST_ASSERT_EQUAL_STRING("2;\xe2\x9c\x93",
                             (const char *)g_events[0].as_osc.osc);
}

void test_utf8_inside_csi_cannot_terminate_or_leak(void)
{
    /* U+2713 inside a CSI: its 0x9C must not act as ST; the CSI completes. */
    uint8_t bs[] = { 0x1B, '[', '3', 0xE2, 0x9C, 0x93, 'm' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('m', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT32(3, g_events[0].as_csi.params[0]);
}

void test_utf8_inside_esc_is_discarded(void)
{
    uint8_t bs[] = { 0x1B, 0xE2, 0x9C, 0x93, '[', '3', 'm' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[0].type);
    TEST_ASSERT_EQUAL_INT32(3, g_events[0].as_csi.params[0]);
}

void test_utf8_overlong_3byte_and_4byte_replaced(void)
{
    /* E0 80 9B would decode to 0x1B and F0 80 80 87 to 0x07: both overlong,
     * both U+FFFD. The shortest valid 3-byte form E0 A0 80 still decodes. */
    uint8_t bs[] = { 0xE0, 0x80, 0x9B, 0xF0, 0x80, 0x80, 0x87, 0xE0, 0xA0, 0x80 };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(3, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_HEX32(0xFFFD, g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_HEX32(0xFFFD, g_events[0].as_print.cps[1]);
    TEST_ASSERT_EQUAL_HEX32(0x0800, g_events[0].as_print.cps[2]);
}

void test_c0_executes_inside_csi(void)
{
    /* LF mid-CSI executes and the sequence continues (dec_ansi_parser). */
    uint8_t bs[] = { 0x1B, '[', '3', 0x0A, '1', 'm' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8(0x0A, g_events[0].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[1].type);
    TEST_ASSERT_EQUAL_INT32(31, g_events[1].as_csi.params[0]);
}

void test_c0_executes_inside_esc(void)
{
    uint8_t bs[] = { 0x1B, 0x0D, '(', '0' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8(0x0D, g_events[0].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_ESC, g_events[1].type);
    TEST_ASSERT_EQUAL_UINT8('(', g_events[1].as_esc.intermediate);
    TEST_ASSERT_EQUAL_UINT8('0', g_events[1].as_esc.final);
}

void test_c0_ignored_inside_strings(void)
{
    /* OSC and DCS passthrough swallow C0 (BEL ends the OSC); no C0 events. */
    uint8_t bs[] = { 0x1B, ']', '2', ';', 'a', 0x0A, 'b', 0x07,
                     0x1B, 'P', 'q', 0x0D, 'x', 0x1B, '\\' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(3, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_OSC, g_events[0].type);
    TEST_ASSERT_EQUAL_STRING("2;ab", (const char *)g_events[0].as_osc.osc);
    TEST_ASSERT_EQUAL_INT(VT_EV_DCS, g_events[1].type);
    TEST_ASSERT_EQUAL_INT(VT_EV_DCS, g_events[2].type);
}

void test_esc_intermediate_st_closes_dcs_and_sos(void)
{
    /* ESC SP \ after DCS unhooks it; after SOS the parser drops it silently. */
    uint8_t bs[] = { 0x1B, 'P', 'q', 'x', 0x1B, ' ', 0x5C,
                     0x1B, 'X', 'x', 0x1B, ' ', 0x5C, 'Z' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(3, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_DCS, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('q', g_events[0].as_dcs.final);
    TEST_ASSERT_EQUAL_INT(VT_EV_DCS, g_events[1].type);
    TEST_ASSERT_EQUAL_UINT8(0x5C, g_events[1].as_dcs.final);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[2].type);
    TEST_ASSERT_EQUAL_HEX32('Z', g_events[2].as_print.cps[0]);
}

void test_dcs_hook_emitted(void)
{
    /* ESC P q … ESC \ — tmux-style passthrough shell */
    uint8_t bs[] = { 0x1B, 'P', 'q', 'a','b','c', 0x1B, '\\' };
    feed_bytes(bs, sizeof(bs));
    /* Phase 1: DCS hook fires on the final byte ('q') */
    TEST_ASSERT_GREATER_OR_EQUAL(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_DCS, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('q', g_events[0].as_dcs.final);
}

/* ':' opens a sub-parameter slot; ';' does not. */
void test_csi_colon_slots(void)
{
    feed_str("\x1b[38:2::1:2:3;4m");
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(7, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_HEX32(0x3Eu, g_events[0].as_csi.colon);
    TEST_ASSERT_EQUAL_INT(-1, g_events[0].as_csi.params[2]);
    TEST_ASSERT_EQUAL_INT(3,  g_events[0].as_csi.params[5]);
    feed_str("\x1b[1;2m");
    TEST_ASSERT_EQUAL_HEX32(0u, g_events[1].as_csi.colon);
}

/* The ST event carries the data; the hook event does not. */
void test_dcs_data_at_st(void)
{
    feed_str("\x1bP+q5463;524742\x1b\\");
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_FALSE(g_events[0].as_dcs.end);
    TEST_ASSERT_EQUAL_UINT8('+', g_events[0].as_dcs.intermediate);
    TEST_ASSERT_EQUAL_UINT8('q', g_events[0].as_dcs.final);
    TEST_ASSERT_TRUE(g_events[1].as_dcs.end);
    TEST_ASSERT_EQUAL_STRING("5463;524742", g_events[1].as_dcs.data);
    /* 0x9C ends it the same way. */
    uint8_t c1[] = { 0x1B, 'P', '$', 'q', 'm', 0x9C };
    feed_bytes(c1, sizeof c1);
    TEST_ASSERT_EQUAL_INT(4, g_event_count);
    TEST_ASSERT_TRUE(g_events[3].as_dcs.end);
    TEST_ASSERT_EQUAL_STRING("m", g_events[3].as_dcs.data);
}

/* Data past VTP_DCS_MAX drops the whole string. */
void test_dcs_overflow_drops_data(void)
{
    uint8_t buf[VTP_DCS_MAX + 8];
    size_t n = 0;
    buf[n++] = 0x1B; buf[n++] = 'P'; buf[n++] = 'q';
    while (n < sizeof buf - 2) buf[n++] = 'X';
    buf[n++] = 0x1B; buf[n++] = '\\';
    feed_bytes(buf, n);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_TRUE(g_events[1].as_dcs.end);
    TEST_ASSERT_FALSE(g_events[1].as_dcs.has_data);
}

/* A DCS that never hooked, or one cut by CAN or another ESC, sends no
 * ST event. */
void test_dcs_without_hook_has_no_end(void)
{
    uint8_t bs[] = { 0x1B, 'P', '1', ':', 'x', 0x1B, '\\',     /* ignored */
                     0x1B, 'P', '+', 0x1B, '\\',               /* no final */
                     0x1B, 'P', 'q', 'a', 0x18,                /* CAN */
                     0x1B, 'P', 'q', 'b', 0x1B, '7' };         /* ESC 7 */
    feed_bytes(bs, sizeof bs);
    for (int i = 0; i < g_event_count; i++)
        if (g_events[i].type == VT_EV_DCS)
            TEST_ASSERT_FALSE(g_events[i].as_dcs.end);
}

void test_dcs_no_crash_on_data(void)
{
    /* Feed a long DCS string and verify no crash or stray events. */
    uint8_t buf[64];
    buf[0] = 0x1B;
    buf[1] = 'P';
    buf[2] = 'q';                  /* final → DCS hook */
    for (int i = 3; i < 62; i++)
        buf[i] = 'X';              /* passthrough data */
    buf[62] = 0x1B;
    buf[63] = '\\';                /* ST */
    feed_bytes(buf, sizeof(buf));
    /* Must have finished in GROUND state — a subsequent printable is visible */
    g_event_count = 0;
    feed_str("A");
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A', g_events[0].as_print.cps[0]);
}

void test_utf8_2byte(void)
{
    /* é encodes as U+00E9, emitted as UTF-8 bytes 0xC3 0xA9. */
    uint8_t bs[] = { 0xC3, 0xA9 };
    feed_bytes(bs, 2);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0x00E9u, g_events[0].as_print.cps[0]);
}

void test_utf8_3byte(void)
{
    /* ╔ = U+2554 → 0xE2 0x95 0x94 */
    uint8_t bs[] = { 0xE2, 0x95, 0x94 };
    feed_bytes(bs, 3);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0x2554u, g_events[0].as_print.cps[0]);
}

void test_utf8_4byte_printed_whole(void)
{
    /* U+1F600 (an SMP emoji) reaches print intact: tsm needs it for the
     * width. The highest code point U+10FFFF does too. */
    uint8_t bs[] = { 0xF0, 0x9F, 0x98, 0x80, 0xF4, 0x8F, 0xBF, 0xBF };
    feed_bytes(bs, sizeof bs);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(2, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0x1F600u, g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32(0x10FFFFu, g_events[0].as_print.cps[1]);
}

void test_utf8_split_across_feeds(void)
{
    /* Feed é in two separate calls: first byte, then second byte. */
    uint8_t b1[] = { 0xC3 };
    uint8_t b2[] = { 0xA9 };
    feed_bytes(b1, 1);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);  /* incomplete */
    feed_bytes(b2, 1);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0x00E9u, g_events[0].as_print.cps[0]);
}

void test_utf8_3byte_split_three_feeds(void)
{
    /* Feed ╔ one byte at a time. */
    uint8_t bs[] = { 0xE2, 0x95, 0x94 };
    vtparse_feed(&g_parser, &bs[0], 1);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
    vtparse_feed(&g_parser, &bs[1], 1);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
    vtparse_feed(&g_parser, &bs[2], 1);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0x2554u, g_events[0].as_print.cps[0]);
}

void test_csi_params_split_across_feeds(void)
{
    /* Truecolor SGR split mid-parameter: the CSI param fast path must
     * carry the partial accumulator across feed boundaries. */
    const char *a = "\x1b[38;2;10;2";
    const char *b = "0;30m";
    feed_bytes((const uint8_t *)a, strlen(a));
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
    feed_bytes((const uint8_t *)b, strlen(b));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('m', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_UINT8(5, g_events[0].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT32(38, g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(2,  g_events[0].as_csi.params[1]);
    TEST_ASSERT_EQUAL_INT32(10, g_events[0].as_csi.params[2]);
    TEST_ASSERT_EQUAL_INT32(20, g_events[0].as_csi.params[3]);
    TEST_ASSERT_EQUAL_INT32(30, g_events[0].as_csi.params[4]);
}

void test_utf8_stray_continuation(void)
{
    /* 0x80 alone (continuation without lead) → U+FFFD */
    uint8_t b = 0x80;
    feed_bytes(&b, 1);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0xFFFDu, g_events[0].as_print.cps[0]);
}

void test_utf8_invalid_overlong_c0(void)
{
    /* 0xC0 0x80 would encode U+0000 as overlong → both bytes → U+FFFD */
    uint8_t bs[] = { 0xC0, 0x80 };
    feed_bytes(bs, 2);
    /* 0xC0 invalid lead → U+FFFD; 0x80 stray continuation → U+FFFD
     * Both buffered then flushed as a single 2-codepoint span. */
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(2, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0xFFFDu, g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32(0xFFFDu, g_events[0].as_print.cps[1]);
}

void test_utf8_interrupted_by_esc(void)
{
    /* Start a 3-byte sequence, then send ESC [ A — parser should recover. */
    uint8_t lead[] = { 0xE2 };            /* start of ╔ */
    uint8_t csi[]  = { 0x1B, '[', 'A' }; /* ESC [ A = CUU 1 */
    feed_bytes(lead, 1);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
    feed_bytes(csi, 3);
    /* The incomplete UTF-8 emits U+FFFD (flushed before ESC), then CSI. */
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0xFFFDu, g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[1].type);
    TEST_ASSERT_EQUAL_UINT8('A', g_events[1].as_csi.final);
}

void test_utf8_mixed_ascii_and_multibyte(void)
{
    /* "A" é "B" — all buffered into one span */
    uint8_t bs[] = { 'A', 0xC3, 0xA9, 'B' };
    feed_bytes(bs, 4);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(3, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32(0x00E9u, g_events[0].as_print.cps[1]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[2]);
}

void test_utf8_state_persists_across_writes(void)
{
    /* Feed a 3-byte sequence byte-by-byte via separate vtparse_feed calls. */
    /* Я encodes as U+042F, emitted as UTF-8 bytes 0xD0 0xAF. */
    uint8_t b0[] = { 0xD0 };
    uint8_t b1[] = { 0xAF };
    vtparse_feed(&g_parser, b0, 1);
    TEST_ASSERT_EQUAL_INT(0, g_event_count);
    vtparse_feed(&g_parser, b1, 1);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32(0x042Fu, g_events[0].as_print.cps[0]);
}

void test_fastpath_run_multi_flush(void)
{
    /* 100 printable bytes in one feed: buffer fills at 64 and flushes
     * mid-run. The trailing flush emits the remaining 36 as a second
     * span. */
    uint8_t bs[100];
    for (int i = 0; i < 100; i++)
        bs[i] = (uint8_t)('A' + (i % 26));
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(64, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[1].type);
    TEST_ASSERT_EQUAL_INT(36, g_events[1].as_print.ncp);
    for (int i = 0; i < 64; i++)
        TEST_ASSERT_EQUAL_UINT32(bs[i], g_events[0].as_print.cps[i]);
    for (int i = 0; i < 36; i++)
        TEST_ASSERT_EQUAL_UINT32(bs[64 + i], g_events[1].as_print.cps[i]);
}

void test_fastpath_run_exactly_64(void)
{
    /* Exactly VTP_PRINT_BUF bytes fills the buffer with no mid-loop flush
     * (the full check is before the store); only the trailing flush emits
     * it, as a single span. */
    uint8_t bs[VTP_PRINT_BUF];
    for (int i = 0; i < VTP_PRINT_BUF; i++)
        bs[i] = (uint8_t)('a' + (i % 26));
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VTP_PRINT_BUF, g_events[0].as_print.ncp);
    for (int i = 0; i < VTP_PRINT_BUF; i++)
        TEST_ASSERT_EQUAL_UINT32(bs[i], g_events[0].as_print.cps[i]);
}

void test_fastpath_interrupted_by_esc(void)
{
    /* Run, CSI sequence, run — the scanner must stop exactly at ESC. */
    uint8_t bs[] = { 'A','A','A','A', 0x1B,'[','A', 'B','B','B','B' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(3, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(4, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A', g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[1].type);
    TEST_ASSERT_EQUAL_UINT8('A', g_events[1].as_csi.final);
    TEST_ASSERT_EQUAL_UINT8(0,   g_events[1].as_csi.nparams);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[2].type);
    TEST_ASSERT_EQUAL_INT(4, g_events[2].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('B', g_events[2].as_print.cps[0]);
}

void test_fastpath_interrupted_by_utf8(void)
{
    /* Run, UTF-8 lead+continuation, run: all land in one span, since nothing
     * crosses a flush boundary (mirrors test_utf8_mixed_ascii_and_multibyte). */
    uint8_t bs[] = { 'A','A','A', 0xC3,0xA9, 'B','B','B' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(7, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[1]);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[2]);
    TEST_ASSERT_EQUAL_UINT32(0x00E9u, g_events[0].as_print.cps[3]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[4]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[5]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[6]);
}

void test_fastpath_interrupted_by_del(void)
{
    /* DEL breaks the scan but is itself silently dropped. No flush happens,
     * so bytes on either side land in the same span. This matches per-byte
     * st_ground, which does not flush on 0x7F. */
    uint8_t bs[] = { 'A','A','A', 0x7F, 'B','B','B' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(6, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A', g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32('A', g_events[0].as_print.cps[1]);
    TEST_ASSERT_EQUAL_UINT32('A', g_events[0].as_print.cps[2]);
    TEST_ASSERT_EQUAL_UINT32('B', g_events[0].as_print.cps[3]);
    TEST_ASSERT_EQUAL_UINT32('B', g_events[0].as_print.cps[4]);
    TEST_ASSERT_EQUAL_UINT32('B', g_events[0].as_print.cps[5]);
}

void test_fastpath_interrupted_by_c1(void)
{
    /* 0x9B (C1) in GROUND is not a recognised UTF-8 lead → U+FFFD, no
     * flush; same single-span behaviour as any other unrecognised high
     * byte. */
    uint8_t bs[] = { 'A','A','A', 0x9B, 'B','B','B' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(7, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[1]);
    TEST_ASSERT_EQUAL_UINT32('A',     g_events[0].as_print.cps[2]);
    TEST_ASSERT_EQUAL_UINT32(0xFFFDu, g_events[0].as_print.cps[3]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[4]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[5]);
    TEST_ASSERT_EQUAL_UINT32('B',     g_events[0].as_print.cps[6]);
}

void test_fastpath_cr_lf_separated_runs(void)
{
    /* CR/LF each flush the current span and emit their own C0 event. */
    uint8_t bs[] = { 'A','A','A', 0x0D, 0x0A,
                     'B','B','B', 0x0D, 0x0A,
                     'C','C','C' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(7, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(3, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A', g_events[0].as_print.cps[0]);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[1].type);
    TEST_ASSERT_EQUAL_UINT8(0x0D, g_events[1].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[2].type);
    TEST_ASSERT_EQUAL_UINT8(0x0A, g_events[2].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[3].type);
    TEST_ASSERT_EQUAL_INT(3, g_events[3].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('B', g_events[3].as_print.cps[0]);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[4].type);
    TEST_ASSERT_EQUAL_UINT8(0x0D, g_events[4].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0, g_events[5].type);
    TEST_ASSERT_EQUAL_UINT8(0x0A, g_events[5].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[6].type);
    TEST_ASSERT_EQUAL_INT(3, g_events[6].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('C', g_events[6].as_print.cps[0]);
}

void test_esc_interrupts_csi(void)
{
    /* Start a CSI, interrupt with ESC, then complete a new ESC sequence.
     * The partial CSI must be silently abandoned. */
    uint8_t bs[] = { 0x1B, '[', '1', '2',  /* partial CSI */
                     0x1B, 'M' };            /* ESC M = RI */
    feed_bytes(bs, 6);
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_ESC, g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8('M', g_events[0].as_esc.final);
}

void test_0x18_resets_to_ground(void)
{
    /* 0x18 (CAN) anywhere → execute C0 + return to GROUND */
    uint8_t bs[] = { 0x1B, '[', '5',  /* partial CSI */
                     0x18,             /* CAN: cancel */
                     'A' };            /* printable in GROUND */
    feed_bytes(bs, 5);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_C0,    g_events[0].type);
    TEST_ASSERT_EQUAL_UINT8(0x18,      g_events[0].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[1].type);
    TEST_ASSERT_EQUAL_INT(1, g_events[1].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('A',      g_events[1].as_print.cps[0]);
}

void test_0x1a_resets_to_ground(void)
{
    /* 0x1A (SUB) anywhere → execute C0 + return to GROUND */
    uint8_t bs[] = { 0x1B, '[', 0x1A, 'B' };
    feed_bytes(bs, 4);
    TEST_ASSERT_EQUAL_INT(2, g_event_count);
    TEST_ASSERT_EQUAL_UINT8(0x1A, g_events[0].as_c0.byte);
    TEST_ASSERT_EQUAL_INT(1, g_events[1].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('B', g_events[1].as_print.cps[0]);
}

void test_csi_ignore_returns_to_ground(void)
{
    /* Malformed CSI should not leave parser stuck.  Next sequence works. */
    uint8_t bs[] = { 0x1B, '[', '1', '?', 'h',
                     0x1B, '[', '2', 'J' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_UINT8('J', g_events[0].as_csi.final);
    TEST_ASSERT_EQUAL_INT32(2,   g_events[0].as_csi.params[0]);
}

void test_sos_pm_apc_ignored_until_st(void)
{
    /* SOS string content must not produce events; text after ST does. */
    uint8_t bs[] = { 0x1B, 'X',
                     'j','u','n','k',
                     0x1B, '\\',
                     'Z' };
    feed_bytes(bs, sizeof(bs));
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[0].type);
    TEST_ASSERT_EQUAL_INT(1, g_events[0].as_print.ncp);
    TEST_ASSERT_EQUAL_UINT32('Z', g_events[0].as_print.cps[0]);
}

void test_numeric_parameter_saturates(void)
{
    feed_str("\x1b[2147483648;999999999999999999999999999999m");
    TEST_ASSERT_EQUAL_INT(1, g_event_count);
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, g_events[0].as_csi.params[0]);
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, g_events[0].as_csi.params[1]);
}

void test_csi_extra_intermediates_are_ignored_across_feeds(void)
{
    const char seq[] = "\x1b[!\"p\x1b[!pX";
    for (size_t split = 0; split < sizeof(seq); split++) {
        setUp();
        vtparse_feed(&g_parser, (const uint8_t *)seq, split);
        vtparse_feed(&g_parser, (const uint8_t *)seq + split,
                     sizeof(seq) - 1 - split);
        TEST_ASSERT_EQUAL_INT(2, g_event_count);
        TEST_ASSERT_EQUAL_INT(VT_EV_CSI, g_events[0].type);
        TEST_ASSERT_EQUAL_UINT8('!', g_events[0].as_csi.intermediate);
        TEST_ASSERT_EQUAL_UINT8('p', g_events[0].as_csi.final);
        TEST_ASSERT_EQUAL_INT(VT_EV_PRINT, g_events[1].type);
        TEST_ASSERT_EQUAL_UINT32('X', g_events[1].as_print.cps[0]);
    }
}

/* Long OSC buffer (OSC 7501) */

static uint8_t g_long_buf[1000 + 1];
static int     g_long_len, g_long_hits;
static bool    g_long_cut;
static uint8_t g_long_last;

static void long_osc(const uint8_t *data, int len, void *user)
{
    vtparse_t *p = user;
    g_long_hits++;
    g_long_len  = len;
    g_long_cut  = vtparse_osc_cut(p);
    g_long_last = len > 0 ? data[len - 1] : 0;
    TEST_ASSERT_EQUAL_UINT8(0, data[len]);
}

static void long_setup(void)
{
    vt_callbacks_t cb = g_rec_cb;
    cb.osc = long_osc;
    vtparse_init(&g_parser, &cb, &g_parser);
    vtparse_set_long_osc(&g_parser, g_long_buf, 1000, "7501;");
    g_long_hits = 0;
}

/* "\x1b]" + head + n x 'a' + 'Z' + BEL */
static size_t long_string(char *out, const char *head, int n)
{
    size_t k = (size_t)sprintf(out, "\x1b]%s", head);
    memset(out + k, 'a', (size_t)n);
    k += (size_t)n;
    out[k++] = 'Z';
    out[k++] = '\x07';
    return k;
}

void test_osc_long_prefix_collects_past_the_short_limit(void)
{
    static char s[1200];
    const size_t n = long_string(s, "7501;", 600);
    for (size_t split = 0; split <= n; split += (split < 12 ? 1 : 97)) {
        long_setup();
        feed_bytes((const uint8_t *)s, split);
        feed_bytes((const uint8_t *)s + split, n - split);
        TEST_ASSERT_EQUAL_INT(1, g_long_hits);
        TEST_ASSERT_EQUAL_INT(5 + 600 + 1, g_long_len);
        TEST_ASSERT_EQUAL_UINT8('Z', g_long_last);
        TEST_ASSERT_FALSE(g_long_cut);
    }
}

void test_osc_long_buffer_reports_its_own_cut(void)
{
    static char s[1200];
    long_setup();
    feed_bytes((const uint8_t *)s, long_string(s, "7501;", 1100));
    TEST_ASSERT_EQUAL_INT(1, g_long_hits);
    TEST_ASSERT_EQUAL_INT(1000, g_long_len);
    TEST_ASSERT_TRUE(g_long_cut);
}

void test_osc_other_numbers_keep_the_short_limit(void)
{
    static char s[1200];
    const char *heads[] = { "75012;", "7501", "2;", "750;" };
    for (size_t i = 0; i < sizeof heads / sizeof *heads; i++) {
        long_setup();
        feed_bytes((const uint8_t *)s, long_string(s, heads[i], 600));
        TEST_ASSERT_EQUAL_INT(1, g_long_hits);
        TEST_ASSERT_EQUAL_INT(VTP_OSC_MAX, g_long_len);
        TEST_ASSERT_TRUE(g_long_cut);
    }
}

void test_osc_after_a_long_string_returns_to_the_short_buffer(void)
{
    static char s[1200];
    long_setup();
    feed_bytes((const uint8_t *)s, long_string(s, "7501;", 300));
    TEST_ASSERT_EQUAL_INT(306, g_long_len);
    feed_bytes((const uint8_t *)s, long_string(s, "2;", 300));
    TEST_ASSERT_EQUAL_INT(VTP_OSC_MAX, g_long_len);
    TEST_ASSERT_TRUE(g_long_cut);
}

void test_osc_short_buffer_cut_is_reported(void)
{
    static char s[400];
    long_setup();
    feed_bytes((const uint8_t *)s, long_string(s, "2;", 100));
    TEST_ASSERT_FALSE(g_long_cut);
    feed_bytes((const uint8_t *)s, long_string(s, "2;", 300));
    TEST_ASSERT_TRUE(g_long_cut);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_csi_extra_intermediates_are_ignored_across_feeds);
    RUN_TEST(test_numeric_parameter_saturates);

    /* C0 controls */
    RUN_TEST(test_c0_bel);
    RUN_TEST(test_c0_bs);
    RUN_TEST(test_c0_lf_cr);
    RUN_TEST(test_c0_so_si);
    RUN_TEST(test_del_ignored);

    RUN_TEST(test_printable_ascii);

    /* ESC sequences */
    RUN_TEST(test_esc_D);
    RUN_TEST(test_esc_M);
    RUN_TEST(test_esc_7_8);
    RUN_TEST(test_esc_eq_gt);
    RUN_TEST(test_esc_with_intermediate);
    RUN_TEST(test_esc_charset_dec_special);

    /* CSI */
    RUN_TEST(test_csi_no_params);
    RUN_TEST(test_csi_one_param);
    RUN_TEST(test_csi_two_params);
    RUN_TEST(test_csi_default_first_param);
    RUN_TEST(test_csi_default_only);
    RUN_TEST(test_csi_private_question_mark);
    RUN_TEST(test_csi_private_gt);
    RUN_TEST(test_csi_intermediate_bang);
    RUN_TEST(test_csi_sub_params_colon);
    RUN_TEST(test_csi_truecolor_semicolons);
    RUN_TEST(test_csi_max_params);
    RUN_TEST(test_csi_malformed_second_private_marker);
    RUN_TEST(test_csi_multiple_sequences);

    /* OSC */
    RUN_TEST(test_osc_bel_terminated);
    RUN_TEST(test_osc_st_terminated);
    RUN_TEST(test_osc_null_terminated);
    RUN_TEST(test_osc_truncation);
    RUN_TEST(test_osc_8bit_st);
    RUN_TEST(test_osc_utf8_0x9c_continuation_is_not_st);
    RUN_TEST(test_osc_keeps_utf8_at_every_feed_split);
    RUN_TEST(test_osc_astral_codepoint_becomes_replacement);
    RUN_TEST(test_osc_drops_c1_codepoints);
    RUN_TEST(test_osc_truncates_on_a_codepoint_boundary);
    RUN_TEST(test_osc_truncation_does_not_carry_into_the_next_string);
    RUN_TEST(test_osc_utf8_then_standalone_0x9c_still_terminates);
    RUN_TEST(test_osc_long_prefix_collects_past_the_short_limit);
    RUN_TEST(test_osc_long_buffer_reports_its_own_cut);
    RUN_TEST(test_osc_other_numbers_keep_the_short_limit);
    RUN_TEST(test_osc_after_a_long_string_returns_to_the_short_buffer);
    RUN_TEST(test_osc_short_buffer_cut_is_reported);
    RUN_TEST(test_utf8_inside_csi_cannot_terminate_or_leak);
    RUN_TEST(test_utf8_inside_esc_is_discarded);
    RUN_TEST(test_utf8_overlong_3byte_and_4byte_replaced);
    RUN_TEST(test_c0_executes_inside_csi);
    RUN_TEST(test_c0_executes_inside_esc);
    RUN_TEST(test_c0_ignored_inside_strings);
    RUN_TEST(test_esc_intermediate_st_closes_dcs_and_sos);

    /* DCS */
    RUN_TEST(test_dcs_hook_emitted);
    RUN_TEST(test_dcs_no_crash_on_data);
    RUN_TEST(test_csi_colon_slots);
    RUN_TEST(test_dcs_data_at_st);
    RUN_TEST(test_dcs_overflow_drops_data);
    RUN_TEST(test_dcs_without_hook_has_no_end);

    /* UTF-8 */
    RUN_TEST(test_utf8_2byte);
    RUN_TEST(test_utf8_3byte);
    RUN_TEST(test_utf8_4byte_printed_whole);
    RUN_TEST(test_utf8_split_across_feeds);
    RUN_TEST(test_utf8_3byte_split_three_feeds);
    RUN_TEST(test_csi_params_split_across_feeds);
    RUN_TEST(test_utf8_stray_continuation);
    RUN_TEST(test_utf8_invalid_overlong_c0);
    RUN_TEST(test_utf8_interrupted_by_esc);
    RUN_TEST(test_utf8_mixed_ascii_and_multibyte);
    RUN_TEST(test_utf8_state_persists_across_writes);

    /* GROUND fast-path run scanner */
    RUN_TEST(test_fastpath_run_multi_flush);
    RUN_TEST(test_fastpath_run_exactly_64);
    RUN_TEST(test_fastpath_interrupted_by_esc);
    RUN_TEST(test_fastpath_interrupted_by_utf8);
    RUN_TEST(test_fastpath_interrupted_by_del);
    RUN_TEST(test_fastpath_interrupted_by_c1);
    RUN_TEST(test_fastpath_cr_lf_separated_runs);

    /* State recovery */
    RUN_TEST(test_esc_interrupts_csi);
    RUN_TEST(test_0x18_resets_to_ground);
    RUN_TEST(test_0x1a_resets_to_ground);
    RUN_TEST(test_csi_ignore_returns_to_ground);
    RUN_TEST(test_sos_pm_apc_ignored_until_st);

    return UNITY_END();
}
