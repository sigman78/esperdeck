/*
 * conf_cmp.c — the tsm conformance check (docs/mosh.md "tsm
 * conformance"). Compares the deck's last mosh screen (a tsm snapshot
 * from mosh_live --snap) with the tmux pane that drew it (pane.sh).
 *
 *   conf_cmp SNAP PANE COLS ROWS
 *
 * A second tsm reads the pane text. Each row is plain text and SGR, so
 * that side uses only printing and SGR. Prints each cell that differs;
 * exit status 1 when any does.
 */
#include "tsm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; *len = (size_t)n; }
    return b;
}

static void show(const tsm_cell_t *c)
{
    printf("U+%04X fg %04x bg %04x a %02x/%02x", c->cp, c->fg, c->bg, c->attrs, c->attrs2);
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: conf_cmp SNAP PANE COLS ROWS\n");
        return 2;
    }
    const int cols = atoi(argv[3]), rows = atoi(argv[4]);
    size_t snap_len, pane_len;
    void *snap = slurp(argv[1], &snap_len);
    char *pane = slurp(argv[2], &pane_len);
    if (!snap || !pane || snap_len != tsm_snap_size(cols, rows)) {
        fprintf(stderr, "cannot read the snapshot or the pane\n");
        return 2;
    }
    tsm_t *deck = tsm_new(cols, rows, 0), *ref = tsm_new(cols, rows, 0);
    if (!tsm_load(deck, snap)) {
        fprintf(stderr, "snapshot size mismatch\n");
        return 2;
    }

    char *line = pane;
    for (int r = 0; r < rows && *line; r++) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char pos[32];
        const int n = snprintf(pos, sizeof(pos), "\033[0m\033[%d;1H", r + 1);
        tsm_feed(ref, (const uint8_t *)pos, (size_t)n);
        tsm_feed(ref, (const uint8_t *)line, strlen(line));
        if (!nl) break;
        line = nl + 1;
    }

    int bad = 0;
    for (int r = 0; r < rows; r++) {
        const tsm_cell_t *a = tsm_row(deck, r), *b = tsm_row(ref, r);
        for (int c = 0; c < cols; c++) {
            if (!memcmp(&a[c], &b[c], sizeof(a[c]))) continue;
            if (bad++ < 60) {
                printf("row %2d col %3d  deck ", r + 1, c + 1);
                show(&a[c]);
                printf("  tmux ");
                show(&b[c]);
                putchar('\n');
            }
        }
    }
    printf("%d cells differ\n", bad);
    tsm_free(deck);
    tsm_free(ref);
    return bad ? 1 : 0;
}
