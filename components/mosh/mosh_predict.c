/*
 * mosh_predict.c — local echo for mosh (docs/mosh.md, "Local echo").
 * New code. Its rules and thresholds follow mosh's client, learnt by
 * reading mosh's source. It copies no mosh code.
 */

#include "mosh_predict.h"
#include "tsm.h"
#include "esp_heap_caps.h"

#include <string.h>

#define PROWS            4      /* rows with guesses at once          */
#define PCURS           16      /* cursor guesses at once             */
#define ORIG_MAX         4      /* earlier contents kept per cell     */

#define SHOW_ON_MS      30u     /* send interval over this: show      */
#define SHOW_OFF_MS     20u     /* at or under this, idle: stop       */
#define FLAG_ON_MS      80u     /* over this: underline the guesses   */
#define FLAG_OFF_MS     50u
#define LATE_MS        250u     /* a guess this old: show guesses     */
#define VERY_LATE_MS  5000u     /* this old: show and underline       */
#define REPAIR_COUNT    10u     /* quick echoes that undo a late one  */
#define REPAIR_GAP_MS  150u     /* the least time between those       */

#define WIDE_BITS (CELL_ATTR2_WIDE | CELL_ATTR2_WIDE_RIGHT)

typedef enum { V_INACTIVE, V_PENDING, V_CORRECT, V_NO_CREDIT, V_WRONG } validity_t;

typedef struct {
    uint64_t   frame;           /* the state whose echo judges it */
    uint64_t   epoch;           /* hidden until this one is proven */
    uint64_t   at;              /* when guessed */
    tsm_cell_t cell;
    uint16_t   orig[ORIG_MAX];  /* contents seen here before */
    uint8_t    n_orig;
    bool       active, unknown;
} pcell_t;

typedef struct {
    int      row;               /* -1: free */
    pcell_t *cells;
} prow_t;

typedef struct {
    uint64_t frame, epoch, at;
    int      row, col;
} pcur_t;

enum { K_GROUND, K_ESC, K_CSI, K_SS3 };

struct mosh_predict {
    mosh_predict_mode_t mode;
    int      cols, rows;
    prow_t   prow[PROWS];
    pcell_t *store;
    pcur_t   cur[PCURS];
    int      n_cur;
    uint64_t epoch;             /* guesses go in this epoch */
    uint64_t confirmed;         /* epochs up to here are proven */
    uint64_t sent, late;
    uint32_t interval;
    bool     slow, flagging;
    unsigned glitch;
    uint64_t last_quick;

    uint8_t  k_state, k_params, u8_need;
    uint32_t u8_cp;
};

static bool blank(const tsm_cell_t *c) { return c->cp == 0 || c->cp == ' '; }

static const tsm_cell_t *scr(const mosh_predict_t *p, const void *screen,
                             int row, int col)
{
    return tsm_snap_cells_ro(screen) + (size_t)row * p->cols + col;
}

static bool tentative(const mosh_predict_t *p, uint64_t epoch)
{
    return epoch > p->confirmed;
}

static void become_tentative(mosh_predict_t *p) { p->epoch++; }

static void cell_reset(pcell_t *c)
{
    c->active = c->unknown = false;
    c->n_orig = 0;
}

static void push_orig(pcell_t *c, uint16_t cp)
{
    if (c->n_orig == ORIG_MAX) {
        memmove(c->orig, c->orig + 1, (ORIG_MAX - 1) * sizeof(c->orig[0]));
        c->n_orig--;
    }
    c->orig[c->n_orig++] = cp;
}

/* A cell guessed again keeps what it showed before, so an echo of an
 * old guess earns no credit. */
static void cell_renew(mosh_predict_t *p, pcell_t *c, uint64_t now)
{
    if (!c->active || c->unknown) cell_reset(c);
    else push_orig(c, c->cell.cp);
    c->active = true;
    c->unknown = false;
    c->epoch = p->epoch;
    c->frame = p->sent + 1;
    c->at = now;
}

void mosh_predict_reset(mosh_predict_t *p)
{
    for (int i = 0; i < PROWS; i++) {
        p->prow[i].row = -1;
        for (int k = 0; k < p->cols; k++) cell_reset(&p->prow[i].cells[k]);
    }
    p->n_cur = 0;
    become_tentative(p);
}

static bool row_idle(const mosh_predict_t *p, const prow_t *r)
{
    for (int k = 0; k < p->cols; k++)
        if (r->cells[k].active) return false;
    return true;
}

/* The guesses of @p row. A row with no guess left frees its slot. NULL
 * when every slot holds guesses: the caller skips the key. */
static pcell_t *row_cells(mosh_predict_t *p, int row)
{
    int free_at = -1;
    for (int i = 0; i < PROWS; i++) {
        if (p->prow[i].row == row) return p->prow[i].cells;
        if (free_at < 0 && (p->prow[i].row < 0 || row_idle(p, &p->prow[i])))
            free_at = i;
    }
    if (free_at < 0) return NULL;
    for (int k = 0; k < p->cols; k++) cell_reset(&p->prow[free_at].cells[k]);
    p->prow[free_at].row = row;
    return p->prow[free_at].cells;
}

static pcur_t *cursor(mosh_predict_t *p) { return &p->cur[p->n_cur - 1]; }

static void push_cursor(mosh_predict_t *p, int row, int col)
{
    if (p->n_cur == PCURS) {
        memmove(p->cur, p->cur + 1, (PCURS - 1) * sizeof(p->cur[0]));
        p->n_cur--;
    }
    p->cur[p->n_cur++] = (pcur_t){ .frame = p->sent + 1, .epoch = p->epoch,
                                   .row = row, .col = col };
}

static void init_cursor(mosh_predict_t *p, const void *screen)
{
    if (p->n_cur == 0) {
        int row, col;
        tsm_snap_cursor(screen, &row, &col);
        push_cursor(p, row, col);
    } else if (cursor(p)->epoch != p->epoch) {
        push_cursor(p, cursor(p)->row, cursor(p)->col);
    }
}

static void cursor_moved(mosh_predict_t *p, uint64_t now)
{
    cursor(p)->frame = p->sent + 1;
    cursor(p)->at = now;
}

/* Drop the guesses of @p epoch and later. */
static void kill_epoch(mosh_predict_t *p, uint64_t epoch, const void *screen)
{
    int n = 0;
    for (int i = 0; i < p->n_cur; i++)
        if (p->cur[i].epoch < epoch) p->cur[n++] = p->cur[i];
    p->n_cur = n;
    int row, col;
    tsm_snap_cursor(screen, &row, &col);
    push_cursor(p, row, col);
    for (int i = 0; i < PROWS; i++) {
        if (p->prow[i].row < 0) continue;
        for (int k = 0; k < p->cols; k++)
            if (p->prow[i].cells[k].epoch >= epoch) cell_reset(&p->prow[i].cells[k]);
    }
    become_tentative(p);
}

/* A row with a wide character from @p col on: the shift cannot model it. */
static bool wide_from(const mosh_predict_t *p, const void *screen, int row, int col)
{
    for (int i = col; i < p->cols; i++)
        if (scr(p, screen, row, i)->attrs2 & WIDE_BITS) return true;
    return false;
}

static void newline_cr(mosh_predict_t *p, const void *screen, uint64_t now)
{
    init_cursor(p, screen);
    cursor(p)->col = 0;
    if (cursor(p)->row < p->rows - 1) {
        cursor(p)->row++;
        return;
    }
    /* The bottom row: the screen scrolls, and a blank row comes in. */
    pcell_t *cells = row_cells(p, cursor(p)->row);
    if (!cells) return;
    for (int i = 0; i < p->cols; i++) {
        pcell_t *c = &cells[i];
        c->active = true;
        c->unknown = false;
        c->epoch = p->epoch;
        c->frame = p->sent + 1;
        c->at = now;
        c->cell = *scr(p, screen, cursor(p)->row, i);
        c->cell.cp = ' ';
        c->cell.attrs2 &= (uint8_t)~WIDE_BITS;
    }
}

static void take_style(tsm_cell_t *dst, const tsm_cell_t *src)
{
    dst->fg = src->fg;
    dst->bg = src->bg;
    dst->attrs = src->attrs;
    dst->attrs2 = src->attrs2 & (uint8_t)~WIDE_BITS;
}

/* A printable character: the shell inserts it at the cursor. */
static void print(mosh_predict_t *p, uint32_t cp, const void *screen, uint64_t now)
{
    if (tsm_wcwidth(cp) != 1 || cp > 0xFFFF) { become_tentative(p); return; }
    init_cursor(p, screen);
    const int row = cursor(p)->row, col = cursor(p)->col;
    if (row < 0 || row >= p->rows || col < 0 || col >= p->cols) {
        mosh_predict_reset(p);
        return;
    }
    if (wide_from(p, screen, row, col)) { become_tentative(p); return; }
    pcell_t *cells = row_cells(p, row);
    if (!cells) { become_tentative(p); return; }
    if (col + 1 >= p->cols) become_tentative(p);   /* the last column may wrap */

    for (int i = p->cols - 1; i > col; i--) {
        pcell_t *c = &cells[i];
        const pcell_t *prev = &cells[i - 1];
        cell_renew(p, c, now);
        push_orig(c, scr(p, screen, row, i)->cp);
        if (i == p->cols - 1 || (prev->active && prev->unknown)) {
            c->unknown = true;
        } else {
            c->cell = prev->active ? prev->cell : *scr(p, screen, row, i - 1);
        }
    }

    pcell_t *c = &cells[col];
    cell_renew(p, c, now);
    tsm_cell_t look;
    tsm_snap_pen(screen, &look);
    if (col > 0) {
        const pcell_t *left = &cells[col - 1];
        look = left->active && !left->unknown ? left->cell : *scr(p, screen, row, col - 1);
    }
    take_style(&c->cell, &look);
    c->cell.cp = (uint16_t)cp;
    push_orig(c, scr(p, screen, row, col)->cp);

    cursor_moved(p, now);
    if (col < p->cols - 1) {
        cursor(p)->col++;
    } else {
        become_tentative(p);
        newline_cr(p, screen, now);
    }
}

/* DEL: the shell deletes left of the cursor and pulls the line in. */
static void backspace(mosh_predict_t *p, const void *screen, uint64_t now)
{
    init_cursor(p, screen);
    const int row = cursor(p)->row;
    if (row < 0 || row >= p->rows) { mosh_predict_reset(p); return; }
    if (cursor(p)->col <= 0) return;
    if (wide_from(p, screen, row, cursor(p)->col - 1)) { become_tentative(p); return; }
    pcell_t *cells = row_cells(p, row);
    if (!cells) { become_tentative(p); return; }
    cursor(p)->col--;
    cursor_moved(p, now);

    for (int i = cursor(p)->col; i < p->cols; i++) {
        pcell_t *c = &cells[i];
        cell_renew(p, c, now);
        push_orig(c, scr(p, screen, row, i)->cp);
        if (i + 2 >= p->cols) {
            c->unknown = true;
            continue;
        }
        const pcell_t *next = &cells[i + 1];
        if (next->active && next->unknown) c->unknown = true;
        else c->cell = next->active ? next->cell : *scr(p, screen, row, i + 1);
    }
}

static void arrow(mosh_predict_t *p, uint8_t final, const void *screen, uint64_t now)
{
    if (final != 'C' && final != 'D') { become_tentative(p); return; }
    init_cursor(p, screen);
    pcur_t *k = cursor(p);
    if (final == 'C' && k->col < p->cols - 1) k->col++;
    else if (final == 'D' && k->col > 0) k->col--;
    else return;
    cursor_moved(p, now);
}

static void one_byte(mosh_predict_t *p, uint8_t b, const void *screen, uint64_t now)
{
    if (p->u8_need) {
        if ((b & 0xC0) == 0x80) {
            p->u8_cp = (p->u8_cp << 6) | (b & 0x3Fu);
            if (--p->u8_need == 0) print(p, p->u8_cp, screen, now);
            return;
        }
        p->u8_need = 0;
        become_tentative(p);
    }
    switch (p->k_state) {
    case K_ESC:
        p->k_state = b == '[' ? K_CSI : b == 'O' ? K_SS3 : K_GROUND;
        p->k_params = 0;
        if (p->k_state == K_GROUND) become_tentative(p);
        return;
    case K_CSI:
        if (b >= 0x40 && b <= 0x7E) {
            p->k_state = K_GROUND;
            if (p->k_params) become_tentative(p);   /* modifiers: unmodelled */
            else arrow(p, b, screen, now);
        } else if (b >= 0x20 && b < 0x40) {
            p->k_params++;
        } else {
            p->k_state = K_GROUND;
            become_tentative(p);
        }
        return;
    case K_SS3:
        p->k_state = K_GROUND;
        arrow(p, b, screen, now);
        return;
    default:
        break;
    }
    if (b == 0x1B)      { p->k_state = K_ESC; return; }
    if (b == 0x7F)      { backspace(p, screen, now); return; }
    if (b == '\r')      { become_tentative(p); newline_cr(p, screen, now); return; }
    if (b < 0x20)       { become_tentative(p); return; }
    if (b < 0x80)       { print(p, b, screen, now); return; }
    if (b >= 0xC2 && b <= 0xDF)      { p->u8_need = 1; p->u8_cp = b & 0x1Fu; }
    else if (b >= 0xE0 && b <= 0xEF) { p->u8_need = 2; p->u8_cp = b & 0x0Fu; }
    else if (b >= 0xF0 && b <= 0xF4) { p->u8_need = 3; p->u8_cp = b & 0x07u; }
    else become_tentative(p);
}

static void take_link(mosh_predict_t *p, const mosh_predict_link_t *l)
{
    p->sent = l->sent;
    p->late = l->echo_ack;
    p->interval = l->send_interval;
}

void mosh_predict_keys(mosh_predict_t *p, const uint8_t *keys, size_t len,
                       const void *screen, const mosh_predict_link_t *link,
                       uint64_t now)
{
    if (p->mode == MOSH_PREDICT_OFF) return;
    mosh_predict_cull(p, screen, link, now);
    for (size_t i = 0; i < len; i++) one_byte(p, keys[i], screen, now);
}

static validity_t cell_validity(const mosh_predict_t *p, const pcell_t *c,
                                const void *screen, int row, int col)
{
    if (!c->active) return V_INACTIVE;
    if (row >= p->rows || col >= p->cols) return V_WRONG;
    if (p->late < c->frame) return V_PENDING;
    if (c->unknown || blank(&c->cell)) return V_NO_CREDIT;
    if (scr(p, screen, row, col)->cp != c->cell.cp) return V_WRONG;
    for (int i = 0; i < c->n_orig; i++)
        if (c->orig[i] == c->cell.cp) return V_NO_CREDIT;
    return V_CORRECT;
}

static validity_t cursor_validity(const mosh_predict_t *p, const pcur_t *k,
                                  const void *screen)
{
    if (k->row < 0 || k->row >= p->rows || k->col < 0 || k->col >= p->cols)
        return V_WRONG;
    if (p->late < k->frame) return V_PENDING;
    int row, col;
    tsm_snap_cursor(screen, &row, &col);
    return row == k->row && col == k->col ? V_CORRECT : V_WRONG;
}

bool mosh_predict_active(const mosh_predict_t *p)
{
    if (p->n_cur) return true;
    for (int i = 0; i < PROWS; i++) {
        if (p->prow[i].row < 0) continue;
        for (int k = 0; k < p->cols; k++)
            if (p->prow[i].cells[k].active) return true;
    }
    return false;
}

void mosh_predict_cull(mosh_predict_t *p, const void *screen,
                       const mosh_predict_link_t *link, uint64_t now)
{
    if (p->mode == MOSH_PREDICT_OFF) return;
    take_link(p, link);

    if (p->interval > SHOW_ON_MS) p->slow = true;
    else if (p->slow && p->interval <= SHOW_OFF_MS && !mosh_predict_active(p))
        p->slow = false;
    if (p->interval > FLAG_ON_MS) p->flagging = true;
    else if (p->interval <= FLAG_OFF_MS) p->flagging = false;
    if (p->glitch > REPAIR_COUNT) p->flagging = true;

    for (int i = 0; i < PROWS; i++) {
        prow_t *r = &p->prow[i];
        if (r->row < 0) continue;
        if (r->row >= p->rows) {
            for (int k = 0; k < p->cols; k++) cell_reset(&r->cells[k]);
            r->row = -1;
            continue;
        }
        for (int k = 0; k < p->cols; k++) {
            pcell_t *c = &r->cells[k];
            switch (cell_validity(p, c, screen, r->row, k)) {
            case V_WRONG:
                if (!tentative(p, c->epoch)) {
                    mosh_predict_reset(p);
                    return;
                }
                kill_epoch(p, c->epoch, screen);
                break;
            case V_CORRECT: {
                if (c->epoch > p->confirmed) p->confirmed = c->epoch;
                if (now - c->at < LATE_MS && p->glitch > 0 &&
                    now >= p->last_quick + REPAIR_GAP_MS) {
                    p->glitch--;
                    p->last_quick = now;
                }
                /* The rest of the row takes the style the server drew. */
                const tsm_cell_t *real = scr(p, screen, r->row, k);
                for (int j = k; j < p->cols; j++) take_style(&r->cells[j].cell, real);
                cell_reset(c);
                break;
            }
            case V_NO_CREDIT:
                cell_reset(c);
                break;
            case V_PENDING:
                if (now - c->at >= VERY_LATE_MS) p->glitch = 2 * REPAIR_COUNT;
                else if (now - c->at >= LATE_MS && p->glitch < REPAIR_COUNT)
                    p->glitch = REPAIR_COUNT;
                break;
            default:
                break;
            }
        }
    }

    if (p->n_cur && cursor_validity(p, cursor(p), screen) == V_WRONG) {
        mosh_predict_reset(p);
        return;
    }
    int n = 0;
    for (int i = 0; i < p->n_cur; i++)
        if (cursor_validity(p, &p->cur[i], screen) == V_PENDING) p->cur[n++] = p->cur[i];
    p->n_cur = n;
}

bool mosh_predict_draw(const mosh_predict_t *p, const void *screen, void *out)
{
    if (p->mode == MOSH_PREDICT_OFF) return false;
    if (!p->slow && !p->glitch && p->mode != MOSH_PREDICT_ALWAYS) return false;

    bool any = false;
    for (int i = 0; i < p->n_cur && !any; i++) any = !tentative(p, p->cur[i].epoch);
    for (int i = 0; i < PROWS && !any; i++) {
        if (p->prow[i].row < 0) continue;
        for (int k = 0; k < p->cols && !any; k++) {
            const pcell_t *c = &p->prow[i].cells[k];
            any = c->active && !tentative(p, c->epoch);
        }
    }
    if (!any) return false;

    memcpy(out, screen, tsm_snap_size(p->cols, p->rows));
    for (int i = 0; i < p->n_cur; i++)
        if (!tentative(p, p->cur[i].epoch))
            tsm_snap_set_cursor(out, p->cur[i].row, p->cur[i].col);

    tsm_cell_t *grid = tsm_snap_cells(out);
    for (int i = 0; i < PROWS; i++) {
        const prow_t *r = &p->prow[i];
        if (r->row < 0 || r->row >= p->rows) continue;
        for (int k = 0; k < p->cols; k++) {
            const pcell_t *c = &r->cells[k];
            if (!c->active || tentative(p, c->epoch)) continue;
            tsm_cell_t *dst = &grid[(size_t)r->row * p->cols + k];
            const bool flag = p->flagging && !(blank(&c->cell) && blank(dst));
            if (c->unknown) {
                if (flag && k != p->cols - 1) dst->attrs |= CELL_ATTR_UNDERLINE;
                continue;
            }
            if (memcmp(dst, &c->cell, sizeof(*dst)) != 0) {
                *dst = c->cell;
                if (flag) dst->attrs |= CELL_ATTR_UNDERLINE;
            }
        }
    }
    return true;
}

mosh_predict_t *mosh_predict_new(int cols, int rows, mosh_predict_mode_t mode)
{
    mosh_predict_t *p = heap_caps_calloc(1, sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_calloc(1, sizeof(*p), MALLOC_CAP_8BIT);
    if (!p) return NULL;
    const size_t n = (size_t)PROWS * (size_t)cols;
    p->store = heap_caps_calloc(n, sizeof(pcell_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p->store) p->store = heap_caps_calloc(n, sizeof(pcell_t), MALLOC_CAP_8BIT);
    if (!p->store) {
        heap_caps_free(p);
        return NULL;
    }
    p->mode = mode;
    p->cols = cols;
    p->rows = rows;
    for (int i = 0; i < PROWS; i++) {
        p->prow[i].row = -1;
        p->prow[i].cells = p->store + (size_t)i * cols;
    }
    p->epoch = 1;
    return p;
}

void mosh_predict_free(mosh_predict_t *p)
{
    if (!p) return;
    heap_caps_free(p->store);
    heap_caps_free(p);
}
