# Font tables: format and decoder

This note explains how the deck stores and draws its bitmap font. It
describes what ships today. It does not propose changes.

- **Byte-level spec:** the header comment in
  `components/font/terminus_font.h`. If this note and the header ever
  disagree, the header wins.
- **Glyph sources and the 15 original symbols:**
  [`components/font/README.md`](../components/font/README.md).
- **Why the render caches are sized as they are:**
  [ARCHITECTURE.md § Glyph tables & the row cache](ARCHITECTURE.md#glyph-tables--the-row-cache--compressed-tables-decode-once-per-row).

Units: 1 KB = 1,024 B.

## Summary

- **Source:** the Terminus font, version 4.49.1, in three sizes: 8×16,
  10×20 and 12×24. Each size has a regular face and a bold face.
- **Format "v1".** Four steps shrink each table:
  1. **Crop:** empty rows above and below each glyph are dropped.
  2. **Dedup:** identical cropped glyphs are stored once.
  3. **Run-length encoding (RLE):** rows are run-length coded,
     PackBits-style.
  4. **Row palette:** at 10×20 and 12×24, common 16-bit rows become 1-byte
     indices into a shared palette.
- **Bold is mostly computed.** A bold glyph is the regular glyph smeared
  sideways by one pixel. Only the glyphs where that gives the wrong
  result are stored.
- **Result:** 17,407 / 19,472 / 21,126 B per size, against 31,120 /
  76,776 / 91,984 B uncompressed. That is 44% / 75% / 77% smaller.
- **At run time:**
  - At boot, the selected size's tables are copied into internal data
    RAM (DRAM).
  - The renderer's interrupt service routine (ISR) decodes glyphs from
    that copy.
  - Two caches in front of the decoder mean that almost no glyph is
    decoded twice.
- **Tables are generated, then committed.** `tools/gen_terminus.py`
  writes `components/font/terminusWxH.c`. The build compiles those files
  as they are and has no generation step.

## Pipeline

```
Terminus BDF files ──┐
tui_symbols.json ────┴─► gen_terminus.py ─► terminusWxH.c   (committed; flash)
                              │ checks every glyph decodes pixel-exact
                              ▼
               font_init():  copy selected size into DRAM   (boot, device only)
                              ▼
   build_row_cache() ─► font_decode_glyph() ─► decoded-glyph cache ─► decode_record()
      (render ISR)          (256 entries)           (on a miss)         (IRAM, -O2)
```

BDF is the Glyph Bitmap Distribution Format, the plain-text bitmap
format Terminus ships in.

## Sizes

All figures come from the size statistics in each generated file's
header. Each column adds up exactly to its total.

| | 8×16 | 10×20 | 12×24 |
|---|---|---|---|
| Regular glyphs | 1,371 | 1,371 | 1,371 |
| Code points that map to '?' (range gaps) | 117 | 117 | 117 |
| Ranges | 89 | 89 | 89 |
| Unique regular records | 1,217 | 1,219 | 1,231 |
| Regular pool | 11,524 B | 13,576 B | 15,222 B |
| Regular index | 2,976 B | 2,976 B | 2,976 B |
| Range directory | 712 B | 712 B | 712 B |
| Row palette | — | 510 B | 510 B |
| Bold glyphs stored (unique records) | 150 (140) | 67 (64) | 56 (55) |
| Bold pool | 1,341 B | 844 B | 852 B |
| Bold index and directory | 854 B | 854 B | 854 B |
| **Total, copied to DRAM at boot** | **17,407 B** | **19,472 B** | **21,126 B** |
| Uncompressed (flat row tables) | 31,120 B | 76,776 B | 91,984 B |

The 1,371 regular glyphs are 1,356 from Terminus plus the deck's 15
original symbols. The bold face covers 415 code points.

The decoded-glyph cache adds 5,136 / 11,280 / 13,328 B of DRAM: 256
glyphs plus 1,040 B of tags.

## The format

### Rows

- **Glyphs are stored row by row,** top to bottom.
- **Row width:** a row is 1 byte when the font is 8 pixels wide or
  less, and 2 bytes otherwise.
- **Bit order:** bit (width − 1) is the leftmost pixel and bit 0 the
  rightmost.
- **Byte order:** 16-bit rows are little-endian in memory.

A decoded glyph is 16 / 40 / 48 bytes.

### Finding a glyph: ranges and index

Each face has two lookup structures:

- **A range directory:** a sorted array of `{first, last, idx}`
  entries. Each entry covers a run of code points.
  - The generator merges two runs when the gap between them is 3 code
    points or fewer. The gap code points then point at the '?' glyph.
    This uses the 117 entries in the table above, and saves an 8-byte
    directory entry for each merge.
- **An index:** one 16-bit entry per code point in a range, holding the
  byte offset of the glyph record in the face's pool.

Lookup:
1. A binary search over the ranges finds the code point.
2. The index entry gives the offset of its record.
3. A code point outside every range decodes as '?'.

Code points are 16-bit, so only the Basic Multilingual Plane (BMP, the
first 65,536 code points) can be stored.

In the bold face, an index entry of `0xFFFF` means "compute this glyph
from the regular one". That is why a pool is limited to 65,534 bytes.

### A record: header, then body

The header gives the cropped row span. Rows outside it are zero.

| Height | Header | Blank glyph |
|---|---|---|
| 16 | 1 byte: `start` in the high 4 bits, `len − 1` in the low 4 bits | one stored `0x00` row, since `len` cannot be 0 |
| 20, 24 | 2 bytes: `start`, then `len` | `len = 0`, with no body |

The body is a run-length stream that produces exactly `len` rows. It is
PackBits-style, but the units are rows, not bytes:

| Control byte `c` | Meaning |
|---|---|
| `c < 0x80` | Literal: the next `c + 1` symbols are rows, in order. |
| `c ≥ 0x80` | Repeat: the next symbol, `(c & 0x7F) + 2` times. |

A symbol is one row:
- **8×16:** the raw row byte.
- **10×20 and 12×24:** a 1-byte index into the row palette. Index
  `0xFF` is an escape, followed by the row as 2 raw bytes,
  little-endian.

The generator splits each record into literal and repeat runs with a
dynamic-programming search, which finds the shortest encoding, not just
a good one.

**Dedup:** records are keyed on (`start`, `len`, cropped rows). Two code
points whose glyphs look the same point at the same record.

### Row palette (10×20 and 12×24 only)

- **What it holds:** the 255 most frequent rows, counted over the
  unique records of both faces.
- **Who uses it:** the regular face and the bold face share one palette
  per size.
- **Size:** 255 entries × 2 B = 510 B.

At 8×16 a raw row is 1 byte already, so there is no palette.

### Bold

Bold is drawn by "smearing": OR-ing each row with a copy of itself
shifted by one pixel. No pixel carries from one row to the next.
- **8×16:** smears left (`row | row << 1`).
- **10×20 and 12×24:** smear right (`row | row >> 1`).

The direction is stored per face, as `smear_left`.

The generator compares each smeared glyph with the real Terminus bold
glyph:
- **When they match,** the bold index holds `0xFFFF`, and the glyph is
  computed at run time.
- **When they differ,** the real bold glyph is stored as an ordinary
  record in the bold pool. This is the "bold glyphs stored" row in the
  sizes table.
- **When the bold source lacks a glyph,** the regular glyph counts as
  the true bold form, so it is stored too if smearing changes it.

The bold face covers only three ranges: ASCII, Latin-1 plus Latin
Extended-A, and basic Cyrillic (U+0400–U+045F). Bold text outside them
shows the regular glyph, unsmeared. The deck's 15 symbols are outside
these ranges too.

### Worked example: 'A' at 8×16

The record is 9 bytes. A flat table would use 16.

```
29          header: start = 2, len = 9 + 1 = 10
00 3C       literal 1:  3C   ..####..
82 42       repeat 4:   42   .#....#.   (rows 3-6)
00 7E       literal 1:  7E   .######.
82 42       repeat 4:   42   .#....#.   (rows 8-11)
```

Rows 0–1 and 12–15 are outside the span and decode as zero.

At 10×20 the same letter goes through the palette:
- **Header:** `03 0D` (start 3, len 13).
- **Body:** `00 08 83 01 00 0F 84 01`, which is literal palette[8],
  repeat-5 palette[1], literal palette[15], repeat-6 palette[1].

That is 10 bytes against 40 flat. The palette indices are a snapshot of
the Terminus 4.49.1 tables: a regeneration can renumber them without
changing any pixel.

## At run time

### Boot copy (device only)

`font_init()` runs once per boot, so changing the font size needs a
reboot.

For the selected size, it copies these into internal DRAM:
- the range directories;
- the indexes;
- the pools;
- the palette.

The other sizes stay in flash and are not touched.

**Why copy:** the render ISR has to keep running while a flash write has
the flash cache disabled.

**If DRAM runs out:** that face keeps its flash tables and still
renders, except during a flash write. The simulator always uses the
tables in place.

### Decode

`decode_record()` and the code around it are in instruction RAM (IRAM)
and safe to call from the ISR. The font component is compiled with `-O2`,
against the project's `-Os`, which roughly halves decode time.

To decode a glyph:
1. Zero the output.
2. Find the code point's record.
3. Expand the record's rows into the output.

For a bold glyph marked `0xFFFF`, decode the regular glyph and smear
it. The smear runs as SWAR (SIMD within a register): 4 rows at a time
at 8×16, 2 rows at a time at the larger sizes.

### Caches in front of the decoder

- **Decoded-glyph cache.** It has 256 entries and is two-way set
  associative, with round-robin replacement.
  - **Key:** the code point, with bit 16 set for bold.
  - **Location:** DRAM.
  - **Filling:** lazy, so the first frame warms it.
  - **On a hit:** the glyph is copied as whole 32-bit words.
- **Row cache.** `build_row_cache()` in the display component asks for
  each cell's glyph once per character row, not once per pixel line.
  The tall fonts render a row in two bands, and the second band reuses
  the first band's work.

The sizing argument and the measurements for both caches are in
[ARCHITECTURE.md](ARCHITECTURE.md#glyph-tables--the-row-cache--compressed-tables-decode-once-per-row)
and [performance.md](performance.md).

### Sprite slots

Code points U+E000–U+E007, in the Private Use Area (PUA), are 8 sprite
slots for pixel-level UI drawing.
- **Storage:** they decode from double-buffered RAM, not from the
  tables.
- **Bold:** they are never smeared.
- **Speed:** a normal glyph pays only one range check on a cache miss
  for them.
- **Updates:** `font_sprite_set()` invalidates the slot's cache entries.

## Generating the tables

`python tools/gen_terminus.py` regenerates all three sizes. Name sizes
on the command line to regenerate only those. `--src` points it at a
local copy of the source release.

What the generator does:
1. **Fetches the source:** downloads the pinned Terminus release once and
   caches it under `tools/.cache/`.
2. **Merges the deck's symbols:** adds the 15 drawings from
   `tui_symbols.json`. It rejects a drawing that collides with a
   Terminus glyph or has the wrong size.
3. **Encodes:** crop, dedup, palette, run-length coding and range
   merging, as above.
4. **Self-verifies:** decodes every code point with a Python copy of the
   C decoder and compares it with the source cells, '?' gaps included.
5. **Checks the bold count:** fails if the bold exception count is not
   150 / 67 / 56. Update those counts when the Terminus version changes.
6. **Writes the files:** one `.c` file per size, with the size
   statistics in its header.

Do not edit the generated arrays by hand. A palette change can renumber
existing records even when no pixel changes.

**Why commit generated sources:** an earlier pipeline committed binary
files and turned them into `.c` at build time. That added a build step,
a container format and a second tool, for no benefit. Regeneration is
rare (a Terminus version bump or a coverage change), so the repo commits
what the compiler reads.

## Tests

The `tests/font` suite builds on a PC with any C compiler.
- **Terminus glyphs:** it decodes every code point of every size,
  regular and bold, and compares a CRC (cyclic redundancy check) of the
  decoded rows with golden values. The golden values were captured from
  the original uncompressed tables.
- **The 15 symbols:** they have their own golden CRCs, kept in
  `tui_symbols_golden.h`.

None of these references comes from the compressor, so a regeneration
that changes any pixel fails the tests.

## Limits

These are the format's limits. Any of them would need a "v2".

- **Code points:** 16-bit, BMP only.
- **Pool size:** 65,534 B per face.
- **Glyph size:** 16 pixels wide at most (2-byte rows), and 16 rows at
  most at height 16 (the 4-bit `len` field).
- **Glyph width:** every glyph is one cell wide. There are no
  double-width glyphs.
- **Bold coverage:** only the three ranges above.
