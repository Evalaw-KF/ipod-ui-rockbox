#!/usr/bin/env python3
"""Generate apps/newui/font_ui.c from the approved design mockup.

The ASCII glyphs are drawn in design/mockups.html (the RAW glyph table); this
script turns that table into a C file so the iPod draws exactly the same
glyphs as the mockup.  Everything else (Latin-1 Supplement U+00A0..U+00FF and
Latin Extended-A U+0100..U+017F, plus the 9 ASCII glyphs the mockup lacks: $ @ \\ ^ ` { | } ~) is defined here:

  * letters that Unicode decomposes into base + one combining mark are built
    by composing the base glyph with a small accent bitmap;
  * letters with no decomposition (AE, O-stroke, eth, thorn, ...) and the
    Latin-1 symbols are hand-drawn in HAND below.

Glyph layout: UI_FONT_ROWS (12) rows.  Rows 0-1 are the "top" rows above the
cap line (room for accents on capitals / ascenders); the classic 10-row glyph
sits in rows 2-11: cap height 8 (rows 2-9), x-height 6 (rows 4-9), descender
rows 10-11.  HAND glyphs are written in the classic 10-row layout (row 0 =
cap line) and shifted down by UI_FONT_TOP when emitted.

Usage:
  python3 tools/newui_gen_font.py ../design/mockups.html apps/newui/font_ui.c \
          [--preview PATH]
"""
import re
import sys
import unicodedata

TOP = 2                 # UI_FONT_TOP: rows above the cap line
OLD_ROWS = 10           # classic layout: cap height 8 + descender 2
ROWS = OLD_ROWS + TOP   # UI_FONT_ROWS
LAT_FIRST, LAT_LAST = 0xA0, 0x17F


# --------------------------------------------------------------------------
# Glyph model: (width, [ROWS strings of '#'/'.' each `width` long])
# --------------------------------------------------------------------------

def make(rows_old):
    """Classic-layout row list -> 12-row glyph (width = widest row)."""
    rows = list(rows_old) + [""] * (OLD_ROWS - len(rows_old))
    assert len(rows) == OLD_ROWS, rows_old
    w = max(len(r) for r in rows)
    rows = [r.ljust(w, ".") for r in rows]
    return (w, ["." * w] * TOP + rows)


def parse_html(html):
    block = re.search(r"const RAW = \[(.*?)\n\];", html, re.S).group(1)
    glyphs = {}
    for m in re.finditer(r"\[\s*(['\"])((?:\\.|(?!\1).)*)\1\s*,\s*'([^']*)'\s*\]", block):
        ch = m.group(2)
        if "\\" in ch:
            ch = ch.encode("ascii").decode("unicode_escape")
        glyphs[ord(ch)] = make(m.group(3).split("|"))
    return glyphs


def masks(g):
    w, rows = g
    out = []
    for r in rows:
        v = 0
        for i, c in enumerate(r):
            if c == "#":
                v |= 1 << i  # bit 0 = leftmost column
        out.append(v)
    return out


def ink(g, r0, r1):
    return any("#" in g[1][r] for r in range(r0, r1))


def blank(w, h=ROWS):
    return ["." * w] * h


def put(rows, x, y, bitmap):
    """OR a bitmap (list of strings) into rows at (x, y); refuse collisions."""
    rows = list(rows)
    for j, line in enumerate(bitmap):
        r = list(rows[y + j])
        for i, c in enumerate(line):
            if c == "#":
                assert r[x + i] != "#", "accent collides with base"
                r[x + i] = "#"
        rows[y + j] = "".join(r)
    return rows


# --------------------------------------------------------------------------
# Accents.  Each accent: {width: [row0, row1]} (2 rows).  The widest variant
# not wider than the base glyph is used (smallest if none fits).
# --------------------------------------------------------------------------
ACCENTS_ABOVE = {
    0x0300: {2: ["#.", ".#"]},                                   # grave
    0x0301: {2: [".#", "#."]},                                   # acute
    0x0302: {3: [".#.", "#.#"]},                                 # circumflex
    0x0303: {5: [".##.#", "#..#."], 3: ["##.", ".##"]},          # tilde
    0x0308: {3: ["#.#", "..."]},                                 # diaeresis
    0x030A: {3: ["###", "#.#"]},                                 # ring
    0x030C: {3: ["#.#", ".#."]},                                 # caron
    0x0306: {5: ["#...#", ".###."], 4: ["#..#", ".##."], 3: ["#.#", "###"]},  # breve
    0x0304: {3: ["###", "..."]},                                 # macron
    0x0307: {1: ["#", "."]},                                     # dot above
    0x030B: {5: ["..#.#", ".#.#."]},                             # double acute
}
CEDILLA = ["#.", ".#"]      # centred under the base
OGONEK = [".#", "#."]       # hooks left from the right edge
OGONEK_NARROW = ["#.", ".#"]
COMMA_ABOVE = ["##", "#."]  # g-cedilla is drawn as a comma above (descender in the way)


def pick(variants, bw):
    fits = [w for w in variants if w <= bw]
    w = max(fits) if fits else min(variants)
    return w, variants[w]


def dotless(g):
    w, rows = g
    rows = list(rows)
    rows[TOP] = "." * w       # old row 0 holds the dot
    return (w, rows)


def compose(base, mark, ascii_glyphs):
    """Base glyph + combining mark -> new glyph, or None if unsupported."""
    bw, brow = base
    if mark in ACCENTS_ABOVE:
        aw, bits = pick(ACCENTS_ABOVE[mark], bw)
        w = max(bw, aw)
        bo = (w - bw + 1) // 2
        ao = (w - aw) // 2
        tall = ink(base, TOP, TOP + 2)          # ink in old rows 0-1: ascender/capital
        y = 0 if tall else TOP
        rows = [("." * bo + r + "." * (w - bw - bo)) for r in brow]
        rows = put(rows, ao, y, bits)
        return (w, rows)
    if mark == 0x0327:                          # cedilla
        if ink(base, TOP + 8, ROWS):            # descender in the way (g)
            aw = 2
            w = max(bw, aw)
            rows = [r.ljust(w, ".") for r in brow]
            return (w, put(rows, (w - aw) // 2, TOP, COMMA_ABOVE))
        w = max(bw, 2)
        rows = [r.ljust(w, ".") for r in brow]
        return (w, put(rows, (bw - 1) // 2, TOP + 8, CEDILLA))
    if mark == 0x0328:                          # ogonek
        w = max(bw, 2)
        rows = [r.ljust(w, ".") for r in brow]
        if bw == 1:
            return (w, put(rows, 0, TOP + 8, OGONEK_NARROW))
        return (w, put(rows, bw - 2, TOP + 8, OGONEK))
    return None


def side_mark(base, mark_rows, gap):
    """Attach a small mark (list of strings, placed in old rows 0..) to the right."""
    bw, brow = base
    mw = max(len(r) for r in mark_rows)
    w = bw + gap + mw
    rows = [r + "." * (w - bw) for r in brow]
    rows = put(rows, bw + gap, TOP, mark_rows)
    return (w, rows)


def join(a, b, gap=1):
    """Place glyph b right of glyph a (OR-ing rows), e.g. IJ, ij."""
    aw, arow = a
    bw, brow = b
    w = aw + gap + bw
    rows = []
    for ra, rb in zip(arow, brow):
        r = ra + "." * (w - aw)
        r = list(r)
        for i, c in enumerate(rb):
            if c == "#":
                r[aw + gap + i] = "#"
        rows.append("".join(r))
    return (w, rows)


# --------------------------------------------------------------------------
# Hand-drawn glyphs, classic 10-row layout (row 0 = cap line, row 7 = baseline,
# rows 8-9 descender).  Rows separated by '|'.
# --------------------------------------------------------------------------
def H(s):
    return make(s.split("|"))


HAND = {
    # ---- missing ASCII ----
    ord("$"): H("..#..|.###.|#.#.#|#.#..|.###.|..#.#|#.#.#|.###.|..#.."),
    ord("@"): H(".#####.|#.....#|#.###.#|#.#.#.#|#.#.#.#|#.####.|#......|.#####."),
    ord("{"): H("..#|.#.|.#.|.#.|#..|.#.|.#.|.#.|..#"),
    ord("|"): H("#|#|#|#|#|#|#|#|#"),
    ord("}"): H("#..|.#.|.#.|.#.|..#|.#.|.#.|.#.|#.."),
    ord("~"): H("|||.##.#|#..#."),
    ord("\\"): H("#...|#...|.#..|.#..|..#.|..#.|...#|...#"),
    ord("^"): H(".#.|#.#"),
    ord("`"): H("#.|.#"),

    # ---- Latin-1 symbols ----
    0xA0: H("..."),                                                            # nbsp
    0xA1: H("#||#|#|#|#|#|#|#"),                                               # inverted !
    0xA2: H("|..#..|.####|#.#..|#.#..|#.#..|.####|..#.."),                     # cent
    0xA3: H("..##.|.#..#|.#...|####.|.#...|.#...|.#...|#####"),                # pound
    0xA4: H("||#...#|.###.|.#.#.|.###.|#...#"),                                # currency
    0xA5: H("#...#|.#.#.|..#..|#####|..#..|#####|..#..|..#.."),                # yen
    0xA6: H("#|#|#|#||#|#|#|#"),                                               # broken bar
    0xA7: H(".###.|#....|.##..|#..#.|.#..#|..##.|....#|.###."),                # section
    0xA8: H("#.#"),                                                            # diaeresis
    0xA9: H("|..###..|.#...#.|#.###.#|#.#...#|#.###.#|.#...#.|..###.."),       # copyright
    0xAA: H(".##|#.#|.##||###"),                                               # fem. ordinal
    0xAB: H("||..#.#|.#.#.|#.#..|.#.#.|..#.#"),                                # <<
    0xAC: H("||||#####|....#"),                                                # not
    0xAD: H("||||###"),                                                        # soft hyphen
    0xAE: H("|..###..|.#...#.|#.###.#|#.##..#|#.#.#.#|.#...#.|..###.."),       # registered
    0xAF: H("###"),                                                            # macron
    0xB0: H(".#.|#.#|.#."),                                                    # degree
    0xB1: H("|..#..|..#..|#####|..#..|..#..||#####"),                          # plus-minus
    0xB2: H("##.|..#|.#.|#..|###"),                                            # superscript 2
    0xB3: H("##.|..#|.#.|..#|##."),                                            # superscript 3
    0xB4: H(".#|#."),                                                          # acute
    0xB5: H("||#...#|#...#|#...#|#...#|#...#|#####|#....|#...."),              # micro
    0xB6: H(".####|###.#|###.#|###.#|.##.#|..#.#|..#.#|..#.#"),                # pilcrow
    0xB7: H("||||#"),                                                          # middle dot
    0xB8: H("||||||||#.|.#"),                                                  # cedilla
    0xB9: H(".#.|##.|.#.|.#.|###"),                                            # superscript 1
    0xBA: H(".#.|#.#|.#.||###"),                                               # masc. ordinal
    0xBB: H("||#.#..|.#.#.|..#.#|.#.#.|#.#.."),                                # >>
    0xBC: H(".#...#..|##...#..|.#..#...|.#..#...|...#.#.#|...#.###|..#....#|..#....#"),  # 1/4
    0xBD: H(".#...#..|##...#..|.#..#...|.#..#...|...#.##.|...#...#|..#...#.|..#..###"),  # 1/2
    0xBE: H("##...#..|..#..#..|##..#...|..#.#...|...#.#.#|...#.###|..#....#|..#....#"),  # 3/4
    0xBF: H("..#..||..#..|..#..|.#...|#....|#...#|.###."),                     # inverted ?
    0xD7: H("||#...#|.#.#.|..#..|.#.#.|#...#"),                                # multiplication
    0xF7: H("||..#..||#####||..#.."),                                          # division

    # ---- letters with no decomposition ----
    0xC6: H("..#####|.#.#...|.#.#...|#..###.|#..#...|#####..|#...#..|#...###"),  # AE
    0xE6: H("||.##.##.|...#..#|.######|#..#...|#..#..#|.#####."),                # ae
    0xD8: H(".###.|#...#|#..##|#.#.#|#.#.#|##..#|#...#|.###."),                  # O-stroke
    0xF8: H("||.###.|#..##|#.#.#|##..#|#...#|.###."),                            # o-stroke
    0xD0: H(".####.|.#...#|.#...#|###..#|.#...#|.#...#|.#...#|.####."),          # Eth
    0xF0: H("..#..|.####|.###.|#...#|#...#|#...#|#...#|.###."),                  # eth
    0xDE: H("#....|####.|#...#|#...#|#...#|####.|#....|#...."),                  # Thorn
    0xFE: H("#....|#....|####.|#...#|#...#|#...#|#...#|####.|#....|#...."),      # thorn
    0xDF: H(".###.|#...#|#...#|#.##.|#...#|#...#|#...#|#.##."),                  # sharp s
    0x0110: None,                                                                # D-stroke (= Eth)
    0x0111: H("....#|..###|.####|#...#|#...#|#...#|#...#|.####"),                # d-stroke
    0x0126: H("#...#|#####|#...#|#####|#...#|#...#|#...#|#...#"),                # H-stroke
    0x0127: H("#....|###..|####.|#...#|#...#|#...#|#...#|#...#"),                # h-stroke
    0x0131: None,                                                                # dotless i (derived)
    0x0138: H("||#..#|#.#.|##..|##..|#.#.|#..#"),                                # kra
    0x013F: H("#....|#....|#....|#....|#...#|#....|#....|####."),                # L-middle dot
    0x0140: H("#..|#..|#..|#..|#.#|#..|#..|#.."),                                # l-middle dot
    0x0141: H(".#...|.#...|.##..|.#...|##...|.#...|.#...|.####"),                # L-stroke
    0x0142: H(".#.|.#.|.#.|.##|.#.|##.|.#.|.#."),                                # l-stroke
    0x0152: H(".######|#..#...|#..#...|#..###.|#..#...|#..#...|#..#...|.######"),  # OE
    0x0153: H("||.##.##.|#..#..#|#..####|#..#...|#..#..#|.##.##."),              # oe
    0x0149: None,                                                                # n-apostrophe (derived)
    0x014A: H("#...#|##..#|##..#|#.#.#|#.#.#|#..##|#..##|#...#|....#|..##."),     # Eng
    0x014B: H("||####.|#...#|#...#|#...#|#...#|#...#|....#|..##."),              # eng
    0x0166: H("#####|..#..|..#..|.###.|..#..|..#..|..#..|..#.."),                # T-stroke
    0x0167: H("|#..|###|#..|#..|###|#..|#..|.##"),                               # t-stroke
    0x017F: H(".##|#..|#..|#..|#..|#..|#..|#.."),                                # long s
}
HAND = {k: v for k, v in HAND.items() if v is not None}


def build(ascii_glyphs):
    """Return dict cp -> glyph for LAT_FIRST..LAT_LAST ."""
    g = dict(ascii_glyphs)
    for cp, gl in HAND.items():
        if cp < 0x80:
            g.setdefault(cp, gl)             # only fill the missing ASCII glyphs
    lat = {cp: gl for cp, gl in HAND.items() if cp >= 0x80}
    lat[0x0110] = lat[0xD0]
    lat[0x0131] = dotless(g[ord("i")])
    lat[0x0149] = join(H("#|#"), g[ord("n")], 1)   # apostrophe + n (rows 2-3 stay above the n)
    # Compose letters decomposing into base + one combining mark.
    for cp in range(LAT_FIRST, LAT_LAST + 1):
        if cp in lat:
            continue
        d = unicodedata.decomposition(chr(cp))
        if not d or d.startswith("<"):
            continue
        parts = [int(x, 16) for x in d.split()]
        if len(parts) != 2:
            continue
        base_cp, mark = parts
        if base_cp == ord("i"):
            base = lat[0x0131]
        elif base_cp == ord("j"):
            base = dotless(g[ord("j")])
        elif base_cp in g:
            base = g[base_cp]
        else:
            continue
        gl = compose(base, mark, g)
        if gl:
            lat[cp] = gl
    # Letters with a caron drawn as an apostrophe beside the stem.
    lat[0x010F] = side_mark(g[ord("d")], ["#", "#"], 1)    # d-caron
    lat[0x0165] = side_mark(g[ord("t")], ["#", "#"], 1)    # t-caron
    lat[0x013E] = side_mark(g[ord("l")], ["#", "#"], 1)    # l-caron
    lat[0x013D] = side_mark(g[ord("L")], ["#", "#"], 0)    # L-caron
    # Ligatures drawn from existing glyphs.
    lat[0x0132] = join(g[ord("I")], g[ord("J")], 1)         # IJ
    lat[0x0133] = join(g[ord("i")], g[ord("j")], 1)         # ij
    missing = [cp for cp in range(LAT_FIRST, LAT_LAST + 1) if cp not in lat]
    assert not missing, ["U+%04X" % c for c in missing]
    for cp, (w, rows) in lat.items():
        assert 0 < w <= 8, "U+%04X width %d" % (cp, w)
        assert len(rows) == ROWS and all(len(r) == w for r in rows), "U+%04X" % cp
    return g, lat


def write_preview(path, ascii_new, lat, extra):
    items = [(cp, gl) for cp, gl in sorted(ascii_new.items())]
    items += [(cp, lat[cp]) for cp in sorted(lat)]
    items += [(cp, gl) for cp, gl in sorted(extra.items())]
    out = ["Preview of non-ASCII glyphs plus the newly added ASCII ones.",
           "'#' = lit pixel.  Rows 0-1 are above the cap line; the cap line and",
           "baseline are marked.  Descender rows are below the baseline.", ""]
    per = 8
    for s in range(0, len(items), per):
        grp = items[s:s + per]
        cellw = [max(g[0] for _, g in grp) for _ in grp]
        cellw = [max(w, 9) for w in (g[0] for _, g in grp)]
        hdr = "  ".join(("U+%04X %s" % (cp, chr(cp) if cp > 32 and cp not in (0xA0, 0xAD) else "?")).ljust(w)
                         for (cp, _), w in zip(grp, cellw))
        total = len(hdr)
        out.append(hdr)
        for r in range(ROWS):
            if r == TOP:
                out.append("-" * total + "  cap line")
            if r == TOP + 8:
                out.append("-" * total + "  baseline")
            out.append("  ".join(g[1][r].ljust(w) for (_, g), w in zip(grp, cellw)).rstrip())
        out.append("")
    open(path, "w", encoding="utf-8").write("\n".join(out) + "\n")


def row_c(g):
    return ", ".join("0x%02x" % v for v in masks(g))


def main():
    args = sys.argv[1:]
    preview = None
    if "--preview" in args:
        i = args.index("--preview")
        preview = args[i + 1]
        del args[i:i + 2]
    src, dst = args
    html_glyphs = parse_html(open(src, encoding="utf-8").read())
    ascii_glyphs = {c: g for c, g in html_glyphs.items() if c < 127}
    html_missing = [chr(c) for c in range(32, 127) if c not in ascii_glyphs]
    g, lat = build(ascii_glyphs)
    still_missing = [chr(c) for c in range(32, 127) if c not in g]
    assert not still_missing, still_missing
    extra = {c: gl for c, gl in html_glyphs.items() if c > 126 and not LAT_FIRST <= c <= LAT_LAST}

    out = []
    out.append("/* GENERATED by tools/newui_gen_font.py from design/mockups.html - do not edit. */")
    out.append('#include "font_ui.h"\n')
    out.append("/* Printable ASCII 32..126. A glyph with width 0 is missing. */")
    out.append("const struct ui_glyph ui_font_ascii[95] = {")
    for c in range(32, 127):
        gl = g[c]
        out.append("    { %d, { %s } }, /* %r */" % (gl[0], row_c(gl), chr(c)))
    out.append("};\n")
    out.append("/* Latin-1 Supplement + Latin Extended-A, index = codepoint - 0xA0. */")
    out.append("const struct ui_glyph ui_font_latin[UI_FONT_LATIN_COUNT] = {")
    for cp in range(LAT_FIRST, LAT_LAST + 1):
        gl = lat[cp]
        name = unicodedata.name(chr(cp), "")
        out.append("    { %d, { %s } }, /* U+%04X %s */" % (gl[0], row_c(gl), cp, name))
    out.append("};\n")
    out.append("/* Anything else (U+2026 ...), searched linearly. */")
    out.append("const struct ui_glyph_ex ui_font_extra[] = {")
    for c in sorted(extra):
        gl = extra[c]
        out.append("    { 0x%04x, { %d, { %s } } }," % (c, gl[0], row_c(gl)))
    out.append("};")
    out.append("const int ui_font_extra_count = %d;" % len(extra))
    open(dst, "w").write("\n".join(out) + "\n")
    if preview:
        new_ascii = {c: g[c] for c in range(32, 127) if c not in ascii_glyphs}
        write_preview(preview, new_ascii, lat, extra)
    print("wrote %s: %d ASCII glyphs (added %s), %d Latin glyphs, %d extra"
          % (dst, 95, "".join(html_missing), len(lat), len(extra)))


if __name__ == "__main__":
    main()
