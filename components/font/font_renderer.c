/*
 * Font rendering implementation — compressed glyph table format ("v2").
 *
 * Glyph tables are not flat per-codepoint row arrays. A directory maps a
 * codepoint to a slot; a small index maps the slot to a variable-length
 * PackBits record in a pool. Braille is drawn by rule and most bold glyphs
 * are smeared from the regular ones. terminus_font.h has the exact format.
 * Rendering always goes through font_decode_glyph(), which expands a
 * record into a plain row buffer. No cached pointer points to a ready-made
 * glyph.
 */

#include "font.h"
#include "terminus_font.h"
#include "esp_attr.h"
#include "esp_log.h"
#include <string.h>

/* The simulator provides an idfsim/esp_heap_caps.h stub. This include stays
 * unconditional, and both targets build the glyph cache. */
#include "esp_heap_caps.h"

#if defined(_MSC_VER)
#include <intrin.h>              /* _ReadWriteBarrier for the sprite flip */
#endif

static const char *TAG = "font_renderer";

/* Every size this build can select, in font_size_t order. A compiled-out
 * size leaves NULL tables — font_init() skips those when honouring (or
 * falling back from) the stored setting. Flash-resident; consulted only
 * during init, never from the ISR. */
typedef struct {
    uint8_t           width;
    uint8_t           height;
    const char       *name;
    const FontTables *tables;   /* NULL when the build skips this size */
} font_variant_t;

static const font_variant_t s_variants[FONT_SIZE_COUNT] = {
    [FONT_SIZE_8X16] = {
        .width = 8, .height = 16, .name = "8x16",
#if FONT_RT_8X16
        .tables = &terminus8x16,
#endif
    },
    [FONT_SIZE_10X20] = {
        .width = 10, .height = 20, .name = "10x20",
#if FONT_RT_10X20
        .tables = &terminus10x20,
#endif
    },
    [FONT_SIZE_12X24] = {
        .width = 12, .height = 24, .name = "12x24",
#if FONT_RT_12X24
        .tables = &terminus12x24,
#endif
    },
};

/* DRAM-resident active state — must be readable from the ISR with the flash
 * cache disabled, so every field the decode path touches lives here. s_tab
 * is a copy of the size's FontTables whose pointers lead into one DRAM
 * block (or, if DRAM ran out at boot, back into flash). */
static DRAM_ATTR FontTables       s_tab;
static DRAM_ATTR const uint8_t   *s_qrec           = NULL;  /* '?' record */

static DRAM_ATTR int              s_width          = 8;
static DRAM_ATTR int              s_height         = 16;
static DRAM_ATTR int              s_rb             = 1;
static DRAM_ATTR size_t           s_glyph_bytes    = 16;

static font_size_t                s_active         = FONT_SIZE_8X16;

/* ---- Dynamic sprite glyphs (contract in font.h) ----
 *
 * Double-buffered per slot: font_sprite_set() fills the inactive buffer,
 * flips `active`, and invalidates the slot's decoded-glyph-cache keys. A
 * cache refill in the ISR always copies a COMPLETE bitmap. The sprite check
 * itself lives only on the cache-miss path (decode_uncached), never in the
 * per-cell hot path. Zero-initialized => every slot starts blank.
 * 4-aligned so the refill's word copy applies (strides 16/40/48 are 4n). */
static DRAM_ATTR _Alignas(4) uint8_t
    s_sprite_rows[FONT_SPRITE_COUNT][2][FONT_MAX_GLYPH_BYTES];
static DRAM_ATTR volatile uint8_t s_sprite_active[FONT_SPRITE_COUNT];
/* Bumped at the START of every set(). A cache fill spanning the whole
 * update sees the change and declines to publish its line (gc_fill). */
static DRAM_ATTR volatile uint8_t s_sprite_gen[FONT_SPRITE_COUNT];

static void gcache_init(void);   /* decoded-glyph cache; see below */

static int            lookup_slot(uint16_t cp);
static const uint8_t *slot_record(unsigned slot);

static uint8_t *s_tab_owned;     /* the DRAM block behind s_tab, if any */

static void *take(uint8_t **p, const void *src, size_t n)
{
    if (!n)
        return NULL;
    void *d = *p;
    memcpy(d, src, n);
    *p += n;
    return d;
}

/* Copy the size's arrays into one internal-DRAM block, so the bounce ISR
 * can read them while an NVS write disables the flash cache. All or
 * nothing: if DRAM runs out, s_tab keeps the flash arrays, which render
 * fine except during flash writes. Runs in the simulator too, so the host
 * tests cover it. Returns the bytes copied. */
static size_t load_tables(const FontTables *src)
{
    const size_t b_bits = (size_t)src->bold_words * sizeof(uint32_t);
    const size_t b_dir  = ((size_t)src->num_ranges + 1u) * sizeof(FontDirEntry);
    const size_t b_bold = (size_t)src->num_bold_ranges * sizeof(FontBoldRange);
    const size_t b_anc  = (((size_t)src->num_slots + 7u) >> 3) * sizeof(uint16_t);
    const size_t b_pal  = (size_t)src->palette_len * sizeof(uint16_t);
    const size_t total  = 2u * b_bits + b_dir + b_bold + b_anc + b_pal
                        + src->bold_words + src->num_slots + src->pool_bytes;

    s_tab = *src;
    heap_caps_free(s_tab_owned);
    s_tab_owned = heap_caps_malloc(total, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_tab_owned) {
        ESP_LOGE(TAG, "No DRAM for font tables (%zu B) - reading flash", total);
        return 0;
    }

    /* Widest elements first, so every array stays naturally aligned. */
    uint8_t *p = s_tab_owned;
    s_tab.bold_exc    = take(&p, src->bold_exc, b_bits);
    s_tab.bold_opp    = take(&p, src->bold_opp, b_bits);
    s_tab.dir         = take(&p, src->dir, b_dir);
    s_tab.bold_ranges = take(&p, src->bold_ranges, b_bold);
    s_tab.anchor      = take(&p, src->anchor, b_anc);
    s_tab.palette     = take(&p, src->palette, b_pal);
    s_tab.bold_rank   = take(&p, src->bold_rank, src->bold_words);
    s_tab.delta       = take(&p, src->delta, src->num_slots);
    s_tab.pool        = take(&p, src->pool, src->pool_bytes);
    return total;
}

bool font_size_available(font_size_t size)
{
    return size >= 0 && size < FONT_SIZE_COUNT && s_variants[size].tables != NULL;
}

const char *font_size_name(font_size_t size)
{
    if (size < 0 || size >= FONT_SIZE_COUNT) return "?";
    return s_variants[size].name;
}

font_size_t font_active_size(void) { return s_active; }
int         font_width(void)       { return s_width;  }
int         font_height(void)      { return s_height; }
size_t      font_glyph_bytes(void) { return s_glyph_bytes; }

/**
 * Initialize the font system: select a size and copy its glyph data from
 * flash into DRAM.
 */
void font_init(font_size_t size)
{
    /* A stored setting can outlive the Kconfig that provided its size. An
     * unavailable request falls back to the first linked size, rather than
     * leaving the renderer without a table. */
    if (!font_size_available(size)) {
        font_size_t fallback = FONT_SIZE_COUNT;
        for (int i = 0; i < FONT_SIZE_COUNT; i++) {
            if (font_size_available((font_size_t)i)) { fallback = (font_size_t)i; break; }
        }
        if (fallback == FONT_SIZE_COUNT) {
            ESP_LOGE(TAG, "no font size linked into this build");
            return;
        }
        if (size >= 0 && size < FONT_SIZE_COUNT)
            ESP_LOGW(TAG, "font %s not in this build — using %s",
                     s_variants[size].name, s_variants[fallback].name);
        size = fallback;
    }

    const font_variant_t *v = &s_variants[size];
    s_active      = size;
    s_width       = v->width;
    s_height      = v->height;
    s_rb          = (int)FONT_ROW_BYTES(v->width);
    s_glyph_bytes = FONT_GLYPH_BYTES(v->width, v->height);

    const size_t copied = load_tables(v->tables);
    const int q = lookup_slot(0x003F);
    s_qrec = q >= 0 ? slot_record((unsigned)q) : NULL;

    ESP_LOGI(TAG, "Font %s ready: %zu B tables in DRAM, %u ranges, %u slots, %u B pool",
             v->name, copied, (unsigned)s_tab.num_ranges, (unsigned)s_tab.num_slots,
             (unsigned)s_tab.pool_bytes);
    gcache_init();
}

/* ---- Decode path: IRAM_ATTR, no libc calls. The bounce ISR may disable
 * the flash cache while it runs. Everything below is reachable from
 * font_decode_glyph(). ---- */

/* Binary search over the directory; returns the slot of @p cp, or -1. */
static IRAM_ATTR int lookup_slot(uint16_t cp)
{
    const FontDirEntry *d = s_tab.dir;
    int lo = 0, hi = (int)s_tab.num_ranges - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) >> 1;
        if (cp < d[mid].first) {
            hi = mid - 1;
        } else {
            const unsigned k = (unsigned)cp - d[mid].first;
            if (k >= (unsigned)(d[mid + 1].base - d[mid].base))
                lo = mid + 1;
            else
                return (int)(d[mid].base + k);
        }
    }
    return -1;
}

/* The record of @p slot, alias followed; NULL for an empty slot. */
static IRAM_ATTR const uint8_t *slot_record(unsigned slot)
{
    const unsigned d = s_tab.delta[slot];
    if (d == FONT_SLOT_EMPTY)
        return NULL;
    const uint8_t *p = s_tab.pool + s_tab.anchor[slot >> 3] + d;
    if (*p == FONT_REC_ALIAS)
        p = s_tab.pool + (p[1] | (p[2] << 8));
    return p;
}

/* Runs before EVERY glyph decode, so its width matters. Measured on internal
 * SRAM: a byte store costs the same as a word store (~5 cyc either way).
 * The cost is per instruction, not per byte, so byte-at-a-time fills pay
 * 4x. Callers hand us the 4-aligned row cache with a 4-multiple glyph
 * stride (16 / 40 / 48 B). The word path is the one that runs. The byte
 * loop stays for the host tests, which pass arbitrary buffers. */
static IRAM_ATTR void zero_fill(void *out, size_t n)
{
    uint8_t *o = (uint8_t *)out;
    if ((((uintptr_t)o | n) & 3u) == 0) {
        uint32_t *w = (uint32_t *)out;
        const size_t nw = n >> 2;
        for (size_t i = 0; i < nw; i++)
            w[i] = 0;
        return;
    }
    for (size_t i = 0; i < n; i++)
        o[i] = 0;
}

/* rb==2 symbol reader. It returns a u8 palette index. Or it reads the 0xFF
 * escape, followed by 2 raw row bytes (little-endian) inline in the pool
 * stream. Advances *pp. */
static IRAM_ATTR uint16_t read_symbol16(const uint8_t **pp)
{
    const uint8_t *p = *pp;
    uint8_t idx = *p++;
    uint16_t val;
    if (idx == 0xFF) {
        uint16_t lo = *p++;
        uint16_t hi = *p++;
        val = (uint16_t)(lo | (hi << 8));
    } else {
        val = s_tab.palette[idx];
    }
    *pp = p;
    return val;
}

/* Decode the plain record at @p p into @p out (already zero-filled by the
 * caller). Header layout depends on the active cell height: h==16 packs
 * start/len into one byte, h>16 uses two. PackBits body decodes exactly
 * `len` rows starting at row `start`. */
static IRAM_ATTR void decode_record(const uint8_t *p, void *out)
{
    int start, len;

    if (s_height == 16) {
        uint8_t hdr = *p++;
        start = (hdr >> 4) & 0x0F;
        len   = (hdr & 0x0F) + 1;
    } else {
        start = *p++;
        len   = *p++;
        if (len == 0)
            return; /* blank glyph, no body — out is already all zero */
    }

    int row = start;
    int remaining = len;

    if (s_rb == 1) {
        uint8_t *rows = (uint8_t *)out;
        while (remaining > 0) {
            uint8_t c = *p++;
            if (c < 0x80) {
                int count = c + 1;
                for (int i = 0; i < count; i++)
                    rows[row++] = *p++;
                remaining -= count;
            } else {
                int count = (c & 0x7F) + 2;
                uint8_t sym = *p++;
                for (int i = 0; i < count; i++)
                    rows[row++] = sym;
                remaining -= count;
            }
        }
    } else {
        uint16_t *rows = (uint16_t *)out;
        while (remaining > 0) {
            uint8_t c = *p++;
            if (c < 0x80) {
                int count = c + 1;
                for (int i = 0; i < count; i++)
                    rows[row++] = read_symbol16(&p);
                remaining -= count;
            } else {
                int count = (c & 0x7F) + 2;
                uint16_t sym = read_symbol16(&p);
                for (int i = 0; i < count; i++)
                    rows[row++] = sym;
                remaining -= count;
            }
        }
    }
}

/* Braille U+2800 + @p bits from the size's dot rule (terminus_font.h).
 * Dots 1-3 and 7 form the left column, dots 4-6 and 8 the right. */
static IRAM_ATTR void decode_braille(unsigned bits, void *out)
{
    const FontBraille *b = &s_tab.braille;
    unsigned l = (bits & 7u) | ((bits >> 3) & 8u);
    unsigned r = ((bits >> 3) & 7u) | ((bits >> 4) & 8u);
    int row = b->row0;
    for (int i = 0; i < 4; i++, row += b->pitch, l >>= 1, r >>= 1) {
        const unsigned m = ((l & 1u) ? b->mask_l : 0u) | ((r & 1u) ? b->mask_r : 0u);
        if (!m)
            continue;
        for (int k = 0; k < b->dot_h; k++) {
            if (s_rb == 1)
                ((uint8_t *)out)[row + k] |= (uint8_t)m;
            else
                ((uint16_t *)out)[row + k] |= (uint16_t)m;
        }
    }
}

/* Regular-face decode. An empty slot or a codepoint outside every range
 * decodes '?'; if '?' itself is missing, `out` stays zeroed. */
static IRAM_ATTR void decode_regular(uint16_t cp, void *out)
{
    zero_fill(out, s_glyph_bytes);

    if (s_tab.braille.dot_h && (unsigned)cp - 0x2800u < 256u) {
        decode_braille((unsigned)cp - 0x2800u, out);
        return;
    }
    const int slot = lookup_slot(cp);
    const uint8_t *rec = slot >= 0 ? slot_record((unsigned)slot) : NULL;
    if (!rec)
        rec = s_qrec;
    if (rec)
        decode_record(rec, out);
}

#if FONT_BOLD_ENABLED
/* Smear one pixel, in place, per row: left when @p left, else right. The
 * smear is a per-row shift-or with no carry between rows. This makes it
 * exactly a SWAR operation. It processes 4 rows (rb==1) or 2 rows (rb==2)
 * per 32-bit word. It masks off the bit that would cross a lane boundary.
 *   left : per lane (v << 1), so clear each lane's bit 0 after shifting.
 *   right: per lane (v >> 1), so clear each lane's top bit after shifting.
 * Both the row cache and the glyph stride are 4-aligned, so the word path
 * always applies. */
static IRAM_ATTR void smear_glyph(void *out, unsigned left)
{
    uint32_t *w = (uint32_t *)out;
    const int nrows = s_height;
    const int rows_per_word = (s_rb == 1) ? 4 : 2;

    if ((((uintptr_t)out & 3u) == 0) && (nrows % rows_per_word) == 0) {
        const int nw = nrows / rows_per_word;
        if (s_rb == 1) {
            if (left)
                for (int i = 0; i < nw; i++) w[i] |= (w[i] << 1) & 0xFEFEFEFEu;
            else
                for (int i = 0; i < nw; i++) w[i] |= (w[i] >> 1) & 0x7F7F7F7Fu;
        } else {
            if (left)
                for (int i = 0; i < nw; i++) w[i] |= (w[i] << 1) & 0xFFFEFFFEu;
            else
                for (int i = 0; i < nw; i++) w[i] |= (w[i] >> 1) & 0x7FFF7FFFu;
        }
        return;
    }

    /* Fallback for a hypothetical odd geometry (no shipped size needs it). */
    if (s_rb == 1) {
        uint8_t *rows = (uint8_t *)out;
        for (int r = 0; r < nrows; r++) {
            uint8_t v = rows[r];
            rows[r] = left ? (uint8_t)(v | ((v << 1) & 0xFF)) : (uint8_t)(v | (v >> 1));
        }
    } else {
        uint16_t *rows = (uint16_t *)out;
        for (int r = 0; r < nrows; r++) {
            uint16_t v = rows[r];
            rows[r] = left ? (uint16_t)(v | ((v << 1) & 0xFFFF)) : (uint16_t)(v | (v >> 1));
        }
    }
}

/* Plain C on purpose: __builtin_popcount calls a libgcc routine in flash. */
static IRAM_ATTR unsigned popcount32(uint32_t v)
{
    v = v - ((v >> 1) & 0x55555555u);
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
}

/* Bold for @p cp: returns false when cp is outside the bold ranges. */
static IRAM_ATTR bool decode_bold(uint16_t cp, void *out)
{
    unsigned n = 0;
    for (unsigned i = 0; i < s_tab.num_bold_ranges; i++) {
        const FontBoldRange *br = &s_tab.bold_ranges[i];
        const unsigned k = (unsigned)cp - br->first;
        if (k >= br->count) {
            n += br->count;
            continue;
        }
        n += k;
        const unsigned w   = n >> 5;
        const uint32_t bit = 1u << (n & 31u);
        if (s_tab.bold_exc[w] & bit) {
            zero_fill(out, s_glyph_bytes);
            const uint8_t *rec = slot_record(s_tab.bold_base + s_tab.bold_rank[w]
                                             + popcount32(s_tab.bold_exc[w] & (bit - 1u)));
            if (rec)
                decode_record(rec, out);
        } else {
            decode_regular(cp, out);
            smear_glyph(out, s_tab.smear_left ^ ((s_tab.bold_opp[w] & bit) ? 1u : 0u));
        }
        return true;
    }
    return false;
}
#endif

/**
 * Decode a glyph's bitmap into @p out — IRAM_ATTR, safe to call from the
 * ISR. See font.h for the contract.
 */
static IRAM_ATTR void decode_uncached(uint16_t cp, bool bold, void *out)
{
    /* Sprite slots decode from RAM — same bitmap for bold (pixel art is not
     * smeared). Only cache misses reach this test, so normal glyph decodes
     * pay nothing for it. The active buffer is complete by construction
     * (font_sprite_set flips after filling). */
    const unsigned slot = (unsigned)cp - FONT_SPRITE_BASE;
    if (slot < FONT_SPRITE_COUNT) {
        const uint8_t *src = s_sprite_rows[slot][s_sprite_active[slot] & 1u];
        uint8_t *o = (uint8_t *)out;
        if ((((uintptr_t)o | s_glyph_bytes) & 3u) == 0) {
            const uint32_t *sw = (const uint32_t *)src;
            uint32_t *ow = (uint32_t *)out;
            const size_t nw = s_glyph_bytes >> 2;
            for (size_t i = 0; i < nw; i++)
                ow[i] = sw[i];
        } else {
            for (size_t i = 0; i < s_glyph_bytes; i++)
                o[i] = src[i];
        }
        return;
    }

#if FONT_BOLD_ENABLED
    /* Outside the bold ranges, bold text shows the regular glyph. */
    if (bold && decode_bold(cp, out))
        return;
#else
    (void)bold;
#endif
    decode_regular(cp, out);
}

/*
 * Decoded-glyph cache — 256 entries, 2-way set associative, bounded.
 *
 * build_row_cache() decodes every visible cell on every frame (3000/frame
 * at 100x30). The working set is far smaller than the font, so the cache
 * keeps decoded rows and evicts stale ones. Sizing and associativity
 * rationale (birthday bound, why not LRU/4-way): "Glyph tables & the row
 * cache" in docs/ARCHITECTURE.md;
 * measured effect in docs/performance.md. Filled lazily; the first frame
 * warms it. Internal DRAM: the bounce ISR reads this with the flash cache
 * disabled.
 */
#define GC_SETS_LOG 7u
#define GC_SETS     (1u << GC_SETS_LOG)          /* 128 */
#define GC_WAYS     2u
#define GC_ENT      (GC_SETS * GC_WAYS)          /* 256 */
#define GC_EMPTY    0xFFFFFFFFu                  /* keys are <= 0x1FFFF */

static DRAM_ATTR uint32_t *s_gc_tag;             /* [GC_ENT]                  */
static DRAM_ATTR uint8_t  *s_gc_bits;            /* [GC_SETS/8] victim bits   */
static DRAM_ATTR uint8_t  *s_gc_data;            /* [GC_ENT][s_glyph_bytes]   */
static uint8_t            *s_gc_owned;           /* single free()able block   */

/* Round-robin victim, advanced only on fill so hits stay read-only. */
static IRAM_ATTR unsigned gc_victim(unsigned set)
{
    const unsigned byte = set >> 3, bit = 1u << (set & 7u);
    const unsigned w = (s_gc_bits[byte] & bit) ? 1u : 0u;
    s_gc_bits[byte] ^= (uint8_t)bit;
    return w;
}

static IRAM_ATTR unsigned gc_fill(unsigned set, uint32_t key,
                                  uint16_t cp, bool bold)
{
    uint32_t *const tg = s_gc_tag + set * GC_WAYS;
    unsigned way;
    if      (tg[0] == GC_EMPTY) way = 0;         /* warm-up: take a free way */
    else if (tg[1] == GC_EMPTY) way = 1;
    else                        way = gc_victim(set);

    const unsigned slot = (unsigned)cp - FONT_SPRITE_BASE;
    const uint8_t  gen  = (slot < FONT_SPRITE_COUNT) ? s_sprite_gen[slot] : 0;

    decode_uncached(cp, bold,
                    s_gc_data + (size_t)(set * GC_WAYS + way) * s_glyph_bytes);

    /* A sprite update racing this fill would otherwise leave old pixels
     * cached under a valid tag. Nothing would invalidate them, since the
     * updater's invalidates ran before our tag store. Publish the line
     * only on an unchanged generation; the caller still gets the decoded
     * bytes, and the next lookup simply refills. */
    if (slot < FONT_SPRITE_COUNT && s_sprite_gen[slot] != gen)
        tg[way] = GC_EMPTY;
    else
        tg[way] = key;
    return way;
}

IRAM_ATTR void font_decode_glyph(uint16_t cp, bool bold, void *out)
{
    if (!s_gc_tag) {
        decode_uncached(cp, bold, out);
        return;
    }
    const uint32_t key = (uint32_t)cp | (bold ? 0x10000u : 0u);
    const unsigned set = (unsigned)((key * 2654435761u) >> (32u - GC_SETS_LOG));
    uint32_t *const tg = s_gc_tag + set * GC_WAYS;

    unsigned way;
    if      (tg[0] == key) way = 0;
    else if (tg[1] == key) way = 1;
    else                   way = gc_fill(set, key, cp, bold);

    const uint32_t *src = (const uint32_t *)(s_gc_data +
        (size_t)(set * GC_WAYS + way) * s_glyph_bytes);
    uint32_t *dst = (uint32_t *)out;
    const size_t nw = s_glyph_bytes >> 2;        /* 4 / 10 / 12 words */
    for (size_t w = 0; w < nw; w++)
        dst[w] = src[w];
}

static void gcache_init(void)
{
    /* font_init() is once-per-boot today (a size change needs a reboot).
     * Do not leave a stale cache behind if that ever changes. */
    s_gc_tag = NULL; s_gc_bits = NULL; s_gc_data = NULL;
    heap_caps_free(s_gc_owned);
    s_gc_owned = NULL;

    /* The hit path copies whole words; every shipped stride is 16/40/48 B. */
    if (s_glyph_bytes & 3u) {
        ESP_LOGW(TAG, "glyph stride %u not word-multiple - cache disabled",
                 (unsigned)s_glyph_bytes);
        return;
    }

    const size_t tag_b  = (size_t)GC_ENT * sizeof(uint32_t);
    const size_t bits_b = GC_SETS / 8u;
    const size_t data_b = (size_t)GC_ENT * s_glyph_bytes;
    uint8_t *buf = heap_caps_malloc(tag_b + bits_b + data_b,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) {
        ESP_LOGW(TAG, "No DRAM for glyph cache (%u B) - decoding per frame",
                 (unsigned)(tag_b + bits_b + data_b));
        return;
    }
    s_gc_owned = buf;
    s_gc_tag   = (uint32_t *)buf;                /* 4-aligned by malloc */
    s_gc_bits  = buf + tag_b;
    s_gc_data  = buf + tag_b + bits_b;           /* = 1040 total, 4-aligned */

    for (unsigned i = 0; i < GC_ENT; i++) s_gc_tag[i] = GC_EMPTY;
    for (unsigned i = 0; i < bits_b; i++) s_gc_bits[i] = 0;

    ESP_LOGI(TAG, "Glyph cache: %u B, %u sets x %u ways x %u B",
             (unsigned)(tag_b + bits_b + data_b), (unsigned)GC_SETS,
             (unsigned)GC_WAYS, (unsigned)s_glyph_bytes);
}

/* ---- Dynamic sprite glyphs: the task-side write path ---- */

/* Drop any cached decode of @p cp, both bold variants. A tag store is a
 * single 32-bit write. The ISR treats GC_EMPTY as a miss, so this stays
 * safe against a concurrent reader. */
static void gc_invalidate_cp(uint16_t cp)
{
    if (!s_gc_tag)
        return;
    for (unsigned b = 0; b <= 1; b++) {
        const uint32_t key = (uint32_t)cp | (b ? 0x10000u : 0u);
        const unsigned set = (unsigned)((key * 2654435761u) >> (32u - GC_SETS_LOG));
        uint32_t *const tg = s_gc_tag + set * GC_WAYS;
        for (unsigned w = 0; w < GC_WAYS; w++)
            if (tg[w] == key) tg[w] = GC_EMPTY;
    }
}

/* Keep the buffer fill ordered before the volatile flip (the compiler may
 * otherwise sink plain stores past a volatile access). */
#if defined(__GNUC__)
#define SPRITE_WRITE_BARRIER()  __asm__ volatile("" ::: "memory")
#else
#define SPRITE_WRITE_BARRIER()  _ReadWriteBarrier()
#endif

void font_sprite_set(unsigned slot, const void *rows)
{
    if (slot >= FONT_SPRITE_COUNT || !rows)
        return;
    const uint16_t cp = font_sprite_cp(slot);
    const uint8_t  nb = (uint8_t)((s_sprite_active[slot] & 1u) ^ 1u);

    /* Generation first: a cache fill overlapping ANY part of this sequence
     * sees the bump and declines to publish (gc_fill) — closing the race
     * the invalidates below cannot (a fill whose tag store lands after the
     * second invalidate). ONE writer per slot (font.h contract). */
    s_sprite_gen[slot]++;
    memcpy(s_sprite_rows[slot][nb], rows, s_glyph_bytes);
    SPRITE_WRITE_BARRIER();

    /* Invalidate around the flip: the first drops entries decoded from the
     * old buffer; the second drops a fill that raced the flip and finished
     * before the generation bump was visible to it. */
    gc_invalidate_cp(cp);
    s_sprite_active[slot] = nb;
    gc_invalidate_cp(cp);
}

void font_sprite_set_rows16(unsigned slot, const uint16_t *rows)
{
    if (slot >= FONT_SPRITE_COUNT || !rows)
        return;
    /* Pack uint16 row values into the active size's row layout here, next
     * to the decoder that defines it — callers never touch the byte
     * format. */
    uint8_t buf[FONT_MAX_GLYPH_BYTES];
    const int h = s_height;
    if (s_rb == 1) {
        for (int r = 0; r < h; r++)
            buf[r] = (uint8_t)rows[r];
    } else {
        for (int r = 0; r < h; r++) {
            buf[2 * r]     = (uint8_t)rows[r];        /* u16 rows, LE */
            buf[2 * r + 1] = (uint8_t)(rows[r] >> 8);
        }
    }
    font_sprite_set(slot, buf);
}

void font_sprite_clear(unsigned slot)
{
    static const uint8_t zeros[FONT_MAX_GLYPH_BYTES];
    font_sprite_set(slot, zeros);
}

void font_sprite_clear_all(void)
{
    for (unsigned s = 0; s < FONT_SPRITE_COUNT; s++)
        font_sprite_clear(s);
}
