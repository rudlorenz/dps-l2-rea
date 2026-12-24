#!/usr/bin/env python3
"""gen_scale_pngs.py — draw the settings-v1 scale bars for the DSD-Gain-style
adjust dialogs (libdpsmod scale clone, rows 9/10).

The stock DSD Gain dialog renders ONE 320x30 bar image (theme1/adjust/
dsd_scale.png) plus N pointer sprites (theme1/adjust/pointer.png) at the
tick positions.  The bar image carries the whole visual: dark 320x30
canvas, tan bracket + light track box on the left (x=3..50), tan
baseline y=15 from x=59, 3px blue ticks (y=5..14) at 40px pitch and the
VALUE TEXT drawn in at y~17..24 under each tick.

We cannot reuse dsd_scale.png for 4/5-step scales (its 7 ticks would
show), so this derives two new bars from it: everything from x=51 right
is erased to the canvas grey and redrawn with our tick pitch and value
labels; the left bracket/track block is copied verbatim.

Output (install into the rootfs at usr/resource/litegui/theme1/adjust/):
    iir_scale.png   4 ticks (pitch 80): 47.44 / 50 / 60 / 70
    dpll_scale.png  5 ticks (pitch 60): 15 / 10 / 5 / 1 / Off
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

SRC = "adjust/dsd_scale.png"
OUT = ("iir_scale.png", "dpll_scale.png")

# tick geometry: first/last tick match stock (x=59 .. x=299)
SCALES = [
    # (file, values, tick x positions, pointer x = tick - 3 (stock: 59 -> 56))
    ("iir_scale.png", ["47.44", "50", "60", "70"],
     [59, 139, 219, 299], [56, 136, 216, 296]),
    ("dpll_scale.png", ["15", "10", "5", "1", "Off"],
     [59, 119, 179, 239, 299], [56, 116, 176, 236, 296]),
]

CANVAS = (74, 74, 74, 255)     # the 320x30 dark grey
TRACK = (103, 103, 103, 255)   # the track box border grey
TRACK_FILL = (217, 217, 217, 255)   # the light grey track / text
TAN = (217, 133, 49, 255)      # the tan bracket + baseline
TICK = (0, 150, 198, 255)      # the blue ticks


def build(src_path, out_dir, font_path=None):
    src = Image.open(src_path).convert("RGBA")
    w, h = src.size
    assert (w, h) == (320, 30), f"unexpected dsd_scale.png size {w}x{h}"
    px = src.load()

    # 207 Phase 6: the font lookup used THREE dirnames, which
    # resolves to <res>/litegui/fonts/ - a directory that does not exist.
    # It then fell back SILENTLY to Pillow's bitmap default font, and the
    # shipped iir/dpll scale bars carry its labels (md5 f7529b52…/46f053ee…
    # vs the msyh-rendered 28914efe…/94f77446…).  Fixed: FOUR dirnames ->
    # <res>/fonts/, and no silent fallback - a missing font is an error.
    font = None
    if font_path:
        font = ImageFont.truetype(font_path, 9)
    else:
        for cand in ("msyh.ttf", "Korean.ttf"):
            p = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(
                os.path.dirname(src_path)))), "fonts", cand)   # <res>/fonts/<font>
            if os.path.exists(p):
                font = ImageFont.truetype(p, 9)
                break
    if font is None:
        raise SystemExit(
            "gen_scale_pngs: no UI font found (<res>/fonts/msyh.ttf|Korean.ttf "
            f"for {src_path!r}); pass --font PATH.  Refusing to draw the "
            "fallback bitmap font silently (that is how the 206 scale bars "
            "shipped with the wrong labels).")

    for fname, values, tick_x, _ in SCALES:
        im = Image.new("RGBA", (320, 30))
        d = ImageDraw.Draw(im)
        # 1. canvas + the left bracket/track block copied verbatim (x<51)
        for y in range(30):
            for x in range(320):
                im.putpixel((x, y), CANVAS)
        for y in range(30):
            for x in range(51):
                im.putpixel((x, y), px[x, y])
        # 2. tan baseline (stock: y=15, x=59..319)
        for x in range(59, 320):
            im.putpixel((x, 15), TAN)
        # 3. blue ticks: 3px wide, y=5..14 (stock shape)
        for tx in tick_x:
            for y in range(5, 15):
                im.putpixel((tx, y), TICK)
                im.putpixel((tx + 1, y), TICK)
                im.putpixel((tx + 2, y), TICK)
        # 4. value labels centered under each tick (stock band y=17..24)
        for tx, v in zip(tick_x, values):
            tw = d.textlength(v, font=font)
            d.text((tx + 1 - tw / 2, 16), v, font=font, fill=TRACK_FILL)
        out = os.path.join(out_dir, fname)
        im.save(out)
        print(f"wrote {out} ({os.path.getsize(out)} B): ticks at {tick_x}, "
              f"labels {values}")


if __name__ == "__main__":
    theme_dir = sys.argv[1] if len(sys.argv) > 1 else "."
    font_path = None
    if "--font" in sys.argv:
        font_path = sys.argv[sys.argv.index("--font") + 1]
    src = os.path.join(theme_dir, SRC)
    build(src, os.path.join(theme_dir, "adjust"), font_path=font_path)
    print("pointer x tables for the .so (tick - 3):")
    for fname, _, tick_x, ptr_x in SCALES:
        print(f"  {fname}: {{{', '.join(str(p) for p in ptr_x)}}}")
