/*
 * dg_dump.c — prints the host bytes in a logged mosh session, to see
 * what a server's diffs carry. lossy_relay.py --log writes the log.
 *
 *   dg_dump KEY LOG
 *
 * Each log line is "s2c HEX" or "c2s HEX". Each server instruction comes
 * out as one line: its numbers, then its host bytes with C escapes.
 */
#include "mosh_ocb.h"
#include "mosh_pb.h"
#include "mosh_wire.h"
#include "mosh_zlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    unsigned v;
    while (n < cap && sscanf(s, "%2x", &v) == 1) {
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static void print_escaped(const uint8_t *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (b[i] == 0x1b)                  fputs("\\e", stdout);
        else if (b[i] == '\\')             fputs("\\\\", stdout);
        else if (b[i] >= 0x20 && b[i] < 0x7f) putchar(b[i]);
        else                               printf("\\x%02x", b[i]);
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: dg_dump KEY LOG\n");
        return 2;
    }
    uint8_t key[MOSH_OCB_KEY_LEN];
    mosh_ocb_t ocb;
    psa_crypto_init();
    if (mosh_ocb_key_from_text(argv[1], strlen(argv[1]), key) != MOSH_OCB_OK ||
        mosh_ocb_init(&ocb, key) != MOSH_OCB_OK) {
        fprintf(stderr, "bad key\n");
        return 2;
    }
    FILE *f = fopen(argv[2], "r");
    if (!f) return 2;

    static char line[2 * 4096 + 16];
    static uint8_t dg[4096], plain[4096], joined[MOSH_FRAG_MAX * MOSH_FRAG_SLOT];
    static uint8_t raw[1 << 20];
    void *tinfl = malloc(mosh_inflate_state_size());
    mosh_frag_asm_t fasm;
    mosh_frag_asm_init(&fasm, joined, sizeof(joined));
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "s2c ", 4) != 0) continue;
        const size_t len = unhex(line + 4, dg, sizeof(dg));
        mosh_packet_t pk;
        mosh_frag_t fr;
        const uint8_t *j;
        size_t jl, rl;
        mosh_pb_inst_t in;
        if (mosh_wire_open(&ocb, true, dg, len, plain, &pk) != 0) continue;
        if (mosh_frag_parse(pk.payload, pk.len, &fr) != 0) continue;
        if (mosh_frag_asm_add(&fasm, &fr, &j, &jl) != MOSH_FRAG_DONE) continue;
        if (mosh_inflate(tinfl, j, jl, raw, sizeof(raw), &rl) != 0 ||
            mosh_pb_inst_decode(raw, rl, &in) != 0)
            continue;
        printf("%llu->%llu ", (unsigned long long)in.old_num, (unsigned long long)in.new_num);
        mosh_pb_reader_t r;
        mosh_pb_op_t op;
        mosh_pb_reader(&r, in.diff, in.diff_len, true);
        while (mosh_pb_next(&r, &op) == 1)
            if (op.kind == MOSH_PB_BYTES) print_escaped(op.bytes, op.len);
        putchar('\n');
    }
    fclose(f);
    mosh_ocb_free(&ocb);
    free(tinfl);
    return 0;
}
