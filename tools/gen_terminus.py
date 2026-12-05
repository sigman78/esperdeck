#!/usr/bin/env python3
"""gen_terminus.py -- generate the compressed glyph tables that ship in components/font.

The script fetches the upstream Terminus Font release (BDF sources),
caching the download once in tools/.cache/. It compresses each size with
format "v2": braille by rule, then crop, dedup (aliases), PackBits and a
row palette, behind a directory and an anchor + delta slot index (spec
in components/font/terminus_font.h, walkthrough in docs/font-format.md).
It self-verifies the emitted arrays: every codepoint must decode
pixel-exact against the BDF cells. Finally, it emits one .c translation
unit per size into components/font/. Developers commit the emitted files
to the repo; the build performs no generation step.

Coverage: the regular face carries the full Terminus repertoire (1356
glyphs) plus 15 original Esperdeck symbols from components/font/tui_symbols.json.
The script merges adjacent codepoint ranges whose gap is 3
codepoints or less. The gap codepoints get empty slots, which draw '?'.

The bold face covers BOLD_SUBSET only. A codepoint is computed at decode
time when smearing the regular glyph one pixel, in the size's default
direction or the opposite one, reproduces its true bold bitmap; two
bitmaps record which. Only the rest store a record.

Usage:
    python gen_terminus.py                  # all sizes, cached download.
    python gen_terminus.py 8x16 12x24       # only these sizes.
    python gen_terminus.py --src PATH       # local terminus dir or .tar.gz.
    python gen_terminus.py --out DIR        # default: components/font.
"""

import argparse
import json
import struct
import sys
import tarfile
import urllib.request
from collections import Counter
from pathlib import Path

TERMINUS_VERSION = "4.49.1"
TERMINUS_URL = ("https://sourceforge.net/projects/terminus-font/files/"
                "terminus-font-{major}/terminus-font-{ver}.tar.gz/download")

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT = REPO_ROOT / "components" / "font"
CACHE_DIR = Path(__file__).resolve().parent / ".cache"
SYMBOLS_PATH = DEFAULT_OUT / "tui_symbols.json"

#           WxH:   (normal BDF,     bold BDF)
SIZES = {(8, 16):  ("ter-u16n.bdf", "ter-u16b.bdf"),
         (10, 20): ("ter-u20n.bdf", "ter-u20b.bdf"),
         (12, 24): ("ter-u24n.bdf", "ter-u24b.bdf")}

# Bold coverage -- subset "A": the scripts a terminal actually bolds.
# Codepoints outside this fall back to the normal glyph, unsmeared.
BOLD_SUBSET = [
    (0x0020, 0x007E),   # ASCII
    (0x00A0, 0x017F),   # Latin-1 supplement + Extended-A
    (0x0400, 0x045F),   # Cyrillic (basic Russian + extensions)
]

# A gap codepoint costs one delta byte; a directory entry costs 4 B.
MAX_MERGE_GAP = 3

BRAILLE_LO = 0x2800     # U+2800..28FF are drawn by a rule, not stored
SLOT_BLOCK = 8          # slots per 16-bit anchor in the index
SLOT_EMPTY = 0xFF       # delta value: no glyph here, draw '?'
REC_ALIAS = 0xFE        # record tag: u16 pool offset of the real record follows
REC_RESERVED = 0xFF     # record tag kept free for a later record kind

# Consistency check pinned to TERMINUS_VERSION -- update these counts (from
# the tool's own report) when bumping the version.
EXPECTED_BOLD_EXCEPTIONS = {8: 80, 10: 49, 12: 30}


def fetch_bdfs(src):
    """Return a dir containing the six ter-u{16,20,24}{n,b}.bdf files.

    src == None: download the pinned release into tools/.cache/ (once).
    src == dir:  use its BDFs directly (release checkout or extracted tree).
    src == .tar.gz: extract the needed BDFs into the cache."""
    wanted = [f for pair in SIZES.values() for f in pair]

    def bdf_dir_ok(d):
        return all((d / f).is_file() for f in wanted)

    if src is not None:
        src = Path(src)
        if src.is_dir():
            if bdf_dir_ok(src):
                return src
            sub = src / f"terminus-font-{TERMINUS_VERSION}"
            if sub.is_dir() and bdf_dir_ok(sub):
                return sub
            sys.exit(f"{src}: missing one of {', '.join(wanted)}")
        if not src.is_file():
            sys.exit(f"{src}: no such file or directory")
        tarball = src
    else:
        CACHE_DIR.mkdir(exist_ok=True)
        (CACHE_DIR / ".gitignore").write_text("*\n")
        tarball = CACHE_DIR / f"terminus-font-{TERMINUS_VERSION}.tar.gz"
        if not tarball.is_file():
            url = TERMINUS_URL.format(
                major=".".join(TERMINUS_VERSION.split(".")[:2]),
                ver=TERMINUS_VERSION)
            print(f"downloading {url}")
            req = urllib.request.Request(url, headers={"User-Agent": "gen_terminus"})
            with urllib.request.urlopen(req) as r:
                data = r.read()
            tarball.write_bytes(data)
            print(f"  -> {tarball} ({len(data)} bytes)")

    out = CACHE_DIR / f"terminus-font-{TERMINUS_VERSION}"
    if bdf_dir_ok(out):
        return out
    out.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tarball, "r:gz") as tf:
        for m in tf.getmembers():
            name = Path(m.name).name
            if name in wanted and m.isfile():
                (out / name).write_bytes(tf.extractfile(m).read())
    if not bdf_dir_ok(out):
        sys.exit(f"{tarball}: does not contain all of {', '.join(wanted)}")
    return out


def add_tui_symbols(normal, width, height, path=SYMBOLS_PATH):
    """Merge full-cell symbol drawings without replacing upstream glyphs."""
    size = f"{width}x{height}"
    glyphs = json.loads(Path(path).read_text(encoding="utf-8"))["glyphs"]
    merged = dict(normal)
    for key, glyph in glyphs.items():
        cp = int(key, 16)
        if not 0 <= cp <= 0xFFFF or cp in merged:
            raise ValueError(f"{path}: invalid or duplicate codepoint U+{cp:04X}")
        rows = glyph.get(size, [])
        if len(rows) != height or any(
                len(row) != width or set(row) - {".", "#"} for row in rows):
            raise ValueError(f"{path}: U+{cp:04X} needs {height} rows of {width} pixels")
        merged[cp] = [int(row.replace(".", "0").replace("#", "1"), 2) for row in rows]
    return merged


def parse_bdf(path):
    """Return (width, height, {codepoint: [row_int; height]})."""
    fbb = None                      # (w, h, xoff, yoff)
    glyphs = {}
    cp = None
    bbx = None
    rows = None
    in_bitmap = False

    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("FONTBOUNDINGBOX"):
            _, w, h, xo, yo = line.split()
            fbb = (int(w), int(h), int(xo), int(yo))
        elif line.startswith("STARTCHAR"):
            cp, bbx, rows, in_bitmap = None, None, [], False
        elif line.startswith("ENCODING"):
            cp = int(line.split()[1])
        elif line.startswith("BBX"):
            _, bw, bh, bx, by = line.split()
            bbx = (int(bw), int(bh), int(bx), int(by))
        elif line.startswith("BITMAP"):
            in_bitmap = True
        elif line.startswith("ENDCHAR"):
            if cp is not None and 0 <= cp <= 0xFFFF:
                glyphs[cp] = compose_cell(fbb, bbx, rows, cp)
            in_bitmap = False
        elif in_bitmap:
            rows.append(line.strip())

    if fbb is None:
        sys.exit("no FONTBOUNDINGBOX in BDF")
    return fbb[0], fbb[1], glyphs


def compose_cell(fbb, bbx, hexrows, cp):
    """Place a BBX-cropped bitmap into the full font cell, right-aligned."""
    fw, fh, fxo, fyo = fbb
    bw, bh, bx, by = bbx
    start_row = (fh + fyo) - (bh + by)
    x_off = bx - fxo
    cell = [0] * fh
    mask = (1 << fw) - 1
    for i, hx in enumerate(hexrows):
        raw = int(hx, 16)
        bits = raw >> (len(hx) * 4 - bw)          # right-align bw bits
        shift = fw - x_off - bw
        val = bits << shift if shift >= 0 else bits >> -shift
        r = start_row + i
        if not 0 <= r < fh:
            if bits:
                print(f"warn: U+{cp:04X} row {r} clipped (set bits outside cell)")
            continue
        if val & ~mask:
            print(f"warn: U+{cp:04X} bits clipped horizontally")
        cell[r] = val & mask
    return cell


def contiguous_ranges(cps):
    cps = sorted(cps)
    out = []
    run = [cps[0], cps[0]]
    for c in cps[1:]:
        if c == run[1] + 1:
            run[1] = c
        else:
            out.append(tuple(run))
            run = [c, c]
    out.append(tuple(run))
    return out


def merge_ranges(ranges, max_gap=MAX_MERGE_GAP):
    ranges = sorted(ranges)
    merged = [list(ranges[0])]
    for lo, hi in ranges[1:]:
        gap = lo - merged[-1][1] - 1
        if gap <= max_gap:
            merged[-1][1] = hi
        else:
            merged.append([lo, hi])
    return [tuple(r) for r in merged]


def bold_ranges_for(font_cps):
    """BOLD_SUBSET clipped to the codepoints the regular font covers."""
    out = []
    for lo, hi in BOLD_SUBSET:
        covered = [c for c in range(lo, hi + 1) if c in font_cps]
        if covered:
            out.extend(contiguous_ranges(covered))
    return out


def crop(rows, height):
    """(start, len, cropped_row_tuple). All-blank: start=0.
    h==16 forces len=1 with a single encoded 0x00 row (the 4-bit len field
    can't express 0); h>16 uses len=0 (no body) for a true blank record."""
    idxs = [i for i, v in enumerate(rows) if v != 0]
    if not idxs:
        return (0, 1, (0,)) if height == 16 else (0, 0, ())
    s, e = idxs[0], idxs[-1]
    return (s, e - s + 1, tuple(rows[s:e + 1]))


def packbits_encode(rows, scost, emit_symbol):
    """Optimal literal/repeat PackBits partition via O(n^2) DP.
    Returns the encoded body bytes (bytearray)."""
    n = len(rows)
    if n == 0:
        return bytearray()
    INF = float("inf")
    dp = [INF] * (n + 1)
    dp[0] = 0
    choice = [None] * (n + 1)
    for i in range(n):
        if dp[i] == INF:
            continue
        base = dp[i] + 1
        # literal runs: length 1..128
        run_cost = 0
        for L in range(1, min(128, n - i) + 1):
            run_cost += scost(rows[i + L - 1])
            total = base + run_cost
            j = i + L
            if total < dp[j]:
                dp[j] = total
                choice[j] = ("lit", i, L)
        # repeat runs: length 2..129, constant symbol
        max_run = 1
        while max_run < min(129, n - i) and rows[i + max_run] == rows[i]:
            max_run += 1
        if max_run >= 2:
            rep_total = base + scost(rows[i])
            for RL in range(2, max_run + 1):
                j = i + RL
                if rep_total < dp[j]:
                    dp[j] = rep_total
                    choice[j] = ("rep", i, RL)
    # reconstruct
    segs = []
    j = n
    while j > 0:
        typ, i, L = choice[j]
        segs.append((typ, i, L))
        j = i
    segs.reverse()
    out = bytearray()
    for typ, i, L in segs:
        if typ == "lit":
            out.append(L - 1)
            for k in range(L):
                emit_symbol(out, rows[i + k])
        else:
            out.append(0x80 | (L - 2))
            emit_symbol(out, rows[i])
    return out


def lane_smear(rows, width, left):
    """Bold smear exactly as the C decoder does it: one pixel per row, no
    carry between rows, masked to the storage lane (8 or 16 bits), not to
    the glyph width."""
    lane = 0xFF if width <= 8 else 0xFFFF
    if left:
        return [(r | (r << 1)) & lane for r in rows]
    return [r | (r >> 1) for r in rows]


def braille_rows(bits, rule, height):
    """Draw braille pattern `bits` (U+2800 + bits) from the size's rule."""
    rows = [0] * height
    left = (bits & 7) | ((bits >> 3) & 8)       # dots 1, 2, 3, 7
    right = ((bits >> 3) & 7) | ((bits >> 4) & 8)  # dots 4, 5, 6, 8
    for i in range(4):
        m = ((rule["mask_l"] if (left >> i) & 1 else 0)
             | (rule["mask_r"] if (right >> i) & 1 else 0))
        if m:
            for k in range(rule["dot_h"]):
                rows[rule["row0"] + i * rule["pitch"] + k] |= m
    return rows


def braille_rule(normal, height):
    """The rule that draws all 256 braille glyphs, or None if the font has
    gaps or any glyph breaks the rule (they then stay in the tables)."""
    cps = range(BRAILLE_LO, BRAILLE_LO + 256)
    if any(cp not in normal for cp in cps):
        return None
    dot1, dot2, dot4 = normal[0x2801], normal[0x2802], normal[0x2808]
    ys1 = [y for y, r in enumerate(dot1) if r]
    ys2 = [y for y, r in enumerate(dot2) if r]
    if not ys1 or not ys2:
        return None
    rule = {"row0": ys1[0], "pitch": ys2[0] - ys1[0], "dot_h": len(ys1),
            "mask_l": dot1[ys1[0]], "mask_r": dot4[ys1[0]]}
    if rule["pitch"] <= 0 or rule["row0"] + 3 * rule["pitch"] + rule["dot_h"] > height:
        return None
    if any(braille_rows(cp - BRAILLE_LO, rule, height) != normal[cp] for cp in cps):
        return None
    return rule


def build_font_data(width, height, normal, real_bold):
    """normal: {cp: [row_int; height]} full regular coverage.
    real_bold: {cp: [row_int; height]} from the bold BDF; a cp absent there
    keeps its normal glyph as the true bold form."""
    rb = 1 if width <= 8 else 2
    font_cps = set(normal)

    braille = braille_rule(normal, height)
    if braille is None:
        print(f"warn: {width}x{height} braille does not follow the dot rule; "
              f"kept in the tables")
    table_cps = sorted(cp for cp in font_cps
                       if not (braille and BRAILLE_LO <= cp < BRAILLE_LO + 256))
    ranges = merge_ranges(contiguous_ranges(table_cps))
    slot_rows = [normal.get(cp) for lo, hi in ranges for cp in range(lo, hi + 1)]
    n_reg_slots = len(slot_rows)
    n_gaps = sum(1 for r in slot_rows if r is None)

    # --- bold: smear default way, smear opposite way, or store ---
    bold_ranges = bold_ranges_for(font_cps)
    assert len(bold_ranges) == 3, f"expected 3 bold ranges, got {bold_ranges}"
    bold_cps = [cp for lo, hi in bold_ranges for cp in range(lo, hi + 1)]
    smear_left = width == 8
    exc_bits, opp_bits = [], []
    for bit, cp in enumerate(bold_cps):
        true_bold = real_bold.get(cp, normal[cp])
        if lane_smear(normal[cp], width, smear_left) == true_bold:
            continue
        if lane_smear(normal[cp], width, not smear_left) == true_bold:
            opp_bits.append(bit)
        else:
            exc_bits.append(bit)
            slot_rows.append(true_bold)

    # --- shared row palette (rb==2 sizes only) ---
    stored = {crop(rows, height) for rows in slot_rows if rows is not None}
    palette, row_to_idx = [], {}
    if rb == 2:
        freq = Counter(row for rec in stored for row in rec[2])
        palette = sorted(freq, key=lambda r: (-freq[r], r))[:255]
        row_to_idx = {r: i for i, r in enumerate(palette)}

    def scost(sym):
        return 1 if rb == 1 or sym in row_to_idx else 3

    def emit_symbol(out, sym):
        if rb == 1:
            out.append(sym & 0xFF)
            return
        idx = row_to_idx.get(sym, 0xFF)
        out.append(idx)
        if idx == 0xFF:
            out.append(sym & 0xFF)
            out.append((sym >> 8) & 0xFF)

    encoded = {}

    def encode_record(rec):
        if rec not in encoded:
            start, ln, rows = rec
            if ln == 0:
                body = bytearray([0, 0])
            elif height == 16:
                body = bytearray([((start & 0xF) << 4) | ((ln - 1) & 0xF)])
                body += packbits_encode(list(rows), scost, emit_symbol)
            else:
                body = bytearray([start, ln]) + packbits_encode(list(rows), scost, emit_symbol)
            assert body[0] < REC_ALIAS, "record header collides with a record tag"
            encoded[rec] = bytes(body)
        return encoded[rec]

    # --- pool in slot order; a repeated glyph becomes an alias ---
    pool = bytearray()
    placed = {}
    offsets = []
    n_alias = 0
    for rows in slot_rows:
        offsets.append(len(pool))
        if rows is None:
            continue
        rec = crop(rows, height)
        body = encode_record(rec)
        if rec in placed and len(body) > 3:
            t = placed[rec]
            pool += bytes([REC_ALIAS, t & 0xFF, t >> 8])
            n_alias += 1
        else:
            placed.setdefault(rec, len(pool))
            pool += body
    if len(pool) > 0xFFFF:
        sys.exit(f"{width}x{height}: pool too large ({len(pool)} B)")

    anchors, delta = [], []
    for i, rows in enumerate(slot_rows):
        if i % SLOT_BLOCK == 0:
            anchors.append(offsets[i])
        if rows is None:
            delta.append(SLOT_EMPTY)
            continue
        d = offsets[i] - anchors[-1]
        if d >= SLOT_EMPTY:
            sys.exit(f"{width}x{height}: slot {i} is {d} B past its block anchor "
                     f"(limit {SLOT_EMPTY - 1}); shrink SLOT_BLOCK")
        delta.append(d)

    directory, base = [], 0
    for lo, hi in ranges:
        directory.append((lo, base))
        base += hi - lo + 1
    directory.append((0xFFFF, base))

    words = (len(bold_cps) + 31) // 32
    bold_exc, bold_opp = [0] * words, [0] * words
    for b in exc_bits:
        bold_exc[b >> 5] |= 1 << (b & 31)
    for b in opp_bits:
        bold_opp[b >> 5] |= 1 << (b & 31)
    bold_rank, acc = [], 0
    for w in bold_exc:
        bold_rank.append(acc)
        acc += bin(w).count("1")
    if bold_rank[-1] > 0xFF:
        sys.exit(f"{width}x{height}: bold rank overflows a byte")

    return {
        "width": width, "height": height, "rb": rb,
        "ranges": ranges, "directory": directory,
        "anchors": anchors, "delta": delta, "pool": bytes(pool),
        "palette": palette, "braille": braille,
        "n_glyphs": len(normal), "n_table_glyphs": len(table_cps),
        "n_gaps": n_gaps, "n_reg_slots": n_reg_slots, "n_alias": n_alias,
        "n_records": len(placed),
        "bold_ranges": [(lo, hi - lo + 1) for lo, hi in bold_ranges],
        "bold_exc": bold_exc, "bold_opp": bold_opp, "bold_rank": bold_rank,
        "n_bold_cps": len(bold_cps), "exception_count": len(exc_bits),
        "opposite_count": len(opp_bits), "smear_left": int(smear_left),
    }


# Self-verification decodes the emitted arrays exactly as font_renderer.c
# does and compares every codepoint against the source cells.

def decode_record(pool, offset, height, rb, palette):
    """Reimplementation of the record decoder (alias already followed)."""
    if height == 16:
        b0 = pool[offset]
        start = (b0 >> 4) & 0xF
        ln = (b0 & 0xF) + 1
        pos = offset + 1
    else:
        start = pool[offset]
        ln = pool[offset + 1]
        pos = offset + 2
        if ln == 0:
            return [0] * height

    def symbol():
        nonlocal pos
        if rb == 1:
            pos += 1
            return pool[pos - 1]
        pidx = pool[pos]
        pos += 1
        if pidx == 0xFF:
            pos += 2
            return pool[pos - 2] | (pool[pos - 1] << 8)
        return palette[pidx]

    body = []
    while len(body) < ln:
        c = pool[pos]
        pos += 1
        if c < 0x80:
            body += [symbol() for _ in range(c + 1)]
        else:
            body += [symbol()] * ((c & 0x7F) + 2)
    assert len(body) == ln, f"packbits overrun at offset {offset}"
    rows = [0] * height
    rows[start:start + ln] = body
    return rows


def slot_offset(data, slot):
    d = data["delta"][slot]
    if d == SLOT_EMPTY:
        return None
    pool = data["pool"]
    off = data["anchors"][slot // SLOT_BLOCK] + d
    if pool[off] == REC_ALIAS:
        off = pool[off + 1] | (pool[off + 2] << 8)
        assert pool[off] < REC_ALIAS, "alias points at another tag"
    return off


def lookup_slot(data, cp):
    d = data["directory"]
    lo, hi = 0, len(d) - 2
    while lo <= hi:
        mid = (lo + hi) >> 1
        first, base = d[mid]
        if cp < first:
            hi = mid - 1
        elif cp - first >= d[mid + 1][1] - base:
            lo = mid + 1
        else:
            return base + cp - first
    return None


def decode_regular(data, cp):
    h, rb, pal = data["height"], data["rb"], data["palette"]
    if data["braille"] and BRAILLE_LO <= cp < BRAILLE_LO + 256:
        return braille_rows(cp - BRAILLE_LO, data["braille"], h)
    slot = lookup_slot(data, cp)
    off = slot_offset(data, slot) if slot is not None else None
    if off is None:
        q = lookup_slot(data, 0x3F)
        off = slot_offset(data, q) if q is not None else None
        if off is None:
            return [0] * h
    return decode_record(data["pool"], off, h, rb, pal)


def decode_glyph(data, cp, bold):
    if bold:
        base = 0
        for first, count in data["bold_ranges"]:
            d = cp - first
            if 0 <= d < count:
                bit = base + d
                w, m = bit >> 5, 1 << (bit & 31)
                if data["bold_exc"][w] & m:
                    slot = (data["n_reg_slots"] + data["bold_rank"][w]
                            + bin(data["bold_exc"][w] & (m - 1)).count("1"))
                    return decode_record(data["pool"], slot_offset(data, slot),
                                         data["height"], data["rb"], data["palette"])
                left = data["smear_left"] ^ (1 if data["bold_opp"][w] & m else 0)
                return lane_smear(decode_regular(data, cp), data["width"], left)
            base += count
    return decode_regular(data, cp)


def verify_data(data, normal, real_bold):
    width, height = data["width"], data["height"]
    q_cell = normal[0x3F]
    errors = []
    checked = 0
    covered = {cp for lo, hi in data["ranges"] for cp in range(lo, hi + 1)}
    for cp in sorted(set(normal) | covered | {0x0001, 0x2FFF, 0xE000, 0xFFFE}):
        want = normal.get(cp, q_cell)
        if decode_glyph(data, cp, False) != want:
            errors.append(f"regular U+{cp:04X}")
        checked += 1
    for first, count in data["bold_ranges"]:
        for cp in range(first, first + count):
            want = real_bold.get(cp, normal[cp])
            if decode_glyph(data, cp, True) != want:
                errors.append(f"bold U+{cp:04X}")
    if errors:
        for e in errors[:20]:
            print("MISMATCH:", e)
        sys.exit(f"FAIL {width}x{height}: {len(errors)} decode mismatch(es)")
    print(f"verify {width}x{height}: {checked} regular cps + "
          f"{data['n_bold_cps']} bold cps decode pixel-exact")


def table_bytes(data):
    """Bytes the boot copy places in DRAM, per array."""
    words = len(data["bold_exc"])
    return {
        "directory": 4 * len(data["directory"]),
        "anchors": 2 * len(data["anchors"]),
        "deltas": len(data["delta"]),
        "pool": len(data["pool"]),
        "palette": 2 * len(data["palette"]),
        "bold maps": 4 * len(data["bold_ranges"]) + 9 * words,
    }


def build_stats(data, flat):
    gb = data["height"] * data["rb"]
    b = table_bytes(data)
    total = sum(b.values())
    n_slots = len(data["delta"])
    n_exc = data["exception_count"]
    lines = [
        f"regular  {data['n_glyphs']} glyphs: {data['n_table_glyphs']} in "
        f"{len(data['ranges'])} ranges (+{data['n_gaps']} range-gap cps -> '?')"
        + (", 256 braille drawn by rule" if data["braille"] else ""),
        f"slots    {n_slots} ({data['n_reg_slots']} regular + {n_exc} bold), "
        f"index {b['anchors']} B anchors + {b['deltas']} B deltas, "
        f"directory {b['directory']} B",
        f"pool     {b['pool']} B: {data['n_records']} records + "
        f"{data['n_alias']} aliases ({b['pool'] / max(1, n_slots - data['n_gaps']):.1f} "
        f"B/glyph vs {gb} B flat)",
    ]
    if b["palette"]:
        lines.append(f"palette  {len(data['palette'])} rows, {b['palette']} B")
    smeared = data["n_bold_cps"] - n_exc
    lines += [
        f"bold     {data['n_bold_cps']} cps in {len(data['bold_ranges'])} ranges: "
        f"{smeared} smeared ({data['opposite_count']} the opposite way), "
        f"{n_exc} stored; maps {b['bold maps']} B",
        f"total    {total} B   "
        f"(flat row tables: {flat} B -> {100.0 * (total - flat) / flat:+.1f}%)",
    ]
    return lines, total


C_HEADER = """\
/*
 * {w}x{h} Esperdeck glyph tables — compressed format v2 (spec in
 * terminus_font.h, encoder in tools/gen_terminus.py).
 *
 * Derived from the Terminus Font {ver} ({nsrc} + {bsrc}).
 * Includes original Esperdeck symbols from tui_symbols.json under the same license.
 * Original symbols copyright (c) 2026 Esperdeck contributors.
 * Copyright (c) 2020 Dimitar Zhekov <dimitar.zhekov@gmail.com>,
 * with Reserved Font Name "Terminus Font".
 * Licensed under the SIL Open Font License, Version 1.1 — full text in
 * components/font/LICENSE. This file is NOT covered by the repository's
 * MIT license.
 *
 * GENERATED file, but COMMITTED: regenerate with
 *     python tools/gen_terminus.py {w}x{h}
 * instead of editing by hand.
 *
{stats}
 */
#include "terminus_font.h"

#if FONT_RT_{w}X{h}

"""


def _hex_lines(vals, fmt, per_line, indent="    "):
    out = []
    for i in range(0, len(vals), per_line):
        chunk = ", ".join(fmt.format(v) for v in vals[i:i + per_line])
        out.append(f"{indent}{chunk},\n")
    return out


def _array(parts, ctype, name, vals, fmt, per_line):
    parts.append(f"static const {ctype} {name}[] = {{\n")
    parts.extend(_hex_lines(vals, fmt, per_line))
    parts.append("};\n\n")


def emit_c(out_path, data, stats_lines, nsrc, bsrc):
    w, h = data["width"], data["height"]
    stats = "\n".join(f" * {ln}".rstrip() for ln in
                      ["Size stats:"] + ["  " + s for s in stats_lines])
    parts = [C_HEADER.format(w=w, h=h, ver=TERMINUS_VERSION,
                             nsrc=nsrc, bsrc=bsrc, stats=stats)]

    _array(parts, "uint8_t", "pool", list(data["pool"]), "0x{:02X}", 16)
    _array(parts, "uint16_t", "anchor", data["anchors"], "0x{:04X}", 8)
    _array(parts, "uint8_t", "delta", data["delta"], "0x{:02X}", 16)
    parts.append("static const FontDirEntry dir[] = {\n")
    parts.extend(f"    {{0x{lo:04X}, {base}}},\n" for lo, base in data["directory"])
    parts.append("};\n\n")
    has_pal = bool(data["palette"])
    if has_pal:
        _array(parts, "uint16_t", "pal", data["palette"], "0x{:04X}", 8)

    parts.append("#if FONT_BOLD_ENABLED\n\n")
    parts.append("static const FontBoldRange bold_ranges[] = {\n")
    parts.extend(f"    {{0x{lo:04X}, {n}}},\n" for lo, n in data["bold_ranges"])
    parts.append("};\n\n")
    _array(parts, "uint32_t", "bold_exc", data["bold_exc"], "0x{:08X}u", 4)
    _array(parts, "uint32_t", "bold_opp", data["bold_opp"], "0x{:08X}u", 4)
    _array(parts, "uint8_t", "bold_rank", data["bold_rank"], "{}", 16)
    parts.append("#endif /* FONT_BOLD_ENABLED */\n\n")

    br = data["braille"] or {"row0": 0, "pitch": 0, "dot_h": 0, "mask_l": 0, "mask_r": 0}
    parts.append(
        f"const FontTables terminus{w}x{h} = {{\n"
        f"    .dir         = dir,\n"
        f"    .anchor      = anchor,\n"
        f"    .delta       = delta,\n"
        f"    .pool        = pool,\n"
        f"    .palette     = {'pal' if has_pal else 'NULL'},\n"
        f"#if FONT_BOLD_ENABLED\n"
        f"    .bold_ranges = bold_ranges,\n"
        f"    .bold_exc    = bold_exc,\n"
        f"    .bold_opp    = bold_opp,\n"
        f"    .bold_rank   = bold_rank,\n"
        f"    .num_bold_ranges = {len(data['bold_ranges'])},\n"
        f"    .bold_words  = {len(data['bold_exc'])},\n"
        f"#endif\n"
        f"    .num_ranges  = {len(data['directory']) - 1},\n"
        f"    .num_slots   = {len(data['delta'])},\n"
        f"    .pool_bytes  = {len(data['pool'])},\n"
        f"    .palette_len = {len(data['palette'])},\n"
        f"    .bold_base   = {data['n_reg_slots']},\n"
        f"    .smear_left  = {data['smear_left']},\n"
        f"    .braille     = {{ .row0 = {br['row0']}, .pitch = {br['pitch']}, "
        f".dot_h = {br['dot_h']},\n"
        f"                     .mask_l = 0x{br['mask_l']:04X}, "
        f".mask_r = 0x{br['mask_r']:04X} }},\n"
        f"}};\n\n"
        f"#endif /* FONT_RT_{w}X{h} */\n")

    Path(out_path).write_text("".join(parts), encoding="utf-8", newline="\n")


def parse_wh(spec):
    w, h = spec.lower().split("x")
    wh = (int(w), int(h))
    if wh not in SIZES:
        sys.exit(f"unknown size {spec}; known: "
                 + " ".join(f"{a}x{b}" for a, b in SIZES))
    return wh


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sizes", nargs="*", default=[],
                    help="sizes to generate (default: all): 8x16 10x20 12x24")
    ap.add_argument("--src", metavar="PATH",
                    help="local terminus dir or .tar.gz (default: cached download)")
    ap.add_argument("--out", metavar="DIR", type=Path, default=DEFAULT_OUT,
                    help="output directory (default: components/font)")
    args = ap.parse_args()

    sizes = [parse_wh(s) for s in args.sizes] or list(SIZES)
    bdf_dir = fetch_bdfs(args.src)

    for wh in sizes:
        w, h = wh
        nsrc, bsrc = SIZES[wh]
        nw, nh, normal = parse_bdf(bdf_dir / nsrc)
        bw, bh, bold = parse_bdf(bdf_dir / bsrc)
        if (nw, nh) != wh or (bw, bh) != wh:
            sys.exit(f"{nsrc}/{bsrc}: size mismatch (normal {nw}x{nh}, "
                     f"bold {bw}x{bh}, expected {w}x{h})")

        normal = add_tui_symbols(normal, w, h)
        data = build_font_data(w, h, normal, bold)
        want_exc = EXPECTED_BOLD_EXCEPTIONS[w]
        if data["exception_count"] != want_exc:
            sys.exit(f"bold exception count mismatch for {w}x{h}: got "
                     f"{data['exception_count']}, expected {want_exc} — update "
                     f"EXPECTED_BOLD_EXCEPTIONS if TERMINUS_VERSION changed")

        verify_data(data, normal, bold)

        # Flat baseline, as format v1 reported it: one plain row array over
        # the merged ranges plus a sparse bold table.
        real_bold_differs = sum(
            1 for lo, n in data["bold_ranges"]
            for cp in range(lo, lo + n) if bold.get(cp, normal[cp]) != normal[cp])
        flat_ranges = merge_ranges(contiguous_ranges(set(normal)))
        flat = ((sum(hi - lo + 1 for lo, hi in flat_ranges) + real_bold_differs)
                * h * data["rb"] + 8 * len(flat_ranges) + 8 * len(data["bold_ranges"]))
        stats_lines, total = build_stats(data, flat)

        out_path = args.out / f"terminus{w}x{h}.c"
        emit_c(out_path, data, stats_lines, nsrc, bsrc)
        print(f"wrote {out_path} ({total} B of table data)")
        for ln in stats_lines:
            print(f"  {ln}")


if __name__ == "__main__":
    main()
