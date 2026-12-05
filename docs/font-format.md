# Font tables: format and decoder

This note explains how the deck stores and draws its bitmap font, format
"v2". It is the byte-level spec: `components/font/terminus_font.h`
declares the structures and points here.

- **The code:** `tools/gen_terminus.py` writes the tables, and
  `components/font/font_renderer.c` decodes them. The generator's
  self-check and the `tests/font` golden checksums keep the two in step.
- **Glyph sources and the 17 original symbols:**
  [`components/font/README.md`](../components/font/README.md).
- **Why the render caches are sized as they are:**
  [ARCHITECTURE.md § Glyph tables & the row cache](ARCHITECTURE.md#glyph-tables--the-row-cache--compressed-tables-decode-once-per-row).

Units: 1 KB = 1,024 B.

## Summary

- **Source:** the Terminus font, version 4.49.1, in three sizes: 8×16,
  10×20 and 12×24. Each size has a regular face and a bold face.
- **Format "v2".** These steps shrink each table:
  1. **Crop:** empty rows above and below each glyph are dropped.
  2. **Dedup:** identical cropped glyphs are stored once; a repeat is a
     3-byte alias.
  3. **Run-length encoding (RLE):** rows are run-length coded,
     PackBits-style.
  4. **Row palette:** at 10×20 and 12×24, common 16-bit rows become 1-byte
     indices into a shared palette.
  5. **Braille by rule:** the 256 braille patterns are drawn from five
     numbers per size, not stored.
  6. **Compact index:** a 16-bit anchor per 8 glyphs plus a 1-byte offset
     per glyph, instead of a 16-bit offset per glyph.
- **Bold is mostly computed.** A bold glyph is the regular glyph smeared
  sideways by one pixel, left or right as chosen per glyph. Only the
  glyphs where neither direction gives the real bold glyph are stored.
- **Result:** 12,090 / 14,203 / 15,646 B per size, against 31,160 /
  76,864 / 92,088 B uncompressed. That is 61% / 82% / 83% smaller.
  Format v1, before it, took 17,433 / 19,500 / 21,154 B.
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
               font_init():  copy selected size into DRAM   (boot)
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
| Regular glyphs | 1,373 | 1,373 | 1,373 |
| of which braille, drawn by rule | 256 | 256 | 256 |
| of which in the tables, in 89 ranges | 1,117 | 1,117 | 1,117 |
| Code points that map to '?' (range gaps) | 117 | 117 | 117 |
| Slots (regular + stored bold) | 1,314 (1,234 + 80) | 1,283 (1,234 + 49) | 1,264 (1,234 + 30) |
| Directory | 360 B | 360 B | 360 B |
| Index: anchors | 330 B | 322 B | 316 B |
| Index: deltas | 1,314 B | 1,283 B | 1,264 B |
| Pool | 9,957 B | 11,599 B | 13,067 B |
| of which aliases | 126 × 3 B | 136 × 3 B | 123 × 3 B |
| Row palette | — | 510 B | 510 B |
| Bold ranges and bitmaps | 129 B | 129 B | 129 B |
| **Total, copied to DRAM at boot** | **12,090 B** | **14,203 B** | **15,646 B** |
| Format v1, for comparison | 17,433 B | 19,500 B | 21,154 B |
| Uncompressed (flat row tables) | 31,160 B | 76,864 B | 92,088 B |

The 1,373 regular glyphs are 1,356 from Terminus plus the deck's 17
original symbols. The bold face covers 415 code points.

The v2 decoder takes 288 B more internal RAM than v1's, measured as the
shift of the heap start in a device build. The net saving is about
5.0 / 5.0 / 5.2 KB of internal RAM.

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

### Finding a glyph: directory, slots and index

Every glyph in the tables has a **slot**: first one per code point in a
range, then one per stored bold glyph.

- **Directory:** a sorted array of `{first, base}` pairs, 4 bytes each,
  plus an end entry. Range *i* starts at code point `first`, and its
  first slot is `base`. Its length is the next entry's `base` minus its
  own.
  - The generator merges two runs of code points when the gap between
    them is 3 code points or fewer. The gap code points get empty slots,
    which draw '?'. These are the 117 gap code points in the table
    above; each costs one byte, against 4 bytes for a directory entry.
- **Index:** a 16-bit `anchor` per block of 8 slots, holding a pool
  offset, and a 1-byte `delta` per slot. The slot's record starts at
  `pool + anchor[slot / 8] + delta`.
  - A delta of `0xFF` marks an empty slot.
  - The generator lays out the pool in slot order and checks that each
    block of 8 records fits in 254 bytes.

Lookup:
1. U+2800–U+28FF go to the braille rule, below.
2. A binary search over the directory finds the code point's slot.
3. The index gives the slot's record.
4. A code point outside every range, or in an empty slot, decodes as '?'.

Code points are 16-bit, so only the Basic Multilingual Plane (BMP, the
first 65,536 code points) can be stored.

**Aliases:** when a glyph repeats one already in the pool, its slot
holds a 3-byte alias instead of a second copy: `0xFE`, then the 16-bit
little-endian pool offset of the real record. Records of 3 bytes or less
are copied instead, since an alias would not be smaller. The first byte
`0xFF` is reserved for a future record kind. Neither value can start a
plain record.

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

**Dedup:** records are keyed on (`start`, `len`, cropped rows). Two
slots whose glyphs look the same share one record, through an alias.

### Row palette (10×20 and 12×24 only)

- **What it holds:** the 255 most frequent rows, counted over the
  unique records, regular and bold.
- **Who uses it:** the regular face and the bold face share one palette
  per size.
- **Size:** 255 entries × 2 B = 510 B.

At 8×16 a raw row is 1 byte already, so there is no palette.

### Braille

The 256 braille patterns, U+2800–U+28FF, are not stored. Each size
carries a rule of five numbers, found by the generator from the
Terminus glyphs:

| | 8×16 | 10×20 | 12×24 |
|---|---|---|---|
| First dot row | 1 | 1 | 1 |
| Rows from one dot row to the next | 4 | 5 | 6 |
| Dot height in rows | 2 | 2 | 3 |
| Left-column mask | 0x40 | 0x080 | 0x200 |
| Right-column mask | 0x04 | 0x004 | 0x008 |

Dots 1, 2, 3 and 7 are the left column, top to bottom; dots 4, 5, 6 and
8 the right. Code point U+2800 + *n* sets dot *k* when bit *k − 1* of
*n* is set.

The generator draws all 256 patterns from the rule and compares them
with the Terminus glyphs. If any differ, it keeps braille in the tables
and sets the dot height to 0, which turns the rule off.

### Bold

Bold is drawn by "smearing": OR-ing each row with a copy of itself
shifted by one pixel. No pixel carries from one row to the next.
- **Left:** `row | row << 1`.
- **Right:** `row | row >> 1`.

Each size has a default direction, `smear_left`: left at 8×16, right at
10×20 and 12×24.

The bold face covers three ranges: ASCII, Latin-1 plus Latin
Extended-A, and basic Cyrillic (U+0400–U+045F). Numbering their code
points 0 to 414, two bitmaps of 415 bits say what to do with each:

| `bold_exc` bit | `bold_opp` bit | Bold glyph |
|---|---|---|
| 0 | 0 | the regular glyph, smeared the default way |
| 0 | 1 | the regular glyph, smeared the other way |
| 1 | — | stored, in a slot after the regular slots |

A stored glyph's slot is `bold_base` plus the number of set `bold_exc`
bits before it. To count them quickly, `bold_rank` holds the count
before each 32-bit word, and the decoder counts the bits within the
word.

The generator compares each glyph with the real Terminus bold glyph:

| | 8×16 | 10×20 | 12×24 |
|---|---|---|---|
| Smeared the default way | 265 | 348 | 359 |
| Smeared the other way | 70 | 18 | 26 |
| Stored | 80 | 49 | 30 |

When the bold source lacks a glyph, the regular glyph counts as the true
bold form, so it is stored too (usually as an alias) if smearing changes
it.

Bold text outside the three ranges shows the regular glyph, unsmeared.
That includes braille and the deck's 17 symbols.

**Bold switched off.** With `CYBERDECK_FONT_BOLD` off, the bold ranges
and bitmaps are compiled out. The stored bold glyphs stay in the shared
pool, so the option now saves only about 130 B of DRAM.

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
- **Body:** `00 05 83 00 00 0D 84 00`, which is literal palette[5],
  repeat-5 palette[0], literal palette[13], repeat-6 palette[0].

That is 10 bytes against 40 flat. The palette indices are a snapshot of
the Terminus 4.49.1 tables: a regeneration can renumber them without
changing any pixel.

## At run time

### Boot copy

`font_init()` runs once per boot, so changing the font size needs a
reboot.

For the selected size, it copies every array into one block of internal
DRAM: directory, index, pool, palette, bold ranges and bitmaps. It then
points a DRAM copy of the size's `FontTables` at that block. The other
sizes stay in flash and are not touched. The simulator does the same
copy, so the host tests cover it.

**Why copy:** the render ISR has to keep running while a flash write has
the flash cache disabled.

**If DRAM runs out:** the copy is all or nothing. The tables stay in
flash and still render, except during a flash write.

### Decode

The decode path is in instruction RAM (IRAM) and safe to call from the
ISR. It calls nothing outside IRAM, except `memset` in ROM. The font
component is compiled with `-O2`, against the project's `-Os`, which
roughly halves decode time.

To decode a regular glyph:
1. Zero the output.
2. For braille, draw the dots and stop.
3. Find the slot, then follow the index and any alias to the record.
4. Expand the record's rows into the output.

For a bold glyph, check the two bitmaps. Either decode the stored glyph,
or decode the regular glyph and smear it. The smear runs as SWAR (SIMD
within a register): 4 rows at a time at 8×16, 2 rows at a time at the
larger sizes.

**Speed:** compared with v1, a lookup adds two loads (anchor and delta)
and a byte check for an alias, and a bold glyph adds a bit count.
Braille gets faster. None of this has been measured on the device yet.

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
3. **Encodes:** braille rule, crop, dedup, palette, run-length coding,
   range merging, slot layout and bold bitmaps, as above.
4. **Self-verifies:** decodes every code point from the emitted arrays
   with a Python copy of the C decoder, and compares it with the source
   cells. That covers '?' gaps, braille and all 415 bold code points.
5. **Checks the bold count:** fails if the stored bold count is not
   80 / 49 / 30. Update those counts when the Terminus version changes.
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
- **The 17 symbols:** they have their own golden CRCs, kept in
  `tui_symbols_golden.h`.

None of these references comes from the compressor, so a regeneration
that changes any pixel fails the tests.

## Limits

These are the format's limits. Any of them would need a new version.

- **Code points:** 16-bit, BMP only.
- **Pool size:** 65,535 B per size.
- **Index:** the records of any 8 consecutive slots must fit in 254 B.
  The largest records today are far below that.
- **Glyph size:** 16 pixels wide at most (2-byte rows), and 16 rows at
  most at height 16 (the 4-bit `len` field).
- **Glyph width:** every glyph is one cell wide. There are no
  double-width glyphs.
- **Bold coverage:** only the three ranges above, at most 255 stored
  bold glyphs.
