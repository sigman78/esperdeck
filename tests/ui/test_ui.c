/*
 * test_ui.c — the kit's layout and interaction logic at every grid the
 * deck ships (100x30, 80x24, 66x20). Guards the contracts screens lean
 * on. Cuts never overlap or leak. Grids stay inside their area. Touch
 * targets keep an odd height. Arrow keys reach every region.
 */

#include "unity.h"
#include <string.h>
#include "ui_hot.h"
#include "ui_layout.h"
#include "ui_part.h"
#include "ui_pure.h"

static const struct { int cols, rows; } GRIDS[] = {
    { 100, 30 }, { 80, 24 }, { 66, 20 },
};
#define NGRIDS ((int)(sizeof GRIDS / sizeof *GRIDS))

void setUp(void) { ui_hot_reset(); ui_hot_begin(0); }
void tearDown(void) {}

static void test_cuts_partition_the_rect(void)
{
    ui_rect_t r = ui_rect(0, 0, 66, 20);
    ui_rect_t head = ui_cut_top(&r, 3);
    ui_rect_t bar  = ui_cut_bottom(&r, 1);
    TEST_ASSERT_EQUAL(0,  head.y);
    TEST_ASSERT_EQUAL(3,  head.h);
    TEST_ASSERT_EQUAL(19, bar.y);
    TEST_ASSERT_EQUAL(1,  bar.h);
    TEST_ASSERT_EQUAL(3,  r.y);
    TEST_ASSERT_EQUAL(16, r.h);

    ui_rect_t left  = ui_cut_left(&r, 10);
    ui_rect_t right = ui_cut_right(&r, 6);
    TEST_ASSERT_EQUAL(0,  left.x);
    TEST_ASSERT_EQUAL(60, right.x);
    TEST_ASSERT_EQUAL(10, r.x);
    TEST_ASSERT_EQUAL(50, r.w);
}

static void test_oversized_cut_takes_all_and_no_more(void)
{
    ui_rect_t r = ui_rect(2, 2, 5, 4);
    ui_rect_t s = ui_cut_top(&r, 99);
    TEST_ASSERT_EQUAL(4, s.h);
    TEST_ASSERT_TRUE(ui_rect_empty(r));
    s = ui_cut_left(&r, -3);
    TEST_ASSERT_EQUAL(0, s.w);
}

static void test_center_and_inset_stay_inside(void)
{
    ui_rect_t o = ui_rect(4, 3, 20, 9);
    ui_rect_t c = ui_center(o, 10, 3);
    TEST_ASSERT_EQUAL(9, c.x);
    TEST_ASSERT_EQUAL(6, c.y);
    c = ui_center(o, 99, 99);
    TEST_ASSERT_EQUAL(20, c.w);
    TEST_ASSERT_EQUAL(9,  c.h);
    TEST_ASSERT_TRUE(ui_rect_empty(ui_inset(o, 10, 0)));
}

static void test_metrics_keep_touch_heights_odd(void)
{
    for (int i = 0; i < NGRIDS; i++) {
        ui_metrics_t m = ui_metrics_for(GRIDS[i].cols, GRIDS[i].rows);
        TEST_ASSERT_EQUAL(1, m.unit % 2);
        TEST_ASSERT_EQUAL(1, m.header % 2);
        TEST_ASSERT_TRUE(m.unit >= 3);
    }
    TEST_ASSERT_EQUAL(UI_WIDE,    ui_metrics_for(100, 30).cls);
    TEST_ASSERT_EQUAL(UI_REGULAR, ui_metrics_for(80, 24).cls);
    TEST_ASSERT_EQUAL(UI_COMPACT, ui_metrics_for(66, 20).cls);
}

/* The body under a header and above the status row. */
static ui_rect_t body_of(int cols, int rows)
{
    ui_metrics_t m = ui_metrics_for(cols, rows);
    ui_rect_t r = ui_rect(0, 0, cols, rows);
    ui_cut_top(&r, m.header);
    ui_cut_bottom(&r, 1);
    return ui_inset(r, m.margin, 0);
}

static void test_grid_cells_tile_without_overlap(void)
{
    for (int i = 0; i < NGRIDS; i++) {
        ui_rect_t body = body_of(GRIDS[i].cols, GRIDS[i].rows);
        ui_grid_t g = ui_grid(body, 2, 3, 2, 0);
        TEST_ASSERT_TRUE(ui_grid_capacity(&g) > 0);
        for (int a = 0; a < ui_grid_capacity(&g); a++) {
            ui_rect_t ra = ui_grid_cell(&g, a);
            TEST_ASSERT_TRUE(ra.x >= body.x && ra.x + ra.w <= body.x + body.w);
            TEST_ASSERT_TRUE(ra.y >= body.y && ra.y + ra.h <= body.y + body.h);
            for (int b = a + 1; b < ui_grid_capacity(&g); b++) {
                ui_rect_t rb = ui_grid_cell(&g, b);
                const bool apart = ra.x + ra.w <= rb.x || rb.x + rb.w <= ra.x ||
                                   ra.y + ra.h <= rb.y || rb.y + rb.h <= ra.y;
                TEST_ASSERT_TRUE(apart);
            }
        }
        TEST_ASSERT_TRUE(ui_rect_empty(ui_grid_cell(&g, ui_grid_capacity(&g))));
    }
}

/* The setup hub holds its eight sections as 4-row tiles at every grid.
 * The columns come from ui_cols_for, so no tile is narrower than 24. */
static void test_hub_tiles_fit_at_every_grid(void)
{
    for (int i = 0; i < NGRIDS; i++) {
        const ui_metrics_t m = ui_metrics_for(GRIDS[i].cols, GRIDS[i].rows);
        ui_rect_t body = body_of(GRIDS[i].cols, GRIDS[i].rows);
        const int cols = ui_cols_for(body.w, 24, m.gutter);
        TEST_ASSERT_TRUE(cols >= 2);
        ui_grid_t g = ui_grid(body, cols, 4, m.gutter, 0);
        TEST_ASSERT_TRUE(ui_grid_capacity(&g) >= 8);
        TEST_ASSERT_TRUE(ui_grid_cell(&g, 0).w >= 24);
    }
}

/* A section lays one choice or one pack of parts per 3-row line. More
 * lines than the body holds make pages. Every line lands on one page. */
static void test_section_pages_instead_of_overflowing(void)
{
    for (int i = 0; i < NGRIDS; i++) {
        const ui_rect_t body = body_of(GRIDS[i].cols, GRIDS[i].rows);
        const int per = body.h / 3;
        TEST_ASSERT_TRUE(per >= 1);
        TEST_ASSERT_EQUAL(1, ui_page_count(per, per));
        TEST_ASSERT_EQUAL(2, ui_page_count(per + 1, per));
        for (int lines = 1; lines <= 12; lines++) {
            const int pages = ui_page_count(lines, per);
            TEST_ASSERT_TRUE(pages * per >= lines);
            TEST_ASSERT_TRUE((pages - 1) * per < lines);
            TEST_ASSERT_EQUAL(pages - 1, ui_page_clamp(99, lines, per));
        }
    }
}

/* A 2x3 grid of regions, ids 1..6 row-major, plus the back target. */
static void lay_six(void)
{
    ui_hot_begin(0);
    ui_hot(ui_rect(0, 0, 10, 3), UI_ID_BACK);
    ui_grid_t g = ui_grid(ui_rect(1, 3, 64, 9), 2, 3, 2, 0);
    for (int i = 0; i < 6; i++)
        ui_hot(ui_grid_cell(&g, i), (ui_id_t)(i + 1));
}

/* The storage limit is 8 profiles. A two-column picker holds them all
 * at every grid. HOME above a 3-row action row holds 6 two-line cards
 * at 66x20. That is the one place paging can occur. */
static void test_profile_limit_fits_or_pages(void)
{
    static const int GRIDS[3][2] = { { 100, 30 }, { 80, 24 }, { 66, 20 } };
    for (int i = 0; i < 3; i++) {
        const ui_metrics_t m = ui_metrics_for(GRIDS[i][0], GRIDS[i][1]);
        ui_rect_t body = ui_rect(m.margin, m.header,
                                 GRIDS[i][0] - 2 * m.margin,
                                 GRIDS[i][1] - m.header - 1);
        ui_grid_t pick = ui_grid(body, 2, 4, m.gutter, 0);
        TEST_ASSERT_TRUE(ui_grid_capacity(&pick) >= 8);

        ui_cut_bottom(&body, m.unit);
        ui_grid_t one = ui_grid(body, 2, m.unit, m.gutter, 0);
        TEST_ASSERT_TRUE(ui_grid_capacity(&one) >= 8);
    }
    ui_rect_t body = ui_rect(1, 3, 64, 16);
    ui_cut_bottom(&body, 3);
    ui_grid_t two = ui_grid(body, 2, 4, 2, 0);
    TEST_ASSERT_EQUAL(6, ui_grid_capacity(&two));
    TEST_ASSERT_EQUAL(2, ui_page_count(8, 6));
}

static void test_pairing_tiles_page_to_hold_every_keyboard(void)
{
    static const int GRIDS[3][2] = { { 66, 20 }, { 80, 24 }, { 100, 30 } };
    for (int i = 0; i < 3; i++) {
        const ui_metrics_t m = ui_metrics_for(GRIDS[i][0], GRIDS[i][1]);
        const ui_rect_t body = ui_rect(m.margin, m.header,
                                       GRIDS[i][0] - 2 * m.margin,
                                       GRIDS[i][1] - m.header - 1);
        const ui_grid_t g = ui_grid(ui_rect(body.x, body.y + 1, body.w,
                                            body.h - 5),
                                    ui_cols_for(body.w, 30, m.gutter), 4,
                                    m.gutter, 0);
        const int cap = ui_grid_capacity(&g);
        const int pages = ui_page_count(8, cap);
        TEST_ASSERT_TRUE(cap >= 1);
        TEST_ASSERT_TRUE(pages * cap >= 8);
        TEST_ASSERT_TRUE(8 - (pages - 1) * cap >= 1);
        TEST_ASSERT_EQUAL(pages - 1, ui_page_clamp(pages + 3, 8, cap));
    }
    TEST_ASSERT_TRUE(ui_page_count(8, 4) == 2);
}

static void test_paging_counts_and_clamps(void)
{
    TEST_ASSERT_EQUAL(1, ui_page_count(0, 6));
    TEST_ASSERT_EQUAL(1, ui_page_count(6, 6));
    TEST_ASSERT_EQUAL(2, ui_page_count(7, 6));
    TEST_ASSERT_EQUAL(3, ui_page_count(13, 6));
    TEST_ASSERT_EQUAL(1, ui_page_count(9, 0));
    TEST_ASSERT_EQUAL(0, ui_page_clamp(-1, 8, 6));
    TEST_ASSERT_EQUAL(1, ui_page_clamp(5, 8, 6));
    TEST_ASSERT_EQUAL(0, ui_page_clamp(1, 6, 6));
}

static void test_hit_resolves_a_cell_to_its_region(void)
{
    lay_six();
    TEST_ASSERT_EQUAL(UI_ID_BACK, ui_hot_at(2, 1));
    TEST_ASSERT_EQUAL(1, ui_hot_at(1, 3));
    TEST_ASSERT_EQUAL(2, ui_hot_at(40, 4));
    TEST_ASSERT_EQUAL(5, ui_hot_at(5, 10));
    TEST_ASSERT_EQUAL(0, ui_hot_at(32, 4));     /* the column gutter */
    TEST_ASSERT_EQUAL(0, ui_hot_at(5, 15));     /* below the grid    */
}

static void test_default_focus_skips_the_back_target(void)
{
    lay_six();
    TEST_ASSERT_EQUAL(1, ui_focus_get());
    TEST_ASSERT_TRUE(ui_focused(1));
}

static void test_arrows_walk_the_grid(void)
{
    lay_six();
    TEST_ASSERT_EQUAL(2, ui_hot_key(K_RIGHT).id);
    TEST_ASSERT_EQUAL(4, ui_hot_key(K_DOWN).id);
    TEST_ASSERT_EQUAL(3, ui_hot_key(K_LEFT).id);
    TEST_ASSERT_EQUAL(5, ui_hot_key(K_DOWN).id);
    TEST_ASSERT_EQUAL(UI_ACT_EDGE, ui_hot_key(K_DOWN).kind);
    TEST_ASSERT_EQUAL(UI_ACT_EDGE, ui_hot_key(K_LEFT).kind);
    TEST_ASSERT_EQUAL(5, ui_focus_get());
}

static void test_up_from_the_top_row_reaches_back(void)
{
    lay_six();
    TEST_ASSERT_EQUAL(UI_ID_BACK, ui_hot_key(K_UP).id);
    TEST_ASSERT_EQUAL(1, ui_hot_key(K_DOWN).id);
}

static void test_every_region_is_reachable_by_arrows(void)
{
    lay_six();
    bool seen[7] = { false };
    static const ui_key_t WALK[] = {
        K_RIGHT, K_DOWN, K_LEFT, K_DOWN, K_RIGHT, K_UP, K_UP, K_LEFT,
    };
    seen[ui_focus_get()] = true;
    for (unsigned i = 0; i < sizeof WALK / sizeof *WALK; i++) {
        ui_act_t a = ui_hot_key(WALK[i]);
        if (a.id && a.id != UI_ID_BACK) seen[a.id] = true;
    }
    for (int id = 1; id <= 6; id++) TEST_ASSERT_TRUE(seen[id]);
}

static void test_enter_presses_the_focused_region(void)
{
    lay_six();
    ui_hot_key(K_RIGHT);
    ui_act_t a = ui_hot_key(K_ENTER);
    TEST_ASSERT_EQUAL(UI_ACT_PRESS, a.kind);
    TEST_ASSERT_EQUAL(2, a.id);
}

static void test_tap_presses_and_hides_the_ring(void)
{
    lay_six();
    ui_act_t a = ui_hot_touch(UI_TOUCH_TAP, 40, 7);
    TEST_ASSERT_EQUAL(UI_ACT_PRESS, a.kind);
    TEST_ASSERT_EQUAL(4, a.id);
    TEST_ASSERT_FALSE(ui_focused(4));
    TEST_ASSERT_TRUE(ui_pressed(4));

    /* The next key only reveals the ring, on the tapped region. */
    a = ui_hot_key(K_DOWN);
    TEST_ASSERT_EQUAL(UI_ACT_MOVE, a.kind);
    TEST_ASSERT_EQUAL(4, a.id);
    TEST_ASSERT_TRUE(ui_focused(4));
    TEST_ASSERT_EQUAL(6, ui_hot_key(K_DOWN).id);
}

static void test_tap_on_a_gutter_does_nothing(void)
{
    lay_six();
    ui_hot_key(K_RIGHT);
    ui_hot_touch(UI_TOUCH_TAP, 40, 7);
    ui_act_t a = ui_hot_touch(UI_TOUCH_TAP, 32, 7);
    TEST_ASSERT_EQUAL(UI_ACT_NONE, a.kind);
    TEST_ASSERT_EQUAL(0, a.id);
}

static void test_pressed_follows_the_finger_and_the_flash_expires(void)
{
    lay_six();
    ui_hot_touch(UI_TOUCH_DOWN, 5, 4);
    TEST_ASSERT_TRUE(ui_pressed(1));
    ui_hot_touch(UI_TOUCH_UP, 5, 4);
    TEST_ASSERT_FALSE(ui_pressed(1));

    ui_hot_touch(UI_TOUCH_TAP, 5, 4);
    TEST_ASSERT_TRUE(ui_pressed(1));
    TEST_ASSERT_TRUE(ui_hot_animating());
    ui_hot_begin(UI_FLASH_FRAMES);
    TEST_ASSERT_FALSE(ui_pressed(1));
}

/* A still page last drew at frame 0. A tap at frame 50 still flashes. */
static void test_flash_runs_on_the_clock_not_the_last_frame(void)
{
    lay_six();
    ui_hot_clock(50);
    ui_hot_touch(UI_TOUCH_TAP, 5, 4);
    ui_hot_begin(50);
    TEST_ASSERT_TRUE(ui_pressed(1));
    ui_hot_clock(50 + UI_FLASH_FRAMES);
    TEST_ASSERT_TRUE(ui_hot_animating());
    ui_hot_begin(50 + UI_FLASH_FRAMES);
    TEST_ASSERT_FALSE(ui_pressed(1));
    ui_hot_clock(51 + UI_FLASH_FRAMES);
    TEST_ASSERT_FALSE(ui_hot_animating());
}

static void test_reset_drops_regions_and_focus(void)
{
    lay_six();
    ui_hot_reset();
    TEST_ASSERT_EQUAL(0, ui_hot_at(5, 4));
    TEST_ASSERT_EQUAL(0, ui_focus_get());
    TEST_ASSERT_EQUAL(UI_ACT_NONE, ui_hot_key(K_DOWN).kind);
}

static void test_region_table_overflow_is_dropped_not_written(void)
{
    ui_hot_begin(0);
    for (int i = 0; i < UI_HOT_MAX + 8; i++)
        ui_hot(ui_rect(i % 60, i / 60, 1, 1), (ui_id_t)(i + 1));
    TEST_ASSERT_EQUAL(UI_HOT_MAX, ui_hot_at((UI_HOT_MAX - 1) % 60,
                                            (UI_HOT_MAX - 1) / 60));
    TEST_ASSERT_EQUAL(0, ui_hot_at(UI_HOT_MAX % 60, UI_HOT_MAX / 60));
}

static void test_len_counts_code_points(void)
{
    TEST_ASSERT_EQUAL(0, ui_len(NULL));
    TEST_ASSERT_EQUAL(0, ui_len(""));
    TEST_ASSERT_EQUAL(3, ui_len("abc"));
    TEST_ASSERT_EQUAL(8, ui_len(UI_S_CHECK " joined"));
    TEST_ASSERT_EQUAL(1, ui_len(UI_S_CHEVRON));
    TEST_ASSERT_EQUAL(2, ui_len(UI_S_MIDDOT "x"));
    TEST_ASSERT_EQUAL(1, ui_len("\xE2"));                /* cut sequence    */
    TEST_ASSERT_EQUAL(1, ui_len("\xF0\x9F\x98\x80"));    /* beyond the BMP  */
}

static void test_one_decoder_walks_a_string(void)
{
    const char *p = UI_S_MIDDOT "a" UI_S_CHECK;
    TEST_ASSERT_EQUAL_HEX16(0x00B7, ui_utf8_next(&p));
    TEST_ASSERT_EQUAL_HEX16('a',    ui_utf8_next(&p));
    TEST_ASSERT_EQUAL_HEX16(0x2713, ui_utf8_next(&p));
    TEST_ASSERT_EQUAL_HEX16(0,      ui_utf8_next(&p));
    p = "\xF0\x9F\x98\x80z";
    TEST_ASSERT_EQUAL_HEX16('?', ui_utf8_next(&p));
    TEST_ASSERT_EQUAL_HEX16('z', ui_utf8_next(&p));
}

static void test_put_writes_what_the_decoder_reads(void)
{
    static const uint16_t CPS[] = { 'A', 0x7F, 0x80, 0xB7, 0x7FF, 0x800,
                                    0x2713, 0xFFFD };
    for (size_t i = 0; i < sizeof CPS / sizeof CPS[0]; i++) {
        char buf[5];
        const int n = ui_utf8_put(buf, CPS[i]);
        const char *p = buf;
        TEST_ASSERT_EQUAL(CPS[i] < 0x80 ? 1 : CPS[i] < 0x800 ? 2 : 3, n);
        TEST_ASSERT_EQUAL(0, buf[n]);
        TEST_ASSERT_EQUAL_UINT16(CPS[i], ui_utf8_next(&p));
        TEST_ASSERT_EQUAL_PTR(buf + n, p);
    }
}

static void test_fit_counts_cells_not_bytes(void)
{
    bool cut = true;
    TEST_ASSERT_EQUAL(3, ui_fit("abc", 8, &cut));
    TEST_ASSERT_FALSE(cut);
    TEST_ASSERT_EQUAL(8, ui_fit("abcdefghij", 8, &cut));
    TEST_ASSERT_TRUE(cut);
    TEST_ASSERT_EQUAL(4, ui_fit(UI_S_CHECK " ok", 4, &cut));
    TEST_ASSERT_FALSE(cut);                          /* 4 cells, 6 bytes */
    TEST_ASSERT_EQUAL(3, ui_fit(UI_S_CHECK " ok", 3, &cut));
    TEST_ASSERT_TRUE(cut);
    TEST_ASSERT_EQUAL(0, ui_fit(NULL, 3, &cut));
}

static bool num(const char *w) { return ui_is_number(w, (int)strlen(w)); }

static void test_number_words(void)
{
    TEST_ASSERT_TRUE(num("55"));
    TEST_ASSERT_TRUE(num("-55"));
    TEST_ASSERT_TRUE(num("+7"));
    TEST_ASSERT_TRUE(num("2.5"));
    TEST_ASSERT_TRUE(num("14:07"));
    TEST_ASSERT_FALSE(num(""));
    TEST_ASSERT_FALSE(num("-"));
    TEST_ASSERT_FALSE(num("2."));
    TEST_ASSERT_FALSE(num(".5"));
    TEST_ASSERT_FALSE(num("1.2.3"));
    TEST_ASSERT_FALSE(num("192.168.1.10"));
    TEST_ASSERT_FALSE(num("12:30:45"));
    TEST_ASSERT_FALSE(num("dBm"));
    TEST_ASSERT_FALSE(num("5x"));
    TEST_ASSERT_FALSE(num("--5"));
    TEST_ASSERT_TRUE(ui_is_number("12abc", 2));      /* the length rules */
}

static void test_centre_counts_an_uneven_split(void)
{
    const int before = ui_faults();
    TEST_ASSERT_EQUAL(6, ui_centre(5, 3, 1));
    TEST_ASSERT_EQUAL(6, ui_centre(5, 4, 2));
    TEST_ASSERT_EQUAL(7, ui_centre(4, 6, 0));
    TEST_ASSERT_EQUAL(before, ui_faults());
    TEST_ASSERT_EQUAL(6, ui_centre(5, 4, 1));        /* 3 spare rows */
    TEST_ASSERT_EQUAL(before + 1, ui_faults());
    ui_fault();
    TEST_ASSERT_EQUAL(before + 2, ui_faults());
}

static void test_rail_thumb_rounds_half_up(void)
{
    int at = -1;
    TEST_ASSERT_EQUAL(6, ui_rail_thumb(12, 0, 2, &at));
    TEST_ASSERT_EQUAL(0, at);
    TEST_ASSERT_EQUAL(6, ui_rail_thumb(12, 1, 2, &at));
    TEST_ASSERT_EQUAL(6, at);
    TEST_ASSERT_EQUAL(4, ui_rail_thumb(12, 1, 3, &at));
    TEST_ASSERT_EQUAL(4, at);                        /* 8 * 1 / 2        */
    /* 5 rows, 2 pages: thumb 2.5 rounds to 3. */
    TEST_ASSERT_EQUAL(3, ui_rail_thumb(5, 0, 2, &at));
    TEST_ASSERT_EQUAL(0, at);
    TEST_ASSERT_EQUAL(3, ui_rail_thumb(5, 1, 2, &at));
    TEST_ASSERT_EQUAL(2, at);
    /* 3 rows, 4 pages: thumb 0.75 rounds to 1; 2 * 1 / 3 rounds to 1. */
    TEST_ASSERT_EQUAL(1, ui_rail_thumb(3, 1, 4, &at));
    TEST_ASSERT_EQUAL(1, at);
    /* 2 rows, 5 pages: thumb 0.4 stays at the minimum of 1. */
    TEST_ASSERT_EQUAL(1, ui_rail_thumb(2, 4, 5, &at));
    TEST_ASSERT_EQUAL(1, at);
    /* 10 rows, 4 pages: thumb 2.5 -> 3; 7 * 1 / 3 = 2.33 -> 2. */
    TEST_ASSERT_EQUAL(3, ui_rail_thumb(10, 1, 4, &at));
    TEST_ASSERT_EQUAL(2, at);
    /* A single page fills the track. */
    TEST_ASSERT_EQUAL(9, ui_rail_thumb(9, 0, 1, &at));
    TEST_ASSERT_EQUAL(0, at);
}

static void test_hold_key_holds_the_focused_region(void)
{
    lay_six();
    ui_hot_touch(UI_TOUCH_TAP, 5, 4);               /* hides the ring    */
    ui_act_t a = ui_hot_key(K_HOLD);
    TEST_ASSERT_EQUAL(UI_ACT_MOVE, a.kind);         /* only the ring     */
    TEST_ASSERT_EQUAL(1, a.id);
    TEST_ASSERT_TRUE(ui_focused(1));
    ui_hot_key(K_RIGHT);
    a = ui_hot_key(K_HOLD);
    TEST_ASSERT_EQUAL(UI_ACT_HOLD, a.kind);
    TEST_ASSERT_EQUAL(2, a.id);
    TEST_ASSERT_FALSE(ui_pressed(2));               /* a hold is no tap  */
}

static void test_release_after_a_hold_presses_nothing(void)
{
    lay_six();
    ui_act_t a = ui_hot_touch(UI_TOUCH_DOWN, 5, 4);
    TEST_ASSERT_EQUAL(1, a.id);
    a = ui_hot_touch(UI_TOUCH_HOLD, 5, 4);
    TEST_ASSERT_EQUAL(UI_ACT_HOLD, a.kind);
    TEST_ASSERT_EQUAL(1, a.id);
    a = ui_hot_touch(UI_TOUCH_UP, 5, 4);
    TEST_ASSERT_NOT_EQUAL(UI_ACT_PRESS, a.kind);
    TEST_ASSERT_FALSE(ui_pressed(1));
    a = ui_hot_touch(UI_TOUCH_TAP, 5, 7);
    TEST_ASSERT_EQUAL(UI_ACT_PRESS, a.kind);
    TEST_ASSERT_EQUAL(3, a.id);
}

static void test_focus_default_only_fills_an_empty_focus(void)
{
    ui_hot_reset();
    ui_hot_begin(0);
    ui_focus_default(4);
    ui_hot(ui_rect(0, 0, 4, 3), 1);
    ui_hot(ui_rect(5, 0, 4, 3), 4);
    TEST_ASSERT_EQUAL(4, ui_focus_get());
    ui_focus_default(1);                            /* focus already set */
    TEST_ASSERT_EQUAL(4, ui_focus_get());

    ui_hot_reset();
    ui_hot_begin(0);
    ui_hot(ui_rect(0, 0, 4, 3), 1);                 /* first region wins */
    ui_focus_default(4);
    TEST_ASSERT_EQUAL(1, ui_focus_get());
}

static void test_debug_pose_forces_a_look(void)
{
    lay_six();
    ui_hot_touch(UI_TOUCH_UP, 0, 0);                /* ring hidden       */
    TEST_ASSERT_FALSE(ui_focused(3));
    ui_debug_pose(3, UI_POSE_FOCUS);
    ui_debug_pose(4, UI_POSE_DOWN);
    TEST_ASSERT_TRUE(ui_focused(3));
    TEST_ASSERT_FALSE(ui_pressed(3));
    TEST_ASSERT_TRUE(ui_pressed(4));
    TEST_ASSERT_FALSE(ui_focused(4));
    TEST_ASSERT_FALSE(ui_focused(5));
    ui_debug_pose(3, UI_POSE_DOWN);                 /* a new pose replaces */
    TEST_ASSERT_FALSE(ui_focused(3));
    TEST_ASSERT_TRUE(ui_pressed(3));
    for (int i = 0; i < 16; i++)
        ui_debug_pose((ui_id_t)(100 + i), UI_POSE_FOCUS);
    ui_debug_pose(200, UI_POSE_FOCUS);              /* table full: dropped */
    TEST_ASSERT_FALSE(ui_focused(200));
    ui_hot_reset();
    TEST_ASSERT_FALSE(ui_pressed(3));
    TEST_ASSERT_FALSE(ui_focused(100));
}

/* A flow packs parts at their own width. A part with no room starts the
 * next row. A part wider than the flow is cut to it. */
static void test_flow_wraps_breaks_and_cuts(void)
{
    ui_flow_t f = ui_flow(ui_rect(2, 5, 30, 4), 2, 3);
    ui_rect_t a = ui_flow_next(&f, 10);
    ui_rect_t b = ui_flow_next(&f, 10);
    ui_rect_t c = ui_flow_next(&f, 10);             /* 12+12+10 > 30     */
    TEST_ASSERT_EQUAL(2,  a.x);
    TEST_ASSERT_EQUAL(5,  a.y);
    TEST_ASSERT_EQUAL(3,  a.h);
    TEST_ASSERT_EQUAL(14, b.x);
    TEST_ASSERT_EQUAL(5,  b.y);
    TEST_ASSERT_EQUAL(2,  c.x);
    TEST_ASSERT_EQUAL(8,  c.y);

    ui_flow_break(&f);                              /* row has a part    */
    TEST_ASSERT_EQUAL(11, f.y);
    ui_flow_break(&f);                              /* row is empty      */
    TEST_ASSERT_EQUAL(11, f.y);
    ui_rect_t d = ui_flow_next(&f, 50);             /* wider than the flow */
    TEST_ASSERT_EQUAL(2,  d.x);
    TEST_ASSERT_EQUAL(30, d.w);
    TEST_ASSERT_EQUAL(11, d.y);
    ui_rect_t e = ui_flow_next(&f, 4);
    TEST_ASSERT_EQUAL(2,  e.x);
    TEST_ASSERT_EQUAL(14, e.y);
}

static void test_own_widths(void)
{
    TEST_ASSERT_EQUAL(10, ui_push_w("Edit"));
    TEST_ASSERT_EQUAL(12, ui_push_w("Cancel"));
    TEST_ASSERT_EQUAL(20, ui_push_w(UI_S_UP " Move earlier"));
    TEST_ASSERT_EQUAL(10, ui_act_w("Key", NULL));
    TEST_ASSERT_EQUAL(25, ui_act_w("Key", "deck-ed25519 " UI_S_CHEVRON));
    TEST_ASSERT_EQUAL(25, ui_act_w("Add network (phone)", ""));
    TEST_ASSERT_EQUAL(8,  ui_caption_w("Tint"));
    TEST_ASSERT_EQUAL(10, UI_SWITCH_W);
}

/* A tab bar has no gaps; a segment is its label and two cells each side,
 * seven at least. */
static void test_chips_width(void)
{
    static const char *const SAVER[5] = { "1", "3", "5", "10", "30" };
    static const char *const AUTH[2] = { "password", "key" };
    static const char *const WOB[4] = { "off", "subtle", "medium", "deep" };
    TEST_ASSERT_EQUAL(35, ui_chips_w(SAVER, 5));
    TEST_ASSERT_EQUAL(19, ui_chips_w(AUTH, 2));
    TEST_ASSERT_EQUAL(35, ui_chips_w(WOB, 4));
    TEST_ASSERT_EQUAL(0,  ui_chips_w(AUTH, 0));
}

/* The form grid at the three fonts. The second control column is a
 * quarter of the body, clamped to 16..24 cells. */
static void test_form_cols(void)
{
    ui_form_cols_t g = ui_form_cols(ui_rect(1, 3, 64, 16), 14, 8);
    TEST_ASSERT_EQUAL(16, g.b);
    TEST_ASSERT_EQUAL(49, g.x2);
    TEST_ASSERT_EQUAL(15, g.x1);
    TEST_ASSERT_EQUAL(26, g.a);
    g = ui_form_cols(ui_rect(1, 3, 78, 20), 14, 8);
    TEST_ASSERT_EQUAL(19, g.b);
    TEST_ASSERT_EQUAL(37, g.a);
    g = ui_form_cols(ui_rect(2, 3, 96, 26), 14, 8);
    TEST_ASSERT_EQUAL(24, g.b);
    TEST_ASSERT_EQUAL(74, g.x2);
    TEST_ASSERT_EQUAL(50, g.a);
}

static void test_cols_grow_with_the_grid(void)
{
    TEST_ASSERT_EQUAL(2, ui_cols_for(30, 30, 2));   /* two at least      */
    TEST_ASSERT_EQUAL(2, ui_cols_for(64, 30, 2));
    TEST_ASSERT_EQUAL(3, ui_cols_for(94, 30, 2));
    TEST_ASSERT_EQUAL(4, ui_cols_for(126, 30, 2));
    TEST_ASSERT_EQUAL(3, ui_cols_for(78, 24, 2));
}

/* The next row straight ahead wins over an aligned region two rows away.
 * Its left edge may be far off. */
static void test_arrow_prefers_the_next_row_straight_ahead(void)
{
    ui_hot_reset();
    ui_hot_begin(0);
    ui_hot(ui_rect(20, 0, 10, 3), 1);
    ui_hot(ui_rect(0, 3, 24, 3), 2);                /* wide, edge far off */
    ui_hot(ui_rect(20, 6, 10, 3), 3);               /* aligned, 2 rows   */
    ui_hot_key(K_HOLD);                             /* shows the ring    */
    TEST_ASSERT_EQUAL(2, ui_hot_key(K_DOWN).id);
}

/* A region straight ahead beats a nearer one off to the side. */
static void test_arrow_prefers_straight_ahead_to_the_side(void)
{
    ui_hot_reset();
    ui_hot_begin(0);
    ui_hot(ui_rect(20, 0, 10, 3), 1);
    ui_hot(ui_rect(0, 3, 10, 3), 2);                /* nearer, aside     */
    ui_hot(ui_rect(20, 9, 10, 3), 3);               /* far, ahead        */
    ui_hot_key(K_HOLD);                             /* shows the ring    */
    TEST_ASSERT_EQUAL(3, ui_hot_key(K_DOWN).id);
}

static void test_entry_window_keeps_the_caret_in_view(void)
{
    /* Room 10 shows nine characters and the caret cell. */
    TEST_ASSERT_EQUAL(0, ui_entry_first(0, 0, 10));
    TEST_ASSERT_EQUAL(0, ui_entry_first(9, 9, 10));      /* fits         */
    TEST_ASSERT_EQUAL(1, ui_entry_first(10, 10, 10));    /* tail         */
    TEST_ASSERT_EQUAL(11, ui_entry_first(20, 20, 10));   /* tail         */
    TEST_ASSERT_EQUAL(0, ui_entry_first(20, 0, 10));     /* head         */
    TEST_ASSERT_EQUAL(0, ui_entry_first(20, 5, 10));
    TEST_ASSERT_EQUAL(5, ui_entry_first(20, 10, 10));    /* middle       */
    for (int len = 0; len <= 40; len++)
        for (int caret = 0; caret <= len; caret++)
            for (int room = 3; room <= 12; room++) {
                const int f = ui_entry_first(len, caret, room);
                TEST_ASSERT_TRUE(f >= 0);
                TEST_ASSERT_TRUE(caret >= f);
                TEST_ASSERT_TRUE(caret - f <= room - 1);
                if (len <= room - 1) TEST_ASSERT_EQUAL(0, f);
                if (caret == len && len > room - 1)
                    TEST_ASSERT_EQUAL(len - (room - 1), f);
            }
}

static void test_text_insert_respects_caret_and_max(void)
{
    char b[8] = "ac";
    int c = 1;
    TEST_ASSERT_TRUE(ui_text_insert(b, 5, &c, 'b'));
    TEST_ASSERT_EQUAL_STRING("abc", b);
    TEST_ASSERT_EQUAL(2, c);
    TEST_ASSERT_TRUE(ui_text_insert(b, 5, &c, 'X'));
    TEST_ASSERT_EQUAL_STRING("abXc", b);
    TEST_ASSERT_TRUE(ui_text_insert(b, 5, &c, 'Y'));
    TEST_ASSERT_EQUAL_STRING("abXYc", b);
    TEST_ASSERT_FALSE(ui_text_insert(b, 5, &c, 'Z'));    /* full        */
    TEST_ASSERT_EQUAL_STRING("abXYc", b);
    TEST_ASSERT_EQUAL(4, c);
    c = 0;
    TEST_ASSERT_FALSE(ui_text_insert(b, 5, &c, '\n'));   /* control     */
    TEST_ASSERT_EQUAL_STRING("abXYc", b);
}

static void test_text_delete_takes_the_char_before_the_caret(void)
{
    char b[8] = "abcd";
    int c = 0;
    TEST_ASSERT_FALSE(ui_text_delete(b, &c));
    TEST_ASSERT_EQUAL_STRING("abcd", b);
    c = 2;
    TEST_ASSERT_TRUE(ui_text_delete(b, &c));
    TEST_ASSERT_EQUAL_STRING("acd", b);
    TEST_ASSERT_EQUAL(1, c);
    c = 3;
    TEST_ASSERT_TRUE(ui_text_delete(b, &c));
    TEST_ASSERT_EQUAL_STRING("ac", b);
    TEST_ASSERT_EQUAL(2, c);
    c = 9;                                   /* past the end: clamped   */
    TEST_ASSERT_TRUE(ui_text_delete(b, &c));
    TEST_ASSERT_EQUAL_STRING("a", b);
    TEST_ASSERT_EQUAL(1, c);
}

static void test_code_plan_spaces_then_packs_then_clips(void)
{
    ui_code_t c = ui_code_plan(0, 0, 25);
    TEST_ASSERT_EQUAL(0, c.bullets + c.dots);
    TEST_ASSERT_EQUAL(0, c.width);
    c = ui_code_plan(3, 4, 25);                  /* three of four        */
    TEST_ASSERT_TRUE(c.spaced);
    TEST_ASSERT_EQUAL(3, c.bullets);
    TEST_ASSERT_EQUAL(1, c.dots);
    TEST_ASSERT_EQUAL(7, c.width);
    c = ui_code_plan(5, 0, 25);                  /* free length          */
    TEST_ASSERT_EQUAL(5, c.bullets);
    TEST_ASSERT_EQUAL(0, c.dots);
    TEST_ASSERT_EQUAL(9, c.width);
    c = ui_code_plan(13, 0, 25);                 /* 25 spaced cells fit  */
    TEST_ASSERT_TRUE(c.spaced);
    TEST_ASSERT_EQUAL(25, c.width);
    c = ui_code_plan(14, 0, 25);                 /* drop the spaces      */
    TEST_ASSERT_FALSE(c.spaced);
    TEST_ASSERT_EQUAL(14, c.width);
    c = ui_code_plan(40, 0, 25);                 /* last bullets only    */
    TEST_ASSERT_FALSE(c.spaced);
    TEST_ASSERT_EQUAL(25, c.bullets);
    TEST_ASSERT_EQUAL(25, c.width);
    for (int len = 0; len <= 64; len++)
        for (int exp = 0; exp <= 24; exp++) {
            c = ui_code_plan(len, exp, 25);
            TEST_ASSERT_TRUE(c.width <= 25);
            TEST_ASSERT_TRUE(c.bullets <= len);
        }
}

static void test_wrap2_breaks_at_the_last_space_that_fits(void)
{
    char a[64], b[64];
    TEST_ASSERT_EQUAL(1, ui_wrap2("wrong password", 20, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING("wrong password", a);
    TEST_ASSERT_EQUAL_STRING("", b);
    TEST_ASSERT_EQUAL(1, ui_wrap2("exactly ten", 11, a, b, sizeof a));
    TEST_ASSERT_EQUAL(2, ui_wrap2("one two three four", 10, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING("one two", a);
    TEST_ASSERT_EQUAL_STRING("three four", b);
    TEST_ASSERT_EQUAL(2, ui_wrap2("abc  def  ghi", 8, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING("abc  def", a);
    TEST_ASSERT_EQUAL_STRING("ghi", b);
}

static void test_wrap2_hard_cuts_a_word_and_keeps_the_rest(void)
{
    char a[64], b[64];
    TEST_ASSERT_EQUAL(2, ui_wrap2("abcdefghijkl", 5, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING("abcde", a);
    TEST_ASSERT_EQUAL_STRING("fghijkl", b);
    TEST_ASSERT_EQUAL(2, ui_wrap2("a bcdefghij", 5, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING("a", a);
    TEST_ASSERT_EQUAL_STRING("bcdefghij", b);
}

static void test_wrap2_never_writes_past_the_buffers(void)
{
    char a[8], b[8];
    memset(a, 'x', sizeof a);
    memset(b, 'x', sizeof b);
    ui_wrap2("aaaa bbbb cccc dddd eeee", 9, a, b, sizeof a);
    TEST_ASSERT_EQUAL(0, a[sizeof a - 1]);
    TEST_ASSERT_EQUAL(0, b[sizeof b - 1]);
    TEST_ASSERT_EQUAL(1, ui_wrap2("", 9, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING("", a);
}

/* E_ is one two-byte character, K_ one three-byte character. */
#define E_ "\xc3\xa9"
#define K_ "\xe2\x9c\x93"

static void test_wrap2_counts_characters_not_bytes(void)
{
    char a[64], b[64];
    /* 14 cells in 26 bytes: it wraps by cells. */
    const char *t = E_ E_ E_ E_ " " E_ E_ E_ E_ " " E_ E_ E_ E_;
    TEST_ASSERT_EQUAL(1, ui_wrap2(t, 14, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING(t, a);
    TEST_ASSERT_EQUAL(2, ui_wrap2(t, 9, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING(E_ E_ E_ E_ " " E_ E_ E_ E_, a);
    TEST_ASSERT_EQUAL_STRING(E_ E_ E_ E_, b);
    TEST_ASSERT_EQUAL(2, ui_wrap2(t, 6, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING(E_ E_ E_ E_, a);
    TEST_ASSERT_EQUAL_STRING(E_ E_ E_ E_ " " E_ E_ E_ E_, b);
    /* A hard cut falls between characters. */
    TEST_ASSERT_EQUAL(2, ui_wrap2(K_ K_ K_ K_ K_ K_, 4, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING(K_ K_ K_ K_, a);
    TEST_ASSERT_EQUAL_STRING(K_ K_, b);
}

static void test_wrap2_cuts_a_full_buffer_between_characters(void)
{
    char a[6], b[6];
    /* Five bytes fit: two whole characters, not two and a half. */
    TEST_ASSERT_EQUAL(1, ui_wrap2(E_ E_ E_ E_ E_, 10, a, b, sizeof a));
    TEST_ASSERT_EQUAL_STRING(E_ E_, a);
    char c[5], d[5];
    TEST_ASSERT_EQUAL(1, ui_wrap2("a" K_ K_, 10, c, d, sizeof c));
    TEST_ASSERT_EQUAL_STRING("a" K_, c);
}

static void span_is(const char *want, ui_span_t sp)
{
    char got[200];
    ui_span_put(got, sizeof got, sp);
    TEST_ASSERT_EQUAL_STRING(want, got);
}

static void test_wrap_spans_gives_the_first_line_its_own_width(void)
{
    ui_span_t sp[4];
    TEST_ASSERT_EQUAL(3, ui_wrap_spans("aa bb cc dd ee ff", 5, 8, sp, 3));
    span_is("aa bb", sp[0]);
    span_is("cc dd ee", sp[1]);
    span_is("ff", sp[2]);
    TEST_ASSERT_EQUAL(1, ui_wrap_spans("short", 10, 4, sp, 3));
    span_is("short", sp[0]);
    TEST_ASSERT_EQUAL(1, ui_wrap_spans("", 10, 10, sp, 3));
    span_is("", sp[0]);
    TEST_ASSERT_EQUAL(0, ui_wrap_spans("abc", 10, 10, sp, 0));
}

static void test_wrap_spans_leaves_the_rest_on_the_last_line(void)
{
    ui_span_t sp[4];
    /* The last line holds what did not fit: the caller draws an ellipsis. */
    TEST_ASSERT_EQUAL(2, ui_wrap_spans("aa bb cc dd ee ff", 5, 5, sp, 2));
    span_is("aa bb", sp[0]);
    span_is("cc dd ee ff", sp[1]);
    TEST_ASSERT_EQUAL(1, ui_wrap_spans("aa bb cc", 5, 5, sp, 1));
    span_is("aa bb cc", sp[0]);
    /* A width under one cell counts as one. */
    TEST_ASSERT_EQUAL(3, ui_wrap_spans("abc", 0, -2, sp, 3));
    span_is("a", sp[0]);
    span_is("c", sp[2]);
}

static void test_wrap_spans_keeps_a_text_longer_than_a_step_line(void)
{
    /* 159 bytes, as a notification body: the spans keep all of it. */
    char t[160];
    for (int i = 0; i < 159; i++) t[i] = (i % 8 == 7) ? ' ' : (char)('a' + i % 8);
    t[159] = '\0';
    ui_span_t sp[3];
    TEST_ASSERT_EQUAL(3, ui_wrap_spans(t, 60, 60, sp, 3));
    TEST_ASSERT_EQUAL_PTR(t, sp[0].s);
    TEST_ASSERT_EQUAL(55, sp[0].len);
    TEST_ASSERT_EQUAL_PTR(t + 159, sp[2].s + sp[2].len);
}

static void test_wrap_n_counts_characters_not_bytes(void)
{
    char l[3][UI_STEP_TEXT];
    TEST_ASSERT_EQUAL(2, ui_wrap_n(K_ K_ K_ " " K_ K_ K_, 3, l, 3));
    TEST_ASSERT_EQUAL_STRING(K_ K_ K_, l[0]);
    TEST_ASSERT_EQUAL_STRING(K_ K_ K_, l[1]);
}

static const char CARD_LONG_BODY[] =
    "rollout of api-gateway 2.14.1 reached 12 of 12 pods; canary error "
    "rate 0.02 % over 15 min; the previous release stays for rollback "
    "until 09:00 UTC tomorrow";

static void test_card_is_as_wide_as_its_text_needs(void)
{
    ui_card_plan_t p;
    /* The floor is the least width: 21 cells of text. */
    TEST_ASSERT_TRUE(ui_card_plan(65, "homelab", 0, "Build",
                                  "finished, 3 warnings", &p));
    TEST_ASSERT_EQUAL(24, p.w);
    TEST_ASSERT_EQUAL(3, p.h);
    TEST_ASSERT_EQUAL(21, p.tw);
    TEST_ASSERT_TRUE(p.has_title);
    TEST_ASSERT_EQUAL(1, p.nlines);
    /* A body of 36 cells and no title: two rows. */
    TEST_ASSERT_TRUE(ui_card_plan(65, "homelab", 0, "",
                                  "backup done: 14.2 GB to nas in 6 min", &p));
    TEST_ASSERT_EQUAL(36 + 3, p.w);
    TEST_ASSERT_EQUAL(2, p.h);
    TEST_ASSERT_FALSE(p.has_title);
    /* A title and no body. */
    TEST_ASSERT_TRUE(ui_card_plan(65, "homelab", 0, "Build", "", &p));
    TEST_ASSERT_EQUAL(2, p.h);
    TEST_ASSERT_EQUAL(0, p.nlines);
}

static void test_card_stops_at_its_limits(void)
{
    ui_card_plan_t p;
    TEST_ASSERT_TRUE(ui_card_plan(99, "vps-fra",
        0, "Deploy to staging: api-gateway 2.14.1 and friends",
        CARD_LONG_BODY, &p));
    TEST_ASSERT_EQUAL(UI_CARD_MAX_W, p.w);
    TEST_ASSERT_EQUAL(4, p.h);
    TEST_ASSERT_EQUAL(2, p.nlines);
    span_is("rollout of api-gateway 2.14.1 reached", p.line[0]);
    /* The last line holds the rest: ui_text ends it in an ellipsis. */
    TEST_ASSERT_EQUAL_PTR(CARD_LONG_BODY + strlen(CARD_LONG_BODY),
                          p.line[1].s + p.line[1].len);
    /* A narrow room narrows the card. Under the least width it has none. */
    TEST_ASSERT_TRUE(ui_card_plan(30, "vps-fra", 0, "", CARD_LONG_BODY, &p));
    TEST_ASSERT_EQUAL(30, p.w);
    TEST_ASSERT_FALSE(ui_card_plan(UI_CARD_MIN_W - 1, "h", 0, "t", "b", &p));
}

static void test_card_head_row_makes_room_for_host_and_count(void)
{
    ui_card_plan_t p;
    /* 34 cells of host, "+3" and its gap, the stripe, a pad and the mark. */
    TEST_ASSERT_TRUE(ui_card_plan(65, "edge-gateway-03.eu-west-2.internal",
                                  2, "", "done", &p));
    TEST_ASSERT_EQUAL(UI_CARD_MAX_W, p.w);
    TEST_ASSERT_EQUAL(2, p.h);
    TEST_ASSERT_TRUE(ui_card_plan(65, "build-box-long-name", 3, "", "ok", &p));
    TEST_ASSERT_EQUAL(19 + 5 + 3 + 3, p.w);
}

static void test_card_counts_characters_not_bytes(void)
{
    ui_card_plan_t p;
    /* 27 cells in 51 bytes. */
    TEST_ASSERT_TRUE(ui_card_plan(65, "pi-garage", 0, "\xd0" "\xa1" "\xd0" "\xb1" "\xd0" "\xbe" "\xd1" "\x80" "\xd0" "\xba" "\xd0" "\xb0",
                                  "\xd0" "\xb7" "\xd0" "\xb0" "\xd0" "\xb2" "\xd0" "\xb5" "\xd1" "\x80" "\xd1" "\x88" "\xd0" "\xb5" "\xd0" "\xbd" "\xd0" "\xb0" ", 3 \xd0" "\xbf" "\xd1" "\x80" "\xd0" "\xb5" "\xd0" "\xb4" "\xd1" "\x83" "\xd0" "\xbf" "\xd1" "\x80" "\xd0" "\xb5" "\xd0" "\xb6" "\xd0" "\xb4" "\xd0" "\xb5" "\xd0" "\xbd" "\xd0" "\xb8" "\xd1" "\x8f", &p));
    TEST_ASSERT_EQUAL(27 + 3, p.w);
    TEST_ASSERT_EQUAL(3, p.h);
    TEST_ASSERT_EQUAL(1, p.nlines);
}

static void test_slide_runs_each_way_in_its_own_time(void)
{
    ui_slide_t s = { 0 };
    /* At rest and away: staying away moves nothing. */
    TEST_ASSERT_EQUAL(0, ui_slide_step(&s, false, 5000, 240, 160));
    /* The way in starts at the first step that asks for it. */
    TEST_ASSERT_EQUAL(0, ui_slide_step(&s, true, 5000, 240, 160));
    TEST_ASSERT_EQUAL(500, ui_slide_step(&s, true, 5120, 240, 160));
    TEST_ASSERT_EQUAL(UI_SLIDE_FULL, ui_slide_step(&s, true, 5240, 240, 160));
    TEST_ASSERT_EQUAL(UI_SLIDE_FULL, ui_slide_step(&s, true, 99000, 240, 160));
    /* The way out has its own time. */
    TEST_ASSERT_EQUAL(UI_SLIDE_FULL, ui_slide_step(&s, false, 99000, 240, 160));
    TEST_ASSERT_EQUAL(750, ui_slide_step(&s, false, 99040, 240, 160));
    TEST_ASSERT_EQUAL(0, ui_slide_step(&s, false, 99160, 240, 160));
    TEST_ASSERT_EQUAL(0, ui_slide_step(&s, false, 99999, 240, 160));
}

static void test_slide_turns_round_from_where_it_is(void)
{
    ui_slide_t s = { 0 };
    ui_slide_step(&s, true, 1000, 240, 160);
    TEST_ASSERT_EQUAL(250, ui_slide_step(&s, true, 1060, 240, 160));
    /* Out from a quarter in: a quarter of the way out remains. */
    TEST_ASSERT_EQUAL(250, ui_slide_step(&s, false, 1060, 240, 160));
    TEST_ASSERT_EQUAL(125, ui_slide_step(&s, false, 1080, 240, 160));
    /* And back in from there. */
    TEST_ASSERT_EQUAL(125, ui_slide_step(&s, true, 1080, 240, 160));
    TEST_ASSERT_EQUAL(625, ui_slide_step(&s, true, 1200, 240, 160));
    TEST_ASSERT_EQUAL(UI_SLIDE_FULL, ui_slide_step(&s, true, 1290, 240, 160));
}

static void test_slide_shift_slows_as_the_part_lands(void)
{
    TEST_ASSERT_EQUAL(41, ui_slide_shift(41, 0));
    TEST_ASSERT_EQUAL(0, ui_slide_shift(41, UI_SLIDE_FULL));
    TEST_ASSERT_EQUAL(10, ui_slide_shift(41, 500));
    TEST_ASSERT_EQUAL(0, ui_slide_shift(0, 0));
    TEST_ASSERT_EQUAL(41, ui_slide_shift(41, -5));
    TEST_ASSERT_EQUAL(0, ui_slide_shift(41, UI_SLIDE_FULL + 5));
    /* Never back the way it came, and each step is no longer than the
     * one before. */
    int prev = 41, step = 41;
    for (int p = 100; p <= UI_SLIDE_FULL; p += 100) {
        const int at = ui_slide_shift(41, p);
        TEST_ASSERT_TRUE(at <= prev);
        TEST_ASSERT_TRUE(prev - at <= step);
        step = prev - at;
        prev = at;
    }
}

static void test_group4_spaces_every_fourth_character(void)
{
    char o[32];
    ui_group4("0123456789abcdef", 16, o, sizeof o);
    TEST_ASSERT_EQUAL_STRING("0123 4567 89ab cdef", o);
    ui_group4("0123456", 7, o, sizeof o);
    TEST_ASSERT_EQUAL_STRING("0123 456", o);
    ui_group4("abcdef", 2, o, sizeof o);
    TEST_ASSERT_EQUAL_STRING("ab", o);
    ui_group4("abcdefgh", 0, o, sizeof o);
    TEST_ASSERT_EQUAL_STRING("", o);
    char small[8];
    ui_group4("0123456789abcdef", 16, small, sizeof small);
    TEST_ASSERT_EQUAL_STRING("0123 45", small);
}

static void test_qr_glyph_holds_two_modules(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x2588, ui_qr_glyph(true, true));
    TEST_ASSERT_EQUAL_HEX16(0x2580, ui_qr_glyph(true, false));
    TEST_ASSERT_EQUAL_HEX16(0x2584, ui_qr_glyph(false, true));
    TEST_ASSERT_EQUAL_HEX16(' ', ui_qr_glyph(false, false));
}

static void test_qr_panel_adds_zone_and_caption(void)
{
    TEST_ASSERT_EQUAL(29, ui_qr_w(25));
    TEST_ASSERT_EQUAL(16, ui_qr_h(25));
    TEST_ASSERT_EQUAL(37, ui_qr_w(33));
    TEST_ASSERT_EQUAL(20, ui_qr_h(33));
    TEST_ASSERT_EQUAL(0, ui_qr_w(0));
    TEST_ASSERT_EQUAL(0, ui_qr_h(0));
}

static void test_wrap_n_stops_at_the_line_limit(void)
{
    char l[4][UI_STEP_TEXT];
    TEST_ASSERT_EQUAL(1, ui_wrap_n("short", 10, l, 3));
    TEST_ASSERT_EQUAL_STRING("short", l[0]);
    TEST_ASSERT_EQUAL(3, ui_wrap_n("aa bb cc dd ee ff", 5, l, 3));
    TEST_ASSERT_EQUAL_STRING("aa bb", l[0]);
    TEST_ASSERT_EQUAL_STRING("cc dd", l[1]);
    TEST_ASSERT_EQUAL_STRING("ee ff", l[2]);
    TEST_ASSERT_EQUAL(2, ui_wrap_n("aa bb cc dd ee ff", 5, l, 2));
    TEST_ASSERT_EQUAL_STRING("cc dd ee ff", l[1]);
}

static void test_steps_wrap_keeps_marks_and_values_apart(void)
{
    const ui_step_t st[] = {
        { '1', "Get the app", NULL, 0 },
        { '2', "Join this Wi-Fi:", "NAME", 3 },
        { '3', "Proof code is off here. The page is open.", NULL, 4 },
        { '!', "Plain HTTP.", NULL, 4 },
    };
    ui_step_line_t r[12];
    const int n = ui_steps_wrap(st, 4, 20, r, 12);
    TEST_ASSERT_EQUAL(7, n);
    TEST_ASSERT_EQUAL_STRING("1", r[0].label);
    TEST_ASSERT_EQUAL_STRING("2", r[1].label);
    TEST_ASSERT_EQUAL_STRING("NAME", r[2].text);
    TEST_ASSERT_EQUAL_STRING("", r[2].label);
    TEST_ASSERT_EQUAL(3, r[2].pen);
    TEST_ASSERT_EQUAL(0, r[1].pen);
    TEST_ASSERT_EQUAL_STRING("3", r[3].label);
    TEST_ASSERT_EQUAL_STRING("", r[4].label);
    TEST_ASSERT_EQUAL(4, r[3].pen);
    TEST_ASSERT_EQUAL(0, r[3].label_pen);
    TEST_ASSERT_EQUAL_STRING("!", r[6].label);
    TEST_ASSERT_EQUAL(4, r[6].label_pen);
    TEST_ASSERT_EQUAL(2, ui_steps_wrap(st, 4, 20, r, 2));
}

/* The real pages must fit the body of every grid: steps, a gap and a
 * state. The QR code sits beside them when it fits. */
static void test_onboard_steps_fit_every_grid(void)
{
    const ui_step_t wifi[] = {
        { '1', "Get the \"ESP SoftAP Provisioning\" app", NULL, 0 },
        { '2', "Join this Wi-Fi:", "PocketTTY-SIM", 1 },
        { '3', "Proof code:", "1A2B3C4D", 4 },
        { '4', "Pick your Wi-Fi and password in the app.", NULL, 0 },
    };
    const ui_step_t host[] = {
        { '1', "Open on your PC:", "http://192.168.1.158", 7 },
        { '2', "Proof code is off in this build. The page is open.", NULL, 4 },
        { '3', "Fill the form and save.", NULL, 0 },
        { '!', "Plain HTTP. Use it on a network you trust.", NULL, 4 },
    };
    ui_step_line_t r[16];
    for (int g = 0; g < NGRIDS; g++) {
        const ui_metrics_t m = ui_metrics_for(GRIDS[g].cols, GRIDS[g].rows);
        const int w = GRIDS[g].cols - 2 * m.margin, h = GRIDS[g].rows - 4;
        for (int k = 0; k < 2; k++) {
            const int size = k ? 25 : 33;
            const bool qr = ui_qr_rows(size, w, h) > 0;
            const int vw = (qr ? w - ui_qr_w(size) - 2 : w) - 4 - 3;
            const int n = ui_steps_wrap(k ? host : wifi, 4, vw, r, 16);
            TEST_ASSERT_TRUE(n + 2 + 1 + 6 <= h);
        }
    }
    TEST_ASSERT_EQUAL(16, ui_qr_rows(25, 64, 16));
    TEST_ASSERT_EQUAL(0, ui_qr_rows(33, 64, 16));
}

/* A tight page loses the caption row first, then the whole code. */
static void test_qr_drops_its_caption_before_the_code(void)
{
    TEST_ASSERT_EQUAL(20, ui_qr_rows(33, 96, 20));
    TEST_ASSERT_EQUAL(19, ui_qr_rows(33, 96, 19));
    TEST_ASSERT_EQUAL(0, ui_qr_rows(33, 96, 18));
    /* The steps keep 30 cells beside the code and its gap. */
    TEST_ASSERT_EQUAL(20, ui_qr_rows(33, 69, 20));
    TEST_ASSERT_EQUAL(0, ui_qr_rows(33, 68, 20));
    TEST_ASSERT_EQUAL(0, ui_qr_rows(0, 96, 20));
}

static void test_note_span_sits_in_the_gap(void)
{
    /* chips end at 20, clock at 58: text from 21, two cells of margin */
    ui_note_span_t s = ui_note_span(1, 20, 58, true);
    TEST_ASSERT_FALSE(s.whole);
    TEST_ASSERT_EQUAL(21, s.x);
    TEST_ASSERT_EQUAL(36, s.w);
}

static void test_note_span_takes_the_row_in_a_tight_gap(void)
{
    ui_note_span_t s = ui_note_span(1, 50, 58, true);
    TEST_ASSERT_TRUE(s.whole);
    TEST_ASSERT_EQUAL(2, s.x);
    TEST_ASSERT_EQUAL(55, s.w);
    s = ui_note_span(1, 43, 58, true);            /* gap 15: whole */
    TEST_ASSERT_TRUE(s.whole);
    s = ui_note_span(1, 42, 58, true);            /* gap 16: stays  */
    TEST_ASSERT_FALSE(s.whole);
}

static void test_note_span_hint_never_takes_the_row(void)
{
    ui_note_span_t s = ui_note_span(1, 50, 58, false);
    TEST_ASSERT_FALSE(s.whole);
    TEST_ASSERT_EQUAL(51, s.x);
    TEST_ASSERT_EQUAL(6, s.w);
}

static void test_note_span_is_never_negative(void)
{
    ui_note_span_t s = ui_note_span(1, 70, 58, false);
    TEST_ASSERT_EQUAL(0, s.w);
    s = ui_note_span(1, 5, 4, true);
    TEST_ASSERT_TRUE(s.w >= 0);
}

static void test_toast_width_counts_pads_and_mark(void)
{
    TEST_ASSERT_EQUAL(12, ui_toast_w(10, false, 60));
    TEST_ASSERT_EQUAL(14, ui_toast_w(10, true, 60));
    TEST_ASSERT_EQUAL(30, ui_toast_w(90, false, 30));    /* clipped */
    TEST_ASSERT_EQUAL(0, ui_toast_w(5, false, 2));
}

static void test_ann_edges_follow_the_announce_rules(void)
{
    TEST_ASSERT_EQUAL(UI_ANN_UP,   ui_ann_edge(UI_SB_OFF, UI_SB_ON, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_UP,   ui_ann_edge(UI_SB_BUSY, UI_SB_ON, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ON, UI_SB_ON, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_FAIL, ui_ann_edge(UI_SB_BUSY, UI_SB_ALERT, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ALERT, UI_SB_ALERT, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_LOST, ui_ann_edge(UI_SB_ON, UI_SB_BUSY, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_LOST, ui_ann_edge(UI_SB_ON, UI_SB_OFF, false, false));
    /* A failure outranks a loss. */
    TEST_ASSERT_EQUAL(UI_ANN_FAIL, ui_ann_edge(UI_SB_ON, UI_SB_ALERT, false, false));
    /* No news for a chip that starts to work, or gives up quietly. */
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_OFF, UI_SB_BUSY, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_BUSY, UI_SB_OFF, false, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ON, UI_SB_ABSENT, false, false));
}

static void test_ann_quiet_drops_only_the_loss(void)
{
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ON, UI_SB_BUSY, false, true));
    TEST_ASSERT_EQUAL(UI_ANN_UP,   ui_ann_edge(UI_SB_BUSY, UI_SB_ON, false, true));
}

static void test_ann_first_poll_counts_when_the_chip_is_on(void)
{
    TEST_ASSERT_EQUAL(UI_ANN_UP,   ui_ann_edge(UI_SB_ABSENT, UI_SB_ON, true, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ABSENT, UI_SB_OFF, true, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ABSENT, UI_SB_BUSY, true, false));
    TEST_ASSERT_EQUAL(UI_ANN_NONE, ui_ann_edge(UI_SB_ABSENT, UI_SB_ALERT, true, false));
}

/* "MyNet 10.0.0.7" is 14 characters: 15 cells with the separator. */
static void test_ann_holds_then_collapses_one_cell_per_step(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, "MyNet 10.0.0.7", 1000);
    TEST_ASSERT_TRUE(ui_ann_step(&a, 1000));
    TEST_ASSERT_EQUAL(15, ui_ann_width(&a));
    TEST_ASSERT_EQUAL(0, ui_ann_chip(&a));
    TEST_ASSERT_FALSE(ui_ann_step(&a, 2000));
    TEST_ASSERT_FALSE(ui_ann_step(&a, 3999));
    TEST_ASSERT_EQUAL(15, ui_ann_width(&a));
    TEST_ASSERT_FALSE(ui_ann_step(&a, 4000));      /* collapse starts */
    TEST_ASSERT_TRUE(ui_ann_step(&a, 4100));
    TEST_ASSERT_EQUAL(14, ui_ann_width(&a));
    TEST_ASSERT_FALSE(ui_ann_step(&a, 4150));
    TEST_ASSERT_TRUE(ui_ann_step(&a, 4200));
    TEST_ASSERT_EQUAL(13, ui_ann_width(&a));
    TEST_ASSERT_TRUE(ui_ann_step(&a, 5400));
    TEST_ASSERT_EQUAL(1, ui_ann_width(&a));
    TEST_ASSERT_TRUE(ui_ann_step(&a, 5500));
    TEST_ASSERT_EQUAL(0, ui_ann_width(&a));
    TEST_ASSERT_EQUAL(-1, ui_ann_chip(&a));
    TEST_ASSERT_FALSE(ui_ann_busy(&a));
    TEST_ASSERT_FALSE(ui_ann_step(&a, 9000));
}

static void test_ann_waiter_shortens_the_hold(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, "abc", 0);
    ui_ann_post(&a, 1, "xy", 0);
    TEST_ASSERT_EQUAL(0, ui_ann_chip(&a));
    ui_ann_step(&a, 0);
    ui_ann_step(&a, 1499);
    TEST_ASSERT_EQUAL(4, ui_ann_width(&a));
    ui_ann_step(&a, 1500);                         /* collapse starts */
    TEST_ASSERT_EQUAL(4, ui_ann_width(&a));
    ui_ann_step(&a, 1600);
    TEST_ASSERT_EQUAL(3, ui_ann_width(&a));
}

static void test_ann_late_waiter_starts_the_collapse_at_once(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, "abcdefgh", 0);
    ui_ann_step(&a, 0);
    ui_ann_post(&a, 1, "xy", 2000);                /* 2 s into a 3 s hold */
    ui_ann_step(&a, 2000);
    TEST_ASSERT_EQUAL(9, ui_ann_width(&a));        /* no jump */
    ui_ann_step(&a, 2100);
    TEST_ASSERT_EQUAL(8, ui_ann_width(&a));
}

static void test_ann_plays_in_order_and_each_starts_full(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, "ab", 0);                   /* 3 cells */
    ui_ann_post(&a, 1, "wxyz", 0);                 /* 5 cells */
    ui_ann_step(&a, 1500);
    ui_ann_step(&a, 1800);                         /* 3 steps: first done */
    TEST_ASSERT_EQUAL(1, ui_ann_chip(&a));
    TEST_ASSERT_EQUAL(5, ui_ann_width(&a));
    TEST_ASSERT_EQUAL(0, ui_ann_waiting(&a));
    TEST_ASSERT_EQUAL_STRING("wxyz", ui_ann_text(&a));
    /* Nothing waits now: the full hold. */
    ui_ann_step(&a, 3299);
    TEST_ASSERT_EQUAL(5, ui_ann_width(&a));
    ui_ann_step(&a, 4800);
    ui_ann_step(&a, 5300);
    TEST_ASSERT_FALSE(ui_ann_busy(&a));
}

static void test_ann_newer_edge_of_a_chip_replaces_its_waiting_one(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, "first", 0);
    ui_ann_post(&a, 1, "old", 0);
    ui_ann_post(&a, 1, "new", 0);
    TEST_ASSERT_EQUAL(1, ui_ann_waiting(&a));
    ui_ann_step(&a, 1500);
    ui_ann_step(&a, 1500 + 600);
    TEST_ASSERT_EQUAL(1, ui_ann_chip(&a));
    TEST_ASSERT_EQUAL_STRING("new", ui_ann_text(&a));
}

static void test_ann_same_chip_waits_behind_its_live_edge(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, "up", 0);
    ui_ann_post(&a, 0, "link lost", 100);
    TEST_ASSERT_EQUAL(1, ui_ann_waiting(&a));
    TEST_ASSERT_EQUAL_STRING("up", ui_ann_text(&a));
}

static void test_ann_queue_keeps_four_and_drops_the_oldest(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    const char *const T[] = { "a", "b", "c", "d", "e", "f" };
    for (int i = 0; i < 6; i++) ui_ann_post(&a, i, T[i], 0);
    TEST_ASSERT_EQUAL(4, ui_ann_waiting(&a));
    TEST_ASSERT_EQUAL_STRING("a", ui_ann_text(&a));
    /* "b" was the oldest waiter: it went. Order c, d, e, f stays. */
    int at = 1500;
    ui_ann_step(&a, at);
    at += 200;
    ui_ann_step(&a, at);                           /* "a" is 2 cells wide */
    TEST_ASSERT_EQUAL_STRING("c", ui_ann_text(&a));
}

static void test_ann_never_sees_a_cell_wider_than_its_text(void)
{
    ui_ann_t a;
    ui_ann_init(&a);
    ui_ann_post(&a, 0, UI_S_CHECK "ok", 0);        /* code points, not bytes */
    TEST_ASSERT_EQUAL(4, ui_ann_width(&a));
    char big[200];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    ui_ann_post(&a, 1, big, 0);
    ui_ann_step(&a, 1500);
    ui_ann_step(&a, 1500 + 100 * 80);              /* waiter text is cut */
    TEST_ASSERT_EQUAL(1, ui_ann_chip(&a));
    TEST_ASSERT_TRUE(ui_ann_width(&a) <= UI_ANN_TEXT);
}

static void test_ann_room_keeps_the_note_gap_and_the_clock_clear(void)
{
    /* Chips end at 20, the clock starts at 58. */
    TEST_ASSERT_EQUAL(22, ui_sb_room(20, 58, true));
    TEST_ASSERT_EQUAL(36, ui_sb_room(20, 58, false));
    TEST_ASSERT_EQUAL(0, ui_sb_room(45, 58, true));
    TEST_ASSERT_EQUAL(0, ui_sb_room(70, 58, false));
    /* With the room used, the note keeps its 16 cells. */
    ui_note_span_t s = ui_note_span(1, 20 + ui_sb_room(20, 58, true), 58, true);
    TEST_ASSERT_FALSE(s.whole);
}

/* HOME header: every pill, the pager and "Hosts" fit at every grid. */
static void test_home_header_fits_pills_pager_and_title(void)
{
    static const char *const PILLS[] = { "Lock", "Setup", "+ New", "Pair" };
    for (int i = 0; i < NGRIDS; i++) {
        const ui_metrics_t m = ui_metrics_for(GRIDS[i].cols, GRIDS[i].rows);
        ui_rect_t head = ui_rect(m.margin, 0, GRIDS[i].cols - 2 * m.margin, 3);
        for (int p = 0; p < 4; p++) {
            ui_cut_right(&head, ui_len(PILLS[p]) + 4);
            ui_cut_right(&head, 1);
        }
        ui_cut_right(&head, UI_PAGES_W + 1);
        TEST_ASSERT_TRUE(head.w >= 1 + ui_len("Hosts"));
    }
}

/* 32 tiles, 2 columns x 4 rows a page: 4 pages. */
static void test_page_step_down_and_up_cross_pages(void)
{
    TEST_ASSERT_EQUAL(8, ui_page_step(K_DOWN, 6, 32, 2, 8));
    TEST_ASSERT_EQUAL(9, ui_page_step(K_DOWN, 7, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_DOWN, 5, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_DOWN, 30, 32, 2, 8));
    TEST_ASSERT_EQUAL(6, ui_page_step(K_UP, 8, 32, 2, 8));
    TEST_ASSERT_EQUAL(7, ui_page_step(K_UP, 9, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_UP, 0, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_UP, 10, 32, 2, 8));
}

static void test_page_step_empty_column_lands_on_the_last_tile(void)
{
    /* Page 2 holds one tile: column 1 is empty. */
    TEST_ASSERT_EQUAL(8, ui_page_step(K_DOWN, 7, 9, 2, 8));
    TEST_ASSERT_EQUAL(8, ui_page_step(K_DOWN, 6, 9, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_DOWN, 8, 9, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_DOWN, 6, 8, 2, 8));
}

static void test_page_step_sideways_turns_only_at_the_page_ends(void)
{
    TEST_ASSERT_EQUAL(8, ui_page_step(K_RIGHT, 7, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_RIGHT, 6, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_RIGHT, 31, 32, 2, 8));
    TEST_ASSERT_EQUAL(7, ui_page_step(K_LEFT, 8, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_LEFT, 9, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_LEFT, 0, 32, 2, 8));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_ENTER, 7, 32, 2, 8));
}

static void test_page_step_stays_on_a_neighbour_page(void)
{
    static const int G[3][2] = { { 2, 8 }, { 2, 10 }, { 3, 18 } };
    static const ui_key_t KEYS[] = { K_UP, K_DOWN, K_LEFT, K_RIGHT };
    for (int g = 0; g < 3; g++)
        for (int at = 0; at < 32; at++)
            for (int k = 0; k < 4; k++) {
                const int to = ui_page_step(KEYS[k], at, 32, G[g][0], G[g][1]);
                if (to < 0) continue;
                TEST_ASSERT_TRUE(to < 32);
                const int d = to / G[g][1] - at / G[g][1];
                TEST_ASSERT_TRUE(d == 1 || d == -1);
            }
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_DOWN, 0, 32, 0, 0));
    TEST_ASSERT_EQUAL(-1, ui_page_step(K_DOWN, 40, 32, 2, 8));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_home_header_fits_pills_pager_and_title);
    RUN_TEST(test_page_step_down_and_up_cross_pages);
    RUN_TEST(test_page_step_empty_column_lands_on_the_last_tile);
    RUN_TEST(test_page_step_sideways_turns_only_at_the_page_ends);
    RUN_TEST(test_page_step_stays_on_a_neighbour_page);
    RUN_TEST(test_ann_edges_follow_the_announce_rules);
    RUN_TEST(test_ann_quiet_drops_only_the_loss);
    RUN_TEST(test_ann_first_poll_counts_when_the_chip_is_on);
    RUN_TEST(test_ann_holds_then_collapses_one_cell_per_step);
    RUN_TEST(test_ann_waiter_shortens_the_hold);
    RUN_TEST(test_ann_late_waiter_starts_the_collapse_at_once);
    RUN_TEST(test_ann_plays_in_order_and_each_starts_full);
    RUN_TEST(test_ann_newer_edge_of_a_chip_replaces_its_waiting_one);
    RUN_TEST(test_ann_same_chip_waits_behind_its_live_edge);
    RUN_TEST(test_ann_queue_keeps_four_and_drops_the_oldest);
    RUN_TEST(test_ann_never_sees_a_cell_wider_than_its_text);
    RUN_TEST(test_ann_room_keeps_the_note_gap_and_the_clock_clear);
    RUN_TEST(test_note_span_sits_in_the_gap);
    RUN_TEST(test_note_span_takes_the_row_in_a_tight_gap);
    RUN_TEST(test_note_span_hint_never_takes_the_row);
    RUN_TEST(test_note_span_is_never_negative);
    RUN_TEST(test_toast_width_counts_pads_and_mark);
    RUN_TEST(test_cuts_partition_the_rect);
    RUN_TEST(test_oversized_cut_takes_all_and_no_more);
    RUN_TEST(test_center_and_inset_stay_inside);
    RUN_TEST(test_metrics_keep_touch_heights_odd);
    RUN_TEST(test_grid_cells_tile_without_overlap);
    RUN_TEST(test_hub_tiles_fit_at_every_grid);
    RUN_TEST(test_section_pages_instead_of_overflowing);
    RUN_TEST(test_hit_resolves_a_cell_to_its_region);
    RUN_TEST(test_default_focus_skips_the_back_target);
    RUN_TEST(test_arrows_walk_the_grid);
    RUN_TEST(test_up_from_the_top_row_reaches_back);
    RUN_TEST(test_every_region_is_reachable_by_arrows);
    RUN_TEST(test_enter_presses_the_focused_region);
    RUN_TEST(test_tap_presses_and_hides_the_ring);
    RUN_TEST(test_tap_on_a_gutter_does_nothing);
    RUN_TEST(test_pressed_follows_the_finger_and_the_flash_expires);
    RUN_TEST(test_flash_runs_on_the_clock_not_the_last_frame);
    RUN_TEST(test_reset_drops_regions_and_focus);
    RUN_TEST(test_region_table_overflow_is_dropped_not_written);
    RUN_TEST(test_profile_limit_fits_or_pages);
    RUN_TEST(test_pairing_tiles_page_to_hold_every_keyboard);
    RUN_TEST(test_paging_counts_and_clamps);
    RUN_TEST(test_len_counts_code_points);
    RUN_TEST(test_one_decoder_walks_a_string);
    RUN_TEST(test_put_writes_what_the_decoder_reads);
    RUN_TEST(test_fit_counts_cells_not_bytes);
    RUN_TEST(test_number_words);
    RUN_TEST(test_centre_counts_an_uneven_split);
    RUN_TEST(test_rail_thumb_rounds_half_up);
    RUN_TEST(test_hold_key_holds_the_focused_region);
    RUN_TEST(test_release_after_a_hold_presses_nothing);
    RUN_TEST(test_focus_default_only_fills_an_empty_focus);
    RUN_TEST(test_debug_pose_forces_a_look);
    RUN_TEST(test_flow_wraps_breaks_and_cuts);
    RUN_TEST(test_own_widths);
    RUN_TEST(test_chips_width);
    RUN_TEST(test_form_cols);
    RUN_TEST(test_cols_grow_with_the_grid);
    RUN_TEST(test_arrow_prefers_the_next_row_straight_ahead);
    RUN_TEST(test_arrow_prefers_straight_ahead_to_the_side);
    RUN_TEST(test_entry_window_keeps_the_caret_in_view);
    RUN_TEST(test_text_insert_respects_caret_and_max);
    RUN_TEST(test_text_delete_takes_the_char_before_the_caret);
    RUN_TEST(test_code_plan_spaces_then_packs_then_clips);
    RUN_TEST(test_wrap2_breaks_at_the_last_space_that_fits);
    RUN_TEST(test_wrap2_hard_cuts_a_word_and_keeps_the_rest);
    RUN_TEST(test_wrap2_never_writes_past_the_buffers);
    RUN_TEST(test_wrap2_counts_characters_not_bytes);
    RUN_TEST(test_wrap2_cuts_a_full_buffer_between_characters);
    RUN_TEST(test_wrap_spans_gives_the_first_line_its_own_width);
    RUN_TEST(test_wrap_spans_leaves_the_rest_on_the_last_line);
    RUN_TEST(test_wrap_spans_keeps_a_text_longer_than_a_step_line);
    RUN_TEST(test_wrap_n_counts_characters_not_bytes);
    RUN_TEST(test_card_is_as_wide_as_its_text_needs);
    RUN_TEST(test_card_stops_at_its_limits);
    RUN_TEST(test_card_head_row_makes_room_for_host_and_count);
    RUN_TEST(test_card_counts_characters_not_bytes);
    RUN_TEST(test_slide_runs_each_way_in_its_own_time);
    RUN_TEST(test_slide_turns_round_from_where_it_is);
    RUN_TEST(test_slide_shift_slows_as_the_part_lands);
    RUN_TEST(test_group4_spaces_every_fourth_character);
    RUN_TEST(test_qr_glyph_holds_two_modules);
    RUN_TEST(test_qr_panel_adds_zone_and_caption);
    RUN_TEST(test_wrap_n_stops_at_the_line_limit);
    RUN_TEST(test_steps_wrap_keeps_marks_and_values_apart);
    RUN_TEST(test_onboard_steps_fit_every_grid);
    RUN_TEST(test_qr_drops_its_caption_before_the_code);
    return UNITY_END();
}
