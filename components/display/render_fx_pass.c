/*
 * render_fx_pass.c — effect APPLICATION on rendered bands: clip window,
 * wobble, static burst, bell tag, progress bar, and the once-per-frame
 * tick.
 * display_fx.c (display_fx_internal.h) owns effect STATE. Every pass does
 * bounded per-band work; none is hot.
 */

#include "render_internal.h"
#include "display_fx_internal.h"
#include "bar_comet.h"

/* The renderer's per-frame view of g_fx_cfg (see render_internal.h). */
DRAM_ATTR display_fx_cfg_t g_fx_snap = {};   /* set_font seeds it pre-scan */

IRAM_ATTR void render_fx_snapshot(void)
{
    /* Seqlock read, no spinning: on an in-flight write keep last frame's
     * snapshot — the ISR preempts the writer on this core, so waiting
     * could never finish. */
    const uint8_t g1 = g_fx_cfg_gen;
    const display_fx_cfg_t tmp = g_fx_cfg;
    if ((g1 & 1) == 0 && g1 == g_fx_cfg_gen)
        g_fx_snap = tmp;
}

/* Visual bell: a red tag flashed in the top-right corner by the ISR. */
#define BELL_TOTAL   40    /* 4 half-periods → two on/off flashes, ~1.0 s */
#define BELL_HALF    10    /* frames per on (or off) half, ~256 ms @39 Hz */

static DRAM_ATTR struct {
    volatile int frames;   /* armed from any task via display_bell()  */
    bool         show;     /* ISR-only, latched at the frame tick     */
} s_bell = {};

void display_bell(void) { s_bell.frames = BELL_TOTAL; }

/* Progress bar: a comet. The shell writes s_bar_in under a seqlock,
 * like g_fx_cfg; the frame tick copies a consistent version and runs the
 * motion in bar_comet.h, timed in ms of the panel's frame. The pass
 * shades it in BAR_STEP px steps, opaque, and paints nothing where the
 * tail has faded out. */
#define BAR_STEP   4                        /* px per shade step */
#define BAR_DARK   10                       /* Q8: fainter is not painted */
#define BAR_GLINT_WHITE 150                 /* Q8 */
#ifdef BUILD_SIMULATOR
#define BAR_FRAME_MS 16                     /* a frame per 16 ms step */
#else
#define BAR_FRAME_MS 26                     /* 16 MHz / (820 x 500): 39 Hz */
#endif

static DRAM_ATTR volatile display_bar_t s_bar_in;
static DRAM_ATTR volatile uint8_t       s_bar_gen;

/* m moves the head, g times the glint; gx is the glint's head, -1 for
 * none. c0 and c1 are the tail and head colours, 5, 6, 5 bit. */
static DRAM_ATTR struct {
    uint8_t      gen;            /* s_bar_gen of the copy in use */
    bool         show, moving, glint, solid, finish;
    int          hot, target;
    uint32_t     done_ms;        /* since a finished bar came to rest */
    uint32_t     lite_ms;        /* since a solid bar came to rest */
    int          fade, lite, floor_lv; /* Q8 */
    color_t      solid_col;
    bar_motion_t m, g;
    int          gx;
    int32_t      inv;            /* (256 << 16) / trail */
    color_t      floor;
    int          c0[3], c1[3];
} s_bar = {};

void display_bar_set(const display_bar_t *b)
{
    s_bar_gen++;                 /* odd: write in flight */
    s_bar_in.show   = b->show;
    s_bar_in.moving = b->moving;
    s_bar_in.width  = b->width > DISPLAY_WIDTH ? DISPLAY_WIDTH : b->width;
    s_bar_in.from   = b->from;
    s_bar_in.to     = b->to;
    s_bar_in.hot    = b->hot;
    s_bar_in.glint  = b->glint;
    s_bar_in.solid  = b->solid;
    s_bar_in.finish = b->finish;
    s_bar_gen++;                 /* even: consistent */
}

static IRAM_ATTR void bar_channels(color_t c, int out[3])
{
    out[0] = (c >> 11) & 0x1F;
    out[1] = (c >> 5) & 0x3F;
    out[2] = c & 0x1F;
}

static IRAM_ATTR void bar_latch(void)
{
    const uint8_t g1 = s_bar_gen;
    if ((g1 & 1) || g1 == s_bar.gen) return;
    const display_bar_t in = {
        .show = s_bar_in.show, .moving = s_bar_in.moving,
        .width = s_bar_in.width, .from = s_bar_in.from, .to = s_bar_in.to,
        .hot = s_bar_in.hot, .glint = s_bar_in.glint,
        .solid = s_bar_in.solid, .finish = s_bar_in.finish,
    };
    if (g1 != s_bar_gen) return;         /* torn: try next frame */
    s_bar.gen = g1;
    const bool faded = s_bar.finish && s_bar.fade == 0;
    if (in.show && (!s_bar.show || (faded && !in.finish))) {
        bar_reset(&s_bar.m);             /* a new bar starts at the left */
        bar_reset(&s_bar.g);
    } else if (s_bar.moving && !in.moving) {
        bar_handoff(&s_bar.m, in.width);
    } else if (!s_bar.moving && in.moving) {
        s_bar.m.clock = 0;
        s_bar.m.lit = false;
    }
    s_bar.show   = in.show;
    s_bar.moving = in.moving;
    s_bar.glint  = in.glint;
    if (in.finish != s_bar.finish) s_bar.done_ms = 0;
    if (in.solid != s_bar.solid) s_bar.lite_ms = 0;
    s_bar.solid  = in.solid;
    s_bar.finish = in.finish;
    s_bar.hot    = in.hot;
    s_bar.target = in.width;
    bar_channels(in.from, s_bar.c0);
    bar_channels(in.to, s_bar.c1);
}

static IRAM_ATTR void bar_tick(void)
{
    bar_latch();
    if (!s_bar.show) return;
    s_bar.gx = -1;
    if (s_bar.moving) {
        bar_sweep(&s_bar.m, DISPLAY_WIDTH, BAR_FRAME_MS);
    } else {
        bar_seek(&s_bar.m, s_bar.target, BAR_FRAME_MS);
        if (s_bar.glint)
            s_bar.gx = bar_glint(&s_bar.g, s_bar.m.x >> 8, s_bar.m.v == 0,
                                 BAR_FRAME_MS);
    }
    const bool rests = !s_bar.moving && s_bar.m.v == 0;
    s_bar.fade = 256;
    if (s_bar.finish && rests) {
        if (s_bar.done_ms < BAR_DONE_HOLD + BAR_DONE_FADE)
            s_bar.done_ms += BAR_FRAME_MS;
        s_bar.fade = bar_fade(s_bar.done_ms);
    }
    s_bar.lite = 0;
    if (s_bar.solid && rests) {
        if (s_bar.lite_ms < BAR_LITE_MS) s_bar.lite_ms += BAR_FRAME_MS;
        s_bar.lite = bar_lite(s_bar.lite_ms);
    }
    s_bar.inv = (256 << 16) / s_bar.m.trail;
    s_bar.floor_lv = (BAR_FLOOR * s_bar.fade) >> 8;
    s_bar.floor = bar_rgb(s_bar.c0, s_bar.c1, 0, s_bar.floor_lv, 0);
    s_bar.solid_col = bar_rgb(s_bar.c0, s_bar.c1, 256, s_bar.fade, 0);
}

/* Tick per-frame counters — called once per frame (scanline 0). */
IRAM_ATTR void render_fx_frame_tick(void)
{
    render_fx_snapshot();
    g_fx_frame++;
    if (g_fx_wipe_left     > 0) g_fx_wipe_left--;
    if (g_fx_collapse_left > 0) g_fx_collapse_left--;
    if (g_fx_static_left   > 0) g_fx_static_left--;
    bar_tick();
    /* Visual bell: latch this frame's on/off flash phase. */
    if (s_bell.frames > 0) {
        s_bell.show = ((BELL_TOTAL - s_bell.frames) / BELL_HALF) % 2 == 0;
        s_bell.frames--;
    } else {
        s_bell.show = false;
    }
}

/* Wipe / collapse clip window: while active, only scanlines in [wv0, wv1)
 * show content; the rest go black, with bright edge lines. */
IRAM_ATTR void render_fx_clip_window(fx_clip_t *c)
{
    c->active = false;
    c->wv0 = 0;
    c->wv1 = DISPLAY_HEIGHT;
    c->ea0 = c->ea1 = c->eb0 = c->eb1 = 0;
    c->ecol = 0;

    if (g_fx_collapse_left > 0 && g_fx_collapse_total > 2) {
        c->active = true;
        c->ecol = 0xFFFFu;                   /* hot white collapsing edges */
        if (g_fx_collapse_left <= 2) {       /* last 2 frames: center flash */
            c->wv0 = c->wv1 = 0;
            c->ea0 = DISPLAY_HEIGHT / 2 - 1;
            c->ea1 = c->ea0 + 2;
        } else {
            /* Window shrinks to ~0 by the time the flash frames start. */
            const int half = (DISPLAY_HEIGHT / 2) * (g_fx_collapse_left - 2)
                                                  / (g_fx_collapse_total - 2);
            c->wv0 = DISPLAY_HEIGHT / 2 - half;
            c->wv1 = DISPLAY_HEIGHT / 2 + half;
            c->ea0 = c->wv0; c->ea1 = c->wv0 + 2;
            c->eb0 = c->wv1 - 2; c->eb1 = c->wv1;
        }
    } else if (g_fx_wipe_left > 0 && g_fx_wipe_total > 0) {
        c->active = true;
        c->ecol = 0x07FFu;                   /* cyan leading edge */
        const int reveal = DISPLAY_HEIGHT * (g_fx_wipe_total - g_fx_wipe_left)
                                          / g_fx_wipe_total;
        c->wv1 = reveal;
        c->ea0 = reveal;
        c->ea1 = reveal + 2 > DISPLAY_HEIGHT ? DISPLAY_HEIGHT : reveal + 2;
    }
}

IRAM_ATTR bool render_fx_band_hidden(const fx_clip_t *c, int band_y0,
                                     int num_scans)
{
    return c->active && (band_y0 >= c->wv1 || band_y0 + num_scans <= c->wv0);
}

/* Fully hidden band: black, plus any edge lines that fall inside it. */
IRAM_ATTR void render_fx_fill_hidden(color_t *dst, int band_y0, int num_scans,
                                     const fx_clip_t *c)
{
    uint32_t *p = (uint32_t *)dst;
    const int words = num_scans * (DISPLAY_WIDTH / 2);
    for (int i = 0; i < words; i++) p[i] = 0;

    const uint32_t e2 = (uint32_t)c->ecol | ((uint32_t)c->ecol << 16);
    for (int n = 0; n < num_scans; n++) {
        const int y = band_y0 + n;
        if ((y >= c->ea0 && y < c->ea1) || (y >= c->eb0 && y < c->eb1)) {
            uint32_t *e = (uint32_t *)(dst + (unsigned)n * DISPLAY_WIDTH);
            for (int i = 0; i < DISPLAY_WIDTH / 2; i++) e[i] = e2;
        }
    }
}

/* Post-pass for bands straddling the visible window: black out hidden
 * scanlines, then draw the bright edge lines. */
IRAM_ATTR void render_fx_clip_apply(color_t *dst, int band_y0, int num_scans,
                                    const fx_clip_t *c)
{
    const uint32_t e2 = (uint32_t)c->ecol | ((uint32_t)c->ecol << 16);
    for (int n = 0; n < num_scans; n++) {
        const int y = band_y0 + n;
        uint32_t *p = (uint32_t *)(dst + (unsigned)n * DISPLAY_WIDTH);
        if ((y >= c->ea0 && y < c->ea1) || (y >= c->eb0 && y < c->eb1)) {
            for (int i = 0; i < DISPLAY_WIDTH / 2; i++) p[i] = e2;
        } else if (y < c->wv0 || y >= c->wv1) {
            for (int i = 0; i < DISPLAY_WIDTH / 2; i++) p[i] = 0;
        }
    }
}

/*
 * CRT line wobble: a ~16-scanline S-wiggle sweeps down the screen. The
 * scan takes the displacement as a per-scanline destination WORD offset.
 * Pixels land wobbled as written, so there is no separate shift pass.
 *
 * The offset must land on an EVEN pixel. RGB565 packs two pixels per
 * 32-bit word, so an odd offset would need a half-word shift. The scan
 * cannot express that. See docs/performance.md, section "Wobble fix", for
 * the design and measured numbers.
 *
 * Fills @p out with one word offset per scanline of the band. Returns
 * true if any offset is non-zero; false lets the scan take its untouched
 * fast path.
 */
IRAM_ATTR bool render_fx_wobble_offsets(int start_scan, int num_scans, int8_t *out)
{
    for (int i = 0; i < num_scans; i++)
        out[i] = 0;

    if (!g_fx_snap.wobble)
        return false;

    /* wob_env = sin(2*pi*(k+1)/17)*127: one full vertical period. dxa adds
     * ±25% amplitude drift (~10 Hz LCG); yc walks the wiggle top down the
     * screen over the 256-frame cycle (>479 = resting). */
    static DRAM_ATTR const int8_t wob_env[16] = {
         46,  86, 114, 126, 122, 101,  67,  23,
        -23, -67, -101, -122, -126, -114, -86, -46,
    };
    const int dx = g_fx_wobble_lut[g_fx_frame];
    const uint32_t hf = (uint32_t)(g_fx_frame >> 2) * 2246822519u;
    const int dxa = (dx * (12 + (int)((hf >> 7) & 7))) >> 4;
    const int yc = (int)(((unsigned)g_fx_frame * 5u) >> 1);
    const int n0 = yc - start_scan;
    bool any = false;
    for (int k = 0; k < 16 && dx != 0; k++) {
        const int n = n0 + k;
        if (n < 0 || n >= num_scans) continue;     /* other band / off */
        /* ±2 px jitter hashed from absolute y + frame — sub-row bands of
         * one frame agree at their seam. Even, like the envelope term. */
        const uint32_t hr = ((uint32_t)(start_scan + n) * 2654435761u)
                          ^ ((uint32_t)(g_fx_frame >> 1) * 2246822519u);
        int d = (dxa * (int)wob_env[k] + 64) >> 7;
        d = (d / 2) * 2;                           /* truncate toward zero */
        d += ((int)((hr >> 9) % 3u) - 1) * 2;
        if (d <= -DISPLAY_WIDTH || d >= DISPLAY_WIDTH) continue;
        out[n] = (int8_t)(d / 2);                  /* pixels -> words */
        any |= out[n] != 0;
    }
    return any;
}

/* Signal-loss static burst — grayscale snow on a few pseudo-random
 * scanlines; transient by design (the one per-pixel-ish pass allowed).
 * The table is 16 packed pixel-pairs indexed by a cheap LCG. */
static DRAM_ATTR const uint32_t s_fx_noise[16] = {
    0x0000FFFFu, 0xFFFF0000u, 0x00000000u, 0xFFFFFFFFu,
    0x84108410u, 0x00008410u, 0x84100000u, 0xC618C618u,
    0x42084208u, 0x0000C618u, 0xFFFF8410u, 0x21042104u,
    0x4208FFFFu, 0x00002104u, 0xC6184208u, 0x8410FFFFu,
};

IRAM_ATTR void render_fx_static(color_t *dst, int start_scan, int num_scans)
{
    if (g_fx_static_left <= 0 || num_scans <= 0)
        return;

    int nl = g_fx_snap.static_lines;
    if (nl > 4) nl = 4;
    /* Seed by BAND, not char row — a per-row seed would repeat the same
     * snow in both halves of a tall row, reading as structure. */
    uint32_t h = ((uint32_t)(start_scan / g_rs.band) * 2654435761u)
               ^ ((uint32_t)g_fx_frame * 2246822519u);
    for (int k = 0; k < nl; k++) {
        h = h * 1664525u + 1013904223u;
        /* Unbiased 0..num_scans-1 from 4 hash bits (scale, not clamp). */
        int n = (int)((((h >> 27) & 15u) * (unsigned)num_scans) >> 4);
        uint32_t *p = (uint32_t *)(dst + (unsigned)n * DISPLAY_WIDTH);
        uint32_t r = h;
        for (int i = 0; i < DISPLAY_WIDTH / 2; i += 4) {
            r = r * 1664525u + 1013904223u;
            p[i]     = s_fx_noise[r         & 15];
            p[i + 1] = s_fx_noise[(r >> 4)  & 15];
            p[i + 2] = s_fx_noise[(r >> 8)  & 15];
            p[i + 3] = s_fx_noise[(r >> 12) & 15];
        }
    }
}

static IRAM_ATTR void bar_fill(color_t *dst, int rows, int a, int b,
                               color_t col)
{
    for (int r = 0; r < rows; r++) {
        color_t *p = dst + r * DISPLAY_WIDTH;
        for (int i = a; i < b; i++) p[i] = col;
    }
}

/* The comet with no percent glows over what is below it. A tail that
 * fades to black would cut a dark notch into a coloured row. */
static IRAM_ATTR void bar_mix(color_t *dst, int rows, int a, int b,
                              color_t col, int alpha)
{
    if (alpha >= 32) {
        bar_fill(dst, rows, a, b, col);
        return;
    }
    for (int r = 0; r < rows; r++) {
        color_t *p = dst + r * DISPLAY_WIDTH;
        for (int i = a; i < b; i++) p[i] = bar_blend(col, p[i], alpha);
    }
}

/* Progress bar: paint scanlines 0 .. DISPLAY_BAR_H-1 of the first band.
 * A step's distance behind the head sets its shade. The tip takes the
 * head colour and white; the shade fades to the tail colour and the
 * floor. */
IRAM_ATTR void render_fx_progress_bar(color_t *dst, int start_scan,
                                      int num_scans)
{
    if (start_scan != 0 || !s_bar.show || !s_bar.m.lit || !s_bar.fade) return;
    const int head = s_bar.m.x >> 8, trail = s_bar.m.trail;
    const int floor = s_bar.moving ? 0 : BAR_FLOOR;
    int x0 = s_bar.moving ? head - trail : 0;
    const int x1 = head < DISPLAY_WIDTH ? head : DISPLAY_WIDTH;
    if (x0 < 0) x0 = 0;
    if (x1 <= x0) return;
    const int rows = num_scans < DISPLAY_BAR_H ? num_scans : DISPLAY_BAR_H;
    if (s_bar.lite == 256) {                 /* lit: one solid line */
        if (s_bar.fade >= BAR_DARK) bar_fill(dst, rows, x0, x1, s_bar.solid_col);
        return;
    }
    const int lite = s_bar.lite;
    for (int x = x0; x < x1; x += BAR_STEP) {
        const int b = x + BAR_STEP < x1 ? x + BAR_STEP : x1;
        const int dist = head - b;
        const int gd = s_bar.gx - b;
        if (!lite && floor && dist >= trail && (gd < 0 || gd >= BAR_GLINT_TRAIL)) {
            if (s_bar.floor_lv >= BAR_DARK)
                bar_fill(dst, rows, x, b, s_bar.floor);   /* most of a fill */
            continue;
        }
        int level = bar_level(dist, trail, s_bar.inv, floor);
        level = ((level + (((256 - level) * lite) >> 8)) * s_bar.fade) >> 8;
        int white = (bar_hot(dist, s_bar.hot) * (256 - lite) >> 8) * s_bar.fade >> 8;
        if (s_bar.gx >= 0) {
            const int gl = bar_level(gd, BAR_GLINT_TRAIL, BAR_GLINT_INV, 0);
            if (gl > level) level = gl;
            white += (gl * BAR_GLINT_WHITE) >> 8;
        }
        if (level < BAR_DARK) continue;
        int hue = dist >= trail ? 0 : 256 - ((dist * s_bar.inv) >> 16);
        hue += ((256 - hue) * lite) >> 8;
        if (s_bar.moving)
            bar_mix(dst, rows, x, b, bar_rgb(s_bar.c0, s_bar.c1, hue, 256, white),
                    (level + 4) >> 3);
        else
            bar_fill(dst, rows, x, b,
                     bar_rgb(s_bar.c0, s_bar.c1, hue, level, white));
    }
}

/* Bell tag — a 16x16 white bell on a red 32px tag, top-right corner; each
 * band of row 0 draws its slice (glyph_row0 offsets into the bitmap). */
IRAM_ATTR void render_fx_bell_tag(color_t *dst, int char_row, int glyph_row0,
                                  int num_scans)
{
    if (char_row != 0 || !s_bell.show || glyph_row0 >= 16)
        return;

    static DRAM_ATTR const uint16_t bell[16] = {
        0x0180, 0x0180, 0x03C0, 0x07E0, 0x07E0, 0x0FF0, 0x0FF0, 0x1FF8,
        0x1FF8, 0x3FFC, 0x3FFC, 0x7FFE, 0x7FFE, 0x0000, 0x0180, 0x0180,
    };
    const color_t red   = 0xF800u;
    const color_t white = 0xFFFFu;
    const int tag_w  = 32;                          /* 32 px wide            */
    const int x0     = DISPLAY_WIDTH - tag_w;       /* hard top-right corner */
    const int bell_x = x0 + (tag_w - 16) / 2;       /* centre the 16px bell  */

    int nrows = num_scans;
    if (nrows > 16 - glyph_row0) nrows = 16 - glyph_row0;   /* 16 px tall */
    for (int n = 0; n < nrows; n++) {
        color_t *p = dst + n * DISPLAY_WIDTH + x0;
        for (int i = 0; i < tag_w; i++) p[i] = red;         /* red background */
        uint16_t bits = bell[glyph_row0 + n];
        color_t *b = dst + n * DISPLAY_WIDTH + bell_x;
        for (int col = 0; col < 16; col++)
            if ((bits >> (15 - col)) & 1u) b[col] = white;  /* white bell     */
    }
}
