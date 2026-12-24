#!/usr/bin/env python3
"""gen_fir_personalities.py — design + emit the ES9038PRO custom-FIR
"personality" kernels for the dpsmod filter-character feature
(specs/fir_personality_spec.md, report §26.3).

The stage-1 custom-FIR RAM (128 Q31 words, kernel rodata image at
0x8041d5a4 in stock V1.3) is, per both device-proven tables, a single
polyphase-position pulse at position 3 (idx 24..31).  The response model
below reproduces every response number recorded in report §26.2 for the
stock (vendor-designed) and 204 (NOS unity-pulse) tables to <= 0.01 dB.

Design law (safe class):
  g[0..7] = words idx 24..31;  g[0] = 0 (both known-good tables);
  sum(g) == 2.0 exactly (Q31 word sum == 2^32 ulp, compensated on the
  largest tap);  |g| <= 1.0 (Q31 representable, 1.0 = 0x7FFFFFFF).

Response model: |H(f)| = |sum_d c[d] e^{-j 2 pi f d / (8 fs)}|
(droop relative to DC; first-image ratio for a tone at f is
|H(fs - f)| / |H(f)|).  Stage-2 (idx 12/13 = 0.9359 taps, delays 12/13
at the 8x rate) rides on top unchanged for every personality and adds
~ -0.14 dB @20 kHz; the IIR corner (reg 7 [2:1]) is the real
anti-imaging low-pass behind every kernel (report §16.2).

Usage:
  python3 gen_fir_personalities.py            # tables + response report
  python3 gen_fir_personalities.py --c NAME   # C array for the .so
  python3 gen_fir_personalities.py --sh NAME  # adb/es9038_test echo
                                              # script for one table
"""
import math
import sys

FS = 44100.0
E8FS = 8 * FS
Q31 = 1 << 31

# exact stock V1.3 stage-1 words (idx 24..31), read from the kernel image
VENDOR_WORDS = [0x00000000, 0x1B1C4DA5, 0x5378435D, 0x5B174C51,
                0x2AF75D0C, 0x0A646235, 0x01905F97, 0xFF6803D5]
# stock stage-2 image (16 words, idx 12/13 nonzero — the loader's image)
STAGE2_WORDS = {12: 0x77CA8D00, 13: 0x77CA8D00}


def leaky(r):
    """Geometric-decay pulse g[p] ~ r^(p-1), p = 1..7.

    One parameter spans NOS (r -> 0: narrow pulse) to ZOH (r = 1:
    uniform 7-phase hold); monotone passband, minimum-phase (energy
    front-loaded, no pre-ring).  r >= ~0.54 keeps the peak <= 1.0.
    """
    g = [0.0] + [r ** (p - 1) for p in range(1, 8)]
    s = sum(g)
    return [0.0] + [2.0 * c / s for c in g[1:]]


def deep_soft():
    """Linear-phase symmetric kernel from the design-space scan
    (report §26.3): deepest image cut of the safe class, ~-3 dB @20k."""
    return [0.0, 0.68, 0.28, 0.04, 0.04, 0.28, 0.68, 0.0]


def hann_sinc(ntaps, fc):
    """Probe-gated multi-position linear-phase low-pass (NOT safe class).

    fc = 2*cutoff/fs.  ntaps=64 (8 positions, idx 0..63) gives the real
    "apodizing" character; requires the multi-position confirmation
    probe (spec §4) before shipping.
    """
    n0 = (ntaps - 1) / 2
    h = []
    for i in range(ntaps):
        x = (i - n0) / 8.0
        s = 1.0 if abs(x) < 1e-9 else math.sin(math.pi * fc * x) / (math.pi * x)
        w = 0.5 * (1 - math.cos(2 * math.pi * (i + 1) / (ntaps + 1)))
        h.append(s * w)
    h[0] = 0.0
    tot = sum(h)
    return [2.0 * c / tot for c in h]


PERSONALITIES = {
    # name: (safe?, kernel g[0..7] floats OR None for word-level defs)
    "nos_pulse": (True, [0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0, 0.0]),
    "nos_mild":  (True, leaky(0.70)),
    "nos_soft":  (True, leaky(0.85)),
    "zoh":       (True, leaky(1.00)),
    "deep_soft": (True, deep_soft()),
    "hiby_ref":  (True, None),          # exact stock words
    "zoh8":      (False, [0.25] * 8),   # phase-0 probe
    "apod_long": (False, hann_sinc(64, 0.95)),
}


def q31_table(g):
    """floats -> Q31 words, sum compensated toward exactly 2^32 ulp.

    +1.0 is not representable in Q31 (0x7FFFFFFF is 1 ulp short), so a
    unity-pulse table can end 1..2 ulp short — the same convention as
    the shipped NOS table itself (sum 2^32-2); the vendor table hits
    2^32 exactly.  Residue goes on the largest tap when it fits.
    """
    words = [max(-(1 << 31), min((1 << 31) - 1, round(c * Q31))) for c in g]
    resid = (1 << 32) - sum(words)
    if resid:
        i = max(range(len(words)), key=lambda j: abs(words[j]))
        if abs(words[i] + resid) < (1 << 31):
            words[i] += resid
    for w in words:
        assert -(1 << 31) <= w < (1 << 31), "Q31 overflow"
    return words


def stage1_image(name):
    """128-word stage-1 RAM image for one personality."""
    safe, g = PERSONALITIES[name]
    if name == "hiby_ref":
        pulse = VENDOR_WORDS
    else:
        pulse = [w & 0xFFFFFFFF for w in q31_table(g)]
    img = [0] * 128
    if len(pulse) == 8:
        img[24:32] = pulse
    else:                                # multi-position kernel
        img[0:len(pulse)] = pulse
    return img


def H(img, f):
    """stage-1 response of a full 128-word image."""
    th = 2.0 * math.pi * f / E8FS
    re = im = 0.0
    for d, w in enumerate(img):
        if w:
            c = (w - (1 << 32) if w >= (1 << 31) else w) / Q31
            re += c * math.cos(th * d)
            im -= c * math.sin(th * d)
    return math.hypot(re, im)


def db(x):
    return 20.0 * math.log10(x) if x > 0 else float("-inf")


def report(img):
    dc = H(img, 0.0)
    droop = [db(H(img, f) / dc) for f in (5000, 10000, 15000, 20000, 22050)]
    img_r = [db(H(img, FS - f) / H(img, f)) for f in (5000, 10000, 15000)]
    mono = all(H(img, i * FS / 44.1) >= H(img, (i + 1) * FS / 44.1) - 1e-9
               for i in range(0, 44) if (i + 1) * FS / 44.1 <= 22050)
    return droop, img_r, mono


def check(img, name):
    words = [w - (1 << 32) if w >= (1 << 31) else w for w in img]
    s = sum(words)
    assert abs(s - (1 << 32)) <= 2, f"{name}: Q31 sum {s}"
    assert max(abs(w) for w in words) < (1 << 31), f"{name}: Q31 overflow"


def main():
    print(f"{'personality':12s} {'sum':>9s}  droop 5k/10k/15k/20k/22k dB"
          f"          img 5k/10k/15k dB        mono")
    for name in PERSONALITIES:
        safe, _ = PERSONALITIES[name]
        img = stage1_image(name)
        check(img, name)
        droop, img_r, mono = report(img)
        flag = "" if safe else "  [probe-gated]"
        print(f"{name:12s} {sum(1 for w in img if w):>3d} nz    "
              + " ".join(f"{d:+.2f}" for d in droop)
              + "   " + " ".join(f"{d:+7.1f}" for d in img_r)
              + f"   {'Y' if mono else 'N'}{flag}")
    print("\n(all: Q31 word sum == 2^32 +-2 ulp (unity-pulse tables land"
          " 1-2 ulp short, the shipped NOS table's own convention;"
          " vendor exact), |c| < 1.0; stage-2 image (idx 12/13 ="
          " 0x77CA8D00) uploaded unchanged with every table)")

    if "--c" in sys.argv:
        name = sys.argv[sys.argv.index("--c") + 1]
        img = stage1_image(name)
        print(f"\n/* stage-1 RAM image: {name} (gen_fir_personalities.py) */")
        print(f"static const unsigned int fir_{name}[128] = {{")
        for i in range(0, 128, 8):
            print("    " + " ".join(f"0x{w:08X}," for w in img[i:i + 8]))
        print("};")

    if "--inc" in sys.argv:
        # 207: emit -> include.  ALL SIX stage-1 tables as the
        # tracked include the .so compiles - the hand-copied blocks in
        # libdpsmod_trace.c are gone, so a hand-typed word can never ship
        # again (build-206 once shipped a hand-typed table wrong).  The
        # write is content-stable: a clean regenerating run rewrites
        # nothing.  checks.fir-gen-golden parses this file and verifies
        # every word against the generator's model.
        import os
        out = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "libdpsmod", "fir_tables.inc")
        text = ("/* fir_tables.inc - GENERATED by gen_fir_personalities.py"
                " --inc; do not edit.\n"
                " * The six per-pick stage-1 RAM images (128 Q31 words"
                " each).  libdpsmod_trace.c\n"
                " * #includes this file; tests/fir_gen_check.py verifies"
                " every word against the\n"
                " * generator's dB model + the spec table"
                " (checks.fir-gen-golden). */\n")
        for name in ("nos_pulse", "nos_mild", "nos_soft", "zoh",
                     "deep_soft", "hiby_ref"):
            img = stage1_image(name)
            text += f"/* stage-1 RAM image: {name} (gen_fir_personalities.py) */\n"
            text += f"static const unsigned int fir_{name}[128] = {{\n"
            for i in range(0, 128, 8):
                text += "    " + " ".join(f"0x{w:08X}," for w in img[i:i + 8]) + "\n"
            text += "};\n"
        old = None
        if os.path.exists(out):
            with open(out) as f:
                old = f.read()
        if old != text:
            with open(out, "w") as f:
                f.write(text)
            print(f"wrote {out}")
        else:
            print(f"{out} unchanged")

    if "--sh" in sys.argv:
        name = sys.argv[sys.argv.index("--sh") + 1]
        img = stage1_image(name)
        print(f"# probe upload: {name} — stage-1 only (reg 32 stage bit 0)")
        print("T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test")
        for i, w in enumerate(img):
            print(f'echo "32 0x{i:02X}" > $T')
            for j in range(4):
                print(f'echo "{33+j} 0x{(w >> (8*j)) & 0xFF:02X}" > $T')
            print('echo "37 0x02" > $T')
        print("# stage-1 loop end: drop prog_we (the vendor loader's ending)")
        print('echo "37 0x04" > $T')
        print('# stage-2 image (16 words, stage bit 0x80)')
        for i in range(16):
            w = STAGE2_WORDS.get(i, 0)
            print(f'echo "32 0x{0x80 | i:02X}" > $T')
            for j in range(4):
                print(f'echo "{33+j} 0x{(w >> (8*j)) & 0xFF:02X}" > $T')
            print('echo "37 0x02" > $T')
        print("# stage-2 loop end: the same ending (report 26.3: 'same ending')")
        print('echo "37 0x04" > $T')
        print('echo "37 0x05" > $T   # engage: prog_en | stage2_even')


if __name__ == "__main__":
    main()
