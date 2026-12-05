/*
 * mosh_ssp.c — client side of SSP (docs/mosh.md, "SSP" and "Screens").
 *
 * Receive: open, join, inflate and decode. Then apply the diff to the
 * work tsm and save the result into the snapshot ring.
 * Send: the keystroke log. Each sent state is a position in the log, so
 * a diff is a byte range of it.
 */
#include "mosh_ssp.h"
#include "mosh_ocb.h"
#include "mosh_pb.h"
#include "mosh_wire.h"
#include "mosh_zlib.h"
#include "esp_heap_caps.h"
#include "psa/crypto.h"
#include <string.h>

#define SEND_INTERVAL_MIN   20u
#define SEND_INTERVAL_MAX  250u
#define ACK_INTERVAL      3000u
#define ACK_DELAY          100u
#define SEND_MINDELAY        1u
#define ACTIVE_RETRY     10000u
#define SHUTDOWN_TRIES      16
#define RTO_MIN             50u
#define RTO_MAX           1000u
#define TS_HOLD_MAX       1000u
#define RTT_SAMPLE_MAX    5000u
#define SENT_MAX            32
#define CHAFF_MAX           16
#define NEVER          UINT64_MAX
#define NUM_SHUTDOWN   UINT64_MAX

enum { REC_KEYS = 'K', REC_RESIZE = 'R' };
#define REC_HDR 3

typedef struct {
    uint64_t num;
    bool     used;
    bool     acked;             /* named as ack_num in a packet we sent */
    uint32_t bells;             /* bells rung on the way to this state  */
    uint64_t echo_ack;          /* our newest state the server echoed   */
    uint8_t *snap;
} slot_t;

typedef struct {
    uint64_t num;
    uint64_t ts;
    uint64_t end;               /* log position: the state is log[0, end) */
} sent_t;

struct mosh_ssp {
    mosh_ssp_cfg_t   cfg;
    mosh_ssp_state_t state;
    mosh_ssp_err_t   err;
    mosh_ssp_stats_t st;

    mosh_ocb_t      *ocb;
    bool             ocb_ready;
    uint64_t         seq_out;
    uint64_t         seq_in_next;
    int32_t          saved_ts;           /* -1: none */
    uint64_t         saved_ts_at;
    float            srtt, rttvar;
    bool             rtt_hit;

    /* receive */
    mosh_frag_asm_t  fasm;
    uint8_t         *frag_buf;
    uint8_t         *raw;                /* inflate output */
    void            *tinfl;
    tsm_t           *work;
    uint64_t         work_num;
    uint32_t         work_bells;         /* slot_t.bells of work_num */
    uint64_t         work_echo;          /* slot_t.echo_ack of work_num */
    bool             fed_bell;           /* the diff now applied rang */
    tsm_bell_fn_t    bell_fn;
    void            *bell_user;
    size_t           snap_size;
    slot_t          *slots;
    int              newest;             /* slot index */
    uint64_t         throwaway;
    uint32_t         screen_gen;
    uint64_t         ack_num;
    uint64_t         last_ack_sent;
    bool             ack_now;
    bool             pending_data_ack;
    uint64_t         last_heard;

    /* send */
    uint8_t         *log;
    size_t           log_cap;
    uint64_t         log_base, log_end;
    sent_t           sent[SENT_MAX + 1];
    int              n_sent;
    int              assumed;
    uint64_t         next_ack, next_send, mindelay;
    int              shutdown_tries;
    uint64_t         shutdown_start;
    uint64_t         frag_id;
    uint8_t         *keybuf, *diff, *inst, *zbuf;
    size_t           diff_cap, inst_cap, zcap;
    uint8_t          dg[MOSH_SEND_MAX];

    mosh_ssp_send_fn send_fn;
    void            *send_user;
};

static void *ssp_alloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (!p) p = heap_caps_calloc(1, n, MALLOC_CAP_8BIT);
    return p;
}

static void fail(mosh_ssp_t *s, mosh_ssp_err_t e)
{
    if (s->state == MOSH_SSP_FAILED) return;
    s->state = MOSH_SSP_FAILED;
    s->err = e;
}

static uint32_t rto(const mosh_ssp_t *s)
{
    float r = s->srtt + 4.0f * s->rttvar;
    uint32_t v = (uint32_t)r;
    if ((float)v < r) v++;
    if (v < RTO_MIN) v = RTO_MIN;
    if (v > RTO_MAX) v = RTO_MAX;
    return v;
}

static uint32_t send_interval(const mosh_ssp_t *s)
{
    float h = s->srtt / 2.0f;
    uint32_t v = (uint32_t)h;
    if ((float)v < h) v++;
    if (v < SEND_INTERVAL_MIN) v = SEND_INTERVAL_MIN;
    if (v > SEND_INTERVAL_MAX) v = SEND_INTERVAL_MAX;
    return v;
}

static uint16_t ts16(uint64_t now)
{
    uint16_t t = (uint16_t)(now & 0xFFFF);
    return t == MOSH_TS_NONE ? 0 : t;
}

/* ---- the snapshot ring */

static int slot_find(const mosh_ssp_t *s, uint64_t num)
{
    for (int i = 0; i < s->cfg.ring; i++)
        if (s->slots[i].used && s->slots[i].num == num) return i;
    return -1;
}

/* A slot for a new state. Pinned: the newest, and acked states at or
 * above the throwaway. Unacked states go first, oldest first. When only
 * pinned states remain, keep the oldest acked one: after lost acks, the
 * server likely diffs from it. Evict the next acked one instead. */
static int slot_take(mosh_ssp_t *s)
{
    for (int i = 0; i < s->cfg.ring; i++)
        if (!s->slots[i].used) return i;
    int pick = -1, oldest = -1, second = -1;
    for (int i = 0; i < s->cfg.ring; i++) {
        const slot_t *c = &s->slots[i];
        if (i == s->newest && s->cfg.ring > 1) continue;
        if (!c->acked) {
            if (pick < 0 || c->num < s->slots[pick].num) pick = i;
        } else if (oldest < 0 || c->num < s->slots[oldest].num) {
            second = oldest;
            oldest = i;
        } else if (second < 0 || c->num < s->slots[second].num) {
            second = i;
        }
    }
    if (pick < 0) {
        pick = second >= 0 ? second : oldest;
        s->st.evicted_acked++;
    }
    s->st.evicted++;
    s->slots[pick].used = false;
    return pick;
}

static void throw_away(mosh_ssp_t *s, uint64_t below)
{
    if (below > s->throwaway) s->throwaway = below;
    for (int i = 0; i < s->cfg.ring; i++)
        if (s->slots[i].used && i != s->newest && s->slots[i].num < s->throwaway)
            s->slots[i].used = false;
}

/* ---- the send side */

static uint64_t front_end(const mosh_ssp_t *s) { return s->sent[0].end; }

/* Drop log bytes every live state already holds. */
static void rationalize(mosh_ssp_t *s)
{
    const uint64_t keep = front_end(s);
    if (keep <= s->log_base) return;
    const size_t drop = (size_t)(keep - s->log_base);
    memmove(s->log, s->log + drop, (size_t)(s->log_end - keep));
    s->log_base = keep;
}

static void add_sent(mosh_ssp_t *s, uint64_t now, uint64_t num)
{
    if (s->n_sent == SENT_MAX) {
        /* as mosh: drop one from the middle, sixteen from the end */
        const int gone = s->n_sent - 16;
        memmove(&s->sent[gone], &s->sent[gone + 1],
                (size_t)(s->n_sent - gone - 1) * sizeof(sent_t));
        s->n_sent--;
    }
    s->sent[s->n_sent++] = (sent_t){ .num = num, .ts = now, .end = s->log_end };
}

static void process_ack(mosh_ssp_t *s, uint64_t ack)
{
    int at = -1;
    for (int i = 0; i < s->n_sent; i++)
        if (s->sent[i].num == ack) { at = i; break; }
    if (at <= 0) return;
    memmove(&s->sent[0], &s->sent[at], (size_t)(s->n_sent - at) * sizeof(sent_t));
    s->n_sent -= at;
    s->assumed = s->assumed >= at ? s->assumed - at : 0;
    rationalize(s);
}

static void update_assumed(mosh_ssp_t *s, uint64_t now)
{
    const uint64_t window = rto(s) + ACK_DELAY;
    s->assumed = 0;
    for (int i = 1; i < s->n_sent; i++) {
        if (now - s->sent[i].ts >= window) return;
        s->assumed = i;
    }
}

static size_t log_rec(const mosh_ssp_t *s, uint64_t pos, uint8_t *kind,
                      const uint8_t **data)
{
    const uint8_t *p = s->log + (size_t)(pos - s->log_base);
    *kind = p[0];
    *data = p + REC_HDR;
    return (size_t)p[1] | (size_t)p[2] << 8;
}

/* UserMessage diff for log[from, log_end): runs of keystrokes merge into
 * one instruction, as the real client sends them. */
static size_t encode_diff(mosh_ssp_t *s, uint64_t from)
{
    size_t out = 0, nkeys = 0;
    uint64_t pos = from;
    while (pos < s->log_end) {
        uint8_t kind;
        const uint8_t *d;
        const size_t n = log_rec(s, pos, &kind, &d);
        pos += REC_HDR + n;
        if (kind == REC_KEYS) {
            memcpy(s->keybuf + nkeys, d, n);
            nkeys += n;
            continue;
        }
        if (nkeys) {
            out += mosh_pb_user_keys(s->diff + out, s->diff_cap - out, s->keybuf, nkeys);
            nkeys = 0;
        }
        int32_t w, h;
        memcpy(&w, d, 4);
        memcpy(&h, d + 4, 4);
        out += mosh_pb_user_resize(s->diff + out, s->diff_cap - out, w, h);
    }
    if (nkeys)
        out += mosh_pb_user_keys(s->diff + out, s->diff_cap - out, s->keybuf, nkeys);
    return out;
}

static void send_datagram(mosh_ssp_t *s, uint64_t now, const uint8_t *frag,
                          size_t len)
{
    uint16_t reply = MOSH_TS_NONE;
    if (s->saved_ts >= 0 && now - s->saved_ts_at < TS_HOLD_MAX) {
        reply = (uint16_t)(s->saved_ts + (int32_t)(now - s->saved_ts_at));
        s->saved_ts = -1;
    }
    const mosh_packet_t pk = { .seq = s->seq_out++, .ts = ts16(now),
                               .ts_reply = reply, .payload = frag, .len = len };
    size_t n = 0;
    if (mosh_wire_seal(s->ocb, false, &pk, s->dg, sizeof(s->dg), &n) != MOSH_WIRE_OK) {
        fail(s, MOSH_SSP_ERR_CRYPTO);
        return;
    }
    s->st.dg_out++;
    if (s->send_fn) s->send_fn(s->dg, n, s->send_user);
}

static void send_instruction(mosh_ssp_t *s, uint64_t now, size_t diff_len,
                             uint64_t old_num, uint64_t new_num)
{
    uint8_t chaff[CHAFF_MAX];
    uint8_t r = 0;
    psa_generate_random(&r, 1);
    const size_t chaff_len = r % (CHAFF_MAX + 1);
    psa_generate_random(chaff, chaff_len);

    const mosh_pb_inst_t in = {
        .protocol_version = MOSH_PROTOCOL_VERSION,
        .old_num = old_num, .new_num = new_num,
        .ack_num = s->ack_num, .throwaway_num = s->sent[0].num,
        .diff = s->diff, .diff_len = diff_len,
        .chaff = chaff, .chaff_len = chaff_len,
    };
    const size_t il = mosh_pb_inst_encode(&in, s->inst, s->inst_cap);
    const size_t zl = il ? mosh_zlib_stored(s->inst, il, s->zbuf, s->zcap) : 0;
    if (!zl) { fail(s, MOSH_SSP_ERR_NOMEM); return; }

    if (new_num == NUM_SHUTDOWN) s->shutdown_tries++;
    const uint64_t id = ++s->frag_id;
    uint8_t frag[MOSH_FRAG_HDR + MOSH_FRAG_SEND];
    for (size_t off = 0, num = 0; off < zl; num++) {
        const size_t n = zl - off < MOSH_FRAG_SEND ? zl - off : MOSH_FRAG_SEND;
        mosh_frag_header(frag, id, (uint16_t)num, off + n == zl);
        memcpy(frag + MOSH_FRAG_HDR, s->zbuf + off, n);
        send_datagram(s, now, frag, MOSH_FRAG_HDR + n);
        off += n;
    }
    for (int i = 0; i < s->cfg.ring; i++)
        if (s->slots[i].used && s->slots[i].num == s->ack_num) s->slots[i].acked = true;
    s->last_ack_sent = s->ack_num;
    s->pending_data_ack = false;
    s->ack_now = false;
    if (s->ack_num == NUM_SHUTDOWN && s->state == MOSH_SSP_RUNNING)
        s->state = MOSH_SSP_REMOTE_CLOSED;
}

static bool closing(const mosh_ssp_t *s) { return s->state == MOSH_SSP_CLOSING; }

static void send_empty_ack(mosh_ssp_t *s, uint64_t now)
{
    const uint64_t num = closing(s) ? NUM_SHUTDOWN : s->sent[s->n_sent - 1].num + 1;
    const uint64_t old = s->sent[s->assumed].num;
    add_sent(s, now, num);
    send_instruction(s, now, 0, old, num);
    s->next_ack = now + ACK_INTERVAL;
    s->next_send = NEVER;
}

static void send_to_receiver(mosh_ssp_t *s, uint64_t now, size_t diff_len)
{
    const uint64_t old = s->sent[s->assumed].num;
    sent_t *back = &s->sent[s->n_sent - 1];
    uint64_t num = back->end == s->log_end ? back->num : back->num + 1;
    if (closing(s)) num = NUM_SHUTDOWN;
    if (num == back->num) {
        back->ts = now;
        s->st.retransmits++;
    } else {
        add_sent(s, now, num);
    }
    send_instruction(s, now, diff_len, old, num);
    s->assumed = s->n_sent - 1;
    s->next_ack = now + ACK_INTERVAL;
    s->next_send = NEVER;
}

static void calculate_timers(mosh_ssp_t *s, uint64_t now)
{
    update_assumed(s, now);
    if ((s->pending_data_ack && s->next_ack > now + ACK_DELAY))
        s->next_ack = now + ACK_DELAY;
    if (s->ack_now) s->next_ack = now;

    const sent_t *back = &s->sent[s->n_sent - 1];
    const bool heard = s->last_heard + ACTIVE_RETRY > now;
    if (s->log_end != back->end) {
        if (s->mindelay == NEVER) s->mindelay = now;
        const uint64_t a = s->mindelay + SEND_MINDELAY, b = back->ts + send_interval(s);
        s->next_send = a > b ? a : b;
    } else if (s->log_end != s->sent[s->assumed].end && heard) {
        s->next_send = back->ts + send_interval(s);
        if (s->mindelay != NEVER && s->mindelay + SEND_MINDELAY > s->next_send)
            s->next_send = s->mindelay + SEND_MINDELAY;
    } else if (s->log_end != front_end(s) && heard) {
        s->next_send = back->ts + rto(s) + ACK_DELAY;
    } else {
        s->next_send = NEVER;
    }
    if (closing(s) || s->ack_num == NUM_SHUTDOWN)
        s->next_ack = back->ts + send_interval(s);
}

void mosh_ssp_tick(mosh_ssp_t *s, uint64_t now)
{
    if (s->state == MOSH_SSP_FAILED || s->state == MOSH_SSP_CLOSED ||
        s->state == MOSH_SSP_REMOTE_CLOSED)
        return;
    if (closing(s)) {
        if (s->sent[0].num == NUM_SHUTDOWN || s->shutdown_tries >= SHUTDOWN_TRIES ||
            now - s->shutdown_start >= ACTIVE_RETRY) {
            s->state = MOSH_SSP_CLOSED;
            return;
        }
    }
    calculate_timers(s, now);
    if (now < s->next_ack && now < s->next_send) return;

    uint64_t from = s->sent[s->assumed].end;
    size_t dl = encode_diff(s, from);
    if (s->assumed != 0) {
        /* resend from the acked state when that costs little more */
        const size_t pl = dl;
        const size_t rl = encode_diff(s, front_end(s));
        if (rl <= pl || (rl < 1000 && rl - pl < 100)) {
            s->assumed = 0;
            dl = rl;
        } else {
            dl = encode_diff(s, from);
        }
    }
    if (dl == 0) {
        if (now >= s->next_ack) {
            send_empty_ack(s, now);
            s->mindelay = NEVER;
        }
        if (now >= s->next_send) {
            s->next_send = NEVER;
            s->mindelay = NEVER;
        }
    } else {
        send_to_receiver(s, now, dl);
        s->mindelay = NEVER;
    }
}

uint32_t mosh_ssp_wait(mosh_ssp_t *s, uint64_t now)
{
    if (s->state == MOSH_SSP_FAILED || s->state == MOSH_SSP_CLOSED ||
        s->state == MOSH_SSP_REMOTE_CLOSED)
        return UINT32_MAX;
    calculate_timers(s, now);
    uint64_t next = s->next_ack < s->next_send ? s->next_ack : s->next_send;
    if (closing(s) && s->shutdown_start + ACTIVE_RETRY < next)
        next = s->shutdown_start + ACTIVE_RETRY;
    if (next == NEVER) return UINT32_MAX;
    if (next <= now) return 0;
    return next - now > UINT32_MAX - 1 ? UINT32_MAX - 1 : (uint32_t)(next - now);
}

static bool log_append(mosh_ssp_t *s, uint8_t kind, const uint8_t *d, size_t n)
{
    if ((size_t)(s->log_end - s->log_base) + REC_HDR + n > s->log_cap) return false;
    uint8_t *p = s->log + (size_t)(s->log_end - s->log_base);
    p[0] = kind;
    p[1] = (uint8_t)n;
    p[2] = (uint8_t)(n >> 8);
    memcpy(p + REC_HDR, d, n);
    s->log_end += REC_HDR + n;
    return true;
}

size_t mosh_ssp_keys(mosh_ssp_t *s, const uint8_t *keys, size_t len)
{
    if (s->state != MOSH_SSP_RUNNING || len == 0) {
        s->st.keys_dropped += (uint32_t)len;
        return 0;
    }
    const size_t room = s->log_cap - (size_t)(s->log_end - s->log_base);
    size_t take = room > REC_HDR ? room - REC_HDR : 0;
    if (take > len) take = len;
    if (take > 0xFFFF) take = 0xFFFF;
    if (take) log_append(s, REC_KEYS, keys, take);
    s->st.keys_dropped += (uint32_t)(len - take);
    return take;
}

void mosh_ssp_shutdown(mosh_ssp_t *s, uint64_t now)
{
    if (s->state != MOSH_SSP_RUNNING) return;
    s->state = MOSH_SSP_CLOSING;
    s->shutdown_start = now;
}

/* ---- the receive side */

static void apply(mosh_ssp_t *s, const mosh_pb_inst_t *in, uint64_t now)
{
    int base = -1;
    if (s->work_num != in->old_num) {
        base = slot_find(s, in->old_num);
        if (base < 0) {
            s->st.missing_base++;
            s->ack_now = true;
            return;
        }
    }
    throw_away(s, in->throwaway_num);
    if (base >= 0) {
        tsm_load(s->work, s->slots[base].snap);
        s->work_num = in->old_num;
        s->work_bells = s->slots[base].bells;
        s->work_echo = s->slots[base].echo_ack;
    }
    s->fed_bell = false;

    mosh_pb_reader_t r;
    mosh_pb_op_t op;
    int rc;
    mosh_pb_reader(&r, in->diff, in->diff_len, true);
    while ((rc = mosh_pb_next(&r, &op)) == 1) {
        if (op.kind == MOSH_PB_BYTES) {
            tsm_feed(s->work, op.bytes, op.len);
        } else if (op.kind == MOSH_PB_ECHOACK) {
            s->work_echo = op.echo_ack;
        } else if (op.kind == MOSH_PB_RESIZE) {
            if (op.width != s->cfg.cols || op.height != s->cfg.rows) {
                fail(s, MOSH_SSP_ERR_RESIZE);
                return;
            }
        }
    }
    if (rc != 0) {
        fail(s, MOSH_SSP_ERR_PROTOCOL);
        return;
    }

    /* The server sends one BEL when the bell count differs between base
     * and new state. A diff from an older base repeats an old bell. Ring
     * only when the count differs from the newest state's, as mosh does. */
    if (s->fed_bell) s->work_bells++;
    if (s->work_bells != s->slots[s->newest].bells && s->bell_fn)
        s->bell_fn(s->bell_user);

    const int slot = slot_take(s);
    tsm_save(s->work, s->slots[slot].snap);
    s->slots[slot] = (slot_t){ .num = in->new_num, .used = true, .acked = false,
                               .bells = s->work_bells, .echo_ack = s->work_echo,
                               .snap = s->slots[slot].snap };
    s->work_num = in->new_num;
    s->newest = slot;
    s->screen_gen++;
    s->st.states_in++;
    s->ack_num = in->new_num;
    s->last_heard = now;
    if (in->diff_len) s->pending_data_ack = true;
}

static void take_timing(mosh_ssp_t *s, const mosh_packet_t *pk, uint64_t now)
{
    if (pk->ts != MOSH_TS_NONE) {
        s->saved_ts = pk->ts;
        s->saved_ts_at = now;
    }
    if (pk->ts_reply == MOSH_TS_NONE) return;
    const uint16_t r16 = (uint16_t)(ts16(now) - pk->ts_reply);
    if (r16 >= RTT_SAMPLE_MAX) return;
    const float r = (float)r16;
    if (!s->rtt_hit) {
        s->srtt = r;
        s->rttvar = r / 2.0f;
        s->rtt_hit = true;
    } else {
        const float d = s->srtt > r ? s->srtt - r : r - s->srtt;
        s->rttvar = 0.75f * s->rttvar + 0.25f * d;
        s->srtt = 0.875f * s->srtt + 0.125f * r;
    }
}

void mosh_ssp_recv(mosh_ssp_t *s, const uint8_t *dg, size_t len, uint64_t now)
{
    if (s->state == MOSH_SSP_FAILED || s->state == MOSH_SSP_CLOSED ||
        s->state == MOSH_SSP_REMOTE_CLOSED)
        return;
    s->st.dg_in++;
    uint8_t plain[MOSH_RECV_MAX];
    mosh_packet_t pk;
    if (mosh_wire_open(s->ocb, true, dg, len, plain, &pk) != MOSH_WIRE_OK) {
        s->st.auth_fail++;
        return;
    }
    if (pk.seq < s->seq_in_next) {
        s->st.late_packets++;
    } else {
        s->seq_in_next = pk.seq + 1;
        take_timing(s, &pk, now);
    }

    mosh_frag_t f;
    const uint8_t *joined;
    size_t jl;
    if (mosh_frag_parse(pk.payload, pk.len, &f) != 0) {
        fail(s, MOSH_SSP_ERR_PROTOCOL);
        return;
    }
    const int fr = mosh_frag_asm_add(&s->fasm, &f, &joined, &jl);
    if (fr == MOSH_FRAG_TOO_BIG) { fail(s, MOSH_SSP_ERR_TOO_BIG); return; }
    if (fr != MOSH_FRAG_DONE) return;

    size_t rl = 0;
    const int zr = mosh_inflate(s->tinfl, joined, jl, s->raw, s->cfg.inflate_cap, &rl);
    if (zr == MOSH_ZLIB_ERR_OVERFLOW) { fail(s, MOSH_SSP_ERR_TOO_BIG); return; }
    if (zr != MOSH_ZLIB_OK) { fail(s, MOSH_SSP_ERR_PROTOCOL); return; }
    mosh_pb_inst_t in;
    if (mosh_pb_inst_decode(s->raw, rl, &in) != MOSH_PB_OK) {
        fail(s, MOSH_SSP_ERR_PROTOCOL);
        return;
    }
    if (in.protocol_version != MOSH_PROTOCOL_VERSION) {
        fail(s, MOSH_SSP_ERR_VERSION);
        return;
    }

    process_ack(s, in.ack_num);
    const uint64_t newest = s->slots[s->newest].num;
    if (slot_find(s, in.new_num) >= 0) { s->st.dup_states++; return; }
    if (in.new_num < newest)           { s->st.late_states++; return; }
    apply(s, &in, now);
}

/* ---- life cycle */

mosh_ssp_t *mosh_ssp_new(const mosh_ssp_cfg_t *cfg, const uint8_t key[16],
                         uint64_t now)
{
    if (cfg->cols <= 0 || cfg->rows <= 0 || cfg->ring < 1 || cfg->frag_slots < 1 ||
        cfg->key_cap < 64 || cfg->key_cap > 0xFFFF)
        return NULL;
    mosh_ssp_t *s = ssp_alloc(sizeof(*s));
    if (!s) return NULL;
    s->cfg = *cfg;
    s->ocb = ssp_alloc(sizeof(*s->ocb));
    s->frag_buf = ssp_alloc(cfg->frag_slots * MOSH_FRAG_SLOT);
    s->raw = ssp_alloc(cfg->inflate_cap);
    s->tinfl = ssp_alloc(mosh_inflate_state_size());
    s->work = tsm_new(cfg->cols, cfg->rows, 0);
    s->snap_size = tsm_snap_size(cfg->cols, cfg->rows);
    s->slots = ssp_alloc((size_t)cfg->ring * sizeof(slot_t));
    s->log_cap = cfg->key_cap;
    s->log = ssp_alloc(s->log_cap);
    s->keybuf = ssp_alloc(s->log_cap);
    s->diff_cap = 3 * s->log_cap + 64;
    s->diff = ssp_alloc(s->diff_cap);
    s->inst_cap = s->diff_cap + 128;
    s->inst = ssp_alloc(s->inst_cap);
    s->zcap = mosh_zlib_stored_bound(s->inst_cap);
    s->zbuf = ssp_alloc(s->zcap);
    bool ok = s->ocb && s->frag_buf && s->raw && s->tinfl && s->work && s->slots &&
              s->log && s->keybuf && s->diff && s->inst && s->zbuf;
    for (int i = 0; ok && i < cfg->ring; i++) {
        s->slots[i].snap = ssp_alloc(s->snap_size);
        ok = s->slots[i].snap != NULL;
    }
    if (!ok) { mosh_ssp_free(s); return NULL; }
    if (psa_crypto_init() != PSA_SUCCESS ||
        mosh_ocb_init(s->ocb, key) != MOSH_OCB_OK) {
        mosh_ssp_free(s);
        return NULL;
    }
    s->ocb_ready = true;
    mosh_frag_asm_init(&s->fasm, s->frag_buf, cfg->frag_slots * MOSH_FRAG_SLOT);

    /* the real client's terminal runs in application cursor mode */
    static const uint8_t decckm[] = "\x1b[?1h";
    tsm_feed(s->work, decckm, sizeof(decckm) - 1);
    tsm_save(s->work, s->slots[0].snap);
    s->slots[0].used = true;
    s->slots[0].acked = true;
    s->newest = 0;
    s->work_num = 0;

    s->saved_ts = -1;
    s->srtt = 1000.0f;
    s->rttvar = 500.0f;
    s->sent[0] = (sent_t){ .num = 0, .ts = now, .end = 0 };
    s->n_sent = 1;
    s->next_ack = now;
    s->next_send = now;
    s->mindelay = NEVER;
    s->last_heard = 0;

    int32_t wh[2] = { cfg->cols, cfg->rows };
    log_append(s, REC_RESIZE, (const uint8_t *)wh, sizeof(wh));
    return s;
}

void mosh_ssp_free(mosh_ssp_t *s)
{
    if (!s) return;
    if (s->ocb_ready) mosh_ocb_free(s->ocb);
    if (s->slots)
        for (int i = 0; i < s->cfg.ring; i++) heap_caps_free(s->slots[i].snap);
    tsm_free(s->work);
    heap_caps_free(s->slots);
    heap_caps_free(s->ocb);
    heap_caps_free(s->frag_buf);
    heap_caps_free(s->raw);
    heap_caps_free(s->tinfl);
    heap_caps_free(s->log);
    heap_caps_free(s->keybuf);
    heap_caps_free(s->diff);
    heap_caps_free(s->inst);
    heap_caps_free(s->zbuf);
    memset(s, 0, sizeof(*s));
    heap_caps_free(s);
}

void mosh_ssp_set_sender(mosh_ssp_t *s, mosh_ssp_send_fn fn, void *user)
{
    s->send_fn = fn;
    s->send_user = user;
}

static void count_bell(void *user)
{
    ((mosh_ssp_t *)user)->fed_bell = true;
}

void mosh_ssp_set_host_cbs(mosh_ssp_t *s, tsm_bell_fn_t bell, tsm_msg_fn_t msg,
                           void *user)
{
    s->bell_fn = bell;
    s->bell_user = user;
    tsm_set_bell_cb(s->work, count_bell, s);
    tsm_set_msg_cb(s->work, msg, user);
}

mosh_ssp_state_t mosh_ssp_state(const mosh_ssp_t *s) { return s->state; }
mosh_ssp_err_t   mosh_ssp_error(const mosh_ssp_t *s) { return s->err; }
const mosh_ssp_stats_t *mosh_ssp_stats(const mosh_ssp_t *s) { return &s->st; }
const void *mosh_ssp_screen(const mosh_ssp_t *s) { return s->slots[s->newest].snap; }
uint32_t    mosh_ssp_screen_gen(const mosh_ssp_t *s) { return s->screen_gen; }
uint64_t    mosh_ssp_screen_num(const mosh_ssp_t *s) { return s->slots[s->newest].num; }
uint64_t    mosh_ssp_last_heard(const mosh_ssp_t *s) { return s->last_heard; }

uint64_t mosh_ssp_echo_ack(const mosh_ssp_t *s) { return s->slots[s->newest].echo_ack; }
uint64_t mosh_ssp_sent_num(const mosh_ssp_t *s) { return s->sent[s->n_sent - 1].num; }
uint32_t mosh_ssp_send_interval(const mosh_ssp_t *s) { return send_interval(s); }

bool mosh_ssp_shutdown_acked(const mosh_ssp_t *s)
{
    return s->n_sent && s->sent[0].num == NUM_SHUTDOWN;
}
uint64_t    mosh_ssp_last_round_trip(const mosh_ssp_t *s) { return s->sent[0].ts; }
uint32_t    mosh_ssp_srtt(const mosh_ssp_t *s) { return (uint32_t)s->srtt; }
uint32_t    mosh_ssp_rto(const mosh_ssp_t *s) { return rto(s); }
