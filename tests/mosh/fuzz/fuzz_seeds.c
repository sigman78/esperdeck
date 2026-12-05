/* Writes the seed corpus (README.md): fuzz_seeds CORPUS_DIR. The
 * subdirectories must exist. Seeds come from the recorded session in
 * real_capture.h, opened with its key, and from small made-up sessions. */
#include "fuzz_common.h"
#include "mosh_wire.h"
#include "mosh_zlib.h"
#include "../real_capture.h"

static const char *s_dir;

static void put(const char *target, const char *name, const uint8_t *d, size_t n)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s/%s", s_dir, target, name);
    FILE *f = fopen(path, "wb");
    CHECK(f);
    CHECK(fwrite(d, 1, n, f) == n);
    fclose(f);
}

typedef struct {
    uint8_t b[16384];
    size_t n;
} buf_t;

static void b8(buf_t *b, uint8_t v) { CHECK(b->n < sizeof b->b); b->b[b->n++] = v; }
static void b16(buf_t *b, uint16_t v) { b8(b, (uint8_t)v); b8(b, (uint8_t)(v >> 8)); }
static void bmem(buf_t *b, const void *p, size_t n)
{
    CHECK(b->n + n <= sizeof b->b);
    memcpy(b->b + b->n, p, n);
    b->n += n;
}
static void bstr(buf_t *b, const char *s) { bmem(b, s, strlen(s)); }

static void host(buf_t *b, uint8_t flags, uint8_t echo, const char *vt)
{
    b8(b, OP_HOST); b8(b, flags); b8(b, echo);
    b16(b, (uint16_t)strlen(vt)); bstr(b, vt);
}

static void keys(buf_t *b, const char *k)
{
    b8(b, OP_KEYS); b8(b, (uint8_t)strlen(k)); bstr(b, k);
}

static void tick(buf_t *b, uint8_t t) { b8(b, OP_TICK); b8(b, t); }

static void from_capture(void)
{
    uint8_t key[16];
    fuzz_key(key);
    mosh_ocb_t ocb;
    CHECK(mosh_ocb_init(&ocb, key) == MOSH_OCB_OK);
    void *infl = malloc(mosh_inflate_state_size());
    static uint8_t plain[MOSH_RECV_MAX], inst[256 * 1024];
    static buf_t frags, ssp;
    char name[64];
    CHECK(infl);

    b8(&frags, 7);
    b8(&ssp, 0x4C);                     /* 80x24, ring 4, echo always */
    for (size_t i = 0; i < sizeof REAL_DGS / sizeof REAL_DGS[0]; i++) {
        const real_dg_t *d = &REAL_DGS[i];
        snprintf(name, sizeof name, "real-dg%02zu", i);
        put("wire", name, d->dg, d->len);
        b8(&ssp, OP_RAW); b16(&ssp, (uint16_t)d->len); bmem(&ssp, d->dg, d->len);
        tick(&ssp, 3);

        mosh_packet_t pk;
        CHECK(mosh_wire_open(&ocb, d->to_client, d->dg, d->len, plain, &pk) == MOSH_WIRE_OK);
        b8(&frags, 1); b16(&frags, (uint16_t)pk.len); bmem(&frags, pk.payload, pk.len);
        mosh_frag_t f;
        CHECK(mosh_frag_parse(pk.payload, pk.len, &f) == MOSH_WIRE_OK);
        if (!f.final || f.num != 0) continue;

        static uint8_t z[MOSH_RECV_MAX + 1];
        z[0] = 5;                       /* the 256 KB cap */
        memcpy(z + 1, f.data, f.len);
        snprintf(name, sizeof name, "real-zlib%02zu", i);
        put("inflate", name, z, f.len + 1);

        size_t n = 0;
        CHECK(mosh_inflate(infl, f.data, f.len, inst, sizeof inst, &n) == MOSH_ZLIB_OK);
        snprintf(name, sizeof name, "real-inst%02zu", i);
        put("pb", name, inst, n);
        mosh_pb_inst_t in;
        CHECK(mosh_pb_inst_decode(inst, n, &in) == MOSH_PB_OK);
        if (in.diff_len) {
            snprintf(name, sizeof name, "real-diff%02zu", i);
            put("pb", name, in.diff, in.diff_len);
        }
    }
    put("wire", "real-fragments", frags.b, frags.n);
    put("ssp", "real-session", ssp.b, ssp.n);
    mosh_ocb_free(&ocb);
    free(infl);
}

static void made_up(void)
{
    static buf_t b;

    /* Fragments joined out of order, then a newer id. */
    b.n = 0;
    b8(&b, 3);
    b8(&b, 0); b8(&b, 1); b8(&b, 1); b8(&b, 4); bstr(&b, "worldwor");
    b8(&b, 2); b8(&b, 1); b8(&b, 0); b8(&b, 3); bstr(&b, "hello ");
    b8(&b, 2); b8(&b, 2); b8(&b, 0); b8(&b, 1); bstr(&b, "xy");
    put("wire", "joins", b.b, b.n);

    static uint8_t z[256];
    const char *text = "\x1b[1;31mhello\x1b[0m\r\n";
    z[0] = 3;
    const size_t zl = mosh_zlib_stored((const uint8_t *)text, strlen(text), z + 1, sizeof z - 1);
    put("inflate", "stored", z, zl + 1);

    static const char *const START[][2] = {
        { "output-connect", "\r\nMOSH CONNECT 60001 ThbnZOqGj9pr9LdyhfYD7w\r\n\r\n"
                            "mosh-server (mosh 1.4.0) [build mosh 1.4.0]\n"
                            "Copyright 2012 Keith Winstein\n[mosh-server detached, pid = 1234]\n" },
        { "output-not-found", "bash: line 1: mosh-server: command not found\n" },
        { "output-locale", "mosh-server needs a UTF-8 native locale to run.\n"
                           "Unfortunately, the local environment ([no charset variables]) "
                           "specifies\nthe character set \"US-ASCII\",\n" },
        { "output-bad", "MOSH CONNECT 70000 short\nMOSH CONNECT 60001 ThbnZOqGj9pr9LdyhfYD7w\n" },
        { "build", "\x0f\x61\xea\x62\xea\x80\x0b/usr/bin/x\x10LANG=C.UTF-8" },
    };
    for (size_t i = 0; i < sizeof START / sizeof START[0]; i++)
        put("start", START[i][0], (const uint8_t *)START[i][1], strlen(START[i][1]));

    /* A shell line typed with local echo, echoed late, then a prompt
     * that does not echo. */
    b.n = 0;
    b8(&b, 0x4C);
    host(&b, 1, 0, "$ ");
    keys(&b, "ab");
    tick(&b, 20);
    host(&b, 1, 1, "ab");
    keys(&b, "c\x7f\x1b[D\x1bOCx");
    tick(&b, 40);
    host(&b, 1, 1, "x");
    keys(&b, "\r");
    host(&b, 1, 1, "\r\nPassword: ");
    keys(&b, "secret\xc3\xa9\xe4\xb8\xad");
    tick(&b, 200);
    host(&b, 1, 2, "");
    b8(&b, OP_SHUTDOWN);
    tick(&b, 100);
    put("ssp", "typing", b.b, b.n);

    /* Screen work: colours, an alternate screen, wide text, scrolling,
     * on the small grid with a ring of one. */
    b.n = 0;
    b8(&b, 0x21);
    host(&b, 0, 0, "\x1b[?1049h\x1b[48;5;19m\x1b[2J\x1b[Hbtop");
    host(&b, 1, 0, "\x1b[3;4r\x1b[4H\n\n\n\x1b[r\xe4\xb8\xad\xe6\x96\x87");
    host(&b, 3, 0, "\x1b[2J\x1b[?1049l\x1b[0m$ ");
    keys(&b, "\x1b[A\x1b[1;5D");
    tick(&b, 255);
    put("ssp", "screen", b.b, b.n);

    /* Raw numbers: an old base, a duplicate, and an early throwaway.
     * Then a resize to a size the deck does not have. */
    b.n = 0;
    b8(&b, 0x0C);
    static uint8_t rs[32];
    const size_t rl = mosh_pb_user_resize(rs, sizeof rs, 81, 24);
    b8(&b, OP_INST); b8(&b, 0); b8(&b, 1); b8(&b, 0); b8(&b, 0);
    b16(&b, 0);
    b8(&b, OP_INST); b8(&b, 1); b8(&b, 1); b8(&b, 0); b8(&b, 0);
    b16(&b, 0);
    b8(&b, OP_INST); b8(&b, 1); b8(&b, 2); b8(&b, 0); b8(&b, 9);
    b16(&b, 0);
    b8(&b, OP_INST); b8(&b, 2); b8(&b, 3); b8(&b, 0); b8(&b, 0);
    b16(&b, (uint16_t)rl); bmem(&b, rs, rl);
    put("ssp", "numbers", b.b, b.n);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: fuzz_seeds CORPUS_DIR\n");
        return 2;
    }
    s_dir = argv[1];
    from_capture();
    made_up();
    return 0;
}
