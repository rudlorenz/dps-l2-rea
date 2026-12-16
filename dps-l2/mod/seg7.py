#!/usr/bin/env python3
"""
Retro cassette-deck 7-segment digits for the Now Playing time counters
(number/0-9.png, colon.png), drawn exactly for the player's fixed canvases.

The player draws the digit images edge to edge with a 1 px gap (measured on the
device photo: "00:00:18" = 76 px = 71 px of images + 7 gaps).  So every glyph keeps
the same 1 px margin left and right inside its canvas, and the digit-to-digit gap
is a constant 3 px:
  0, 2-9  12x16 canvas, segments in x 1..11, y 1..15 (10x14 cell)
  1        5x16 canvas, one vertical bar (cols 2-3), same height and thickness
  :        3x16 canvas, two pixel-crisp 2x2 dots (cols 1-2) on the upper/lower half

Segments: 2 px thick, chamfered (pointed) ends, 1 px gap at the joints - drawn as
polygons at 8x and box-filtered down, so straight edges are pixel-crisp and only
the chamfers are anti-aliased.  GHOST > 0 also draws the unlit segments faintly,
like a real LCD/VFD counter.

usage: seg7.py <installed litegui dir> [ghost alpha 0-255, default 28]
       seg7.py --preview out.png         (mock-ups of the timer bar)
"""
import os, sys
from PIL import Image, ImageDraw

SS = 8
T = 2.0                     # segment thickness
GAP = 1.0                   # tip gap at the joints
SEGS = {                    # lit segments per digit (a top, b top-right, c bottom-right, d bottom, e bottom-left, f top-left, g middle)
    '0': 'abcdef', '1': 'bc', '2': 'abged', '3': 'abgcd', '4': 'fgbc', '5': 'afgcd',
    '6': 'afgedc', '7': 'abc', '8': 'abcdefg', '9': 'abcdfg',
}


def seg_polys(x0, y0, w, h):
    """7 segment polygons for a cell at (x0, y0) of size w x h (pixel units)"""
    xl, xr = x0 + T / 2, x0 + w - T / 2         # vertical centre lines
    yt, ym, yb = y0 + T / 2, y0 + h / 2, y0 + h - T / 2
    t = T / 2

    def hseg(y, xa, xb):
        return [(xa, y), (xa + t, y - t), (xb - t, y - t), (xb, y), (xb - t, y + t), (xa + t, y + t)]

    def vseg(x, ya, yb_):
        return [(x, ya), (x + t, ya + t), (x + t, yb_ - t), (x, yb_), (x - t, yb_ - t), (x - t, ya + t)]

    return {
        'a': hseg(yt, xl + GAP / 2, xr - GAP / 2), 'g': hseg(ym, xl + GAP / 2, xr - GAP / 2),
        'd': hseg(yb, xl + GAP / 2, xr - GAP / 2),
        'f': vseg(xl, yt + GAP / 2, ym - GAP / 2), 'e': vseg(xl, ym + GAP / 2, yb - GAP / 2),
        'b': vseg(xr, yt + GAP / 2, ym - GAP / 2), 'c': vseg(xr, ym + GAP / 2, yb - GAP / 2),
    }


def render(polys_alpha, W, H):
    """[(polygon, alpha)] -> L image W x H (box-filtered from SS x)"""
    big = Image.new('L', (W * SS, H * SS), 0)
    d = ImageDraw.Draw(big)
    for poly, a in polys_alpha:                 # segments never overlap
        d.polygon([(x * SS, y * SS) for x, y in poly], fill=a)
    return big.resize((W, H), Image.BOX)


def glyph(ch, ghost=0):
    """RGBA glyph (white) for '0'-'9' or ':'"""
    if ch == ':':
        W, H = 3, 16                            # 2x2 dots, centred on the upper/lower half of the cell
        polys = [([(1, 4), (3, 4), (3, 6), (1, 6)], 255),         # cols 1-2: pixel-crisp
                 ([(1, 10), (3, 10), (3, 12), (1, 12)], 255)]
    elif ch == '1':
        W, H = 5, 16
        p = seg_polys(-6.0, 1, 10, 14)          # cell placed so its right bar sits on cols 2-3
        polys = [(p['b'], 255), (p['c'], 255)]
    else:
        W, H = 12, 16
        p = seg_polys(1, 1, 10, 14)
        polys = [(p[s], 255 if s in SEGS[ch] else ghost) for s in 'abcdefg' if s in SEGS[ch] or ghost]
    a = render(polys, W, H)
    im = Image.new('RGBA', (W, H), (255, 255, 255, 0))
    im.putalpha(a)
    return im


def install(lg, ghost):
    d = os.path.join(lg, 'theme1', 'number')
    for ch in '0123456789:':
        p = os.path.join(d, 'colon.png' if ch == ':' else ch + '.png')
        old = Image.open(p)
        g = glyph(ch, ghost)
        if old.size != g.size:
            raise SystemExit(f'seg7: {p} is {old.size}, expected {g.size} - not changed')
        g.save(p, optimize=True)
    print(f'seg7: 11 counter glyphs (0-9, colon) drawn as 7-segment digits, ghost {ghost}')


def preview(out):
    bar = (131, 89, 47)                          # timer bar colour (cassette panel)
    rows = []
    for ghost in (0, 28, 48):
        line = Image.new('RGB', (300, 22), bar)
        x = 6
        for k, s in enumerate(('00:00:18', '00:04:33', '01:57:09')):
            for ch in s:
                g = glyph(ch, ghost)
                line.paste(g, (x, 3), g); x += g.width + 1      # 1 px gap, as the player
            x += 18
        rows.append(line)
    sheet = Image.new('RGB', (300 * 3 + 20, (22 * 3 + 12) * len(rows) + 30 + 22 * len(rows)), (25, 25, 25))
    d = ImageDraw.Draw(sheet)
    y = 4
    for ghost, line in zip((0, 28, 48), rows):
        d.text((4, y), f'ghost {ghost}  (3x)', fill=(0, 177, 233)); y += 12
        sheet.paste(line.resize((900, 66), Image.NEAREST), (4, y)); y += 70
    d.text((4, y), '1:1', fill=(0, 177, 233)); y += 12
    for line in rows:
        sheet.paste(line, (4, y)); y += 24
    sheet.save(out)


if __name__ == '__main__':
    if sys.argv[1] == '--preview':
        preview(sys.argv[2])
    else:
        install(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 28)
