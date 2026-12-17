# FIR personality feature spec ("settings v2" candidate)

Status: **design spec** — nothing built yet. Prerequisites: the v2
firmware pair passes its device validation (report §31), then one
**adb-only probe round** (§4) on that pair validates the whole
delivery route before any code is written. Design source:
`dps-l2/mod/gen_fir_personalities.py` (the kernels, Q31 tables, and
the probe upload scripts are emitted from it). Decode record:
report §26.3.

The feature: a sixth custom settings row — **Filter Character** —
that selects the ES9038PRO's custom-FIR oversampling kernel (the same
machinery the shipped NOS entry rides, report §25.8/§26.2), from a
designed lineup: NOS Pulse / NOS Mild / NOS Soft / ZOH / Deep Soft /
HiBy Ref — plus, after the probe confirms multi-position kernels, a
true linear-phase **Apodizing** filter. Zero kernel changes; both
shipped kernels (13_205 and 11_205) get the feature with the same
.so.

## 1. The machinery (all decoded; sources cited)

**Registers** (datasheet v3.6): reg 32 = FIR RAM address —
`[7] coeff_stage` (0 = stage 1), `[6:0] coeff_addr`; regs 33–36 =
`prog_coeff_data`, one 32-bit signed coefficient, **LSB byte in reg
33 → MSB in reg 36**; reg 37 = `[7] bypass_osf [4] filter_length
[3] prog_ext [2] stage2_even [1] prog_we [0] prog_en`.

**The vendor's own upload protocol — verbatim from the driver**
(`Audio_Filter_stage1` @`0x8034bfa4`, `Audio_Filter_stage2`
@`0x8034c0f8`, `Audio_FIR_Init` = stage1 + tail-jump stage2
@`0x8034c250`; disassembled from the 205p1 kernel, report §26.3):

```
per coefficient (stage-1: 128 words from kernel rodata 0x8041d5a4):
    reg32 <- idx            (coeff_stage = 0)
    reg33 <- word & 0xFF ;  reg34 <- (word>>8)  & 0xFF
    reg35 <- (word>>16)&0xFF; reg36 <- (word>>24) & 0xFF
    reg37 <- 0x02           (prog_we pulse)
after the loop:  reg37 <- 0x04   (drop prog_we, set stage2_even)
stage-2: same, 16 words from 0x8041d7b8, reg32 <- 0x80 | idx
engage (caller, FIR_EN @0x8034bee8):   reg37 <- 0x05
disengage (FIR_EN(0)):                 reg7 <- cache7 | 0x40
                                       reg37 <- 0x00
```

No address auto-increment — reg 32 is rewritten per coefficient.
The stage-2 image is the vendor's own: all zero except idx 12/13 =
`0x77CA8D00` (×0.9359); it is uploaded **unchanged with every
personality** and adds ~−0.14 dB @20 kHz (near-flat 2-tap; the
16-word RAM vs the datasheet's 27/28-coefficient stage-2 is not
fully understood — we follow the loader, not the datasheet).

**The mute discipline** (the NOS cave entry @`0x803d5bc0`, verbatim):
save the two channel-volume registers (driver cache `+0x84`/`+0x8c`
= regs 16/17), volume setters ← **0xFF** (both channels), 200 ms,
`Audio_FIR_Init`, `FIR_EN(1)`, 200 ms, restore. Userspace replication:
raw-read regs 16/17 (`echo 16 > $T`, value lands in dmesg — the
printk format is captured in probe step 1), write `0xFF` to both,
upload, engage, write the saved bytes back. (Alternative restore:
re-`cset` the current ALSA volume — probe step 6 checks whether the
driver's put re-writes the chip when the value is unchanged.)

**Why userspace can do all of this**: `es9038_test`'s two-field write
(`echo "R 0xVV" > $T`) is a **raw** I²C write through the same
primitive the loaders use (`0x802e50cc`), bypassing the driver cache
by design (§27.2). The merge-cave hook intercepts **only reg 7 and
reg 0xD** (disassembly @`0x803d5c74`: `a1==7` merges iir bits from
the written byte, `a1==0xd` merges [7:5]; everything else falls
through to the original write) — regs 32–37 pass verbatim. A
consequence worth recording: the raw reg-7 path takes the **mute bit
from the cache**, so reg 7 cannot be muted from userspace; the
reg-16/17 volume mute is the correct channel (and it is what the
kernel's own cave uses).

**The design law** (report §26.2, validated): stage-1 is 128 Q31
words; both device-proven tables are single-position pulses at
position 3 (idx 24..31), DC gain exactly 2.0 (Q31 word sum 2³²;
unity pulses land 1–2 ulp short — the shipped NOS table's own
convention), `idx24 = 0` in both. Response model
`|H(f)| = |Σ c[d]·e^{-j2πf·d/(8fs)}|` reproduces every number
recorded in §26.2 to ≤0.01 dB (both references re-verified in the
generator). Safe class: one-period kernels, `g[0]=0`, sum 2, `|c|≤1`.

## 2. The kernels (`gen_fir_personalities.py` output)

Droop in dB re DC (44.1 kHz); image = first-image ratio for a tone
at the given frequency (more negative = more rejection). All
monotone passband except where noted; stage-2 adds −0.14 dB @20k on
top of every row; the IIR corner (reg 7 [2:1]) is the real
anti-imaging low-pass behind every kernel and stays a separate row.

| personality | kernel | droop 10k/15k/20k/22k | image 5k/10k/15k |
|---|---|---|---|
| `nos_pulse` | the shipped unity pulse `{0,0,1,1,0,0,0,0}` | −0.03/−0.08/−0.14/−0.17 | −0.5/−0.4/−0.2 |
| `hiby_ref` | exact stock V1.3 words (idx 25–31) | −0.14/−0.32/−0.57/−0.69 | −2.2/−1.5/−0.9 |
| `nos_mild` | leaky-hold r=0.70 | −0.41/−0.93/−1.65/−2.01 | −5.9/−4.3/−2.5 |
| `nos_soft` | leaky-hold r=0.85 | −0.52/−1.19/−2.16/−2.64 | −9.2/−6.3/−3.6 |
| `zoh` | uniform 7-phase hold (leaky r=1) | −0.56/−1.28/−2.33/−2.88 | −11.2/−7.3/−4.1 |
| `deep_soft` | symmetric `{0,.68,.28,.04,.04,.28,.68,0}` | −0.69/−1.60/−3.00/−3.74 | −23.8/−11.5/−5.9 |
| `zoh8` * | true 8-phase ZOH `{0.25×8}` | −0.74/−1.70/−3.12/−3.87 | −17.7/−10.5/−5.7 |
| `apod_long` * | 64-tap Hann-sinc, cutoff 20.9 kHz | +0.04/−0.64/−4.64/−7.98 | −60.8/−53.4/−38.6 |

\* **probe-gated** (§4 steps 4–5): `zoh8` breaks the `idx24=0`
convention (unknown whether phase-0-of-position is special); 
`apod_long` is a **multi-position** kernel (idx 0..63) — the §26.2
open question ("do multi-position kernels work as the polyphase
math says") now answerable with adb alone. Its ~0.07 dB passband
ripple is windowing, not a defect. Beyond these, the datasheet's
**extended 256-tap stage-1** (`filter_length=1` + `prog_ext` for
coefficients 128–255, stereo-only — channels 3–8 lose oversampling,
harmless here) is a further expansion path for a near-brickwall
custom filter, probe-gated on top of step 5.

The **leaky-hold family** `g[p] ∝ r^(p−1)` is the lineup's spine: one
parameter interpolates NOS (r→0, narrow pulse) to ZOH (r=1, uniform
hold), monotone passband, energy front-loaded (minimum phase, no
pre-ring) — "NOS with one-pole smoothing". `zoh` is the classic
staircase DAC character (note: the shipped `nos_pulse` is a *narrow
pulse*, harder-edged than a textbook ZOH — `zoh` is the gentler
sibling, not a duplicate). `hiby_ref` restores HiBy's own designed
minimum-phase pulse (displaced on every modded kernel by hunk 9's
table rewrite) as a selectable character. `deep_soft` is the
deepest safe-class kernel (linear phase, double-pulse envelope).
DSD is unaffected by every row (the FIR is bypassed there; response
= the IIR corner) — personalities are PCM-only, same as the shipped
NOS.

## 3. Delivery route: userspace push (primary)

The personality apply runs **entirely in the .so** via the proven
`es9038_test` channel — the vendor loader sequence replicated
byte-for-byte (§1). No kernel patches, no cave code, no builder
changes; works identically on the 13_205 (v13) and 11_205 (C1)
kernels since it never touches kernel memory. Upload size: 128+16
coefficients × 6 single-byte writes = 864 sysfs writes, one
`sh()`-spawned helper script per apply (~10–100 ms of I²C; the two
200 ms mutes dominate). The kernel tables at `0x8041d5a4` are
**never rewritten** — the shipped picker NOS entry keeps its
device-proven route untouched.

Rejected-for-now alternative (recorded for the future): kernel-
resident tables + dispatch values 13–15 (free in the control's 0..15
range; the ≈6.3 KB free-space survey §27.3 fits several 512 B
tables). Costs: a kernel rebuild + cave dispatch code per kernel,
device-confirmation of each new gap at first use, and no benefit the
userspace route doesn't already deliver. Revisit only if a
boot-time-native lineup or a kernel-side resume hook is ever wanted.

## 4. The probe (adb-only, on the flashed v2 pair — no image build)

All steps use `T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test`,
the §29.3 instruments, and `dmesg`. Run with playback idle where
muted.

1. **Formats & readbacks**: `echo 37 > $T; echo 16 > $T; echo 32 >
   $T` — capture the one-field read printk format (needed for the
   volume save/restore); confirm reg 37 reads `0x00` stock.
2. **Protocol end-to-end**: with the picker on a shape filter (not
   NOS), run `gen_fir_personalities.py --sh nos_pulse` output by
   hand *with the §1 mute discipline* → engage. Must sound
   **identical** to the picker's NOS entry (same coefficients, same
   reg 37 state — only the route differs). Then restore: `echo "37
   0x00" > $T` + re-`cset` the saved `ES9038_PRO Digital Filter`
   shape value (the stock put path rewrites reg 7 from the picked
   value). If identical: the whole route is proven.
3. **RAM readback**: write one coefficient (addr 0, a distinctive
   word), then `echo 33..36 > $T` — if the chip returns RAM data,
   the feature gains a full upload-verify loop; if not, verification
   stays behavioral (step 2) + dmesg line audit.
4. **`zoh8`** (phase-0 nonzero): upload + engage; listen for basic
   sanity (music, no artifacts) vs `zoh` — decides whether the
   `idx24=0` convention is a constraint or a choice.
5. **`apod_long`** (multi-position): upload + engage; listening
   check vs `deep_soft` (clearly different: −38..−61 dB images vs
   −6..−24). This answers §26.2's "one confirmation image" question
   without building one.
6. **Mute/restore mechanics**: raw-read 16/17 → `echo "16 0xff" >
   $T; echo "17 0xff" > $T` → raw-write back the saved bytes;
   separately test the `amixer cset`-same-value restore path.
   Whichever is deterministic becomes the apply-path restore.
7. **Resume volatility**: personality engaged → suspend/resume →
   `echo 37 > $T`: does `0x05` survive? (Also answers the standing
   NOS-suspend/resume open item, report §31.)
8. **`ls /dev/i2c-*`**: if the bus node exists, a future .so
   revision can do the whole upload natively in C (no sh/dmesg) —
   note the finding either way.

## 5. The feature build (settings v2)

**Versions**: `.so` VER 47 / S92 VER 48 — the v13 wrap fix (report
§29.7) took VER 46/47 ahead of this feature (the discipline: every
functional change bumps both, .so VER + 1 = S92 VER).

**UI**: sixth custom row (row 14; `tr_wrap_cnt` bound and
`row_patches` bounds 14 → 15, one more state-carrying label), opened
as **picker instance #2** of the struct-driven v12 picker (the v1
spec's instance slot freed when v1.1 made DPLL a scale dialog — the
instance machinery: entry count, label callback, `cur()`, `apply(i)`
is instance-agnostic and device-proven). Menu (initial):
`Standard / NOS Pulse / NOS Mild / NOS Soft / ZOH / Deep Soft /
HiBy Ref` (+ `Apodizing` after probe step 5, if confirmed). The final
menu is the owner's pick at build time — the tables are data.

**Apply paths** (all in the .so; tables embedded as C arrays,
~3 KB for six personalities — or the leaky family computed at
runtime from `r` if .so size ever matters):

- *personality pick*: spawn the helper script (the §1 discipline):
  save regs 16/17 (probe-validated read path) → mute both ← 0xFF →
  200 ms → stage-1 upload → stage-2 upload → `reg37 0x04` →
  `reg37 0x05` → 200 ms → restore. v12.3 opening-release swallow +
  `TR_GET_CHILD`/`orig_tv` title refresh as in every picker.
- *Standard pick*: `reg37 0x00` + re-`cset` the saved Digital Filter
  shape value (restores reg 7's shape — FIR_EN(1) cleared the cache's
  shape bits at engage, so an explicit re-put is required; the stock
  put path derives reg 7 from the picked value, not the stale cache).
- *cross-row coherence*: picking any shape (values 0–7) in the
  Digital Filter picker disengages the custom FIR via the stock
  restore branch (`j 0x8034bc60`, decoded §26.3) — the kernel does
  the work; the .so (which drives that picker) only sets the
  firchar row's state/title back to Standard. The picker's own NOS
  entry (8) keeps its device-proven cave route; the firchar row's
  `NOS Pulse` is the userspace twin (identical words) — both stay
  selectable, the row title tracks the last route used. IIR /
  DPLL / reg-13 rows are orthogonal (reg 7 [2:1], reg 12, reg 13)
  and work unchanged under any personality.
- *state*: `/data/mod/firchar` (index; **absent = Standard**, the
  image default — write on pick only, the A2l-defaults discipline).
- *boot reapply*: after the existing rows' reapply, if firchar ≠
  Standard: re-run the upload + engage (mutes included — boot is
  silent anyway). Note the driver never touches reg 37 on its own
  except through the FIR Filter kcontrol (nobody drives it), so a
  Standard state needs no reapply.
- *suspend/resume*: pending probe step 7. If volatile: v2.1
  options are (a) a resume-detection decode round (the driver's
  resume burst is the natural hook target — kernel-side, or a
  player-side path the .so already sees), or (b) documented
  manual re-pick, matching whatever the NOS volatility test
  settles on. Not a launch blocker either way; the probe decides.

**Validation** (the standard ladder): probe §4 → build VER 46/S92
47 → `nix flake check` (the scale harness unchanged unless the
firchar worker grows new idioms — if it does, extend the harness
with the worker's echo/cset sequence against the fake logger) →
flash → adb: reg 37 readback `0x05` when engaged, dmesg upload-line
audit, reg-7 iir bits intact, picker round-trips → listening
rounds vs the picker NOS and the shape filters.

## 6. Risks and unknowns

- Coefficient RAM readback may not work (probe 3) — verification
  then rests on the step-2 equivalence test and dmesg audit.
- The per-coefficient `reg37 0x02` pulse and the `0x04` ending are
  replicated verbatim; if the chip latches on the data bytes, the
  extra writes are the vendor's own redundancy — no risk either way.
- The 16-word stage-2 RAM image is vendor-derived, not datasheet-
  explained (27/28-coefficient sine/cosine stage-2); we ship exactly
  what the proven loaders write.
- Concurrent driver writes during the upload window: the driver
  writes volume-class regs only; the mute makes the window quiet
  either way. The `es9038_test` route serializes on the driver's
  i2c client like every other settings row.
- `zoh8`/`apod_long` stay out of the shipped menu until their probe
  steps pass; the generator keeps them marked `[probe-gated]`.
- DSD: no personality effect (FIR bypassed) — the row's listening
  notes should say so, so nobody "hears" a change that cannot exist.

## 7. Inventory

| file | role |
|---|---|
| `dps-l2/mod/gen_fir_personalities.py` | the design source: model validation, kernels, Q31 tables, `--c` / `--sh` emitters |
| `specs/fir_personality_spec.md` | this spec |
| `dps_l2_report.md` §26.3 | the decode + design record (loader protocol, cave discipline, design space) |
