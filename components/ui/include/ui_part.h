/*
 * ui_part.h — the kit's parts: plain slabs on the theme background.
 * A part has half-cell top and bottom edges and square corners. Tone
 * shows depth. Colour marks a state. A part reads its own focus and
 * pressed state from ui_hot.
 *
 * Included through cyberdeck_ui.h. Design notes: docs/ui-kit.md.
 * Reference drawing: tools/uimock.
 */

#pragma once

#include "ui_hot.h"
#include "ui_layout.h"
#include "ui_pure.h"

/* UTF-8 forms of the kit glyphs, for string literals. C sources stay
 * ASCII: write UI_S_CHECK " joined". */
#define UI_S_CHECK   "\xE2\x9C\x93"   /* U+2713 check mark              */
#define UI_S_CROSS   "\xE2\x9C\x98"   /* U+2718 heavy ballot x          */
#define UI_S_TIMES   "\xC3\x97"       /* U+00D7 multiplication sign     */
#define UI_S_CHEVRON "\xE2\x80\xBA"   /* U+203A opens another page      */
#define UI_S_BULLET  "\xE2\x80\xA2"   /* U+2022 one masked character    */
#define UI_S_MIDDOT  "\xC2\xB7"       /* U+00B7 a step not started      */
#define UI_S_UP      "\xE2\x86\x91"   /* U+2191                         */
#define UI_S_DOWN    "\xE2\x86\x93"   /* U+2193                         */
#define UI_S_LEFT    "\xE2\x86\x90"   /* U+2190 erase                   */
#define UI_S_POINT_L "\xE2\x97\x84"   /* U+25C4 back, previous page     */
#define UI_S_ARROW   "\xE2\x96\xBA"   /* U+25BA next page               */
#define UI_S_ENTER   "\xE2\x86\xB5"   /* U+21B5 the Enter key           */
#define UI_S_RIGHT   "\xE2\x86\x92"   /* U+2192                         */

/** Code points in a UTF-8 string: its width in cells. */
int ui_len(const char *s);

/** Paint the whole screen in the theme background. */
void ui_slate(void);

/* The page split of a slate screen. The status row is the bottom row.
 * The body is inset by the side margin. The header is the top three
 * body rows. `area` is header and body as one rect, for a centered
 * panel. ui_slate_page paints the background first. */
typedef struct {
    ui_rect_t header, body, status, area;
    ui_metrics_t m;
} ui_slate_t;
ui_slate_t ui_slate_page(void);

/* Tone: how much a part stands out. */
enum {
    UI_TONE_CARD = 0,   /* neutral panel                                */
    UI_TONE_TINT,       /* dark accent: a caution, the chosen row       */
    UI_TONE_SOLID,      /* bright accent: the main action               */
};

#define UI_PART_CENTER     0x01   /* centered title                      */
#define UI_PART_OFF        0x02   /* disabled: muted, not a touch target */
#define UI_PART_LIT        0x04   /* holds the pressed look              */
#define UI_PART_PLAIN      0x08   /* card title in regular weight        */
#define UI_PART_RIGHT_BOLD 0x10   /* right text in the title style       */
#define UI_PART_UNITS      0x20   /* right text is a number and a unit   */
#define UI_PART_ROOMY      0x40   /* three cells of side padding: a part */
                                  /* drawn at its own width              */

/* Styles of one part in its present state. */
typedef struct {
    uint8_t pen;               /* OVERLAY_COL_* for every cell            */
    uint8_t fill, edge;        /* inner cells; half-row edge cells        */
    uint8_t title, detail;     /* first line; second line and trailers    */
    bool    card;              /* neutral panel: text may take a colour   */
    bool    off;
    bool    focus;             /* key focus: the part wears focus bars    */
} ui_look_t;

/** The look of part @p id. Off beats focus. Focus and pressed share one
 *  light look: focus takes the focus colour, pressed keeps @p accent.
 *  Id 0 has no focus and no pressed state. */
ui_look_t ui_look(ui_id_t id, uint8_t tone, uint8_t accent, uint8_t flags);

/** Draw a slab in @p r: edge rows and fill. Needs three rows. */
void ui_slab(ui_rect_t r, const ui_look_t *k);

/** A colour stripe: the first column of a slab, at its full height. */
void ui_stripe(ui_rect_t r, uint8_t accent);

/** Key-focus bars: a half-cell sand bar and a dark slit at each end of
 *  the slab. Nothing unless @p k has key focus. A @p striped part keeps
 *  its stripe as the left bar and takes the slit in the second column. */
void ui_focus_bars(ui_rect_t r, const ui_look_t *k, bool striped);

/** A text panel: a card-tone slab, with a stripe when @p stripe is an
 *  accent. Not a touch target. Text on it takes the UI_PANEL styles. */
void ui_panel(ui_rect_t r, uint8_t stripe);

/** Top row of @p lines text rows centered in @p h rows from @p y. An
 *  uneven split counts as a layout fault and puts the text one row high. */
int ui_centre(int y, int h, int lines);

/** Layout faults since start: a part with no room, an off-center label.
 *  A host tool reads it after a draw. A correct screen adds none. */
int ui_faults(void);

/** Text with its units dimmed. A word right after a number draws in
 *  @p unit. A number is digits with at most one '.' or ':' part. */
void ui_units(ui_rect_t r, const char *text, uint8_t value, uint8_t unit,
              int align);

/* The one tappable part. Three rows hold one line; four rows hold a
 * title and a detail line. */
typedef struct {
    const char *title;
    const char *detail;     /* second line, or NULL                      */
    const char *right;      /* text at the right end of the title row    */
    uint8_t     tone;       /* UI_TONE_*                                 */
    uint8_t     accent;     /* OVERLAY_COL_*                             */
    uint8_t     stripe;     /* accent of a stripe at the left edge, or 0 */
    uint8_t     reserve;    /* cells kept free at the right for a control */
    uint8_t     pad;        /* side padding; 0 picks 2 wide, 1 narrow    */
    uint8_t     flags;      /* UI_PART_*                                 */
    uint8_t     detail_pen; /* mark colour of the detail, card only; 0 none */
} ui_part_t;

/* Where a part put its text, for a caller that adds a control. */
typedef struct { ui_look_t k; int y; ui_rect_t inn; } ui_part_box_t;

/** Draw a part and register its region. @p box may be NULL. Returns
 *  false and counts a fault when @p r is under 4 by 3 cells. */
bool ui_part(ui_rect_t r, ui_id_t id, const ui_part_t *p, ui_part_box_t *box);

/** A button: one centered label. */
bool ui_push(ui_rect_t r, ui_id_t id, const char *label, uint8_t tone,
             uint8_t accent, uint8_t flags);

/* Own widths. A part is as wide as its text needs, never as wide as its
 * row; ui_flow packs such parts. Ten cells is the narrowest part a
 * finger hits at the small font. Only tiles in a grid and text panels
 * take a width from the layout. */

/** Width of a button: the label and three cells each side, 10 at least. */
int ui_push_w(const char *label);

/** Width of a one-line part with UI_PART_ROOMY or pad 3. @p right may
 *  be NULL. */
int ui_act_w(const char *title, const char *right);

#define UI_SWITCH_W 10          /* cells of a switch                     */

/** Width of a ui_chips tab bar: a segment per label, its label and two
 *  cells each side, seven at least. */
int ui_chips_w(const char *const *labels, int n);

/** Width of a caption column: the caption and two cells each side. A page
 *  passes its longest caption, so its controls start at one x. */
int ui_caption_w(const char *caption);

/** A caption on the page background, on the centre row of @p r, two
 *  cells in from each side. The control beside it is the touch target. */
void ui_caption(ui_rect_t r, const char *text);

/** HOME's title: bold white @p word over a six-colour underline, then
 *  @p version dim, up to its first '-'. A tight @p r drops the version,
 *  then the whole mark. Returns the cells used, 0 when nothing fits. */
int ui_wordmark(ui_rect_t r, const char *word, const char *version);

/** The captions of form row @p i on grid @p g. @p cap goes in the first
 *  caption column, @p cap2 (or NULL) in the second. Returns the row's top. */
int ui_form_row(ui_rect_t body, const ui_form_cols_t *g, int i,
                const char *cap, const char *cap2);

/** A header button cut from the right end of @p header, with a gap.
 *  Call for the rightmost one first. */
void ui_pill(ui_rect_t *header, ui_id_t id, const char *label, uint8_t tone,
             uint8_t accent, uint8_t flags);

/* Value controls. Key focus adds the focus bars over the control's own
 * colours, so it never hides the value. A finger washes the control in
 * its own accent. The caption is the caller's (ui_caption). */

/** A switch, UI_SWITCH_W cells from the left of @p r. It is a pill with
 *  a knob at one end and the word in the free track. On: knob right,
 *  green. Off: knob left, grey. UI_PART_OFF draws it muted and inert. */
void ui_switch(ui_rect_t r, ui_id_t id, bool on, uint8_t flags);

/** One choice of @p n: a tab bar from the left of @p r. Each label has a
 *  segment, with ids from @p id_base. The chosen segment has a bold label
 *  over an underline in @p accent (0: blue). A bar wider than @p r is a
 *  fault and draws nothing. */
void ui_chips(ui_rect_t r, ui_id_t id_base, const char *const *labels,
              int n, int value, uint8_t accent);

#define UI_PAGES_W 19           /* cells ui_pages takes at a header's end */

/** Page stepper for the right end of a header: previous, "2/3", next.
 *  Draws nothing for a single page. Returns the header rect left of it. */
ui_rect_t ui_pages(ui_rect_t header, ui_id_t prev, ui_id_t next,
                   int page, int pages);

/** Position rail, one column: a thumb on a faint track. */
void ui_rail(ui_rect_t r, int page, int pages);

/** Thumb of a rail of @p h rows: first row in @p at, returns its length. */
int ui_rail_thumb(int h, int page, int pages, int *at);

/** Page header in three rows. With @p back the whole slab is the back
 *  target (UI_ID_BACK) and @p path leads the title. Without it: a bold
 *  title and a muted note on the background. A note that does not fit
 *  whole is dropped, never clipped. */
void ui_title(ui_rect_t r, const char *path, const char *title,
              const char *note, bool back);

/* One line of a text panel. A pen makes its text bold. A label without
 * a pen takes the label hue. A value without a pen dims its units. */
typedef struct {
    const char *label, *value;
    uint8_t     value_pen, label_pen;   /* OVERLAY_COL_*, 0 for plain    */
    const char *tail;                   /* state mark after the value    */
    uint8_t     tail_pen;
} ui_info_row_t;

/** A text panel: not a touch target. @p r must hold @p n + 2 rows. */
void ui_info(ui_rect_t r, const ui_info_row_t *rows, int n, uint8_t stripe);

/** Cells wide and high of the QR panel for @p size modules, caption row
 *  included. Zero for no code. */
int ui_qr_w(int size);
int ui_qr_h(int size);

/** A QR code on a white panel, as half blocks. @p r is ui_qr_w by ui_qr_h
 *  cells; one row less leaves the caption out. @p mod answers one module
 *  and gives false outside the code. */
void ui_qr(ui_rect_t r, int size, bool (*mod)(int x, int y),
           const char *caption);

/** A state line: @p mark and @p text in @p pen. It wraps to two lines and
 *  stops at @p r's height. Returns the rows it took. */
int ui_state(ui_rect_t r, const char *mark, uint8_t pen, const char *text);

/* The onboarding page: steps on a text panel, then a state. A QR code
 * sits at the right if it fits. With no steps it is a result card. */
typedef struct {
    const ui_step_t *steps;
    int         nsteps;
    int         qr_size;            /* modules; 0 for no code              */
    bool      (*qr_mod)(int x, int y);
    const char *qr_caption;
    const char *mark;               /* UTF-8 glyph before the state        */
    uint8_t     pen;                /* state colour                        */
    const char *state;              /* one line, wrapped to two            */
    const char *state2;             /* set: the state is a striped panel   */
} ui_onboard_t;

/** Draw the page into @p body (the slate page body, header cut off). */
void ui_onboard(ui_rect_t body, const ui_onboard_t *o);

/* The status row. A chip is a run of cells; each cell has its own state,
 * so a lit lock sits inside a plain chip. Docs: docs/status-bar.md. */
#define UI_SB_CELLS 12          /* cells in one chip, label included     */

/* DIM is a quiet cell inside a lit chip: the chip's wash, dim text. */
enum { UI_SB_ABSENT = 0, UI_SB_OFF, UI_SB_ON, UI_SB_BUSY, UI_SB_ALERT,
       UI_SB_DIM };

typedef struct {
    uint8_t  state;             /* UI_SB_*                               */
    uint8_t  accent;            /* OVERLAY_COL_*; 0 takes the chip's own */
    bool     keep;              /* never swap in the spinner or the mark */
    uint16_t cp;
} ui_sb_cell_t;

typedef struct {
    uint8_t      accent;        /* the ON accent of its cells            */
    uint8_t      n;             /* cells used                            */
    ui_sb_cell_t cell[UI_SB_CELLS];
} ui_sb_chip_t;

enum { UI_NOTE_NONE = 0, UI_NOTE_PLAIN, UI_NOTE_GOOD, UI_NOTE_ALERT };

typedef struct {
    const ui_sb_chip_t *chips;  /* drawn left to right                   */
    int         nchips;
    const char *clock;          /* "14:07", or empty to hide it          */
    const char *note;           /* a live message, or NULL               */
    uint8_t     tone;           /* UI_NOTE_* of the note                 */
    const char *hint_touch;     /* shown while no note is live           */
    const char *hint_keys;      /* instead, once a key lit the focus     */
    uint32_t    frame;          /* animation clock: BUSY blink, spinner  */
    const char *xtext;          /* detail a chip stretches to, or NULL   */
    int         xchip;          /* index in chips of the stretched chip  */
    int         xw;             /* cells shown: a blank, then the text   */
} ui_status_t;

/** Draw a status row in the one-row rect @p r. It paints a panel-tone
 *  bar, the chips and the clock at the right. The note or the hint fills
 *  the gap between them. A stretched chip carries @p xtext in its own
 *  wash, clipped to ui_sb_room so a live note keeps its gap. */
void ui_status(ui_rect_t r, const ui_status_t *s);

/** A toast: a panel-tone box, as wide as its text, at the right end of
 *  the one-row rect @p r. Tone UI_NOTE_GOOD puts a check mark first. */
void ui_toast(ui_rect_t r, const char *text, uint8_t tone);

/* A notification from the remote. extra counts the arrivals the card
 * stands in for. accent is the host's colour. */
typedef struct {
    const char *host, *title, *body;
    int         extra;
    uint8_t     accent;
} ui_card_t;

/** A notification card: flat rows at the top right of @p area, over the
 *  live terminal. The first row is the deck's: the host name, the count
 *  and a close mark. Text from the remote starts on the second row. The
 *  touch target @p id is three rows at least. Returns that target, or an
 *  empty rect when @p area has no room for a card. */
ui_rect_t ui_card(ui_rect_t area, ui_id_t id, const ui_card_t *c);

/** The width ui_card gives this card in @p room cells; 0 with no room.
 *  The grid drops the cells past its edge. An area moved to the right
 *  slides the card off it. */
int ui_card_w(int room, const ui_card_t *c);

/* The session sheet. title is the title the remote set; NULL or "" shows
 * "not set". status and notes are the right texts of those parts. */
typedef struct {
    const char *host, *title, *status, *notes, *uptime, *session;
    bool        status_bold, notes_bold;
    ui_id_t     id_status, id_notes, id_setup, id_reset, id_disconnect;
} ui_sheet_t;

/** The session sheet: a slate sheet centred over the dimmed terminal,
 *  above the status row. The title line is the first under the header.
 *  The actions are in two columns, Disconnect alone on the last row, and
 *  the clocks share the last line. Returns the sheet's rect: a tap
 *  outside it goes back. */
ui_rect_t ui_sheet(const ui_sheet_t *s);

/* One entry of the notification history. right is the repeat count and
 * the age. */
typedef struct {
    const char *title, *body, *right;
    bool        unread;
} ui_note_t;

/** A row of the notification history in the one-row rect @p r. An
 *  unread entry has a blue mark. The title is bold and the body follows
 *  it. @p right_w is the width of the right column, the same for every
 *  row of a page. Text that does not fit ends in an ellipsis. Not a
 *  touch target. */
void ui_note_row(ui_rect_t r, const ui_note_t *e, int right_w);

/* The deck's own prefix of a program status record. The mark and the
 * label come from a fixed vocabulary, never from the remote. */
typedef enum {
    UI_MARK_RUN,      /* working with a percent */
    UI_MARK_SPIN,     /* working, no percent: the spinner */
    UI_MARK_HOLD,     /* working, paused */
    UI_MARK_ALLOW, UI_MARK_ASK, UI_MARK_AUTH, UI_MARK_WAIT,   /* blocked */
    UI_MARK_DONE, UI_MARK_FAIL, UI_MARK_IDLE,
} ui_mark_t;

/* One program status record. progress -1 is none. right is the age. */
typedef struct {
    uint8_t     mark;        /* ui_mark_t */
    uint8_t     depth;       /* tree depth, 0 = root */
    int8_t      progress;
    const char *app, *title, *msg, *right;
} ui_prog_t;

#define UI_PROG_RIGHT_W 6   /* cells of the right column */

/** A row of the status page in the one-row rect @p r. Its indent
 *  shows the depth. The prefix comes first, in its state colour. Then the
 *  remote's app (label hue), title (bold) and msg. At the right: the
 *  percent while it runs with one, else @p e->right.
 *
 *  The percent also fills the row's background from the left: the cyan
 *  well, the neutral well while paused. @p frame
 *  turns the spinner. Text that does not fit ends in an ellipsis. Not
 *  a touch target. */
void ui_prog_row(ui_rect_t r, const ui_prog_t *e, uint32_t frame);

/** Cells a status row needs to show all of @p e. */
int ui_prog_w(const ui_prog_t *e);

/* The island: the most urgent record, one row at the top. text is the
 * title, else the message; NULL for the compact island. more counts the
 * other records. */
typedef struct {
    uint8_t     mark;        /* ui_mark_t */
    int8_t      progress;    /* -1 = none */
    const char *app, *text;
    int         more;
} ui_island_t;

/** Cells the island needs to show all of @p s. */
int ui_island_w(const ui_island_t *s);

/** The island at @p x, @p y, @p w cells wide: a one-row panel. The
 *  deck's prefix comes first, in its state colour. A thin rule, then the
 *  remote's app (label hue) and text, cut to fit. "+N" ends it. While the
 *  shape still moves (@p content false) only the mark and the label
 *  draw, each when it fits. */
void ui_island(int x, int y, int w, const ui_island_t *s, uint32_t frame,
               bool content);

/** The island over a span in eighths of a cell, @p x8 to @p x8 + @p w8.
 *  Whole cells take the panel. A mostly covered left edge cell is a
 *  right half block. The right edge cell is a left block in eighths.
 *  Both edges are panel ink on the screen. */
void ui_island_at(int x8, int y, int w8, const ui_island_t *s,
                  uint32_t frame, bool content);

/** The tree peek under the island: the same span in eighths, from row
 *  @p y down @p h2 half rows. Whole rows take the panel, with the
 *  island's edges. An odd half row ends it in upper half blocks. With
 *  @p content the @p n rows draw as status rows on the panel, without
 *  the age. */
void ui_peek_at(int x8, int y, int w8, int h2, const ui_prog_t *rows, int n,
                uint32_t frame, bool content);

#define UI_ENTRY_MASK 0x01  /* draw the value as bullets                */
#define UI_ENTRY_EDIT 0x02   /* lit, with a caret after the value        */
#define UI_ENTRY_BAD  0x04   /* invalid: red stripe, red value, a mark   */

/** A form field: an optional label, then the value. @p label_w is the
 *  label column width in cells; 0 picks 10. A NULL or empty label leaves
 *  the value alone in the field; the form puts its caption on the page. */
void ui_entry(ui_rect_t r, ui_id_t id, const char *label, const char *value,
              int label_w, uint8_t flags);

/** ui_entry with the caret at character @p caret of the value. The caret
 *  shows on the character it sits on; a long value scrolls to keep it in
 *  view. ui_entry puts it after the last character. */
void ui_entry_at(ui_rect_t r, ui_id_t id, const char *label, const char *value,
                 int label_w, uint8_t flags, int caret);
