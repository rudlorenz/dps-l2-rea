#!/usr/bin/env python3
"""
Redraw the text baked into theme images with the UI font (Sony SST, see
merge_font.py), so the Now Playing screen uses one typeface everywhere.

Images (canvas sizes, colours and positions stay exactly as installed - the player
draws them at fixed coordinates):
  number/0-9, colon, slash, percent, L, R, -_b   time counters (00:04:33) etc.
  topbar/bal (text part only, headphone icon kept), gain_high/low (G=H, G=L),
  aptx_a/aptx_s (A, S)
  playing/menu/gain_high0/1, gain_low0/1, spdif_out0/1 (S/P; 0 = white, 1 = blue)

For each image: colour = its dominant opaque colour; the old text's ink box gives
the cap height (glyphs of one group share one font size so e.g. all digits match),
the baseline (= ink bottom) and the position (top bar: left edge, so the
spacing to the neighbouring icons stays; elsewhere: centre).  The text is rendered with
FreeType hinting at the native pixel size (crisp, no resampling); a glyph that is
wider than its slot is rendered 4x and squeezed horizontally into it.

Fonts: given a folder with the SST family (mod/fonts/sst), each group uses the
weight in WEIGHTS (Medium, Medium Condensed for narrow symbols; falling back to
SSTRg.TTF); given one .ttf, every group uses it.

usage: theme_font.py <installed litegui dir> <font.ttf | SST font folder>
"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

# (path, text, group, x0 of the text area)  group: font size shared by members
JOBS = [(f'number/{c}.png', c, 'digits', 0) for c in '0123456789'] + [
    ('number/colon.png', ':', 'digits', 0),
    ('number/slash.png', '/', 'small', 0),
    ('number/percent.png', '%', 'small', 0),
    ('number/L.png', 'L', 'small', 0),
    ('number/R.png', 'R', 'small', 0),
    ('number/-_b.png', '-', 'small', 0),
    ('topbar/bal.png', 'BAL', 'bal', 22),
    ('topbar/gain_high.png', 'G=H', 'gain', 0),
    ('topbar/gain_low.png', 'G=L', 'gain', 0),
    ('topbar/aptx_a.png', 'A', 'aptx', 0),
    ('topbar/aptx_s.png', 'S', 'aptx', 0),
    ('playing/menu/gain_high0.png', 'G=H', 'gain', 0),
    ('playing/menu/gain_high1.png', 'G=H', 'gain', 0),
    ('playing/menu/gain_low0.png', 'G=L', 'gain', 0),
    ('playing/menu/gain_low1.png', 'G=L', 'gain', 0),
    ('playing/menu/spdif_out0.png', 'S/P', 'spdif', 0),
    ('playing/menu/spdif_out1.png', 'S/P', 'spdif', 0),
]
# reference glyph of each group whose ink height must equal the old cap height
REF = {'digits': '0', 'small': 'L', 'bal': 'B', 'gain': 'H', 'aptx': 'A', 'spdif': 'P'}
# SST weight per group when a font folder is given.  Medium: at 12-14 px it gives
# the digits/labels solid ~2 px strokes (Regular looks thin next to the stock
# outlined digits, Bold/Heavy start to fill in the counters of 0/6/8/9);
# condensed for the narrow symbol slots (% is 6 px wide, L/R 8-9 px).
WEIGHTS = {'digits': 'SSTMedium.TTF', 'small': 'SSTMediumCn.TTF', 'bal': 'SSTMedium.TTF',
           'gain': 'SSTMedium.TTF', 'aptx': 'SSTMedium.TTF', 'spdif': 'SSTMedium.TTF'}
SS = 4


def font_for(font, grp):
    if not os.path.isdir(font):
        return font
    p = os.path.join(font, WEIGHTS[grp])
    return p if os.path.exists(p) else os.path.join(font, 'SSTRg.TTF')


def ink_box(im, x0=0):
    a = im.getchannel('A').point(lambda v: 255 if v > 40 else 0)
    b = a.crop((x0, 0, im.width, im.height)).getbbox()
    return (b[0] + x0, b[1], b[2] + x0, b[3]) if b else None


def dominant(im, x0=0):
    cnt = {}
    for y in range(im.height):
        for x in range(x0, im.width):
            p = im.getpixel((x, y))
            if p[3] > 200:
                cnt[p[:3]] = cnt.get(p[:3], 0) + 1
    return max(cnt, key=cnt.get) if cnt else (255, 255, 255)


def size_for(fontpath, ch, h):
    """largest pixel size whose hinted rendering of ch is <= h px tall"""
    best = 6
    for s in range(6, 64):
        f = ImageFont.truetype(fontpath, s)
        b = f.getmask(ch).getbbox()
        if b and b[3] - b[1] <= h:
            best = s
        elif b:
            break
    return best


def render(fontpath, size, text, color, box, ib, align):
    """text into box=(x0, y0, x1, y1), placed like the old ink box ib:
    baseline = ib bottom (dash: centred on ib; colon: centred on the digit height);
    align 'c' = centred on ib, 'l' = ink starts at ib left"""
    f = ImageFont.truetype(fontpath, size)
    l, t, r, b = f.getbbox(text, anchor='ls')
    w = r - l
    W = box[2] - box[0]
    base = ib[3]
    if text == '-':
        base = round((ib[1] + ib[3]) / 2 - (t + b) / 2)
    elif text == ':':                           # centred on the digits (canvas = digit band)
        base = round(box[3] / 2 - (t + b) / 2)
    layer = Image.new('L', (box[2], box[3]), 0)
    if w <= W:
        x = round((ib[0] + ib[2]) / 2 - (l + r) / 2) if align == 'c' else ib[0] - l
        x = max(box[0] - l, min(x, box[2] - r))
        ImageDraw.Draw(layer).text((x, base), text, font=f, fill=255, anchor='ls')
    else:                                       # too wide: render 4x, squeeze into the slot
        fb = ImageFont.truetype(fontpath, size * SS)
        lb, tb, rb, bb = fb.getbbox(text, anchor='ls')
        big = Image.new('L', (rb - lb + 2 * SS, box[3] * SS), 0)
        ImageDraw.Draw(big).text((-lb + SS, base * SS), text, font=fb, fill=255, anchor='ls')
        bx = big.getbbox()
        big = big.crop((bx[0], 0, bx[2], big.height))
        small = big.resize((W, box[3]), Image.LANCZOS)
        layer.paste(small, (box[0], 0))
    out = Image.new('RGBA', layer.size, color + (0,))
    out.putalpha(layer)
    return out


def main(lg, font):
    t1 = os.path.join(lg, 'theme1')
    jobs = []
    for rel, text, grp, x0 in JOBS:
        p = os.path.join(t1, rel)
        if not os.path.exists(p):
            print(f'theme_font: {rel} missing - skipped'); continue
        im = Image.open(p).convert('RGBA')
        ib = ink_box(im, x0)
        if not ib:
            print(f'theme_font: {rel} has no ink - skipped'); continue
        jobs.append((p, rel, text, grp, x0, im, ib))
    # group size: reference glyph height = smallest old cap height in the group
    # (members whose own text is the reference glyph or a digit define it)
    sizes = {}
    for grp in {j[3] for j in jobs}:
        hs = [ib[3] - ib[1] for p, rel, text, g, x0, im, ib in jobs if g == grp and (REF[grp] in text or text.isdigit())]
        if not hs:
            hs = [ib[3] - ib[1] for p, rel, text, g, x0, im, ib in jobs if g == grp]
        sizes[grp] = size_for(font_for(font, grp), REF[grp], min(hs))
    n = 0
    for p, rel, text, grp, x0, im, ib in jobs:
        color = dominant(im, x0)
        box = (x0, 0, im.width, im.height)
        txt = render(font_for(font, grp), sizes[grp], text, color, box, ib, 'l' if rel.startswith('topbar/') else 'c')
        out = im.copy()
        if x0:                                  # keep the icon left of the text area
            out.paste(Image.new('RGBA', (im.width - x0, im.height), (0, 0, 0, 0)), (x0, 0))
        else:
            out = Image.new('RGBA', im.size, (0, 0, 0, 0))
        out.alpha_composite(txt)
        out.save(p, optimize=True)
        n += 1
    print(f'theme_font: {n} images redrawn: ' +
          ', '.join(f'{g} {os.path.basename(font_for(font, g))} {s}px' for g, s in sorted(sizes.items())))


if __name__ == '__main__':
    main(*sys.argv[1:3])
