/*
 * mosh_pb.h — the protobuf messages mosh sends, hand-coded: varints and
 * length-delimited fields only. Field numbers: docs/mosh.md, "Messages".
 * Decoders point into the caller's buffer and copy nothing.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MOSH_PB_OK         0
#define MOSH_PB_ERR      (-1)   /* malformed or truncated */

#define MOSH_PROTOCOL_VERSION 2u

/* TransportBuffers.Instruction. The encoder always writes all seven
 * fields in field order, as mosh does. */
typedef struct {
    uint32_t protocol_version;
    uint64_t old_num, new_num, ack_num, throwaway_num;
    const uint8_t *diff;  size_t diff_len;
    const uint8_t *chaff; size_t chaff_len;
} mosh_pb_inst_t;

/* Returns the encoded length, or 0 when @p cap is too small. */
size_t mosh_pb_inst_encode(const mosh_pb_inst_t *in, uint8_t *out,
                           size_t cap);
int mosh_pb_inst_decode(const uint8_t *buf, size_t len, mosh_pb_inst_t *out);

/* One instruction of a HostMessage (server to client) or a UserMessage
 * (client to server). Each carries one extension; when several appear,
 * the first kind in this list wins, as in mosh. */
typedef enum {
    MOSH_PB_NONE = 0,
    MOSH_PB_BYTES,      /* hostbytes.hoststring or keystroke.keys */
    MOSH_PB_RESIZE,
    MOSH_PB_ECHOACK,    /* host messages only */
} mosh_pb_kind_t;

typedef struct {
    mosh_pb_kind_t kind;
    const uint8_t *bytes; size_t len;
    int32_t  width, height;
    uint64_t echo_ack;
} mosh_pb_op_t;

typedef struct {
    const uint8_t *p, *end;
    bool host;
} mosh_pb_reader_t;

/* Iterate the diff of a HostMessage (@p host true) or UserMessage.
 * mosh_pb_next() returns 1 with an op, 0 at the end, or MOSH_PB_ERR.
 * An instruction with no known extension comes back as MOSH_PB_NONE. */
void mosh_pb_reader(mosh_pb_reader_t *r, const uint8_t *diff, size_t len,
                    bool host);
int mosh_pb_next(mosh_pb_reader_t *r, mosh_pb_op_t *op);

/* Append one UserMessage instruction to @p out. Returns the bytes
 * written, or 0 when @p cap is too small. */
size_t mosh_pb_user_keys(uint8_t *out, size_t cap,
                         const uint8_t *keys, size_t len);
size_t mosh_pb_user_resize(uint8_t *out, size_t cap,
                           int32_t width, int32_t height);
