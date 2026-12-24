#!/usr/bin/env python3
"""scale_pngs_check.py — build 207 Phase 6: the wall gate for
gen_scale_pngs.py, the generator of the settings-v1 scale bars
(iir_scale.png / dpll_scale.png).

The bug this gate exists for: the generator's font lookup resolved to
<res>/litegui/fonts/ (three dirnames) - a directory that does not exist -
and fell back SILENTLY to Pillow's bitmap default font.  The shipped 206
scale bars carry those wrong-font labels (host-proven: the fixed path
re-renders them byte-different with msyh.ttf).  The fix is four dirnames
(-> <res>/fonts/) plus a LOUD refusal when no font resolves.

The gate is structural, not byte-golden (byte goldens would churn with
every Pillow bump while this check must survive them):

  1. a synthetic dsd_scale.png fixture (320x30, solid distinctive
     colors: the x<51 left block + a canvas) at the DEVICE layout
     <tmp>/usr/resource/litegui/theme1/adjust/, with the font ONLY at
     <tmp>/usr/resource/fonts/ (where the fixed path looks) - the buggy
     three-dirname path finds nothing there;
  2. the generator run for real: outputs exist, are 320x30, the left
     block is copied verbatim from the fixture, the blue ticks sit at
     the spec'd x/y, and the label band under each tick carries real
     text pixels in the track color;
  3. the font is REQUIRED: hiding the font dir makes the generator exit
     non-zero with the refusal message (the silent-fallback regression
     is dead);
  4. --font PATH works from outside the tree (the host/gate route).

usage: scale_pngs_check.py <gen_script> <font_ttf> <workdir>
  (the wall runs it with the repo-tracked SSTRg.TTF as the fixture font)
"""
import os
import shutil
import subprocess
import sys

from PIL import Image

CANVAS = (74, 74, 74, 255)
TICK = (0, 150, 198, 255)
TRACK_FILL = (217, 217, 217, 255)
LEFT = (1, 2, 3, 255)          # the fixture's verbatim-copied left block
REST = (200, 100, 50, 255)     # the fixture's canvas stand-in

n_fail = 0


def check(cond, msg):
    global n_fail
    print(("  ok   " if cond else "  FAIL ") + msg)
    if not cond:
        n_fail += 1


def make_fixture(work):
    theme = os.path.join(work, "usr", "resource", "litegui", "theme1")
    adjust = os.path.join(theme, "adjust")
    os.makedirs(adjust, exist_ok=True)
    src = Image.new("RGBA", (320, 30), REST)
    px = src.load()
    for y in range(30):
        for x in range(51):
            px[x, y] = LEFT
    src.save(os.path.join(adjust, "dsd_scale.png"))
    return theme, adjust


def run_gen(gen, theme, font=None):
    cmd = [sys.executable, gen, theme]
    if font:
        cmd += ["--font", font]
    return subprocess.run(cmd, capture_output=True, text=True)


def ticks_and_labels_ok(path, tick_x, values):
    im = Image.open(path).convert("RGBA")
    px = im.load()
    ok = im.size == (320, 30)
    # the left block is copied verbatim (x<51), the rest re-painted
    ok = ok and px[10, 15] == LEFT and px[60, 20] != REST
    for tx in tick_x:
        for (x, y) in ((tx, 5), (tx + 2, 5), (tx, 14), (tx + 2, 14)):
            if px[x, y] != TICK:
                ok = False
        if px[tx + 3, 5] != CANVAS or px[tx, 4] != CANVAS:
            ok = False
    # real label text: a substantial band of non-canvas pixels under
    # each tick (the text draws at y=16 with a ~9 px font; thin glyphs
    # like '60' can antialias without a single exact-fill pixel, so the
    # check counts label pixels instead of hunting pure ones).  The
    # window stays right of the verbatim-copied left block (x<51),
    # whose own pixels are not canvas.
    for tx in tick_x:
        x0 = max(55, tx - 30)
        band = [px[x, y] for x in range(x0, min(320, tx + 30))
                for y in range(16, 26)]
        if sum(1 for p in band if p != CANVAS) < 12:
            ok = False
    return ok


def main():
    gen, font, work = sys.argv[1], sys.argv[2], sys.argv[3]
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work, exist_ok=True)

    print("== 1. the device-layout fixture (font only at <res>/fonts)")
    theme, adjust = make_fixture(work)
    fonts_dir = os.path.join(work, "usr", "resource", "fonts")
    os.makedirs(fonts_dir, exist_ok=True)
    shutil.copy(font, os.path.join(fonts_dir, "msyh.ttf"))
    check(os.path.exists(os.path.join(fonts_dir, "msyh.ttf")), "fixture tree built")

    print("== 2. the generator renders with the resolved font")
    r = run_gen(gen, theme)
    check(r.returncode == 0, f"generator exits 0 ({r.stderr.strip()[:120]})")
    iir = os.path.join(adjust, "iir_scale.png")
    dpll = os.path.join(adjust, "dpll_scale.png")
    check(os.path.exists(iir) and os.path.exists(dpll), "both scale bars written")
    if os.path.exists(iir) and os.path.exists(dpll):
        check(ticks_and_labels_ok(iir, [59, 139, 219, 299], 4),
              "iir_scale: 320x30, left block verbatim, 4 blue ticks, label text")
        check(ticks_and_labels_ok(dpll, [59, 119, 179, 239, 299], 5),
              "dpll_scale: 320x30, left block verbatim, 5 blue ticks, label text")

    print("== 3. no font -> LOUD refusal (the silent fallback is dead)")
    shutil.rmtree(fonts_dir)
    r2 = run_gen(gen, theme)
    check(r2.returncode != 0, "generator fails without a font")
    check("no UI font" in (r2.stderr + r2.stdout) and "Refusing" in (r2.stderr + r2.stdout),
          "the refusal message names the problem")

    print("== 4. --font PATH renders from outside the tree")
    r3 = run_gen(gen, theme, font=font)
    check(r3.returncode == 0, "--font works (host/gate route)")
    check(ticks_and_labels_ok(iir, [59, 139, 219, 299], 4),
          "--font output carries the ticks and label text too")

    shutil.rmtree(work, ignore_errors=True)
    if n_fail:
        print(f"SCALE-PNGS: {n_fail} FAILURES")
        return 1
    print("ALL SCALE PNG CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
