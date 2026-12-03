/*
 * ui_part.c — the kit's parts (ui_part.h): slabs on the theme
 * background. A part asks ui_look() for its styles and paints cells.
 * Each function ports its sketch in tools/uimock/sketches-mo.js.
 * ui_part honours UI_PART_ROOMY (pad 3). Value controls (ui_switch,
 * ui_chips) keep their colours under focus and add the bars.
 */

#include "cyberdeck_ui.h"
#include "ui_pure.h"

#include <stdio.h>
#include <string.h>

/* Key focus is one colour on every part. Labels beside values share a hue. */
#define PART_FOCUS OVERLAY_COL_AMBER
#define PART_LABEL OVERLAY_COL_CYAN

static const char *str(const char *s) { return s ? s : ""; }

static bool has(const char *s) { return s && *s; }

void ui_slate(void)
{
    ui_pen(OVERLAY_COL_DEFAULT);
    ui_fill(0, 0, ui_cols(), ui_rows(), UI_TEXT);
}

ui_slate_t ui_slate_page(void)
{
    ui_slate();
    ui_slate_t p;
    p.m = ui_metrics();
    ui_rect_t r = ui_rect(0, 0, ui_cols(), ui_rows());
    p.status = ui_cut_bottom(&r, 1);
    p.body   = ui_inset(r, p.m.margin, 0);
    p.area   = p.body;
    p.header = ui_cut_top(&p.body, 3);
    return p;
}

ui_look_t ui_look(ui_id_t id, uint8_t tone, uint8_t accent, uint8_t flags)
{
    const bool focus = id && ui_focused(id);
    const bool down  = (flags & UI_PART_LIT) || (id && ui_pressed(id));
    ui_look_t k = { 0 };

    if (flags & UI_PART_OFF) {
        k.pen = OVERLAY_COL_DEFAULT;
        k.fill = UI_PANEL;
        k.edge = UI_PANEL_EDGE;
        k.title = k.detail = UI_PANEL_MUTED;
        k.card = k.off = true;
    } else if (focus || down) {
        k.pen = focus ? PART_FOCUS : accent;
        k.fill = k.detail = UI_FOCUS;
        k.edge = UI_FOCUS_EDGE;
        k.title = UI_FOCUS | UI_BOLD;
        k.focus = focus;
    } else if (tone == UI_TONE_SOLID) {
        k.pen = accent;
        k.fill = k.detail = UI_BAR;
        k.edge = UI_BAR_EDGE;
        k.title = UI_BAR | UI_BOLD;
    } else if (tone == UI_TONE_TINT) {
        k.pen = accent;
        k.fill = k.detail = UI_WELL;
        k.edge = UI_WELL_EDGE;
        k.title = UI_WELL | UI_BOLD;
    } else {
        k.pen = OVERLAY_COL_DEFAULT;
        k.fill = UI_PANEL;
        k.edge = UI_PANEL_EDGE;
        k.title = UI_PANEL | ((flags & UI_PART_PLAIN) ? 0 : UI_BOLD);
        k.detail = UI_PANEL_MUTED;
        k.card = true;
    }
    return k;
}

void ui_slab(ui_rect_t r, const ui_look_t *k)
{
    const int x1 = r.x + r.w - 1, y1 = r.y + r.h - 1;
    ui_pen(k->pen);
    for (int x = r.x; x <= x1; x++) {
        ui_putch(x, r.y, UI_HALF_DN, k->edge);
        ui_putch(x, y1, UI_HALF_UP, k->edge);
    }
    ui_fill(r.x, r.y + 1, r.w, r.h - 2, k->fill);
}

void ui_stripe(ui_rect_t r, uint8_t accent)
{
    ui_pen(accent);
    ui_putch(r.x, r.y, UI_HALF_DN, UI_BAR_EDGE);
    for (int y = r.y + 1; y < r.y + r.h - 1; y++)
        ui_putch(r.x, y, ' ', UI_BAR);
    ui_putch(r.x, r.y + r.h - 1, UI_HALF_UP, UI_BAR_EDGE);
    ui_pen(OVERLAY_COL_DEFAULT);
}

/* One bar column: corner glyphs in the edge style, the middle in `ms`. */
static void bar_col(int x, ui_rect_t r, uint16_t top, uint16_t mid,
                    uint16_t bot, const ui_look_t *k, uint8_t ms)
{
    ui_putch(x, r.y, top, k->edge);
    for (int y = r.y + 1; y < r.y + r.h - 1; y++)
        ui_putch(x, y, mid, ms);
    ui_putch(x, r.y + r.h - 1, bot, k->edge);
}

void ui_focus_bars(ui_rect_t r, const ui_look_t *k, bool striped)
{
    if (!k->focus) return;
    ui_pen(k->pen);
    if (striped)
        bar_col(r.x + 1, r, UI_QUAD_LR, UI_LHALF, UI_QUAD_UR, k, k->fill);
    else
        bar_col(r.x, r, UI_QUAD_LL, UI_RHALF, UI_QUAD_UL, k, k->fill);
    bar_col(r.x + r.w - 1, r, UI_QUAD_LR, UI_LHALF, UI_QUAD_UR, k, k->fill);
}

void ui_panel(ui_rect_t r, uint8_t stripe)
{
    const ui_look_t k = ui_look(0, UI_TONE_CARD, 0, 0);
    ui_slab(r, &k);
    if (stripe) ui_stripe(r, stripe);
}

void ui_units(ui_rect_t r, const char *text, uint8_t value, uint8_t unit,
              int align)
{
    if (!text) return;
    ui_text(r, text, value, align);
    if (value == unit || ui_rect_empty(r)) return;

    const int len = ui_len(text);
    const int n = len < r.w ? len : r.w;
    const int x0 = r.x + (align == UI_CENTER ? (r.w - n) >> 1
                        : align == UI_RIGHT ? r.w - n : 0);
    const int last = len > r.w ? n - 1 : n;
    bool after_number = false;
    int i = 0;
    const char *p = text;

    while (i < len) {
        if (*p == ' ') { p++; i++; continue; }
        const char *w = p;
        int j = i;
        while (*p && *p != ' ') { ui_utf8_next(&p); j++; }
        const bool number = ui_is_number(w, (int)(p - w));
        if (!number && after_number) {
            const char *q = w;
            for (int c = i; c < j && c < last; c++)
                ui_putch(x0 + c, r.y, ui_utf8_next(&q), unit);
        }
        after_number = number;
        i = j;
    }
}

bool ui_part(ui_rect_t r, ui_id_t id, const ui_part_t *p, ui_part_box_t *box)
{
    if (r.w < 4 || r.h < 3) { ui_fault(); return false; }
    const bool off = p->flags & UI_PART_OFF;
    if (!off) ui_hot(r, id);
    const ui_look_t k = ui_look(id, p->tone, p->accent, p->flags);
    ui_slab(r, &k);
    if (!k.off && p->stripe) ui_stripe(r, p->stripe);
    ui_focus_bars(r, &k, !k.off && p->stripe);
    ui_pen(k.pen);

    const int pad = p->pad ? p->pad
                  : (p->flags & UI_PART_ROOMY) ? 3 : (r.w >= 10 ? 2 : 1);
    const ui_rect_t inn = ui_rect(r.x + pad, r.y + 1, r.w - 2 * pad, r.h - 2);
    const bool two = has(p->detail);
    const int y = ui_centre(inn.y, inn.h, two ? 2 : 1);
    const int al = (p->flags & UI_PART_CENTER) ? UI_CENTER : UI_LEFT;
    int w = inn.w - p->reserve;

    if (has(p->right)) {
        const int n = ui_len(p->right);
        const ui_rect_t rr = ui_rect(inn.x + w - n, y, n, 1);
        if (p->flags & UI_PART_UNITS)
            ui_units(rr, p->right, (uint8_t)(k.title & ~UI_BOLD), k.detail,
                     UI_RIGHT);
        else
            ui_text(rr, p->right,
                    (p->flags & UI_PART_RIGHT_BOLD) ? k.title : k.detail,
                    UI_RIGHT);
        w -= n + 1;
    }
    ui_text(ui_rect(inn.x, y, w, 1), str(p->title), k.title, al);
    if (two) {
        const bool mark = p->detail_pen && k.card && !k.off;
        if (mark) ui_pen(p->detail_pen);
        ui_text(ui_rect(inn.x, y + 1, inn.w - p->reserve, 1), p->detail,
                mark ? k.title : k.detail, al);
    }
    ui_pen(OVERLAY_COL_DEFAULT);
    if (box) { box->k = k; box->y = y; box->inn = inn; }
    return true;
}

bool ui_push(ui_rect_t r, ui_id_t id, const char *label, uint8_t tone,
             uint8_t accent, uint8_t flags)
{
    const ui_part_t p = { .title = label, .tone = tone, .accent = accent,
                          .flags = (uint8_t)(flags | UI_PART_CENTER) };
    return ui_part(r, id, &p, NULL);
}

void ui_pill(ui_rect_t *header, ui_id_t id, const char *label, uint8_t tone,
             uint8_t accent, uint8_t flags)
{
    ui_push(ui_cut_right(header, ui_len(label) + 4), id, label, tone, accent,
            flags);
    ui_cut_right(header, 1);
}

void ui_caption(ui_rect_t r, const char *text)
{
    ui_pen(OVERLAY_COL_DEFAULT);
    ui_text(ui_rect(r.x + 2, ui_centre(r.y, r.h, 1), r.w - 4, 1), str(text),
            UI_TEXT, UI_LEFT);
}

int ui_wordmark(ui_rect_t r, const char *word, const char *version)
{
    static const uint8_t SPECTRUM[6] = {
        OVERLAY_COL_RED, OVERLAY_COL_AMBER, OVERLAY_COL_GREEN,
        OVERLAY_COL_CYAN, OVERLAY_COL_BLUE, OVERLAY_COL_MAGENTA,
    };
    const int n = ui_len(word);
    if (n == 0 || r.w < 1 + n) return 0;
    char ver[24];
    snprintf(ver, sizeof ver, "%.*s", (int)strcspn(str(version), "-"),
             str(version));
    const int vn = ui_len(ver);
    const int x = r.x + 1, y = ui_centre(r.y, r.h, 1);
    ui_pen(OVERLAY_COL_WHITE);
    ui_text(ui_rect(x, y, n, 1), word, UI_TEXT | UI_BOLD, UI_LEFT);
    for (int i = 0; i < n; i++) {
        ui_pen(SPECTRUM[i * 6 / n]);
        ui_putch(x + i, y + 1, UI_HALF_UP, UI_BAR_EDGE);
    }
    ui_pen(OVERLAY_COL_DEFAULT);
    if (vn == 0 || r.w < 2 + n + vn) return 1 + n;
    ui_text(ui_rect(x + n + 1, y, vn, 1), ver, UI_MUTED, UI_LEFT);
    return 2 + n + vn;
}

int ui_form_row(ui_rect_t body, const ui_form_cols_t *g, int i,
                const char *cap, const char *cap2)
{
    const int y = body.y + i * 3;
    ui_caption(ui_rect(body.x, y, g->cap_w, 3), cap);
    if (has(cap2)) ui_caption(ui_rect(g->x2 - g->cap2_w, y, g->cap2_w, 3), cap2);
    return y;
}

/* Key focus on a value control: the bars alone, in the focus colour. */
static const ui_look_t FOCUS_BARS = { .pen = PART_FOCUS, .fill = UI_FOCUS,
                                      .edge = UI_FOCUS_EDGE, .focus = true };

/* Focus beats a finger on a value control. */
static bool val_down(ui_id_t id, bool *focus)
{
    *focus = ui_focused(id);
    return !*focus && ui_pressed(id);
}

void ui_switch(ui_rect_t r, ui_id_t id, bool on, uint8_t flags)
{
    if (r.w < UI_SWITCH_W || r.h < 3) { ui_fault(); return; }
    const ui_rect_t sr = ui_rect(r.x, r.y, UI_SWITCH_W, r.h);
    const int y = ui_centre(sr.y, sr.h, 1);
    const bool off = flags & UI_PART_OFF;
    bool focus = false, down = false;
    if (!off) {
        ui_hot(sr, id);
        down = val_down(id, &focus);
    }
    const int kn = 4, tn = UI_SWITCH_W - kn;
    const uint8_t acc = on ? OVERLAY_COL_GREEN : OVERLAY_COL_DEFAULT;
    ui_look_t t = { .pen = OVERLAY_COL_DEFAULT, .fill = UI_PANEL,
                    .edge = UI_PANEL_EDGE, .title = UI_PANEL_MUTED };
    if (!off && down)
        t = (ui_look_t){ .pen = acc, .fill = UI_FOCUS, .edge = UI_FOCUS_EDGE,
                         .title = UI_FOCUS | UI_BOLD };
    else if (!off && on)
        t = (ui_look_t){ .pen = OVERLAY_COL_GREEN, .fill = UI_WELL,
                         .edge = UI_WELL_EDGE, .title = UI_WELL | UI_BOLD };
    const ui_look_t knob = off
        ? (ui_look_t){ .pen = OVERLAY_COL_DEFAULT, .fill = UI_WELL, .edge = UI_WELL_EDGE }
        : (ui_look_t){ .pen = acc, .fill = UI_BAR, .edge = UI_BAR_EDGE };
    ui_slab(ui_rect(sr.x + (on ? 0 : kn), sr.y, tn, sr.h), &t);
    ui_slab(ui_rect(sr.x + (on ? tn : 0), sr.y, kn, sr.h), &knob);
    ui_pen(t.pen);
    ui_text(ui_rect(sr.x + (on ? 1 : kn), y, tn - 1, 1), on ? "On" : "Off",
            t.title, UI_CENTER);
    if (focus) ui_focus_bars(sr, &FOCUS_BARS, false);
    ui_pen(OVERLAY_COL_DEFAULT);
}

void ui_chips(ui_rect_t r, ui_id_t id_base, const char *const *labels,
              int n, int value, uint8_t accent)
{
    if (ui_chips_w(labels, n) > r.w || r.h < 3) { ui_fault(); return; }
    const uint8_t acc = accent ? accent : OVERLAY_COL_BLUE;
    const int y = ui_centre(r.y, r.h, 1), y1 = r.y + r.h - 1;
    bool was_quiet = true;
    int x = r.x;

    for (int i = 0; i < n; i++) {
        const ui_id_t id = (ui_id_t)(id_base + i);
        const int w = ui_chips_w(&labels[i], 1);
        const ui_rect_t sr = ui_rect(x, r.y, w, r.h);
        const bool chosen = i == value;
        bool focus;
        ui_hot(sr, id);
        const bool down = val_down(id, &focus);
        const ui_look_t k = down
            ? (ui_look_t){ .pen = chosen ? acc : OVERLAY_COL_DEFAULT,
                           .fill = UI_FOCUS, .edge = UI_FOCUS_EDGE,
                           .title = UI_FOCUS }
            : (ui_look_t){ .pen = OVERLAY_COL_DEFAULT, .fill = UI_PANEL,
                           .edge = UI_PANEL_EDGE, .title = UI_PANEL };
        ui_slab(sr, &k);
        if (chosen) {
            ui_pen(acc);
            for (int c = 0; c < w; c++)
                ui_putch(x + c, y1, UI_HALF_UP, UI_BAR_EDGE);
        }
        /* A thin tick parts two quiet neighbours. */
        const bool quiet = !focus && !down;
        if (i > 0 && quiet && was_quiet) {
            ui_pen(OVERLAY_COL_DEFAULT);
            ui_putch(x, y, UI_LEFT_1, UI_PANEL_MUTED);
        }
        was_quiet = quiet;
        ui_pen(k.pen);
        ui_text(ui_rect(x, y, w, 1), labels[i],
                (uint8_t)(k.title | (chosen ? UI_BOLD : 0)), UI_CENTER);
        if (focus) ui_focus_bars(sr, &FOCUS_BARS, false);
        ui_pen(OVERLAY_COL_DEFAULT);
        x += w;
    }
}

ui_rect_t ui_pages(ui_rect_t header, ui_id_t prev, ui_id_t next,
                   int page, int pages)
{
    if (pages <= 1) return header;
    ui_rect_t r = ui_cut_right(&header, UI_PAGES_W);
    const int y = ui_centre(r.y, r.h, 1);
    const ui_rect_t pr = ui_cut_left(&r, 6), nx = ui_cut_right(&r, 6);
    ui_push(pr, prev, UI_S_POINT_L, UI_TONE_CARD, 0,
            page <= 0 ? UI_PART_OFF : 0);
    ui_push(nx, next, UI_S_ARROW, UI_TONE_CARD, 0,
            page >= pages - 1 ? UI_PART_OFF : 0);
    ui_pen(OVERLAY_COL_DEFAULT);
    char label[24];
    snprintf(label, sizeof label, "%d/%d", page + 1, pages);
    ui_text(ui_rect(r.x, y, r.w, 1), label, UI_TEXT | UI_BOLD, UI_CENTER);
    ui_cut_right(&header, 1);
    return header;
}

void ui_rail(ui_rect_t r, int page, int pages)
{
    if (pages <= 1 || r.h < 2) return;
    int at;
    const int thumb = ui_rail_thumb(r.h, page, pages, &at);
    ui_pen(OVERLAY_COL_DEFAULT);
    for (int i = 0; i < r.h; i++)
        ui_putch(r.x, r.y + i, UI_RHALF,
                 i >= at && i < at + thumb ? UI_MUTED : UI_PANEL_EDGE);
}

void ui_title(ui_rect_t r, const char *path, const char *title,
              const char *note, bool back)
{
    const int y = ui_centre(r.y, r.h, 1);
    if (!back) {
        const int tl = ui_len(title);
        ui_pen(OVERLAY_COL_DEFAULT);
        ui_text(ui_rect(r.x + 1, y, tl, 1), title, UI_TEXT | UI_BOLD, UI_LEFT);
        if (has(note) && r.w - tl - 3 >= ui_len(note))
            ui_text(ui_rect(r.x + tl + 3, y, r.w - tl - 3, 1), note, UI_MUTED,
                    UI_LEFT);
        return;
    }
    ui_hot(r, UI_ID_BACK);
    const ui_look_t k = ui_look(UI_ID_BACK, UI_TONE_TINT, OVERLAY_COL_BLUE, 0);
    ui_slab(r, &k);
    ui_focus_bars(r, &k, false);
    int x = r.x + 2;
    ui_putch(x, y, UI_POINT_L, k.title);
    x += 3;
    if (has(path)) {
        const int pl = ui_len(path);
        ui_puts_u8(x, y, path, k.detail);
        ui_puts_u8(x + pl, y, " /", k.detail);
        x += pl + 3;
    }
    const int room = r.x + r.w - 2 - x;
    const int nl = has(note) ? ui_len(note) : 0;
    ui_text(ui_rect(x, y, room - (nl ? nl + 2 : 0), 1), title, k.title,
            UI_LEFT);
    if (nl)
        ui_text(ui_rect(r.x + r.w - 2 - nl, y, nl, 1), note, k.detail,
                UI_RIGHT);
    ui_pen(OVERLAY_COL_DEFAULT);
}

void ui_info(ui_rect_t r, const ui_info_row_t *rows, int n, uint8_t stripe)
{
    if (r.h != n + 2) { ui_fault(); return; }
    ui_panel(r, stripe);

    int lw = 0;
    for (int i = 0; i < n; i++) {
        const int l = ui_len(str(rows[i].label));
        if (l > lw) lw = l;
    }
    lw += 2;
    for (int i = 0; i < n; i++) {
        const ui_info_row_t *w = &rows[i];
        const int y = r.y + 1 + i, vx = r.x + 2 + lw, vw = r.w - 4 - lw;
        const int vl = ui_len(w->value);
        ui_pen(w->label_pen ? w->label_pen : PART_LABEL);
        ui_text(ui_rect(r.x + 2, y, lw, 1), str(w->label),
                w->label_pen ? UI_PANEL | UI_BOLD : UI_PANEL_MUTED, UI_LEFT);
        ui_pen(w->value_pen);
        if (w->value_pen)
            ui_text(ui_rect(vx, y, vw, 1), str(w->value), UI_PANEL | UI_BOLD,
                    UI_LEFT);
        else
            ui_units(ui_rect(vx, y, vw, 1), str(w->value), UI_PANEL,
                     UI_PANEL_MUTED, UI_LEFT);
        if (has(w->tail)) {
            ui_pen(w->tail_pen);
            ui_text(ui_rect(vx + vl + 2, y, vw - vl - 2, 1), w->tail,
                    UI_PANEL | UI_BOLD, UI_LEFT);
        }
    }
    ui_pen(OVERLAY_COL_DEFAULT);
}

void ui_qr(ui_rect_t r, int size, bool (*mod)(int x, int y),
           const char *caption)
{
    const int span = ui_qr_w(size), crows = ui_qr_h(size) - 1;
    ui_pen(OVERLAY_COL_WHITE);
    ui_fill(r.x, r.y, r.w, r.h, UI_BAR);
    for (int cr = 0; cr < crows; cr++) {
        for (int cc = 0; cc < span; cc++) {
            const int my = 2 * cr - UI_QR_ZONE;
            const uint16_t g = ui_qr_glyph(mod(cc - UI_QR_ZONE, my),
                                           mod(cc - UI_QR_ZONE, my + 1));
            if (g != ' ') ui_putch(r.x + cc, r.y + cr, g, UI_BAR);
        }
    }
    if (r.h > crows)
        ui_text(ui_rect(r.x, r.y + crows, r.w, 1), str(caption), UI_BAR,
                UI_CENTER);
    ui_pen(OVERLAY_COL_DEFAULT);
}

int ui_state(ui_rect_t r, const char *mark, uint8_t pen, const char *text)
{
    char lines[2][UI_STEP_TEXT];
    int n = ui_wrap_n(str(text), r.w - 4, lines, 2);
    if (n > r.h) n = r.h < 0 ? 0 : r.h;
    ui_pen(pen);
    if (n > 0)
        ui_text(ui_rect(r.x + 2, r.y, 1, 1), str(mark), UI_TEXT | UI_BOLD,
                UI_LEFT);
    for (int i = 0; i < n; i++)
        ui_text(ui_rect(r.x + 4, r.y + i, r.w - 4, 1), lines[i], UI_TEXT,
                UI_LEFT);
    ui_pen(OVERLAY_COL_DEFAULT);
    return n;
}

/* Rows of a panel: the first lines of @p text, then plain @p text2. */
static int state_rows(ui_info_row_t *rows, char (*a)[UI_STEP_TEXT],
                      char (*b)[UI_STEP_TEXT], const ui_onboard_t *o, int vw)
{
    const int na = ui_wrap_n(str(o->state), vw, a, 2);
    for (int i = 0; i < na; i++)
        rows[i] = (ui_info_row_t){ .label = i ? "" : str(o->mark),
                                   .value = a[i], .value_pen = OVERLAY_COL_WHITE,
                                   .label_pen = i ? 0 : o->pen };
    int n = na;
    if (has(o->state2)) {
        const int nb = ui_wrap_n(o->state2, vw, b, 2);
        for (int i = 0; i < nb; i++)
            rows[n++] = (ui_info_row_t){ .label = "", .value = b[i] };
    }
    return n;
}

void ui_onboard(ui_rect_t body, const ui_onboard_t *o)
{
    ui_rect_t left = body;
    const int qw = ui_qr_w(o->qr_size);
    const int qh = o->qr_mod ? ui_qr_rows(o->qr_size, body.w, body.h) : 0;
    char a[2][UI_STEP_TEXT], b[2][UI_STEP_TEXT];
    ui_info_row_t rows[16];

    if (qh) {
        ui_qr(ui_rect(body.x + body.w - qw, body.y, qw, qh), o->qr_size,
              o->qr_mod, o->qr_caption);
        left.w = body.w - qw - 2;
    }
    if (o->nsteps <= 0) {
        const int w = left.w < 46 ? left.w : 46;
        ui_onboard_t head = *o;
        head.state2 = NULL;
        int n = state_rows(rows, a, b, &head, w - 4 - 3);
        rows[n++] = (ui_info_row_t){ .label = "", .value = "" };
        rows[n++] = (ui_info_row_t){ .label = "", .value = str(o->state2) };
        ui_info(ui_center(left, w, n + 2), rows, n, o->pen);
        return;
    }

    ui_step_line_t lines[16];
    const int n = ui_steps_wrap(o->steps, o->nsteps, left.w - 4 - 3, lines, 16);
    for (int i = 0; i < n; i++)
        rows[i] = (ui_info_row_t){ .label = lines[i].label,
                                   .value = lines[i].text,
                                   .value_pen = lines[i].pen,
                                   .label_pen = lines[i].label_pen };
    ui_info(ui_cut_top(&left, n + 2), rows, n, 0);
    ui_cut_top(&left, 1);
    if (!has(o->state2)) {
        ui_state(left, o->mark, o->pen, o->state);
        return;
    }
    const int ns = state_rows(rows, a, b, o, left.w - 4 - 3);
    ui_info(ui_cut_top(&left, ns + 2), rows, ns, o->pen);
}

#define SB_BLINK_FRAMES 8        /* BUSY blink half-period                */
#define SB_ALERT_ICON   0x2718u  /* heavy ballot x                        */

/* One chip cell's look. Blink swaps whole styles: OR-ing two would alias
 * to a third (docs/overlay-style.md). */
static void sb_look(const ui_sb_cell_t *c, uint8_t accent, uint32_t frame,
                    uint16_t *cp, uint8_t *style, uint8_t *pen)
{
    *cp = c->cp;
    switch (c->state) {
    case UI_SB_ON:
        *style = UI_FOCUS;
        *pen   = c->accent ? c->accent : accent;
        break;
    case UI_SB_BUSY:
        if (!c->keep) *cp = spinner_glyph(frame);
        *style = (frame / SB_BLINK_FRAMES) & 1 ? UI_WELL : UI_FOCUS;
        *pen   = OVERLAY_COL_AMBER;
        break;
    case UI_SB_ALERT:
        if (!c->keep) *cp = SB_ALERT_ICON;
        *style = UI_FOCUS;
        *pen   = OVERLAY_COL_RED;
        break;
    case UI_SB_DIM:
        *style = UI_FOCUS_MUTED;
        *pen   = c->accent ? c->accent : accent;
        break;
    default:                     /* OFF: a grey well */
        *style = UI_WELL;
        *pen   = c->accent ? c->accent : OVERLAY_COL_DEFAULT;
        break;
    }
}

/* A chip: an opening pad, its cells, an optional stretch, a closing pad.
 * Both pads take the first cell's look, never a lock cell's, so the run
 * reads as one wash. The stretch takes that look without the blink. */
static int sb_chip(int x, int y, const ui_sb_chip_t *c, uint32_t frame,
                   const char *xtext, int xw)
{
    uint16_t cp;
    uint8_t  style, pen;

    sb_look(&c->cell[0], c->accent, frame, &cp, &style, &pen);
    const uint8_t pad_style = style, pad_pen = pen;
    ui_pen(pen);
    ui_putch(x++, y, ' ', style | UI_BOLD);
    for (int i = 0; i < c->n; i++) {
        sb_look(&c->cell[i], c->accent, frame, &cp, &style, &pen);
        ui_pen(pen);
        ui_putch(x++, y, cp, style | UI_BOLD);
    }
    uint8_t end_style = pad_style, end_pen = pad_pen;
    if (xw > 0) {
        sb_look(&c->cell[0], c->accent, 0, &cp, &end_style, &end_pen);
        ui_pen(end_pen);
        for (int i = 0; i < xw; i++)
            ui_putch(x++, y, i ? ui_utf8_next(&xtext) : ' ',
                     end_style | UI_BOLD);
    }
    ui_pen(end_pen);
    ui_putch(x++, y, ' ', end_style | UI_BOLD);
    ui_pen(OVERLAY_COL_DEFAULT);
    return x;
}

static uint8_t note_pen(uint8_t tone)
{
    return tone == UI_NOTE_GOOD  ? OVERLAY_COL_GREEN
         : tone == UI_NOTE_ALERT ? OVERLAY_COL_RED : OVERLAY_COL_DEFAULT;
}

void ui_status(ui_rect_t r, const ui_status_t *s)
{
    const int y = r.y, left = r.x + 1;
    ui_pen(OVERLAY_COL_DEFAULT);
    ui_fill(r.x, y, r.w, 1, UI_PANEL);

    int clock_x = r.x + r.w;
    if (has(s->clock)) {
        const int n = ui_len(s->clock);
        clock_x = r.x + r.w - (n + 2) - 1;
        ui_pen(OVERLAY_COL_BLUE);
        ui_putch(clock_x, y, ' ', UI_FOCUS | UI_BOLD);
        ui_text(ui_rect(clock_x + 1, y, n, 1), s->clock, UI_FOCUS | UI_BOLD,
                UI_LEFT);
        ui_putch(clock_x + 1 + n, y, ' ', UI_FOCUS | UI_BOLD);
        ui_pen(OVERLAY_COL_DEFAULT);
    }

    int x = left;
    for (int i = 0; i < s->nchips; i++) {
        const ui_sb_chip_t *c = &s->chips[i];
        if (c->n == 0 || c->cell[0].state == UI_SB_ABSENT) continue;
        if (x > left) x++;
        x += c->n + 2;
    }
    int xw = 0;
    if (has(s->xtext) && s->xchip >= 0 && s->xchip < s->nchips) {
        xw = 1 + ui_len(s->xtext);
        if (xw > s->xw) xw = s->xw;
        const int room = ui_sb_room(x, clock_x, has(s->note));
        if (xw > room) xw = room;
    }
    x = left;
    for (int i = 0; i < s->nchips; i++) {
        const ui_sb_chip_t *c = &s->chips[i];
        if (c->n == 0 || c->cell[0].state == UI_SB_ABSENT) continue;
        if (x > left) {
            ui_pen(OVERLAY_COL_DEFAULT);
            ui_putch(x++, y, UI_VLINE, UI_PANEL);
        }
        const bool more = i == s->xchip && xw > 0;
        x = sb_chip(x, y, c, s->frame, s->xtext, more ? xw : 0);
    }

    const bool note = has(s->note);
    const ui_note_span_t sp = ui_note_span(left, x, clock_x, note);
    if (note) {
        if (sp.whole) ui_fill(left, y, clock_x - left, 1, UI_PANEL);
        ui_pen(note_pen(s->tone));
        ui_text(ui_rect(sp.x, y, sp.w, 1), s->note, UI_PANEL | UI_BOLD,
                UI_LEFT);
    } else {
        const bool ring = ui_focused(ui_focus_get());
        const char *hint = ring && has(s->hint_keys) ? s->hint_keys
                                                     : s->hint_touch;
        if (has(hint)) {
            ui_pen(OVERLAY_COL_DEFAULT);
            ui_text(ui_rect(sp.x, y, sp.w, 1), hint, UI_PANEL_MUTED, UI_LEFT);
        }
    }
    ui_pen(OVERLAY_COL_DEFAULT);
}

void ui_toast(ui_rect_t r, const char *text, uint8_t tone)
{
    const bool mark = tone == UI_NOTE_GOOD;
    const int w = ui_toast_w(ui_len(text), mark, r.w);
    if (w == 0) return;
    const int x = r.x + r.w - w;
    ui_pen(OVERLAY_COL_DEFAULT);
    ui_fill(x, r.y, w, 1, UI_PANEL);
    ui_pen(note_pen(tone));
    int tx = x + 1;
    if (mark) {
        ui_putch(tx, r.y, 0x2713, UI_PANEL | UI_BOLD);
        tx += 2;
    }
    ui_text(ui_rect(tx, r.y, x + w - 1 - tx, 1), text, UI_PANEL | UI_BOLD,
            UI_LEFT);
    ui_pen(OVERLAY_COL_DEFAULT);
}

/* The card's count text and its layout in @p room cells. */
static bool card_plan(int room, const ui_card_t *c, char extra[12],
                      ui_card_plan_t *p)
{
    extra[0] = '\0';
    if (c->extra > 0) snprintf(extra, 12, "+%d", c->extra);
    return ui_card_plan(room, str(c->host), ui_len(extra), str(c->title),
                        str(c->body), p);
}

int ui_card_w(int room, const ui_card_t *c)
{
    char extra[12];
    ui_card_plan_t p;
    return card_plan(room, c, extra, &p) ? p.w : 0;
}

ui_rect_t ui_card(ui_rect_t area, ui_id_t id, const ui_card_t *c)
{
    char extra[12];
    ui_card_plan_t p;
    if (!card_plan(area.w, c, extra, &p)) return ui_rect(0, 0, 0, 0);
    const int ew = extra[0] ? ui_len(extra) + 2 : 0;

    const ui_rect_t r = ui_rect(area.x + area.w - p.w, area.y, p.w, p.h);
    const ui_rect_t hit = ui_rect(r.x, r.y, r.w, r.h > 3 ? r.h : 3);
    const int x = r.x + 2;
    ui_hot(hit, id);

    ui_pen(OVERLAY_COL_BLUE);
    ui_fill(r.x, r.y, r.w, 1, UI_WELL);
    ui_putch(r.x + r.w - 2, r.y, 0x2718, UI_WELL);
    if (extra[0])
        ui_text(ui_rect(r.x + r.w - 3 - ew, r.y, ew - 1, 1), extra,
                UI_WELL | UI_BOLD, UI_RIGHT);
    ui_text(ui_rect(x, r.y, p.tw - 2 - ew, 1), str(c->host), UI_WELL | UI_BOLD,
            UI_LEFT);

    ui_pen(OVERLAY_COL_DEFAULT);
    ui_fill(r.x, r.y + 1, r.w, r.h - 1, UI_PANEL);
    int y = r.y + 1;
    if (p.has_title)
        ui_text(ui_rect(x, y++, p.tw, 1), c->title, UI_PANEL | UI_BOLD, UI_LEFT);
    for (int i = 0; i < p.nlines; i++) {
        /* The last line runs to the end of the body. */
        char line[UI_CARD_MAX_W * 3 + 1];
        const char *text = p.line[i].s;
        if (i < p.nlines - 1) {
            ui_span_put(line, sizeof line, p.line[i]);
            text = line;
        }
        ui_text(ui_rect(x, y++, p.tw, 1), text, UI_PANEL, UI_LEFT);
    }

    ui_pen(c->accent);
    for (int i = 0; i < r.h; i++) ui_putch(r.x, r.y + i, ' ', UI_BAR);
    ui_pen(OVERLAY_COL_DEFAULT);
    return hit;
}

#define SHEET_COL 27   /* one column of actions */
#define SHEET_LW  9    /* the label column of its text lines */

static void sheet_label(int x, int y, const char *text)
{
    ui_pen(OVERLAY_COL_CYAN);
    ui_text(ui_rect(x, y, SHEET_LW, 1), text, UI_TEXT, UI_LEFT);
    ui_pen(OVERLAY_COL_DEFAULT);
}

ui_rect_t ui_sheet(const ui_sheet_t *s)
{
    const int cols = ui_cols(), rows = ui_rows();
    const int cw = SHEET_COL, g = ui_metrics().gutter;

    ui_dim();
    const ui_rect_t area = ui_rect(0, 0, cols, rows > 1 ? rows - 1 : rows);
    const ui_rect_t sheet = ui_center(area, 2 * cw + g + 2, 18);
    ui_fill(sheet.x, sheet.y, sheet.w, sheet.h, UI_TEXT);
    ui_rect_t inn = ui_inset(sheet, 1, 1);
    const int x2 = inn.x + cw + g;

    ui_focus_default(s->id_status);
    ui_title(ui_cut_top(&inn, 3), "Session", str(s->host), NULL, true);
    int y = ui_cut_top(&inn, 2).y;
    const bool set = s->title && s->title[0];
    sheet_label(inn.x + 1, y, "Title");
    ui_text(ui_rect(inn.x + 1 + SHEET_LW, y, inn.w - 2 - SHEET_LW, 1),
            set ? s->title : "not set", set ? UI_TEXT : UI_MUTED, UI_LEFT);

    y = ui_cut_top(&inn, 3).y;
    ui_part(ui_rect(inn.x, y, cw, 3), s->id_status,
            &(ui_part_t){ .title = "Status", .right = s->status,
                          .flags = s->status_bold ? UI_PART_RIGHT_BOLD : 0 },
            NULL);
    ui_part(ui_rect(x2, y, cw, 3), s->id_notes,
            &(ui_part_t){ .title = "Notifications", .right = s->notes,
                          .flags = s->notes_bold ? UI_PART_RIGHT_BOLD : 0 },
            NULL);
    y = ui_cut_top(&inn, 3).y;
    ui_part(ui_rect(inn.x, y, cw, 3), s->id_setup,
            &(ui_part_t){ .title = "Setup", .right = UI_S_CHEVRON }, NULL);
    ui_part(ui_rect(x2, y, cw, 3), s->id_reset,
            &(ui_part_t){ .title = "Reset terminal" }, NULL);
    y = ui_cut_top(&inn, 3).y;
    ui_part(ui_rect(inn.x, y, cw, 3), s->id_disconnect,
            &(ui_part_t){ .title = "Disconnect", .tone = UI_TONE_TINT,
                          .accent = OVERLAY_COL_RED }, NULL);

    ui_cut_top(&inn, 1);
    const char *const lab[2] = { "Uptime", "Session" };
    const char *const val[2] = { s->uptime, s->session };
    for (int i = 0; i < 2; i++) {
        const int x = (i ? x2 : inn.x) + 1;
        sheet_label(x, inn.y, lab[i]);
        ui_units(ui_rect(x + SHEET_LW, inn.y, cw - 2 - SHEET_LW, 1),
                 str(val[i]), UI_TEXT, UI_MUTED, UI_LEFT);
    }
    return sheet;
}

void ui_note_row(ui_rect_t r, const ui_note_t *e, int right_w)
{
    ui_pen(OVERLAY_COL_BLUE);
    if (e->unread) ui_putch(r.x, r.y, ' ', UI_BAR);
    ui_pen(OVERLAY_COL_DEFAULT);
    ui_units(ui_rect(r.x + r.w - 1 - right_w, r.y, right_w, 1), str(e->right),
             UI_TEXT, UI_MUTED, UI_RIGHT);
    int x = r.x + 2, room = r.w - 2 - right_w - 3;
    if (e->title && e->title[0]) {
        const int len = ui_len(e->title), tl = len < room ? len : room;
        ui_text(ui_rect(x, r.y, tl, 1), e->title, UI_TEXT | UI_BOLD, UI_LEFT);
        x += tl + 2;
        room -= tl + 2;
    }
    if (room > 0) ui_text(ui_rect(x, r.y, room, 1), str(e->body), UI_TEXT, UI_LEFT);
}

static const struct {
    uint16_t cp;
    uint8_t  pen;
    char     label[6];
} MARKS[] = {
    [UI_MARK_RUN]   = { 0x25B6, OVERLAY_COL_CYAN,    "RUN" },
    [UI_MARK_SPIN]  = { 0,      OVERLAY_COL_CYAN,    "RUN" },
    [UI_MARK_HOLD]  = { 0x25AE, OVERLAY_COL_CYAN,    "HOLD" },
    [UI_MARK_ALLOW] = { 0x25C6, OVERLAY_COL_AMBER,   "ALLOW" },
    [UI_MARK_ASK]   = { 0x25C6, OVERLAY_COL_AMBER,   "ASK" },
    [UI_MARK_AUTH]  = { 0x25C6, OVERLAY_COL_AMBER,   "AUTH" },
    [UI_MARK_WAIT]  = { 0x25C6, OVERLAY_COL_AMBER,   "WAIT" },
    [UI_MARK_DONE]  = { 0x2713, OVERLAY_COL_GREEN,   "DONE" },
    [UI_MARK_FAIL]  = { 0x2718, OVERLAY_COL_RED,     "FAIL" },
    [UI_MARK_IDLE]  = { 0x25CB, OVERLAY_COL_DEFAULT, "IDLE" },
};

/* A status row in @p base text and @p muted units: the page's, or the
 * panel's under the island. */
static void prog_row(ui_rect_t r, const ui_prog_t *e, uint32_t frame,
                     uint8_t base, uint8_t muted)
{
    const int mark = e->mark < (int)(sizeof MARKS / sizeof MARKS[0]) ? e->mark : UI_MARK_IDLE;
    const int depth = e->depth > 6 ? 6 : e->depth;
    int x = r.x + 1 + depth * 2;
    ui_pen(MARKS[mark].pen);
    ui_putch(x, r.y, mark == UI_MARK_SPIN ? spinner_glyph(frame) : MARKS[mark].cp,
             base | UI_BOLD);
    ui_text(ui_rect(x + 2, r.y, 5, 1), MARKS[mark].label, base | UI_BOLD,
            UI_LEFT);
    x += 8;
    int room = r.x + r.w - 2 - UI_PROG_RIGHT_W - x;
    const char *const text[3] = { e->app, e->title, e->msg };
    static const uint8_t pen[3] = { OVERLAY_COL_CYAN, OVERLAY_COL_DEFAULT,
                                    OVERLAY_COL_DEFAULT };
    const uint8_t style[3] = { base, base | UI_BOLD, base };
    for (int i = 0; i < 3 && room > 0; i++) {
        if (!has(text[i])) continue;
        const int len = ui_len(text[i]), n = len < room ? len : room;
        ui_pen(pen[i]);
        ui_text(ui_rect(x, r.y, n, 1), text[i], style[i], UI_LEFT);
        x += n + 2;
        room -= n + 2;
    }

    const int rx = r.x + r.w - 1 - UI_PROG_RIGHT_W;
    const bool runs = mark == UI_MARK_RUN || mark == UI_MARK_HOLD;
    if (runs && e->progress >= 0) {
        char pct[8];
        snprintf(pct, sizeof pct, "%d %%", e->progress);
        ui_pen(OVERLAY_COL_DEFAULT);
        ui_units(ui_rect(rx, r.y, UI_PROG_RIGHT_W, 1), pct, base, muted,
                 UI_RIGHT);
        const int n = (e->progress * r.w * 2 + 100) / 200;
        ui_pen(mark == UI_MARK_HOLD ? OVERLAY_COL_DEFAULT : OVERLAY_COL_CYAN);
        if (n > 0) ui_tint(r.x, r.y, n, 1, UI_WELL);
    } else {
        ui_pen(OVERLAY_COL_DEFAULT);
        ui_units(ui_rect(rx, r.y, UI_PROG_RIGHT_W, 1), str(e->right), base,
                 muted, UI_RIGHT);
    }
    ui_pen(OVERLAY_COL_DEFAULT);
}

void ui_prog_row(ui_rect_t r, const ui_prog_t *e, uint32_t frame)
{
    prog_row(r, e, frame, UI_TEXT, UI_MUTED);
}

int ui_prog_w(const ui_prog_t *e)
{
    const int depth = e->depth > 6 ? 6 : e->depth;
    const char *const text[3] = { e->app, e->title, e->msg };
    int w = 11 + depth * 2 + UI_PROG_RIGHT_W, k = 0;
    for (int i = 0; i < 3; i++)
        if (has(text[i])) w += ui_len(text[i]) + (k++ ? 2 : 0);
    return w;
}

/* The island's strings: the percent, "app: text", and "+N". */
typedef struct {
    char pct[8], text[256], tail[12];
} island_strs_t;

static int island_mark(const ui_island_t *s)
{
    return s->mark < (int)(sizeof MARKS / sizeof MARKS[0]) ? s->mark
                                                            : UI_MARK_IDLE;
}

static void island_strs(const ui_island_t *s, island_strs_t *o)
{
    const int mark = island_mark(s);
    o->pct[0] = o->tail[0] = '\0';
    if ((mark == UI_MARK_RUN || mark == UI_MARK_HOLD) && s->progress >= 0)
        snprintf(o->pct, sizeof o->pct, "%d%%", s->progress);
    if (has(s->app) && has(s->text))
        snprintf(o->text, sizeof o->text, "%s: %s", s->app, s->text);
    else
        snprintf(o->text, sizeof o->text, "%s", has(s->app) ? s->app : str(s->text));
    if (s->more) snprintf(o->tail, sizeof o->tail, "+%d", s->more);
}

int ui_island_w(const ui_island_t *s)
{
    island_strs_t o;
    island_strs(s, &o);
    const int prefix = 3 + ui_len(MARKS[island_mark(s)].label)
                     + (o.pct[0] ? 1 + ui_len(o.pct) : 0);
    const int tail = (o.tail[0] ? 2 + ui_len(o.tail) : 0) + 1;
    return prefix + (o.text[0] ? 3 + ui_len(o.text) : 0) + tail;
}

/* Text at *cx, cut at @p end; *cx moves past it. */
static void island_put(int *cx, int end, int y, const char *s, uint8_t pen,
                       uint8_t style)
{
    const int len = ui_len(s), room = end - *cx, n = len < room ? len : room;
    if (n <= 0) return;
    ui_pen(pen);
    ui_text(ui_rect(*cx, y, n, 1), s, style, UI_LEFT);
    *cx += n;
}

void ui_island(int x, int y, int w, const ui_island_t *s, uint32_t frame,
               bool content)
{
    const int mark = island_mark(s);
    island_strs_t o;
    island_strs(s, &o);
    const uint8_t pen = MARKS[mark].pen;
    const int end = x + w - 1;
    ui_pen(OVERLAY_COL_DEFAULT);
    ui_fill(x, y, w, 1, UI_PANEL);
    int cx = x + 1;
    ui_pen(pen);
    if (cx < end)
        ui_putch(cx, y, mark == UI_MARK_SPIN ? spinner_glyph(frame) : MARKS[mark].cp,
                 UI_PANEL | UI_BOLD);
    cx += 2;
    if (!content) {
        if (cx + ui_len(MARKS[mark].label) <= end)
            island_put(&cx, end, y, MARKS[mark].label, pen, UI_PANEL | UI_BOLD);
        ui_pen(OVERLAY_COL_DEFAULT);
        return;
    }
    island_put(&cx, end, y, MARKS[mark].label, pen, UI_PANEL | UI_BOLD);
    if (o.pct[0]) {
        cx++;
        island_put(&cx, end, y, o.pct, pen, UI_PANEL | UI_BOLD);
    }
    const int tl = ui_len(o.tail);
    const int room = end - cx - 3 - (o.tail[0] ? 2 + tl : 0);
    if (o.text[0] && room > 0) {
        cx++;
        ui_pen(OVERLAY_COL_DEFAULT);
        ui_putch(cx++, y, 0x2502, UI_PANEL_MUTED);
        cx++;
        const int len = ui_len(o.text), n = len < room ? len : room;
        const int al = has(s->app) ? ui_len(s->app) : 0;
        if (al && n > al) {
            island_put(&cx, end, y, s->app, OVERLAY_COL_CYAN, UI_PANEL);
            ui_pen(OVERLAY_COL_DEFAULT);
            ui_text(ui_rect(cx, y, n - al, 1), o.text + strlen(s->app), UI_PANEL,
                    UI_LEFT);
            cx += n - al;
        } else {
            ui_pen(al ? OVERLAY_COL_CYAN : OVERLAY_COL_DEFAULT);
            ui_text(ui_rect(cx, y, n, 1), o.text, UI_PANEL, UI_LEFT);
            cx += n;
        }
    }
    if (o.tail[0] && end - cx >= 2 + tl) {
        cx = end - tl;
        island_put(&cx, end, y, o.tail, OVERLAY_COL_DEFAULT, UI_PANEL_MUTED);
    }
    ui_pen(OVERLAY_COL_DEFAULT);
}

/* A span in eighths of a cell: whole cells bx to rx, and the edge cells.
 * The left edge cell lx draws when the span takes 2 to 5 of its eighths.
 * The span takes fr eighths of the right edge cell rx. */
typedef struct {
    int lx, fl, bx, rx, fr;
} span8_t;

static span8_t span8(int x8, int w8)
{
    span8_t s;
    s.lx = x8 >> 3;
    s.fl = (8 - (x8 & 7)) & 7;
    s.bx = (s.fl == 0 || s.fl >= 6) ? s.lx : s.lx + 1;
    s.rx = (x8 + w8) >> 3;
    s.fr = (x8 + w8) & 7;
    return s;
}

static void span8_edges(const span8_t *s, int y)
{
    ui_pen(OVERLAY_COL_DEFAULT);
    if (s->fl >= 2 && s->fl < 6) ui_putch(s->lx, y, UI_RHALF, UI_PANEL_EDGE);
    if (s->fr > 0) ui_putch(s->rx, y, (uint16_t)(0x2590 - s->fr), UI_PANEL_EDGE);
}

void ui_island_at(int x8, int y, int w8, const ui_island_t *s,
                  uint32_t frame, bool content)
{
    const span8_t sp = span8(x8, w8);
    span8_edges(&sp, y);
    if (sp.rx > sp.bx) ui_island(sp.bx, y, sp.rx - sp.bx, s, frame, content);
}

void ui_peek_at(int x8, int y, int w8, int h2, const ui_prog_t *rows, int n,
                uint32_t frame, bool content)
{
    const span8_t sp = span8(x8, w8);
    if (sp.rx <= sp.bx) return;
    const int w = sp.rx - sp.bx;
    for (int i = 0; i < h2 / 2; i++) {
        span8_edges(&sp, y + i);
        ui_fill(sp.bx, y + i, w, 1, UI_PANEL);
        if (content && i < n)
            prog_row(ui_rect(sp.bx, y + i, w, 1), &rows[i], frame, UI_PANEL,
                     UI_PANEL_MUTED);
    }
    if (h2 & 1)
        for (int x = sp.bx; x < sp.rx; x++)
            ui_putch(x, y + h2 / 2, UI_HALF_UP, UI_PANEL_EDGE);
}

void ui_entry(ui_rect_t r, ui_id_t id, const char *label, const char *value,
              int label_w, uint8_t flags)
{
    ui_entry_at(r, id, label, value, label_w, flags, ui_len(value));
}

void ui_entry_at(ui_rect_t r, ui_id_t id, const char *label, const char *value,
                 int label_w, uint8_t flags, int caret)
{
    const bool edit = flags & UI_ENTRY_EDIT, bad = flags & UI_ENTRY_BAD;
    const ui_part_t pt = { .title = "", .accent = OVERLAY_COL_CYAN,
                           .stripe = bad ? OVERLAY_COL_RED : 0,
                           .flags = edit ? UI_PART_LIT : 0 };
    ui_part_box_t b;
    if (!ui_part(r, id, &pt, &b)) return;

    const ui_look_t *k = &b.k;
    const int lw = !has(label) ? 0 : label_w ? label_w : 10;
    const int vx = b.inn.x + lw, vw = b.inn.w - lw;
    const int n = ui_len(value);
    const int room = vw - (bad ? 2 : 0);
    if (caret > n) caret = n;
    if (caret < 0) caret = 0;
    const int first = edit && n > room - 1 ? ui_entry_first(n, caret, room) : 0;
    const int show = n - first;
    char dots[3 * 100 + 1];
    const char *shown = str(value);
    const char *under = NULL;       /* the character the caret sits on */

    if (flags & UI_ENTRY_MASK) {
        const int d = show < 100 ? show : 100;
        for (int i = 0; i < d; i++) memcpy(dots + 3 * i, UI_S_BULLET, 3);
        dots[3 * d] = 0;
        shown = dots;
        if (caret < n) under = UI_S_BULLET;
    } else {
        for (int i = first; i > 0; i--) ui_utf8_next(&shown);
        if (caret < n) {
            under = str(value);
            for (int i = caret; i > 0; i--) ui_utf8_next(&under);
        }
    }

    if (lw) {
        ui_pen(k->card ? PART_LABEL : k->pen);
        ui_text(ui_rect(b.inn.x, b.y, lw - 1, 1), label, k->detail, UI_LEFT);
    }
    ui_pen(bad && k->card ? OVERLAY_COL_RED : k->pen);
    ui_text(ui_rect(vx, b.y, vw - (bad ? 2 : 0), 1), shown, k->title, UI_LEFT);
    if (bad) ui_putch(b.inn.x + b.inn.w - 1, b.y, '!', k->title);
    ui_pen(k->pen);
    if (edit) {
        const int cx = vx + caret - first, cmax = vx + vw - 1;
        const uint16_t cp = under ? ui_utf8_next(&under) : ' ';
        ui_pen(OVERLAY_COL_WHITE);
        ui_putch(cx < cmax ? cx : cmax, b.y, cp, UI_BAR);
    }
    ui_pen(OVERLAY_COL_DEFAULT);
}
