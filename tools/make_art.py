#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 – Copyright 2026 Stephen Cummins (CU_STE).
"""DROVER's pictures, drawn as a dartboard: each track a band of wedges, its hits in the track's colour and its rests in
the board's own (black and cream in the wide bands, deep red and green in the thin ones), with the wires, a ring of step
numbers, the bull, and a dart in a hit. A track is a band of filled wedges, never a ring of dots on a line.

  python3 tools/make_art.py            writes docs/logo.svg (the hub card, 1024 square), docs/icon.svg (the firmware's
                                       icon, 640 x 360) and site/mark.svg (the page's mark, 64 square). The PNGs are those
                                       rendered at their size: docs/card.png, site/img/card.png, drover/icon.png.
"""
import math
from pathlib import Path

from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parents[1]
FONT = ROOT / "site" / "fonts" / "BarlowSemiCondensed-700.woff2"

BG, CREAM, WIRE = "#0E0D0C", "#F4EFE6", "#9C968C"
# the tracks as the firmware starts them and the page's sketch plays them: steps, hits, colour
TRACKS = [(16, 5, "#FF6A1F"), (16, 7, "#3FE0D0"), (12, 4, "#E8C22A"), (8, 3, "#C77DFF")]
# the board, outside in, as a dartboard's proportions (its double ring at 1.0): (outer, inner, rests, track)
SINGLE = ("#16130F", "#E3D6BB")              # the singles' black and cream
RING = ("#5E1A14", "#163F2B")                # the double and treble rings' red and green
BANDS = [(1.00, 0.93, RING, 0),              # A: the double ring
         (0.93, 0.62, SINGLE, 1),            # B: the outer single
         (0.62, 0.55, RING, 2),              # C: the treble ring
         (0.55, 0.12, SINGLE, 3)]            # D: the inner single
BULL = (0.12, "#1E7A4C", 0.05, "#E0412B")    # the outer bull, green; the bull, red


def hit(n, hits, i):
    return hits > 0 and (i * hits) % n < hits


def wedge(cx, cy, r0, r1, a0, a1):
    """an annular sector, angles in turns from the top, clockwise"""
    def pt(r, a):
        t = 2 * math.pi * a
        return cx + r * math.sin(t), cy - r * math.cos(t)
    big = 1 if a1 - a0 > 0.5 else 0
    (x0, y0), (x1, y1), (x2, y2), (x3, y3) = pt(r1, a0), pt(r1, a1), pt(r0, a1), pt(r0, a0)
    return (f"M{x0:.2f} {y0:.2f}A{r1:.2f} {r1:.2f} 0 {big} 1 {x1:.2f} {y1:.2f}"
            f"L{x2:.2f} {y2:.2f}A{r0:.2f} {r0:.2f} 0 {big} 0 {x3:.2f} {y3:.2f}Z")


def board(cx, cy, R, wire=2.0, numbers=True, steps=None, dart=True):
    """the dartboard, its double ring at radius R; the number ring, if any, out to 1.2 R"""
    out = []
    if numbers:
        out.append(f'<circle cx="{cx}" cy="{cy}" r="{1.2 * R:.2f}" fill="#050505"/>')
    for r_out, r_in, rests, t in BANDS:
        n, hits, col = TRACKS[t] if steps is None else (steps[t][0], steps[t][1], TRACKS[t][2])
        for i in range(n):
            a0, a1 = (i - 0.5) / n, (i + 0.5) / n      # each step's wedge centred on its angle, as a dartboard's are
            fill = col if hit(n, hits, i) else rests[i % 2]
            out.append(f'<path d="{wedge(cx, cy, r_in * R, r_out * R, a0, a1)}" fill="{fill}" '
                       f'stroke="{WIRE}" stroke-width="{wire}" stroke-linejoin="round"/>')
    ob, obc, b, bc = BULL
    out.append(f'<circle cx="{cx}" cy="{cy}" r="{ob * R:.2f}" fill="{obc}" stroke="{WIRE}" stroke-width="{wire}"/>')
    out.append(f'<circle cx="{cx}" cy="{cy}" r="{b * R:.2f}" fill="{bc}" stroke="{WIRE}" stroke-width="{wire}"/>')
    if numbers:                                         # track A's steps, 1 at the top, as a dartboard's numbers
        n = TRACKS[0][0]
        for i in range(n):
            t = 2 * math.pi * i / n
            x, y = cx + 1.1 * R * math.sin(t), cy - 1.1 * R * math.cos(t)
            out.append(text_path(str(i + 1), x, y, 0.13 * R, "#D9D2C6", anchor="middle", middle=True))
    if dart:
        out.append(dart_svg(cx, cy, R))
    return "\n".join(out)


def dart_svg(cx, cy, R):
    """a dart in track B's step 4 (a hit: 3 * 7 % 16 < 7), its flight up over the board, seen a little from the side"""
    a = 2 * math.pi * (3 / 16)
    tx, ty = cx + 0.76 * R * math.sin(a), cy - 0.76 * R * math.cos(a)
    L, ang = 0.46 * R, math.radians(-104)              # its length, and the way it leans
    ux, uy = math.cos(ang), math.sin(ang)               # along the dart, from the tip back
    px, py = -uy, ux                                    # across it
    def p(s, w):
        return f"{tx + ux * s * L + px * w * L:.2f},{ty + uy * s * L + py * w * L:.2f}"
    s = []
    s.append(f'<polygon points="{p(0, 0)} {p(0.22, -0.018)} {p(0.22, 0.018)}" fill="#C9C4BB"/>')                   # point
    s.append(f'<polygon points="{p(0.2, -0.045)} {p(0.5, -0.05)} {p(0.5, 0.05)} {p(0.2, 0.045)}" fill="#2B2926" '
             f'stroke="{CREAM}" stroke-width="{0.006 * R:.2f}"/>')                                                    # barrel
    for k in range(5):                                                                                                 # its grip
        q = 0.25 + k * 0.05
        s.append(f'<line x1="{p(q, -0.047).split(",")[0]}" y1="{p(q, -0.047).split(",")[1]}" '
                 f'x2="{p(q, 0.047).split(",")[0]}" y2="{p(q, 0.047).split(",")[1]}" stroke="#8E877C" stroke-width="{0.008 * R:.2f}"/>')
    s.append(f'<polygon points="{p(0.5, -0.016)} {p(0.78, -0.014)} {p(0.78, 0.014)} {p(0.5, 0.016)}" fill="{CREAM}"/>')  # shaft
    s.append(f'<polygon points="{p(0.70, 0)} {p(0.86, -0.17)} {p(1.0, -0.17)} {p(0.94, 0)}" fill="#FF6A1F"/>')       # flights
    s.append(f'<polygon points="{p(0.70, 0)} {p(0.86, 0.17)} {p(1.0, 0.17)} {p(0.94, 0)}" fill="#C4501A"/>')
    return "\n".join(s)


_font = None


def text_path(txt, x, y, size, fill, anchor="start", middle=False, track=0.0):
    """text as a path, so the SVG needs no font: Barlow Semi Condensed Bold (OFL, site/fonts)"""
    global _font
    if _font is None:
        _font = TTFont(FONT)
    f, gs = _font, _font.getGlyphSet()
    cmap, upm = f.getBestCmap(), f["head"].unitsPerEm
    k = size / upm
    names = [cmap[ord(c)] for c in txt]
    width = sum(gs[g].width for g in names) * k + track * size * (len(names) - 1)
    x0 = x - width / 2 if anchor == "middle" else x - width if anchor == "end" else x
    cap = f["OS/2"].sCapHeight * k
    base = y + cap / 2 if middle else y
    d, pen_x = [], x0
    for g in names:
        pen = SVGPathPen(gs)
        gs[g].draw(TransformPen(pen, (k, 0, 0, -k, pen_x, base)))
        d.append(pen.getCommands())
        pen_x += gs[g].width * k + track * size
    return f'<path d="{" ".join(d)}" fill="{fill}"/>'


def svg(w, h, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
            f'<rect width="{w}" height="{h}" fill="{BG}"/>\n{body}\n</svg>\n')


def main():
    logo = svg(1024, 1024, board(512, 440, 300, wire=2.2) + "\n" + text_path("DROVER", 512, 935, 150, CREAM, "middle", track=0.08))
    icon = svg(640, 360, board(166, 180, 128, wire=1.3) + "\n" + text_path("DROVER", 478, 180, 74, CREAM, "middle", middle=True, track=0.06))
    # the mark, at 30 px on the bar: four bands of eight, no numbers, no dart
    mark = svg(64, 64, board(32, 32, 30, wire=0.5, numbers=False, dart=False,
                             steps=[(8, 3), (8, 5), (8, 2), (8, 3)])).replace('width="64" height="64" ', "")
    (ROOT / "docs" / "logo.svg").write_text(logo)
    (ROOT / "docs" / "icon.svg").write_text(icon)
    (ROOT / "site" / "mark.svg").write_text(mark)
    print("docs/logo.svg, docs/icon.svg, site/mark.svg")


if __name__ == "__main__":
    main()
