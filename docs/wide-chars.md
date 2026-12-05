# Wide characters: CJK, emoji and zero-width marks

Status: stage 1 built (branch `feat/wide-chars`); stages 2–5 are
proposals. Written 2026-12-04.

Some characters take two terminal columns. These are CJK (Chinese,
Japanese and Korean) ideographs, kana, Hangul, fullwidth forms and most
emoji. Others take none: combining accents, the zero-width joiner and
variation selectors. The host decides how many columns each character
takes with `wcwidth()`, and full-screen programs place text by that
count. The deck currently draws every character in exactly one cell.

This note covers what breaks today, the fix in stages, the memory
budget, and two measurements: how small a CJK bitmap font compresses,
and how to make the larger font sizes from a 16-pixel font.

## Before stage 1

- **Every character takes one cell.** tsm has no width table.
  `CELL_ATTR2_WIDE_RIGHT` is defined in `tsm.h` but nothing sets it or
  reads it.
- **Code points above U+FFFF become U+FFFD,** still one cell wide.
  `vtparse.c` rejects anything outside the BMP (Basic Multilingual
  Plane) because the font cannot draw it. Most emoji live there.
- **Combining marks take a cell of their own,** where the host counts
  zero.

The host and the deck therefore disagree about where the cursor is
after any such character. vim, tmux, shell prompts and long log lines
all misplace text on that line, and the error carries on to the end
of the line. This is a correctness bug today, not a missing feature.

## Stages

| Stage | What it does | Cost | Depends on |
|---|---|---|---|
| 1 | Correct widths; wide characters show their glyph or a two-cell box | 1.5 KB of flash, no DRAM; the cursor pass draws two cells | nothing |
| 2 | Real CJK glyphs at 8×16, from a 16 px font | about 0.7 MB flash, 8 KB DRAM | stage 1 |
| 3 | The same glyphs at 10×20 and 12×24, generated at run time | a few hundred bytes of code | stage 2 |
| 4 | Monochrome emoji above U+FFFF | one cell flag, more font data | stage 2 |
| 5 | Optional: a learned table for smoother diagonals | a lookup table | stage 3, training data |

Stage 1 is worth doing on its own. It fixes the layout bug even if no
CJK glyph is ever drawn.

## Stage 1: correct widths

Status: built on branch `feat/wide-chars` (2026-12-04), host-tested and
fuzzed, not yet run on the deck.

### Width table

`tools/gen_wcwidth.py` generates `components/tsm/src/wcwidth_table.h`
from the Unicode Character Database. The generator follows glibc's
rules, so the deck agrees with what Linux hosts compute:

- **2:** East Asian Wide and Fullwidth (including unassigned code
  points in the CJK and Hangul blocks), plus emoji with default emoji
  presentation.
- **0:** nonspacing and enclosing marks (Mn, Me), format characters
  (Cf) except U+00AD and the prepended concatenation marks, Hangul
  medial vowels and final consonants (U+1160..U+11FF, U+D7B0..U+D7FF),
  and U+200B.
- **1:** everything else, including East Asian Ambiguous characters
  (box drawing, Cyrillic, Greek). This matches xterm and glibc outside
  CJK locales. The deck's own UI and Cyrillic text depend on it.
- **Private Use Area:** 1, so Nerd Font and powerline symbols keep
  their current width.

The table is pinned to **Unicode 16.0.0**; its header names the
version. The output was checked against glibc 2.32 (Unicode 13) over
every code point: the only differences are unassigned code points in
wide blocks, which glibc reports as -1 and the deck as 2. Hosts on
older glibc see newer emoji as width 1. A mismatch only misplaces
the characters whose width changed.

The table takes 1,452 bytes of flash, down from 2,632 for a plain list
of 32-bit runs:

| Part | Size | What it holds |
|---|---|---|
| Plain pages | 128 B | one bit per 64-code-point BMP page: the whole page has width 1 |
| Wide pages | 128 B | the same for pages that are wholly width 2 (CJK, Hangul) |
| Run index | 124 B | one entry per 16 runs: start code point and byte offset |
| Runs | 1,072 B | 488 runs of width 0 or 2, as varint gap and length |

Code points below U+0300 never reach the table. Most other text is
answered by one of the two page bitmaps. The rest, mainly combining
marks and code points above U+FFFF, takes a binary search of the index
and at most 16 run decodes. A host test checks every code point against
a checksum the generator emits.

Host timing per lookup, against the earlier flat table (x86, -O2):

| Text | Flat table | Compressed |
|---|---|---|
| Cyrillic, box drawing, braille, math | 7–11 ns | 2 ns |
| CJK, Hangul | 17–18 ns | 2 ns |
| Greek and Cyrillic mixed | 10 ns | 6 ns |
| Combining marks | 8 ns | 8 ns |
| Emoji (above U+FFFF) | 17 ns | 26 ns |

Emoji are the only slower case. The page bitmaps cover only the BMP,
and emoji are rare in terminal output.

The whole print path (`tsm_feed`, 100×30 screen, host, -O2) changes as
follows against master:

| Text | Master | Stage 1 |
|---|---|---|
| ASCII | 4.0 ns/byte | 4.2 ns/byte |
| ASCII with SGR | 8.5 ns/byte | 8.8 ns/byte |
| Box drawing and braille | 2.8 ns/byte | 3.4 ns/byte |
| Cyrillic | 3.7 ns/byte | 4.5 ns/byte |
| CJK | 3.4 ns/byte | 6.5 ns/byte |
| Emoji | 2.6 ns/byte | 6.1 ns/byte |

ASCII and Latin-1 skip the lookup. Wide characters take the
per-glyph path; master printed them wrongly, in one cell. The deck has
not been measured.

### What tsm does

The chosen behaviour follows xterm wherever terminals disagree. The
xterm, VTE, kitty, foot and alacritty sources were read (2026-12-04
snapshots), not run.

- **Width before substitution.** `vtparse.c` passes every valid code
  point up to U+10FFFF. tsm looks up the width from the real code
  point and only then stores code points above U+FFFF as U+FFFD.
- **Printing a wide character** writes the code point and
  `CELL_ATTR2_WIDE` in the left cell, a blank with
  `CELL_ATTR2_WIDE_RIGHT` in the right cell, both with the current
  SGR (Select Graphic Rendition), and moves the cursor by two.
- **Last column, autowrap on:** the character wraps first and leaves
  the last cell untouched (xterm, VTE, kitty).
- **Last column, autowrap off:** the character is dropped and the
  cursor stays (xterm, alacritty). VTE and kitty move it back one
  column instead.
- **One-column terminal:** a wide character is dropped (xterm, kitty).
- **Half overwrites.** Printing over either half, EL and ED (erase in
  line and in display), ECH, DCH, ICH (erase, delete and insert
  characters) and insert mode turn the other half into a blank in the
  current colours, as an erase leaves it (xterm). VTE, kitty and
  alacritty keep that cell's own colours; foot and alacritty skip
  the repair for erase, ICH and DCH.
- **ICH** that pushes a left half off the right margin blanks it.
- **REP** (repeat) repeats a wide character as wide.
- **Width 0.** A zero-width character is dropped: it does not move the
  cursor and is not stored. xterm and the others attach it to the
  previous cell; the deck cannot draw that, and hosts normally send
  precomposed (NFC) text.
- **Pair invariant.** Every `WIDE` cell has a `WIDE_RIGHT` cell right of
  it and the other way round, on the live grid, the alternate screen
  and in history. The fuzz target checks it after every input.

### What the display draws

vterm decides per wide character, with `font_has_glyph()`:

- **The font has a glyph** for it: the glyph draws in the left cell
  and the right cell stays blank. This is how xterm shows a narrow
  glyph for a wide character. Today only U+231B HOURGLASS takes this
  path: it is in `tui_symbols.json`, and Unicode makes it an emoji of
  width 2. Stage 2's CJK glyphs will take it as well.
- **The font has no glyph,** or the character was above U+FFFF and is
  stored as U+FFFD: a box across both cells.

vterm draws the box's left half as U+FDD0 and its right half as U+FDD1.
These are Unicode noncharacters, which no host sends: tsm stores
U+FDD0..U+FDEF from the host as U+FFFD. The two box halves are entries
in `tui_symbols.json` at all three sizes, 22 bytes per font. They
are ordinary glyph data, so the render ISR (interrupt service routine)
does no new work per pixel. `font_has_glyph()` runs in the vterm task,
for wide cells only.

### Cursor

- **Width.** On a wide character the block cursor covers both cells,
  and the right half of a pair counts as the pair (xterm, VTE,
  alacritty). `display_set_cursor()` takes the width; the cursor pass
  inverts two cells instead of one.
- **Overlays.** If an overlay covers the right cell, the cursor draws
  one cell. The status island treats a two-cell cursor as two cells
  when it decides whether to step aside.
- **Position after a wide character in the last column.** The cursor
  stays on the last column with wrap pending, as after any printed
  character. A cursor position report says the last column, as xterm,
  VTE, foot and alacritty do (kitty reports the next line).

### Not verified

These were read from source, not run against a real terminal:

- the drop at the last column with autowrap off: xterm also drops the
  rest of the same text run, which tsm does not copy;
- the colours of a blanked half (current colours, xterm) against VTE's
  own-colours rule;
- how vim, tmux and htop look with the deck's rules. A session on the
  deck is the next check.

### Tests

`tests/tsm` covers each rule above: wrap and drop at the last column,
both half overwrites, EL, ECH, ICH and DCH across a pair, insert mode,
REP of a wide character against literal printing, an emoji above
U+FFFF, zero-width marks, noncharacters, scrollback, and the width
table at every code point. `tests/font` checks the two box glyphs and
that they mirror each other. `tests/island` checks the two-cell cursor.

## Stage 2: real CJK glyphs at 8×16

### The constraint

The render ISR reads glyphs only from internal DRAM. It keeps drawing
while flash writes have the flash cache turned off, and PSRAM sits
behind the same cache. The Terminus tables are copied to DRAM at boot
for this reason. A CJK font is far too large for that, so the ISR
cannot read it directly.

### Design: a staged glyph-slot cache

1. **The font lives in flash, compressed.** The task-side code reads
   it; the ISR never does.
2. **vterm stages glyphs before the display sees them.** `copy_row()`
   in `vterm.c` copies dirty cells into the display's DRAM cell buffer.
   For each wide character it looks the code point up in a map of
   slots:
   - **Hit:** it writes the slot number into the display cell instead
     of the code point.
   - **Miss:** it decodes the glyph into a free slot first.
3. **A slot is a DRAM bitmap of both halves.** The left cell and the
   `WIDE_RIGHT` cell each draw their half.
4. **The ISR fetches slot glyphs in the glyph cache's miss path,**
   the way sprite glyphs work today. A cache hit costs the same as any
   other glyph. The cache key must tell slot numbers from code points.
   It is `cp | bold << 16` today, so one more key bit is needed.
5. **The tsm grid keeps the real code point.** Scrollback and repaint
   go through `copy_row()` again and restage as needed.

### Slots

- **No Private Use Area code points.** Slots must not reuse sprite
  code points: remote text in the U+E000 range (Nerd Fonts) would draw
  slot contents. A display-cell flag in `attrs2` marks a slot cell,
  and bits 3 to 7 are free.
- **Write once, no double buffer.** A slot is filled before any cell
  points at it and is never rewritten while a cell on screen uses it,
  so it needs no double buffer.
- **Eviction.** On a miss with no free slot, vterm evicts the least
  recently staged slot that no visible cell uses.
- **When every slot is in use,** the cell falls back to the stage 1
  box.

### Memory

A slot holds two half-glyphs. The sizes below assume today's unpacked
glyph layout of 1 or 2 bytes per row.

| Font size | Wide glyph | Bytes per slot | 256 slots | 128 slots |
|---|---|---|---|---|
| 8×16 | 16×16 | 32 | 8 KB | 4 KB |
| 10×20 | 20×20 | 80 | 20 KB | 10 KB |
| 12×24 | 24×24 | 96 | 24 KB | 12 KB |

There are about 50 KB of internal DRAM free, and the largest free block
is 31,744 B (both measured August to October 2026; check again before
sizing). The proposal is 256 slots at 8×16 and 128 at the larger sizes,
set in Kconfig. Packing slot bits tightly would save 37% at 10×20,
because the decode happens in the miss path and not in the scan loop.

A dense page of Chinese text can hold several hundred distinct
characters. The slot count should be set after measuring real pages.

### Risk: the ISR glyph cache

The ISR glyph cache holds 256 decoded glyphs. A dense CJK page needs
two cache entries per character, so it can overflow the cache, and
overflow costs ISR time.

- **In favour:** a slot fill is a plain copy, cheaper than the
  PackBits decode Terminus glyphs need.
- **Measured so far:** the worst case is 477 distinct Latin glyphs, at
  65% of the 20 MHz band deadline.
- **Needed before merge:** this has to go through the
  `CYBERDECK_BENCH_STRESS` cycle with a CJK stress page.

### Font source

GNU Unifont 18.0.02 has 16×16 glyphs for CJK Unified Ideographs,
extension A, compatibility ideographs, kana, Hangul syllables and
jamo, CJK symbols and fullwidth forms. Those ranges hold 41,061
glyphs, 1.31 MB raw. Unifont is offered under the SIL Open Font
License 1.1, like Terminus (confirm the terms of the pinned release
before shipping).

A generator in the style of `tools/gen_terminus.py` would:
- download a pinned release;
- emit the compressed table;
- check every glyph pixel-exact against the source;
- pin golden CRCs in `tests/font`.

### Compression (measured)

Measured on the PC over the 41,061 glyphs. The context-model rows
are ideal code lengths, including the probability table. A real
arithmetic coder adds 1 to 2 B per glyph for its index and flush.

| Scheme | Ratio | Size | Random access |
|---|---|---|---|
| Raw | 1.0× | 1.31 MB | per glyph |
| Crop + PackBits (the Terminus format) | 0.97× | 1.35 MB | per glyph |
| Deflate, blocks of 64 glyphs | 1.9× | 0.70 MB | per block |
| Deflate, blocks of 256 glyphs | 2.1× | 0.63 MB | per block |
| Static context model + arithmetic coding | 1.9–2.1× | 0.63–0.68 MB | per glyph |
| Same, coded against a similar glyph in the block | 2.3–2.4× | 0.55 MB | per block |
| Reference to any glyph in the font (upper bound) | ~3.4× | ~0.39 MB | n/a |
| Small neural network predictor (52→32→1), unseen glyphs | 2.2× | 0.60 MB | per glyph |
| xz over the whole file (reference only) | 3.2× | 0.41 MB | none |

What the numbers say:

- **PackBits does not help.** The glyphs are 30% ink with short runs.
- **A neural network gains nothing** over a plain lookup table of the
  same neighbour pixels, and it costs hundreds of operations per pixel.
- **The remaining slack is radical reuse between glyphs.** Only
  schemes that code a glyph against a similar glyph capture it.
  Unicode orders ideographs by radical, which is also why block
  deflate works.

**Proposal: deflate in blocks of 64 glyphs.** The ESP32-S3 ROM already
contains `tinfl`, so the decoder costs no code. Keep a few decoded
blocks (2 KB each) cached in PSRAM.

- **Speed:** a miss costs an estimated well under 1 ms, in task
  context (not measured on the device).
- **Space:** the 0.70 MB fits in the 3 MB app partition, which is
  1.50 MB used today.
- **If space gets tight later:** coding each glyph against a similar
  one gets to about 2.5–3×, at the price of a custom decoder.

## Stage 3: 10×20 and 12×24 from the 16 px font

I know of no free monochrome bitmap CJK font at 20 or 24 px. Generating
those sizes from the 16 px glyphs at stage time solves this without
more flash.

**The rule that hand-drawn fonts follow:** strokes do not grow. Terminus
draws "H" with 1-pixel strokes at 8×16, 10×20 and 12×24; only the
gaps get wider. Upscaling therefore means inserting rows and columns,
4 of each for 20 px and 8 of each for 24 px.

**Bridge insertion.** An inserted row between source rows `a` and `b`
is:

- `a & b`, which continues vertical strokes;
- plus a diagonal link at a pixel of `a`, but only where a pixel of `b`
  would otherwise lose its 8-connected neighbour.

Columns use the same rule on the transposed bitmap. Insertion points
are spread evenly.

Measured on 3,000 random glyphs, counting solid 2×2 ink blocks per
glyph to find thickened strokes (the 16 px source has 0.4):

| Method | 20 px | 24 px |
|---|---|---|
| Nearest neighbour (duplicate rows and columns) | 24.7 | 48.2 |
| Bridge insertion, even spacing | 1.1 | 1.5 |
| Bridge insertion, positions searched per glyph | 1.0 | 1.6 |

- **Topology:** all methods kept every glyph's stroke and hole count.
- **Nearest neighbour** leaves uneven bold blotches.
- **Bridge insertion** keeps strokes 1 px wide.
- **Searching for insertion points per glyph** adds nothing over even
  spacing.

**Cost:** about ten AND/OR/shift operations per inserted 32-bit row,
roughly a microsecond per glyph, in task context.

**Known flaw:** diagonals and curves get stair-stepped, mostly at
24 px.

## Stage 4: emoji

- **Colour emoji are out.** A cell has one foreground and one
  background colour.
- **Monochrome emoji** come from Unifont's upper-plane file at 16 px.
  They use the same slots and the same upscaler.
- **Storage:** the tsm grid has to keep code points above U+FFFF. A
  plane-1 bit in `attrs2` adds 0x10000 to `cp`, which covers the emoji
  blocks.
- **Presentation sequences:** VS16 (U+FE0F) and joiner sequences follow
  the width table. Text and emoji presentation are not modelled.

## Stage 5: a learned diagonal table (optional)

Smoothing the stair-steps is the one place where a learned model
could help. It would be a lookup table from a 3×4 source neighbourhood
to the inserted pixel, not a network. Training needs the same glyphs
drawn by hand at two sizes. The public-domain Japanese bitmap fonts
jiskan16, Kappa20 and jiskan24 may provide that, but this note has not
checked them. They would also give stage 3 a real accuracy score; its
current numbers are proxies.

## Size by script

Glyph counts and storage for each script, in full and stripped of rare
parts. Sources:

- **Wide glyphs:** GNU Unifont 18.0.02, 16×16.
- **Narrow glyphs:** Unifont 8×16 for what is possible, Terminus 4.49.1
  for what ships today.
- **Stripped subsets** come from the national character-set standards,
  read out of Python's codecs: GB2312, Big5, JIS X 0208/0213 and
  KS X 1001.
- **Emoji** come from Unicode 18.0 `emoji-data.txt`.

### Narrow scripts (one cell)

These glyphs are decoded by the render ISR, so their tables live in
**internal DRAM**, not in flash. The shipped format costs 10.6, 12.1
and 13.3 B per glyph at 8×16, 10×20 and 12×24, including its index.
Sizes for the full sets are that rate times the Unifont glyph count;
they are estimates, not encoded.

| Group | Contents | In Terminus today | Available in Unifont | DRAM for the full set, 8×16 / 10×20 / 12×24 |
|---|---|---|---|---|
| Latin, stripped | ASCII, Latin-1, Extended-A, Romanian ș ț | 323 | 322 | 3.3 / 3.8 / 4.2 KB |
| Latin, full | adds Extended-B, IPA, Extended Additional, Extended-C/D/E | 409 | 1,257 | 13.0 / 14.9 / 16.3 KB |
| Cyrillic, stripped | U+0400–045F plus Ukrainian Ґ ґ | 98 | 98 | 1.0 / 1.2 / 1.3 KB |
| Cyrillic, full | all four Cyrillic blocks | 176 | 421 | 4.4 / 5.0 / 5.5 KB |
| Symbols, TUI (text user interface) set | general punctuation, currency, arrows, box drawing, block elements, geometric shapes, Braille | 489 | 732 | 7.6 / 8.6 / 9.5 KB |
| Symbols, full | U+2000–2BFF, without default-emoji characters | 639 | 1,669 | 17.3 / 19.7 / 21.7 KB |

- **Stripped Latin and Cyrillic** are already complete in Terminus.
- **Closing the gaps costs DRAM,** not flash: about 1 KB of DRAM per
  100 glyphs, against about 50 KB free. The full Latin and Symbols sets
  would cost 13–22 KB each.
- **The cheaper route for rare narrow glyphs is the stage 2 slot path:**
  flash storage, staged on demand.
- **Style mismatch:** Unifont's 8×16 glyphs are drawn differently from
  Terminus, and the larger sizes would need upscaling from 8×16.

### Wide scripts (two cells)

These go through the stage 2 slot cache, so they cost **flash**, not
DRAM.
- **Flash** column: deflate in 64-glyph blocks plus its index, measured.
- **10×20 and 12×24:** no extra flash, because stage 3 generates them.

| Group | Contents | Glyphs | Raw, 16 px | Flash |
|---|---|---|---|---|
| CJK punctuation and fullwidth forms | U+3000–303F, FF01–FF60, FFE0–FFE6; all three languages need it | 166 | 5 KB | 2 KB |
| Chinese, Simplified | GB2312 hanzi | 6,763 | 211 KB | 139 KB |
| Chinese, Traditional | Big5 level 1 (frequent characters) | 5,401 | 169 KB | 114 KB |
| Chinese, both | GB2312 + Big5 level 1 | 8,836 | 276 KB | 183 KB |
| Chinese / Han, full | Unified Ideographs, Extension A, compatibility ideographs, radicals, bopomofo | 28,528 | 892 KB | 600 KB |
| Japanese, stripped | kana + JIS level 1 kanji | 3,172 | 99 KB | 65 KB |
| Japanese, middle | kana + all JIS X 0208 kanji | 6,562 | 205 KB | 136 KB |
| Japanese, full | kana + JIS X 0213 kanji in the BMP | 9,946 | 311 KB | 209 KB |
| Korean, stripped | KS X 1001 Hangul (2,350) + compatibility jamo | 2,444 | 76 KB | 21 KB |
| Korean, full | all 11,172 Hangul syllables + jamo | 11,634 | 364 KB | 86 KB |
| Emoji, stripped | default-emoji code points from Emoji 11.0 (2018) or older | 1,007 | 32 KB | 21 KB |
| Emoji, full | every default-emoji code point | 1,202 | 38 KB | 25 KB |

Totals, because the Han sets overlap (Unicode unifies characters shared
by Chinese, Japanese and Korean):

| Bundle | Glyphs | Flash |
|---|---|---|
| Han, stripped union: GB2312 + Big5 level 1 + JIS level 1 | 9,237 | 191 KB |
| C+J+K stripped: that union + punctuation + kana + KS X 1001 Hangul | 12,054 | 215 KB |
| C+J+K full | 40,903 | 690 KB |
| C+J+K stripped + emoji full | 13,256 | about 240 KB |
| C+J+K full + emoji full | 42,105 | about 715 KB |

Notes:
- **Hangul compresses about 4×** where Han compresses about 1.5×.
  Syllables are built from a few jamo shapes in fixed positions, so
  neighbouring glyphs repeat.
- **Stripping saves most of the space:** a stripped C+J+K set is 30% of
  the full one and covers everyday text in all three languages.
- **Unifont gaps:** 26 default-emoji code points have no 16×16 glyph
  in Unifont. These would show the stage 1 box.
- **Planes 2 and 3** (CJK Extension B and later) are out of scope. They
  are rare outside names and historical text, and the 302 JIS X 0213
  kanji that live there are left out of the "full" Japanese row. Unifont
  draws 13,827 of these ideographs, if they are ever wanted.

## Open questions

1. Which scripts matter? If emoji in prompts and logs are the main
   case, stage 1 alone may be enough for a long time. The sizes are in
   [Size by script](#size-by-script).
2. Slot counts: 256 / 128 / 128 as proposed, or measure real CJK
   pages first?
3. Font in the app partition (simplest; it is flashed with the app) or
   in the storage partition (smaller app image; it needs its own
   update path)?
4. Should East Asian Ambiguous characters be width 2 as a per-profile
   setting, for hosts that run a CJK locale?
5. Is stage 5 worth fetching and checking the JIS font pairs for?
