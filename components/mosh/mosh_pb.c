/*
 * mosh_pb.c — proto2 wire format, the subset mosh uses. The reader
 * skips unknown fields. Groups and over-long varints are errors.
 */
#include "mosh_pb.h"
#include <string.h>

enum { WT_VARINT = 0, WT_I64 = 1, WT_LEN = 2, WT_I32 = 5 };

/* ---- reading */

static int get_varint(const uint8_t **p, const uint8_t *end, uint64_t *v)
{
    uint64_t r = 0;
    for (int i = 0; i < 10; i++) {
        if (*p >= end) return MOSH_PB_ERR;
        const uint8_t b = *(*p)++;
        if (i == 9 && b > 1) return MOSH_PB_ERR;
        r |= (uint64_t)(b & 0x7F) << (7 * i);
        if (!(b & 0x80)) { *v = r; return MOSH_PB_OK; }
    }
    return MOSH_PB_ERR;
}

static int get_tag(const uint8_t **p, const uint8_t *end, uint32_t *field,
                   int *wt)
{
    uint64_t t;
    if (get_varint(p, end, &t) || (t >> 3) == 0 || (t >> 3) > 0x1FFFFFFF)
        return MOSH_PB_ERR;
    *field = (uint32_t)(t >> 3);
    *wt = (int)(t & 7);
    return MOSH_PB_OK;
}

static int get_len(const uint8_t **p, const uint8_t *end,
                   const uint8_t **data, size_t *len)
{
    uint64_t n;
    if (get_varint(p, end, &n) || n > (uint64_t)(end - *p)) return MOSH_PB_ERR;
    *data = *p;
    *len = (size_t)n;
    *p += n;
    return MOSH_PB_OK;
}

static int skip(const uint8_t **p, const uint8_t *end, int wt)
{
    uint64_t v;
    const uint8_t *d;
    size_t n;
    switch (wt) {
    case WT_VARINT: return get_varint(p, end, &v);
    case WT_LEN:    return get_len(p, end, &d, &n);
    case WT_I64:    n = 8; break;
    case WT_I32:    n = 4; break;
    default:        return MOSH_PB_ERR;
    }
    if (n > (size_t)(end - *p)) return MOSH_PB_ERR;
    *p += n;
    return MOSH_PB_OK;
}

int mosh_pb_inst_decode(const uint8_t *buf, size_t len, mosh_pb_inst_t *out)
{
    memset(out, 0, sizeof(*out));
    const uint8_t *p = buf, *end = buf + len;
    while (p < end) {
        uint32_t f;
        int wt;
        uint64_t v;
        if (get_tag(&p, end, &f, &wt)) return MOSH_PB_ERR;
        if (f >= 1 && f <= 5) {
            if (wt != WT_VARINT || get_varint(&p, end, &v)) return MOSH_PB_ERR;
            switch (f) {
            case 1: out->protocol_version = (uint32_t)v; break;
            case 2: out->old_num = v;       break;
            case 3: out->new_num = v;       break;
            case 4: out->ack_num = v;       break;
            case 5: out->throwaway_num = v; break;
            }
        } else if (f == 6 || f == 7) {
            const uint8_t *d;
            size_t n;
            if (wt != WT_LEN || get_len(&p, end, &d, &n)) return MOSH_PB_ERR;
            if (f == 6) { out->diff = d;  out->diff_len = n; }
            else        { out->chaff = d; out->chaff_len = n; }
        } else if (skip(&p, end, wt)) {
            return MOSH_PB_ERR;
        }
    }
    return MOSH_PB_OK;
}

/* Sub-message readers: the LEN field @p want, or the varints @p fa and
 * @p fb. They skip other fields. For a repeated field the last wins. */
static int sub_bytes(const uint8_t *d, size_t n, uint32_t want,
                     const uint8_t **b, size_t *blen)
{
    const uint8_t *p = d, *end = d + n;
    *b = NULL;
    *blen = 0;
    while (p < end) {
        uint32_t f;
        int wt;
        if (get_tag(&p, end, &f, &wt)) return MOSH_PB_ERR;
        if (f == want) {
            if (wt != WT_LEN || get_len(&p, end, b, blen)) return MOSH_PB_ERR;
        } else if (skip(&p, end, wt)) {
            return MOSH_PB_ERR;
        }
    }
    return MOSH_PB_OK;
}

static int sub_varints(const uint8_t *d, size_t n, uint32_t fa, uint32_t fb,
                       uint64_t *va, uint64_t *vb)
{
    const uint8_t *p = d, *end = d + n;
    *va = *vb = 0;
    while (p < end) {
        uint32_t f;
        int wt;
        if (get_tag(&p, end, &f, &wt)) return MOSH_PB_ERR;
        if (f == fa || f == fb) {
            if (wt != WT_VARINT || get_varint(&p, end, f == fa ? va : vb))
                return MOSH_PB_ERR;
        } else if (skip(&p, end, wt)) {
            return MOSH_PB_ERR;
        }
    }
    return MOSH_PB_OK;
}

void mosh_pb_reader(mosh_pb_reader_t *r, const uint8_t *diff, size_t len,
                    bool host)
{
    r->p = diff;
    r->end = diff + len;
    r->host = host;
}

static int parse_op(const uint8_t *d, size_t n, bool host, mosh_pb_op_t *op)
{
    const uint8_t *p = d, *end = d + n;
    bool got_bytes = false, got_resize = false, got_echo = false;
    memset(op, 0, sizeof(*op));

    while (p < end) {
        uint32_t f;
        int wt;
        const uint8_t *s;
        size_t sn;
        if (get_tag(&p, end, &f, &wt)) return MOSH_PB_ERR;
        const bool known = f == 2 || f == 3 || (host && f == 7);
        if (!known) {
            if (skip(&p, end, wt)) return MOSH_PB_ERR;
            continue;
        }
        if (wt != WT_LEN || get_len(&p, end, &s, &sn)) return MOSH_PB_ERR;
        if (f == 2) {
            if (sub_bytes(s, sn, 4, &op->bytes, &op->len)) return MOSH_PB_ERR;
            got_bytes = true;
        } else if (f == 3) {
            uint64_t w, h;
            if (sub_varints(s, sn, 5, 6, &w, &h)) return MOSH_PB_ERR;
            op->width = (int32_t)(uint32_t)w;
            op->height = (int32_t)(uint32_t)h;
            got_resize = true;
        } else {
            uint64_t a, unused;
            if (sub_varints(s, sn, 8, 0, &a, &unused)) return MOSH_PB_ERR;
            op->echo_ack = a;
            got_echo = true;
        }
    }
    op->kind = got_bytes  ? MOSH_PB_BYTES
             : got_resize ? MOSH_PB_RESIZE
             : got_echo   ? MOSH_PB_ECHOACK
             :              MOSH_PB_NONE;
    return MOSH_PB_OK;
}

int mosh_pb_next(mosh_pb_reader_t *r, mosh_pb_op_t *op)
{
    while (r->p < r->end) {
        uint32_t f;
        int wt;
        if (get_tag(&r->p, r->end, &f, &wt)) return MOSH_PB_ERR;
        if (f != 1) {
            if (skip(&r->p, r->end, wt)) return MOSH_PB_ERR;
            continue;
        }
        const uint8_t *d;
        size_t n;
        if (wt != WT_LEN || get_len(&r->p, r->end, &d, &n)) return MOSH_PB_ERR;
        return parse_op(d, n, r->host, op) ? MOSH_PB_ERR : 1;
    }
    return 0;
}

/* ---- writing */

static size_t varint_len(uint64_t v)
{
    size_t n = 1;
    while (v >= 0x80) { v >>= 7; n++; }
    return n;
}

typedef struct {
    uint8_t *p, *end;
    bool ok;
} writer_t;

static void put_varint(writer_t *w, uint64_t v)
{
    if ((size_t)(w->end - w->p) < varint_len(v)) { w->ok = false; return; }
    while (v >= 0x80) { *w->p++ = (uint8_t)(v | 0x80); v >>= 7; }
    *w->p++ = (uint8_t)v;
}

static void put_field_varint(writer_t *w, uint32_t f, uint64_t v)
{
    put_varint(w, (uint64_t)f << 3 | WT_VARINT);
    put_varint(w, v);
}

static void put_field_len(writer_t *w, uint32_t f, size_t len)
{
    put_varint(w, (uint64_t)f << 3 | WT_LEN);
    put_varint(w, len);
}

static void put_raw(writer_t *w, const uint8_t *d, size_t n)
{
    if (!w->ok || (size_t)(w->end - w->p) < n) { w->ok = false; return; }
    if (n) memcpy(w->p, d, n);
    w->p += n;
}

static size_t field_len_size(uint32_t f, size_t len)
{
    return varint_len((uint64_t)f << 3) + varint_len(len) + len;
}

size_t mosh_pb_inst_encode(const mosh_pb_inst_t *in, uint8_t *out, size_t cap)
{
    writer_t w = { out, out + cap, true };
    put_field_varint(&w, 1, in->protocol_version);
    put_field_varint(&w, 2, in->old_num);
    put_field_varint(&w, 3, in->new_num);
    put_field_varint(&w, 4, in->ack_num);
    put_field_varint(&w, 5, in->throwaway_num);
    put_field_len(&w, 6, in->diff_len);
    put_raw(&w, in->diff, in->diff_len);
    put_field_len(&w, 7, in->chaff_len);
    put_raw(&w, in->chaff, in->chaff_len);
    return w.ok ? (size_t)(w.p - out) : 0;
}

size_t mosh_pb_user_keys(uint8_t *out, size_t cap,
                         const uint8_t *keys, size_t len)
{
    const size_t ks = field_len_size(4, len);   /* Keystroke         */
    const size_t in = field_len_size(2, ks);    /* Instruction       */
    writer_t w = { out, out + cap, true };
    put_field_len(&w, 1, in);
    put_field_len(&w, 2, ks);
    put_field_len(&w, 4, len);
    put_raw(&w, keys, len);
    return w.ok ? (size_t)(w.p - out) : 0;
}

size_t mosh_pb_user_resize(uint8_t *out, size_t cap,
                           int32_t width, int32_t height)
{
    const uint64_t wv = (uint64_t)(int64_t)width;
    const uint64_t hv = (uint64_t)(int64_t)height;
    const size_t rs = 1 + varint_len(wv) + 1 + varint_len(hv);
    const size_t in = field_len_size(3, rs);
    writer_t w = { out, out + cap, true };
    put_field_len(&w, 1, in);
    put_field_len(&w, 3, rs);
    put_field_varint(&w, 5, wv);
    put_field_varint(&w, 6, hv);
    return w.ok ? (size_t)(w.p - out) : 0;
}
