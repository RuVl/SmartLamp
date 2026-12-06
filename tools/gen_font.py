#!/usr/bin/env python3
"""Generates src/core/FontData.cpp: the running-text fonts, from the X11
misc-fixed BDF files.

The fonts are Markus Kuhn's ISO 10646 builds of the X11 "fixed" family,
public domain ("Public domain font. Share and enjoy."). They are not vendored:
fetch xorg's font/misc-misc (https://gitlab.freedesktop.org/xorg/font/misc-misc)
and point this script at the directory holding 5x8.bdf, 6x10.bdf and 7x13B.bdf:

    python3 tools/gen_font.py path/to/misc-misc > src/core/FontData.cpp

What it does to them:
- keeps only the lamp's character set (core::glyphOf in Font.cpp maps code
  points onto it; the order here must match that function);
- trims every glyph to its inked columns, so the fixed-width font becomes
  proportional ("i" is one column, "Ж" five) and a running text reads as
  words rather than a row of boxes; spacing is added back by the renderer;
- stores each glyph column-major, one bit per row, top row in bit 0: a
  scrolling text is drawn column by column.
"""

import os
import sys

# The lamp's character set, in glyph-index order. Must match glyphOf().
CHARSET = (
    [chr(c) for c in range(0x20, 0x7F)]          # 0..94   ASCII
    + [chr(c) for c in range(0x410, 0x450)]      # 95..158 А..я
    + ["Ё", "ё", "°", "№", "«", "»", "—", "…"]   # 159..166
)

FONTS = [
    # name, file, width of the space glyph
    ("Font5x8", "5x8.bdf", 3),
    ("Font6x10", "6x10.bdf", 3),
    ("Font7x13B", "7x13B.bdf", 4),
]

# Glyphs drawn here instead of taken from the BDF, as rows of the full cell.
# The 5x8 "Ё" has no dots (it is the "Е" glyph); a lamp that shows "ЁЛКА"
# as "ЕЛКА" is a bug report.
OVERRIDES = {
    ("5x8.bdf", "Ё"): [
        # Five-row body under a gap row: on the matrix dots sitting right on
        # the bar read as a comb ("Ш" over "Е").
        "#.#..",
        ".....",
        "####.",
        "#....",
        "###..",
        "#....",
        "####.",
        ".....",
    ],
}


def load_bdf(path):
    glyphs = {}
    ascent = descent = None
    enc = bbx = None
    with open(path, encoding="latin-1") as fh:
        lines = fh.read().split("\n")
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("FONT_ASCENT"):
            ascent = int(line.split()[1])
        elif line.startswith("FONT_DESCENT"):
            descent = int(line.split()[1])
        elif line.startswith("ENCODING"):
            enc = int(line.split()[1])
        elif line.startswith("BBX"):
            bbx = list(map(int, line.split()[1:]))
        elif line.startswith("BITMAP"):
            rows = []
            i += 1
            while not lines[i].startswith("ENDCHAR"):
                rows.append(int(lines[i], 16))
                i += 1
            glyphs[enc] = (bbx, rows)
        i += 1
    return glyphs, ascent, descent


def raster(glyph, ascent, height):
    """The glyph as height rows of column bits, in cell coordinates."""
    (w, h, xo, yo), rows = glyph
    bw = ((w + 7) // 8) * 8
    cell = [[0] * (w + max(xo, 0)) for _ in range(height)]
    for r, v in enumerate(rows):
        y = ascent - yo - h + r
        if not 0 <= y < height:
            continue
        for c in range(w):
            if v >> (bw - 1 - c) & 1:
                cell[y][c + max(xo, 0)] = 1
    return cell


def build(name, path, space):
    glyphs, ascent, descent = load_bdf(path)
    height = ascent + descent
    columns = []   # per glyph: list of column masks
    for ch in CHARSET:
        cp = ord(ch)
        if cp not in glyphs:
            sys.exit(f"{path}: no glyph for U+{cp:04X}")
        art = OVERRIDES.get((os.path.basename(path), ch))
        if art:
            cell = [[1 if c == "#" else 0 for c in row] for row in art]
        else:
            cell = raster(glyphs[cp], ascent, height)
        width = len(cell[0])
        cols = [sum(cell[y][x] << y for y in range(height)) for x in range(width)]
        while cols and cols[0] == 0:
            cols.pop(0)
        while cols and cols[-1] == 0:
            cols.pop()
        if not cols:
            cols = [0] * space
        columns.append(cols)

    row_bytes = 1 if height <= 8 else 2
    out = []
    out.append(f"    // {os.path.basename(path)}: {height} rows, ascent {ascent}, "
               f"{sum(len(c) for c in columns)} columns")
    out.append(f"    const uint8_t k{name}Bits[] CORE_PROGMEM = {{")
    for ch, cols in zip(CHARSET, columns):
        data = []
        for c in cols:
            data.append(c & 0xFF)
            if row_bytes == 2:
                data.append(c >> 8)
        label = {"\\": "backslash", " ": "space"}.get(ch, ch)
        out.append("        " + ", ".join(f"0x{b:02X}" for b in data) + f",  // {label}")
    out.append("    };")
    offsets = [0]
    for cols in columns:
        offsets.append(offsets[-1] + len(cols))
    if offsets[-1] > 0xFFFF:
        sys.exit("too many columns for 16-bit offsets")
    out.append(f"    // Start column of each glyph, and the end of the last one.")
    out.append(f"    const uint8_t k{name}Offsets[] CORE_PROGMEM = {{")
    for i in range(0, len(offsets), 12):
        chunk = offsets[i:i + 12]
        out.append("        " + ", ".join(f"{o & 0xFF}, {o >> 8}" for o in chunk) + ",")
    out.append("    };")
    return "\n".join(out), height, ascent


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    src = sys.argv[1]
    body = []
    meta = []
    for name, file, space in FONTS:
        text, height, ascent = build(name, os.path.join(src, file), space)
        body.append(text)
        meta.append(f"//   k{name}: {file}, {height} rows, ascent {ascent}")
    print("// Generated by tools/gen_font.py - do not edit by hand.")
    print("//")
    print("// X11 misc-fixed fonts by Markus Kuhn and the X Consortium, ISO 10646")
    print("// builds from xorg font/misc-misc: \"Public domain font. Share and enjoy.\"")
    print("// Trimmed to the lamp's character set and to inked columns.")
    print("//")
    print("\n".join(meta))
    print()
    print('#include "Font.h"')
    print()
    print("namespace core")
    print("{")
    print("\n\n".join(body))
    print("}")


if __name__ == "__main__":
    main()
