#!/usr/bin/env python3
"""gen_wcwidth.py -- generate tsm's character width table from pinned Unicode data.

Rules follow glibc's wcwidth() (localedata/unicode-gen/utf8_gen.py), so the
deck counts columns the way Linux hosts do:

  0  general category Mn, Me or Cf, except U+00AD SOFT HYPHEN and the
     Prepended_Concatenation_Mark characters; assigned Hangul medial vowels
     and final consonants (U+1160..U+11FF, U+D7B0..U+D7FF); U+200B.
  2  East_Asian_Width W or F, plus U+3248..U+324F and U+4DC0..U+4DFF as
     glibc has them. Unassigned code points that EastAsianWidth.txt
     defaults to W (@missing lines) are 2 as well: glibc says -1 there, and
     a newer host that knows the character says 2.
  1  everything else: Ambiguous, Private Use, other unassigned.

Width 0 wins over width 2. Controls never reach the table.

The script downloads the UCD files once into tools/.cache/ and writes
components/tsm/src/wcwidth_table.h. Developers commit the output; the build
does not run this script.

Encoding (decoder: components/tsm/src/wcwidth.c):
  s_wcw_plain  one bit per 64-code-point page of the BMP: set when the whole
               page has width 1, so common text skips the search.
  s_wcw_wide   the same for pages that are wholly width 2 (CJK, Hangul).
  s_wcw_runs   the runs of width 0 or 2 in code point order, each as two
               LEB128 varints: the gap from the end of the previous run,
               then (length - 1) << 1 | (width == 2).
  s_wcw_index  one entry per BLOCK runs: the code point the block's first
               gap counts from (bits 31..11) and its byte offset (10..0).
The script decodes its own output back to the runs before writing, and
emits a checksum of every code point's width for the host test.

Usage:
    python gen_wcwidth.py                    # pinned version, cached download.
    python gen_wcwidth.py --unicode 13.0.0   # another version (for checks).
    python gen_wcwidth.py --dump FILE        # also write "cp width" lines for
                                             # every code point with width != 1.
"""

import argparse
import re
import sys
import urllib.request
from pathlib import Path

UNICODE_VERSION = "16.0.0"
UCD_URL = "https://www.unicode.org/Public/{ver}/ucd/{path}"
FILES = {"eaw": "EastAsianWidth.txt",
         "gc": "extracted/DerivedGeneralCategory.txt",
         "props": "PropList.txt"}

REPO_ROOT = Path(__file__).resolve().parent.parent
CACHE_DIR = Path(__file__).resolve().parent / ".cache"
OUT_PATH = REPO_ROOT / "components" / "tsm" / "src" / "wcwidth_table.h"

MAX_CP = 0x10FFFF
BLOCK = 16                        # runs per index entry
PAGE = 64                         # code points per s_wcw_plain bit


def fetch(ver, path):
    local = CACHE_DIR / f"ucd-{ver}" / path
    if not local.exists():
        local.parent.mkdir(parents=True, exist_ok=True)
        url = UCD_URL.format(ver=ver, path=path)
        print(f"downloading {url}", file=sys.stderr)
        with urllib.request.urlopen(url, timeout=60) as r:
            local.write_bytes(r.read())
    return local.read_text(encoding="utf-8")


LINE = re.compile(r"^([0-9A-F]{4,6})(?:\.\.([0-9A-F]{4,6}))?\s*;\s*(\w+)")
MISSING = re.compile(r"^#\s*@missing:\s*([0-9A-F]{4,6})\.\.([0-9A-F]{4,6})\s*;\s*(\w+)")


def ranges(text, with_missing=False):
    """Yield (lo, hi, value); @missing defaults first, so explicit lines win."""
    missing, explicit = [], []
    for line in text.splitlines():
        m = MISSING.match(line) if with_missing else None
        if m:
            missing.append((int(m[1], 16), int(m[2], 16), m[3]))
            continue
        m = LINE.match(line)
        if m:
            lo = int(m[1], 16)
            hi = int(m[2], 16) if m[2] else lo
            explicit.append((lo, hi, m[3]))
    return missing + explicit


def widths(ver):
    w = bytearray([1]) * (MAX_CP + 1)
    for lo, hi, v in ranges(fetch(ver, FILES["eaw"]), with_missing=True):
        val = 2 if v in ("W", "F") else 1
        w[lo:hi + 1] = bytes([val]) * (hi - lo + 1)
    for lo, hi in ((0x3248, 0x324F), (0x4DC0, 0x4DFF)):
        w[lo:hi + 1] = bytes([2]) * (hi - lo + 1)
    assigned = bytearray(MAX_CP + 1)
    for lo, hi, v in ranges(fetch(ver, FILES["gc"])):
        if v != "Cn":
            assigned[lo:hi + 1] = bytes([1]) * (hi - lo + 1)
        if v in ("Mn", "Me", "Cf"):
            w[lo:hi + 1] = bytes(hi - lo + 1)
    for lo, hi, v in ranges(fetch(ver, FILES["props"])):
        if v == "Prepended_Concatenation_Mark":
            w[lo:hi + 1] = bytes([1]) * (hi - lo + 1)
    w[0x00AD] = 1
    for lo, hi in ((0x1160, 0x11FF), (0xD7B0, 0xD7FF), (0x200B, 0x200B)):
        for cp in range(lo, hi + 1):
            if assigned[cp]:
                w[cp] = 0
    return w


def runs(w):
    """Maximal runs of width 0 or 2."""
    out = []
    cp = 0
    while cp <= MAX_CP:
        v = w[cp]
        if v == 1:
            cp += 1
            continue
        lo = cp
        while cp <= MAX_CP and w[cp] == v:
            cp += 1
        out.append((lo, cp - 1, v))
    return out


def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return out


def encode(entries):
    stream, index, cursor = bytearray(), [], 0
    for i, (lo, hi, v) in enumerate(entries):
        if i % BLOCK == 0:
            assert len(stream) < 1 << 11, "offset field too small"
            index.append(cursor << 11 | len(stream))
        stream += varint(lo - cursor)
        stream += varint((hi - lo) << 1 | (1 if v == 2 else 0))
        cursor = hi + 1
    return stream, index


def decode(stream, index):
    """Inverse of encode(), as the C decoder walks it."""
    out, pos, cursor = [], 0, 0
    while pos < len(stream):
        if len(out) % BLOCK == 0:
            assert index[len(out) // BLOCK] == cursor << 11 | pos, "bad index"
        vals = []
        for _ in range(2):
            n, shift = 0, 0
            while True:
                b = stream[pos]
                pos += 1
                n |= (b & 0x7F) << shift
                shift += 7
                if not b & 0x80:
                    break
            vals.append(n)
        lo = cursor + vals[0]
        hi = lo + (vals[1] >> 1)
        out.append((lo, hi, 2 if vals[1] & 1 else 0))
        cursor = hi + 1
    return out


def uniform_pages(w, width):
    bits = [0] * (0x10000 // PAGE // 32)
    for page in range(0x10000 // PAGE):
        if all(x == width for x in w[page * PAGE:(page + 1) * PAGE]):
            bits[page // 32] |= 1 << (page % 32)
    return bits


def checksum(w):
    """FNV-1a over the width of every code point 0..U+10FFFF."""
    h = 0x811C9DC5
    for x in w:
        h = ((h ^ x) * 0x01000193) & 0xFFFFFFFF
    return h


def rows(values, fmt, per):
    return "\n".join("    " + ", ".join(fmt.format(x) for x in values[i:i + per]) + ","
                     for i in range(0, len(values), per))


def emit(ver, entries, w):
    stream, index = encode(entries)
    assert decode(stream, index) == entries, "encoding does not round-trip"
    plain, wide = uniform_pages(w, 1), uniform_pages(w, 2)
    text = (
        "/* Generated by tools/gen_wcwidth.py from Unicode "
        f"{ver} -- do not edit. */\n"
        "/* Encoding: see the docstring of tools/gen_wcwidth.py. */\n"
        "#pragma once\n\n"
        "#include <stdint.h>\n\n"
        f'#define TSM_WCWIDTH_UNICODE "{ver}"\n'
        f"#define TSM_WCWIDTH_FIRST   0x{entries[0][0]:04X}u\n"
        f"#define TSM_WCWIDTH_BLOCK   {BLOCK}\n"
        f"#define TSM_WCWIDTH_PAGE    {PAGE}\n"
        f"#define TSM_WCWIDTH_CHECK   0x{checksum(w):08X}u\n\n"
        "#ifndef TSM_WCWIDTH_MACROS_ONLY\n"
        f"static const uint32_t s_wcw_plain[{len(plain)}] = {{\n"
        + rows(plain, "0x{:08X}u", 6) + "\n};\n\n"
        f"static const uint32_t s_wcw_wide[{len(wide)}] = {{\n"
        + rows(wide, "0x{:08X}u", 6) + "\n};\n\n"
        f"static const uint32_t s_wcw_index[{len(index)}] = {{\n"
        + rows(index, "0x{:08X}u", 6) + "\n};\n\n"
        f"static const uint8_t s_wcw_runs[{len(stream)}] = {{\n"
        + rows(list(stream), "0x{:02X}", 12) + "\n};\n"
        "#endif\n")
    size = 8 * len(plain) + 4 * len(index) + len(stream)
    return text, f"{len(entries)} runs, {size} B ({8 * len(plain)} pages, " \
                 f"{4 * len(index)} index, {len(stream)} runs)"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--unicode", default=UNICODE_VERSION)
    ap.add_argument("--out", type=Path, default=OUT_PATH)
    ap.add_argument("--dump", type=Path)
    args = ap.parse_args()

    w = widths(args.unicode)
    entries = runs(w)
    text, summary = emit(args.unicode, entries, w)
    args.out.write_text(text, encoding="utf-8", newline="\n")
    print(f"{args.out}: {summary}", file=sys.stderr)
    if args.dump:
        with open(args.dump, "w", encoding="ascii", newline="\n") as f:
            for cp in range(MAX_CP + 1):
                if 0xD800 <= cp <= 0xDFFF:
                    continue
                if w[cp] != 1:
                    f.write(f"{cp:X} {w[cp]}\n")


if __name__ == "__main__":
    main()
