/*
 * app_saver.c - the idle screensaver: one screen, a table of savers.
 * Pure eye-candy on a real screen. The plugin tick pushes SCR_SAVER
 * when session_guard reports the deck idle on HOME or the gate pad.
 * Any input pops it. The lock policy lives in session_guard.c
 * (extensibility item 7). The savers are the saver_*.c files.
 */

#include "app_internal.h"
#include "app_saver.h"
#include "app_screens.h"
#include "app_settings.h"
#include "app_widgets.h"
#include "cyberdeck_plugin.h"
#include "session_guard.h"
#include "keystore.h"
#include "esp_heap_caps.h"

#include <string.h>

/* Input inside this window after the saver went up still acts on the
 * screen underneath. A keypress aimed at a HOME visible milliseconds
 * ago must not vanish into a wake. */
#define SAVER_WAKE_GRACE_MS  1000

/* With more than one saver on, each shows for this long. */
#define SAVER_MIX_TURN_MS    120000

static const saver_def_t *const SAVERS[] = {
    &saver_rain, &saver_fire, &saver_life, &saver_sparks, &saver_snow,
};
#define N_SAVERS  ((int)NELEM(SAVERS))

static struct {
    app_saver_cfg_t cfg;     /* [saver] as the plugin loader read it  */
    uint32_t  on;            /* bit i: SAVERS[i] takes its turn       */
    uint8_t   cur;           /* the saver on screen                   */
    uint8_t   mix_next;
    bool      mix_seeded;
    void     *st;            /* state of the saver on screen, in PSRAM */
    uint64_t  since;         /* when the saver went up                */
    uint64_t  began;         /* when the saver on screen started      */
    uint64_t  turn;          /* when the next saver takes over        */
} s_sv = { .cfg = { .idle_min = APP_SAVER_DEFAULT_MIN, .enabled = true },
           .on = 1 };

/* Bold 6x7 block font (2-px strokes) for the saver clock, bit 5 =
 * leftmost column. Digits 0-9 plus ':' at index 10. */
static const uint8_t k_clk_font[11][7] = {
    { 0x1E, 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E },   /* 0 */
    { 0x0C, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F },   /* 1 */
    { 0x1E, 0x33, 0x03, 0x06, 0x0C, 0x18, 0x3F },   /* 2 */
    { 0x3F, 0x06, 0x0C, 0x06, 0x03, 0x33, 0x1E },   /* 3 */
    { 0x06, 0x0E, 0x1A, 0x36, 0x3F, 0x06, 0x06 },   /* 4 */
    { 0x3F, 0x30, 0x3E, 0x03, 0x03, 0x33, 0x1E },   /* 5 */
    { 0x1E, 0x30, 0x3E, 0x33, 0x33, 0x33, 0x1E },   /* 6 */
    { 0x3F, 0x03, 0x06, 0x0C, 0x18, 0x18, 0x18 },   /* 7 */
    { 0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E },   /* 8 */
    { 0x1E, 0x33, 0x33, 0x1F, 0x03, 0x03, 0x1E },   /* 9 */
    { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 },   /* : */
};

bool saver_clk_read(saver_clk_t *c)
{
    char s[8];
    if (!clock_str(s, sizeof s)) return false;
    for (int i = 0; i < 5; i++)
        c->glyph[i] = s[i] == ':' ? 10 : (uint8_t)(s[i] - '0');
    c->colon_on = ((app.anim_frame / 5) & 1) == 0;
    return true;
}

bool saver_clk_px(const saver_clk_t *c, int px, int py)
{
    if (px < 0 || px >= SAVER_CLK_W || py < 0 || py >= SAVER_CLK_H)
        return false;
    const int col = px % 7;
    if (col == 6) return false;                       /* gap between glyphs */
    const uint8_t gl = c->glyph[px / 7];
    if (gl == 10 && !c->colon_on) return false;
    return (k_clk_font[gl][py] >> (5 - col)) & 1;
}

/* n + 1: spot 0 must hash like any other, not pin the corner. */
void saver_spot(uint32_t n, int w, int h, int *x, int *y)
{
    const uint32_t hash = (n + 1) * 2654435761u;
    const int sx = ui_cols() - w - 3, sy = ui_rows() - h - 3;
    *x = 2 + (sx > 0 ? (int)(hash % (uint32_t)sx) : 0);
    *y = 2 + (sy > 0 ? (int)((hash >> 10) % (uint32_t)sy) : 0);
}

int saver_count(void) { return N_SAVERS; }

const char *saver_name(int i)
{
    return i >= 0 && i < N_SAVERS ? SAVERS[i]->name : "";
}

const char *saver_blurb(int i)
{
    return i >= 0 && i < N_SAVERS ? SAVERS[i]->blurb : "";
}

bool saver_on(int i)
{
    return i >= 0 && i < N_SAVERS && ((s_sv.on >> i) & 1u);
}

int saver_on_count(void)
{
    int n = 0;
    for (int i = 0; i < N_SAVERS; i++) n += saver_on(i);
    return n;
}

bool saver_toggle(int i)
{
    if (i < 0 || i >= N_SAVERS) return false;
    const uint32_t next = s_sv.on ^ (1u << i);
    if (!next) return false;
    s_sv.on = next;
    return true;
}

bool saver_enabled(void)          { return s_sv.cfg.enabled; }
void saver_set_enabled(bool on)   { s_sv.cfg.enabled = on; }

void saver_on_list(char *buf, size_t sz)
{
    size_t len = 0;
    if (sz) buf[0] = '\0';
    for (int i = 0; i < N_SAVERS; i++) {
        if (!saver_on(i)) continue;
        const size_t n = strlen(SAVERS[i]->name);
        if (len + n + 2 > sz) break;
        if (len) buf[len++] = ',';
        memcpy(buf + len, SAVERS[i]->name, n + 1);
        len += n;
    }
}

/* Read the "on" list: saver names with commas between. A file with no
 * list, or with no name a saver has, gives the rain. */
static esp_err_t saver_init(void)
{
    s_sv.on = 0;
    for (const char *p = s_sv.cfg.on; *p;) {
        while (*p == ' ') p++;
        const char *e = strchr(p, ',');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        const char *next = p + n + (e ? 1 : 0);
        while (n && p[n - 1] == ' ') n--;
        for (int i = 0; i < N_SAVERS; i++)
            if (strlen(SAVERS[i]->name) == n && !memcmp(p, SAVERS[i]->name, n))
                s_sv.on |= 1u << i;
        p = next;
    }
    if (!s_sv.on) s_sv.on = 1;
    return ESP_OK;
}

/* One block serves every saver. The savers run one at a time, and the
 * block stays for the next idle run. */
static void saver_begin(int ix, uint64_t now)
{
    size_t max = 0;
    for (int i = 0; i < N_SAVERS; i++)
        if (SAVERS[i]->state_size > max) max = SAVERS[i]->state_size;
    if (!s_sv.st)
        s_sv.st = heap_caps_malloc(max, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_sv.cur   = (uint8_t)ix;
    s_sv.began = now;
    s_sv.turn  = now + SAVER_MIX_TURN_MS;
    if (!s_sv.st) return;
    memset(s_sv.st, 0, max);
    SAVERS[ix]->start(s_sv.st, ((uint32_t)now | 1u) * 2654435761u);
}

/* The next saver that is on after @p from, or @p from when it is the
 * only one. */
static int next_on(int from)
{
    for (int k = 1; k <= N_SAVERS; k++) {
        const int i = (from + k) % N_SAVERS;
        if (saver_on(i)) return i;
    }
    return from;
}

/* The saver of the next turn. The first one depends on when the deck
 * went idle. */
static int mix_take(uint64_t now)
{
    if (!s_sv.mix_seeded) {
        s_sv.mix_seeded = true;
        int skip = (int)((now / 1000) % (uint64_t)saver_on_count());
        s_sv.mix_next = (uint8_t)next_on(N_SAVERS - 1);
        while (skip-- > 0) s_sv.mix_next = (uint8_t)next_on(s_sv.mix_next);
    }
    int ix = s_sv.mix_next;
    if (!saver_on(ix)) ix = next_on(ix);
    s_sv.mix_next = (uint8_t)next_on(ix);
    return ix;
}

/* @p arg: 0 takes the next saver that is on; n > 0 asks for saver
 * n - 1, on or not, and holds it. */
static void saver_enter(intptr_t arg, uint64_t now)
{
    s_sv.since = now;
    const bool forced = arg > 0 && arg <= N_SAVERS;
    saver_begin(forced ? (int)arg - 1 : mix_take(now), now);
    if (forced) s_sv.turn = UINT64_MAX;
}

static void saver_render(uint64_t now)
{
    ui_fill(0, 0, ui_cols(), ui_rows(), 0);
    if (s_sv.st)
        SAVERS[s_sv.cur]->render(
            s_sv.st, (uint32_t)((now - s_sv.began) / ANIM_PERIOD_MS));
    ui_pen(OVERLAY_COL_DEFAULT);
}

static void saver_tick(uint64_t now)
{
    /* One saver on gets no turn: a restart would show. */
    if (now >= s_sv.turn && saver_on_count() > 1)
        saver_begin(mix_take(now), now);
    if (now >= app.next_anim) {
        app.next_anim = now + ANIM_PERIOD_MS;
        nav_invalidate();
    }
}

/* Wake. Inside the grace the input also acts on the revealed screen.
 * With a locked store a real wake lands on the non-skippable device
 * pad, never on what the saver covered. The store went cold when the
 * deck idled (session_guard). */
static void saver_input(const cyberdeck_input_t *ev, ui_key_t k, char ch,
                        uint64_t now)
{
    /* The gesture wakes the deck, not the finger-down that opens it. A
     * wake on PRESS would hand its TAP to the screen under the saver. */
    if (ev->type == CYBERDECK_INPUT_PRESS ||
        ev->type == CYBERDECK_INPUT_RELEASE) return;
    bool swallow = now - s_sv.since >= SAVER_WAKE_GRACE_MS;
    if (swallow && keystore_state() == KEYSTORE_LOCKED) {
        unlock_open_gate(now);
        return;
    }
    nav_pop(now);
    if (!swallow)
        nav_dispatch_input(ev, k, ch, now);
}

const nav_screen_t saver_screen = {
    .name = "saver", .enter = saver_enter, .tick = saver_tick,
    .input = saver_input, .render = saver_render,
    .chrome = NAV_CHROME_NONE,
};

/* Engage: the saver covers an idle HOME, and the idle DEVICE gate pad.
 * That pad is non-skippable and must not sit lit forever. A wake routes
 * straight back onto it. */
static void saver_plugin_tick(uint64_t now)
{
    if (!s_sv.cfg.enabled) return;
    int cur = nav_current();
    bool eligible = cur == SCR_HOME ||
                    (cur == SCR_UNLOCK && unlock_is_gate());
    if (eligible && session_guard_idle(now))
        nav_push(SCR_SAVER, 0, now);
}

const cyberdeck_plugin_t saver_plugin = {
    .name = "saver",
    .init = saver_init,
    .tick = saver_plugin_tick,
    .settings = app_saver_fields, .settings_obj = &s_sv.cfg,
};

#ifdef BUILD_SIMULATOR
/* Simulator test hook: put the saver called @p name up at once, over
 * HOME or the gate pad. False for a name no saver has. */
bool cyberdeck_app_debug_saver(const char *name, uint64_t now)
{
    for (int i = 0; i < N_SAVERS; i++) {
        if (strcmp(name, SAVERS[i]->name) != 0) continue;
        if (nav_current() == SCR_SAVER) saver_enter(i + 1, now);
        else nav_push(SCR_SAVER, i + 1, now);
        nav_invalidate();
        return true;
    }
    return false;
}

const char *cyberdeck_app_debug_saver_name(void)
{
    return nav_current() == SCR_SAVER ? SAVERS[s_sv.cur]->name : "";
}
#endif
