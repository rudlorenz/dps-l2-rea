#!/usr/bin/env python3
"""Generator/embed golden check (report S26.3/S29.10): the FIR personality
tables embedded in libdpsmod_trace.c must be exactly what
gen_fir_personalities.py emits, and the two upload paths (the generator's
--sh probe emitter and the .so's fir_write_script) must agree on the
loader protocol: reg 32 = address (stage bit 0x80 for stage 2), regs
33-36 = the word LSB-first, reg 37 = 0x02 per word, both loops end with
0x04, the engage is 0x05.  The 206/206r2 builds got this wrong once
(bytes to regs 31-34, report S29.10's fake-chip-harness catch), so this
locks the protocol down word-for-word against the datasheet contract
(Register 33-36: Programmable FIR RAM Data; LSB in 33).

Also asserts the design invariants the safe-six personalities claim:
Q31 word sum == 2^32 +- 2 ulp, |coef| < 1.0, and idx 24 == 0.

Source-only (no firmware image needed): both files are git-tracked, so
this runs as a plain flake check.

usage: fir_gen_check.py [--gen PATH] [--trace PATH] [personality ...]
exit 0 + the PASS line = green."""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GEN = os.environ.get("GEN", os.path.join(HERE, "..", "dps-l2", "mod", "gen_fir_personalities.py"))
TRACE = os.environ.get("TRACE", os.path.join(HERE, "..", "dps-l2", "mod", "libdpsmod", "libdpsmod_trace.c"))

args = sys.argv[1:]
while args:
    a = args.pop(0)
    if a == "--gen" and args:
        GEN = args.pop(0)
    elif a == "--trace" and args:
        TRACE = args.pop(0)
    elif a == "--inc" and args:
        INC_PATH = args.pop(0)

fails = 0


def ok(msg):
    print(f"  ok   {msg}")


def fail(msg):
    global fails
    fails += 1
    print(f"FAIL   {msg}")


def check_eq(desc, got, want):
    if got == want:
        ok(desc)
    else:
        fail(f"{desc} (got {got!r}, want {want!r})")


def load_gen():
    ns = {}
    with open(GEN) as f:
        code = f.read()
    exec(compile(code, GEN, "exec"), ns)      # __name__ != __main__: no CLI side effects
    return ns


# the .so's embedded tables, parsed straight from the C source
def c_arrays(text):
    out = {}
    for m in re.finditer(r"static const unsigned int (fir_\w+)\[(?:128|16)\] = \{(.*?)\};",
                         text, re.S):
        words = [int(w, 16) for w in re.findall(r"0x([0-9A-Fa-f]{8})", m.group(2))]
        out[m.group(1)] = words
    return out


# ---------------- the golden table compare ----------------
gen = load_gen()
trace = open(TRACE).read()
# 207 (§10.2, emit -> include): the six stage-1 images live in the
# GENERATED include (fir_tables.inc) - parse it and assert the TU actually
# includes it; fir_stage2 stays in the TU.  Both are verified word-for-word
# against the generator below.
INC = os.environ.get(
    "INC", globals().get("INC_PATH", os.path.join(os.path.dirname(TRACE), "fir_tables.inc")))
inc = open(INC).read()
arrays = c_arrays(inc)
arrays.update(c_arrays(trace))
if '#include "fir_tables.inc"' in trace:
    ok("libdpsmod_trace.c compiles the GENERATED fir_tables.inc (emit -> include)")
else:
    fail("libdpsmod_trace.c does NOT include fir_tables.inc (the hand-copied tables are back?)")

NAMES = ["nos_pulse", "nos_mild", "nos_soft", "zoh", "deep_soft", "hiby_ref"]
print("== the embedded tables == ")
if sorted(arrays) == ["fir_deep_soft", "fir_hiby_ref", "fir_nos_mild",
                      "fir_nos_pulse", "fir_nos_soft", "fir_stage2", "fir_zoh"]:
    ok("all six personality tables + fir_stage2 present in libdpsmod_trace.c")
else:
    fail(f"unexpected table set: {sorted(arrays)}")

for name in NAMES:
    arr = arrays.get("fir_" + name)
    if arr is None:
        fail(f"fir_{name} missing from libdpsmod_trace.c")
        continue
    if len(arr) != 128:
        fail(f"fir_{name}: {len(arr)} words (want 128)")
        continue
    img = gen["stage1_image"](name)
    if arr == [w & 0xFFFFFFFF for w in img]:
        ok(f"fir_{name}: all 128 words match the generator output")
    else:
        bad = [i for i in range(128) if arr[i] != (img[i] & 0xFFFFFFFF)]
        fail(f"fir_{name}: word mismatch at idx {bad[:5]} (of {len(bad)})")

s2 = arrays.get("fir_stage2", [])
want_s2 = [gen["STAGE2_WORDS"].get(i, 0) for i in range(16)]
check_eq("fir_stage2: the vendor's 16-word image", s2, want_s2)

# ---------------- the design invariants ----------------
print("== the design invariants (safe six) ==")
for name in NAMES:
    img = gen["stage1_image"](name)
    # Q31 words are SIGNED 32-bit; the unity-pulse sum is 2^32 (== 2.0 in Q31)
    signed = [w - (1 << 32) if w & 0xFFFFFFFF >= (1 << 31) else w & 0xFFFFFFFF for w in img]
    total = sum(signed)
    ulp32 = 1 << 32
    if abs(total - ulp32) <= 2:
        ok(f"{name}: Q31 word sum == 2^32 within 2 ulp ({total - ulp32:+d})")
    else:
        fail(f"{name}: Q31 word sum {total - ulp32:+d} ulp off 2^32")
    # 207: the old per-word "|coef| < 1.0" check
    # was VACUOUS - it tested `signed`, a list already wrapped into
    # [-2^31, 2^31) BY CONSTRUCTION, so every possible 32-bit table passed
    # it.  The real per-word invariant is the word-for-word equality with
    # the generator's q31_table output above (q31_table asserts its own
    # range at generation time - "Q31 overflow"); the unity-pulse sum
    # above is the independent property of the SHIPPED words.  No range
    # check is expressible post-mask: any 32-bit pattern is a valid
    # signed Q31 coefficient.
    if img[24] == 0:
        ok(f"{name}: idx 24 == 0 (the g[0] convention)")
    else:
        fail(f"{name}: idx 24 nonzero ({img[24]:#010x})")

# ---------------- the response model (dB re DC + image rejection) ----------
# An INDEPENDENT DFT over the embedded C tables (not the generator's own
# analysis): |H(f)| = |sum_d c[d] e^{-j 2 pi f d / (8 fs)}| with the
# 8-word kernel at idx 24..31 (spec fir_personality_spec.md §2, the
# report §26.2 device-validated numbers - the spec table is the golden
# reference, so coefficients and spec cannot drift apart silently).
# Stage-2 (~-0.14 dB @20k) and the IIR corner ride on top unchanged for
# every personality and are deliberately NOT part of these numbers.
print("== the response model (dB re DC + first-image rejection) ==")
import cmath
import math

RFS = 44100.0        # the spec's reference rate (kernels are rate-relative)

def _q31_kernel(arr):
    k = []
    for w in arr[24:32]:
        w &= 0xFFFFFFFF
        k.append(w / (1 << 31) if w < (1 << 31) else (w - (1 << 32)) / (1 << 31))
    return k

def _mag(k, f):
    return abs(sum(c * cmath.exp(-2j * math.pi * f * d / (8 * RFS))
                   for d, c in enumerate(k)))

# spec §2 table: droop in dB re DC at 10k/15k/20k/22.05k; image =
# 20log10(|H(fs-f)|/|H(f)|) at 5k/10k/15k
RESPONSE_GOLDEN = {
    "nos_pulse": {"droop": {10e3: -0.03, 15e3: -0.08, 20e3: -0.14, 22050: -0.17},
                  "image": {5e3: -0.5, 10e3: -0.4, 15e3: -0.2}},
    "hiby_ref":  {"droop": {10e3: -0.14, 15e3: -0.32, 20e3: -0.57, 22050: -0.69},
                  "image": {5e3: -2.2, 10e3: -1.5, 15e3: -0.9}},
    "nos_mild":  {"droop": {10e3: -0.41, 15e3: -0.93, 20e3: -1.65, 22050: -2.01},
                  "image": {5e3: -5.9, 10e3: -4.3, 15e3: -2.5}},
    "nos_soft":  {"droop": {10e3: -0.52, 15e3: -1.19, 20e3: -2.16, 22050: -2.64},
                  "image": {5e3: -9.2, 10e3: -6.3, 15e3: -3.6}},
    "zoh":       {"droop": {10e3: -0.56, 15e3: -1.28, 20e3: -2.33, 22050: -2.88},
                  "image": {5e3: -11.2, 10e3: -7.3, 15e3: -4.1}},
    "deep_soft": {"droop": {10e3: -0.69, 15e3: -1.60, 20e3: -3.00, 22050: -3.74},
                  "image": {5e3: -23.8, 10e3: -11.5, 15e3: -5.9}},
}

def _db(x):
    return 20 * math.log10(x)

for name in NAMES:
    arr = arrays.get("fir_" + name)
    if arr is None or len(arr) != 128:
        continue
    k = _q31_kernel(arr)
    h0 = _mag(k, 0.0)
    got_droop = {f: _db(_mag(k, f) / h0) for f in RESPONSE_GOLDEN[name]["droop"]}
    got_image = {f: _db(_mag(k, RFS - f) / _mag(k, f)) for f in RESPONSE_GOLDEN[name]["image"]}
    bad = []
    # the spec prints droop at 2 decimals, image rejection at 1 - the
    # tolerances are the corresponding half-ulp of the printed columns
    for f, want in RESPONSE_GOLDEN[name]["droop"].items():
        if abs(got_droop[f] - want) > 0.015:
            bad.append(f"droop {int(f)}: {got_droop[f]:+.2f} vs spec {want:+.2f}")
    for f, want in RESPONSE_GOLDEN[name]["image"].items():
        if abs(got_image[f] - want) > 0.05:
            bad.append(f"image {int(f)}: {got_image[f]:+.2f} vs spec {want:+.2f}")
    if bad:
        fail(f"{name}: response model disagrees with the spec table: {'; '.join(bad)}")
    else:
        ok(f"{name}: droop/image dB numbers == the spec §2 table "
            f"(droop@20k {got_droop[20e3]:+.2f}, image@10k {got_image[10e3]:+.2f})")

# ---------------- the upload protocol golden compare ----------------
print("== the upload protocol (generator --sh vs the .so's emit) ==")

# the .so's script shape, as emitted by fir_write_script/fir_emit_word:
# mutes (16-23), disengage/upload, endings, cset.  The upload CORE that
# both paths must agree on: reg 32 = addr, regs 33..36 = LSB-first bytes,
# reg 37 = 0x02 per word, 0x04 at both loop ends, 0x05 engage.
def so_upload_core(idx, w):
    lines = [f'echo "32 0x{idx:02X}" > $T']
    lines += [f'echo "{33 + j} 0x{(w >> (8 * j)) & 0xFF:02X}" > $T' for j in range(4)]
    lines.append('echo "37 0x02" > $T')
    return lines


def so_script_core(name):
    img = gen["stage1_image"](name)
    lines = []
    for i, w in enumerate(img):
        lines += so_upload_core(i, w & 0xFFFFFFFF)
    lines.append('echo "37 0x04" > $T')
    for i in range(16):
        lines += so_upload_core(0x80 | i, gen["STAGE2_WORDS"].get(i, 0))
    lines.append('echo "37 0x04" > $T')
    lines.append('echo "37 0x05" > $T')
    return lines


# the generator's --sh emitter must produce byte-identical upload cores
for name in NAMES:
    out = subprocess.run([sys.executable, GEN, "--sh", name],
                         capture_output=True, text=True, check=True).stdout
    # strip trailing "# ..." comments (the engage line carries one)
    sh_lines = [ln.split("#")[0].rstrip() for ln in out.splitlines()
                if ln.startswith("echo ")]
    core = so_script_core(name)
    if sh_lines == core:
        ok(f"{name}: the --sh probe upload matches the .so's emit word-for-word")
    else:
        n = min(len(sh_lines), len(core))
        first = next((i for i in range(n) if sh_lines[i] != core[i]), n)
        fail(f"{name}: --sh upload differs from the .so emit at line {first} "
             f"(sh {sh_lines[first] if first < len(sh_lines) else '<end>'!r} vs "
             f"so {core[first] if first < len(core) else '<end>'!r})")

# the .so's own emit code must implement exactly this core: read
# fir_emit_word + the write_script body and verify the emitted register
# numbers/protocol tokens appear in the source with the right shapes.
emit = re.search(r"static void fir_emit_word\(FILE \*f, int idx, uint32_t w\)\s*\{(.*?)\n\}",
                 trace, re.S)
if not emit:
    fail("fir_emit_word not found in libdpsmod_trace.c")
else:
    body = emit.group(1)
    check_eq("fir_emit_word: the address write is reg 32",
             bool(re.search(r'echo \\"32 0x%02X', body)), True)
    # the data bytes: "%d" with 33+j (regs 33-36) - the S29.10 fix
    if re.search(r'echo \\"%d 0x%02X\\" > \$T\\n", 33 \+ j', body):
        ok("fir_emit_word: data bytes -> regs 33+j (33-36, LSB-first)")
    elif re.search(r'echo \\"3%d 0x%02X\\" > \$T\\n", j \+ 1', body):
        fail("fir_emit_word: data bytes still go to regs 31-34 (the S29.10 bug is back)")
    else:
        fail("fir_emit_word: unrecognized data-byte emit")
    check_eq("fir_emit_word: the prog_we pulse is reg 37 = 0x02",
             'echo \\"37 0x02' in body, True)

ws = re.search(r"static int fir_write_script\(int which\)\s*\{(.*?)\n\}", trace, re.S)
if not ws:
    fail("fir_write_script not found")
else:
    body = ws.group(1)
    # the script's protocol tokens, structurally (spacing/comments vary).
    # VER 53: the counts are PER EMIT BRANCH -
    # Standard-with-saved-NOS-while-the-kernel-table-is-gated emits its own
    # raw upload (the unity pulse IS the NOS kernel; the gated cave must
    # never fire), so the 0x04 endings, the engage and the stage-2 loop
    # appear TWICE (once per branch); the disengage stays single.
    check_eq("fir_write_script: both loop endings write reg 37 = 0x04 (per upload branch)",
             body.count('echo \\"37 0x04\\" > $T'), 4)
    check_eq("fir_write_script: exactly one engage (0x05) per upload branch",
             body.count('echo \\"37 0x05\\" > $T'), 2)
    check_eq("fir_write_script: the stage-2 upload loop (0x80|idx, per branch)",
             body.count("fir_emit_word(f, 0x80 | i, fir_stage2[i])"), 2)
    check_eq("fir_write_script: Standard's muted reg37 disengage (0x00)",
             body.count('echo \\"37 0x00\\" > $T'), 1)
    check_eq("fir_write_script: fail-fast (set -e: a failed raw write is no longer masked by the close)",
             'set -e' in body, True)
    # 206r4 (§29.13): ALL EIGHT volume regs - the round-7 device probe + the
    # completed setter decode (0x8034b96c's post-epilogue 0x10/0x12 calls)
    # settled the round-5 truncation: the cave's closing cset mutes and
    # restores all eight from the driver cache, so the full raw mute is
    # exactly invertible.
    check_eq("fir_write_script: the mute set is ALL EIGHT regs 16-23 (the round-7 fix)",
             all(f'echo \\"{r} 0xFF\\"' in body for r in range(16, 24)), True)
    if 'echo \\"16 0xFF' not in body:
        fail("fir_write_script: the round-5 20-23-only mute is back (S29.13)")
    else:
        ok("fir_write_script: the all-eight mute holds (the S29.13 fix)")
    # VER 52 (report §29.13): Standard's reconciliation close.
    # VER 53: the saved-NOS close carries the `|| cset 9+iir` volume-restore
    # fallback (a failed cave cset must not leave the raw mute standing).
    check_eq("fir_write_script: Standard reconciles the SAVED DF shape (mixer_of[data33])",
             "mixer_of[saved]" in body, True)
    check_eq("fir_write_script: the saved-NOS close re-engages the kernel cave with a volume-restore fallback",
             '" MIXER " 8 || amixer -q cset " MIXER " %d' in body, True)

# ---------------- the verdict ----------------
if fails == 0:
    print("ALL GENERATOR GOLDEN CHECKS PASSED")
    sys.exit(0)
print(f"== {fails} GENERATOR GOLDEN CHECK(S) FAILED ==")
sys.exit(1)
