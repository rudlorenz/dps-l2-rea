# FIR personality feature spec ("settings v2" candidate)

Status: **shipped in build 206, fixed in builds 206r2/r3/r4, carried
into 207** (report
§29.8 + the round-5 root-cause §29.9 + the §29.10 rebuild + the
§29.13 pre-flash rounds; the 206r4 pair `.so` VER 54 / S92 VER
55 is KEPT TRACKED as the pre-refactor record — the current pair is
207's `update_13_207`/`update_11_207`, `.so` VER 55 / S92 VER 56,
the route unchanged under the armed reconciler, report §34; the
206/206r2/206r3 builds are superseded, and their image pairs were
untracked from git at the owner's call);
the first 206r2 candidate, VER 48/49 with the §29.10 byte-register
bug, was never flashed).
The owner decided straight-to-build: the §4 probe round was skipped
and its questions transfer to the validation session (§6 of
`BUILD_206_DEBUG.md` orders them) — step 6 (the same-value cset)
was settled by the round-5 disassembly instead (no skip: the IIR
cave runs unconditionally for values 9–12). The menu ships the
**safe six** per the owner's pick — `zoh8` and `apod_long` stay
probe-gated and out. The 206 volume-restore design was **wrong**
(raw-muted regs 16/17, which the kernel cave's setters never
rewrite — the device-round-5 stuck mute) and is corrected in
206r2 (§1/§3). Design source:
`dps-l2/mod/gen_fir_personalities.py` (the kernels, Q31 tables, and
the probe upload scripts are emitted from it). Decode record:
report §26.3 (corrected in place by §29.9).

The feature: a sixth custom settings row — **Filter Character** —
that selects the ES9038PRO's custom-FIR oversampling kernel (the same
machinery the shipped NOS entry rides, report §25.8/§26.2), from a
designed lineup: NOS Pulse / NOS Mild / NOS Soft / ZOH / Deep Soft /
HiBy Ref — plus, after a probe confirms multi-position kernels, a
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
save the channel volumes (driver cache `+0x84`/`+0x8c` — the cache
*value slots* for regs 16/17), volume setters ← **0xFF** (both
channels), 200 ms,
`Audio_FIR_Init`, `FIR_EN(1)`, 200 ms, restore. **The setters —
CORRECTED in place (§29.13, the round-7 device probe + the completed
disassembly; the round-5 reading below was truncated): the setters
chip-write ALL EIGHT volume regs** (`0x8034b96c` → regs
0x14/0x16/**0x10/0x12** = 20/22/16/18, `0x8034b8d8` mirroring
21/23/17/19, each from its driver-cache slot — the round-5 read
stopped after the first two calls per channel and missed the
post-epilogue pair, concluding "chip-writes only 20–23"). Every
kernel cave's complete mute/restore therefore rides **all eight**
regs 16–23, device-probed in round 7 (reg 16 read
`0x16 → 0xFF → 0x16` across the cset window, while the old 20–23-only
userspace mute sat at `0xFF` inaudibly mid-playback). The historical
round-5 reading — *"their chip writes go to regs 0x14/0x16 and
0x15/0x17 — decimal 20–23 … the complete mute/restore therefore rides
regs 20–23, and a userspace replication must mute the same set"* —
produced the 206r2 "mute exactly 20–23" script (a partial mute,
inaudible half the converter set), and mis-attributed the flashed
206's stuck silence to volume registers; §29.13 re-attributes it to
the §29.10 scrambled emit. Probe step 6's question (the same-value
cset) was settled by the same disassembly: the Digital Filter put
dispatches values 9–12 into the IIR cave unconditionally — no
old/new comparison anywhere.

**Why userspace can do all of this**: `es9038_test`'s two-field write
(`echo "R 0xVV" > $T`) is a **raw** I²C write through the same
primitive the loaders use (`0x802e50cc`), bypassing the driver cache
by design (§27.2). The merge-cave hook intercepts **only reg 7 and
reg 0xD** (disassembly @`0x803d5c74`: `a1==7` merges iir bits from
the written byte, `a1==0xd` merges [7:5]; everything else falls
through to the original write) — regs 32–37 pass verbatim. A
consequence worth recording: the raw reg-7 path takes the **mute bit
from the cache**, so reg 7 cannot be muted from userspace; the
regs-20–23 volume mute is the correct channel (and it is what the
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

## 3. Delivery route: the kernel-table swap (primary — 206r4) with the userspace push (fallback)

**206r4 (report §29.13)**: the personality apply now routes
through the kernel's own NOS cave. The `.so` writes the picked
kernel's 128-word stage-1 image into the kernel's rodata table
(physical `0x41d5a4`) via `/dev/mem` — plain `lseek`+`write`,
deliberately never `mmap` (the kernel's copy lands through its
own cached direct-map alias, the same one `Audio_FIR_Init` reads,
so the X1000's aliasing caches never see a second virtual
color) — then fires `amixer cset 'ES9038_PRO Digital Filter' 8`.
The cave does everything the userspace route had to fake, at
kernel speed: the all-eight-volume-reg setter mute (§29.13's
completed decode), `Audio_FIR_Init` uploading OUR stage-1 + the
vendor stage-2 (~0.3–0.5 s for the same 870 I²C writes that
cost ~7–10 ms each from the sysfs route), `FIR_EN(1)` engaging
reg 37 = 5 **and clearing the cache's reg-7 shape bits to 000**
(the true programmable-FIR position, now surviving every
stream-start resume), then the volume restore. Afterwards the
`.so` writes the hunk-9 unity pulse back into the kernel table,
so the stock Digital Filter → NOS entry stays honest. Side
effect to expect: after any character apply the Digital Filter
mixer value sits at 8 — the DF row *is* in the NOS position,
which is the truthful display for an engaged programmable FIR.

**The fallback (and Standard's disengage)** stays the shipped
userspace push: the `es9038_test` helper script — now muting
**all eight** volume regs 16–23 raw (the round-7 correction:
the setters chip-write every volume register, and the closing
cset's cave mutes/restores all eight from the driver cache, so
the full raw mute is exactly invertible; the round-5 "20–23
only" set was inaudible mid-playback, half the converter set)
— runs automatically whenever `/dev/mem` cannot be opened.
Standard's pick keeps the script route (a raw `reg37←0`
disengage inside the mute window + the cset restore).

**206 implementation note — the volume restore.** The original
design saved/restored regs 16/17 via the dmesg single-field readback
(probe step 1's open question). The shipped 206 build instead ended
the helper script with `amixer cset 'ES9038_PRO Digital Filter'
9+iir` — the device-proven IIR apply cave — **but muted regs 16/17
raw, which the round-5 decode believed the cave's restore never
rewrites ("its setters chip-write only regs 20–23"): the
round-5 device stuck-silence, now re-attributed in §29.13 to the
§29.10 scrambled emit the flashed 206 carried. The completed
decode: the setters DO write all eight regs. The 206r2 script's
"mutes exactly 20–23" was therefore a partial mute (inaudible
mid-playback); 206r4 widened it to all eight. The reg-16/17
dmesg readback remains the prepared fallback if the cave route
ever fails on chip (§1; `BUILD_206_DEBUG.md` §1).

**Loudness note (the owner's round-6/7 A/B)**: every kernel is
DC-gain-matched (tap sums ≈ 2.0) and the programmable-FIR path
is gain-matched to the built-in filters (kernel-NOS ≡ our NOS
Pulse ≡ the DF shapes, device A/B'd) — a character sounding
"quieter" than Standard is its designed in-band droop (the §2
dB tables), not a level change.

Rejected-for-now alternative (recorded for the future): kernel-
resident tables + dispatch values 13–15 (free in the control's 0..15
range; the ≈6.3 KB free-space survey §27.3 fits several 512 B
tables). Costs: a kernel rebuild + cave dispatch code per kernel,
device-confirmation of each new gap at first use. The 206r4
kernel-table swap delivers the kernel-speed upload without any
of that; revisit the resident route only if a boot-time-native
lineup or a kernel-side resume hook is ever wanted.

## 4. The probe (adb-only — steps 4–5 POSTPONED to a later round by the owner, 2026-12-19)

The owner postponed the `zoh8`/`apod_long` probes (steps 4–5) to a
future round (208+); ready-made wrapped scripts for both exist from
the 206r2 session. Steps 1–3 are answered: the readback format is
`data:0xN` (no padding, captured on-device), reg 37 answers `0x5`
engaged / `0x0` clear, and the route equivalence held on the
device (the picker and the hand upload sound identical).

All steps use `T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test`,
the §29.3 instruments, and `dmesg`. Run with playback idle where
muted. The owner's straight-to-build decision skipped the dedicated
probe round; each step is now a *diagnostic* for the 206 session
rather than a gate (the shipped menu needs none of them):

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
6. **Mute/restore mechanics**: (settled by the round-5 disassembly,
   CORRECTED in §1 by the round-7 decode — kept as the on-chip
   confirmation step, all-eight form) mute regs **16–23** raw →
   `amixer cset 'ES9038_PRO Digital Filter' 9+iir` →
   read all eight back: the IIR-cave restore must have rewritten
   every one; the same-value cset is *not* skipped (no old/new compare
   in the put/cave). Also raw-mute 16/17 once and read back after a
   cset to confirm the setters never reach them (the 206 bug class).
7. **Resume volatility**: personality engaged → suspend/resume →
   `echo 37 > $T`: does `0x05` survive? (Also answers the standing
   NOS-suspend/resume open item, report §31.)
8. **`ls /dev/i2c-*`**: if the bus node exists, a future .so
   revision can do the whole upload natively in C (no sh/dmesg) —
   note the finding either way.

## 5. The feature build (settings v2 — SHIPPED as build 206)

**Versions**: `.so` VER 49 / S92 VER 50 (206r2, report §29.9/§29.10) —
the 206 build shipped VER 47/48, the v13 wrap fix (report
§29.7) took VER 46/47 ahead of this feature (the discipline: every
functional change bumps both, .so VER + 1 = S92 VER; the current
tree is VER 55 / VER 56 since the 207 pair flip, report §34 —
VER 54 / VER 55 through the §29.13 pre-flash rounds,
206r4). Both this
feature and the scrobbler landed in the same 206 delta; the 206r2
rebuild (VER 49/50) adds the round-5 mute/reapply fixes and the
§29.10 byte-register fix (the coefficient data bytes must go to
regs 33–36 LSB-first — `fir_gen_check.py`'s golden compare gates
exactly this).

**UI**: sixth custom row (row 14; `tr_wrap_cnt` bound and
`row_patches` bounds 14 → **16** with the scrobbler's row 15), opened
as **picker instance #3** of the struct-driven v12 picker (the v1
spec's instance slot freed when v1.1 made DPLL a scale dialog — the
instance machinery: entry count, label callback, `cur()`, `apply(i)`
is instance-agnostic and device-proven). **Menu (shipped, the
owner's pick)**: `Standard / NOS Pulse / NOS Mild / NOS Soft / ZOH /
Deep Soft / HiBy Ref` — the safe six; `Apodizing` (and `zoh8`) wait
for probe steps 4–5 on a confirmed route. State file:
`/data/.dpsmod/firchar` (index 0..6; **absent = Standard**, the
image default — write on pick only).

**Apply paths** (all in the .so; tables embedded as C arrays,
~3 KB for six personalities, programmatically re-verified against
the generator at build time). **The routes below are the shipped
206/206r2 history — the CURRENT route is §3 (206r4: the kernel-table
swap + NOS cave, script as fallback) and the VER-52/VER-53/VER-54
behavior notes inline (VER 53: the stock table refused from the
allow-list, picks fully transactional, failed picks roll the state
back, the gated dirty table redirects every NOS-cave path to the raw
script, and the script is fail-fast; VER 54: the failed-pick
reconcile is STATE-AWARE — a still-engaged previous character
[reg37 = 5] is kept instead of disengaged by the stock-shape
reconcile, a verified disengage commits Standard, the failed boot
tick reconciles per edge, the kernel-table gate arms on identity
refusal/read failure and persists to /data/.dpsmod/kmemgate with a
never-written untrusted arm and a self-healing dirty arm, and the
post-cset restore/partial repair are read-back-verified); kept for
the record.**

- *personality pick* (206r2): regenerate + `sh()` the helper
  script (`/data/.dpsmod/fir.sh`): mute regs 20/21/22/23 raw ←
  `0xFF` (the round-5 decode's set — §1's correction widens this to
  all eight, VER 51) →
  200 ms → stage-1 upload → `reg37 0x04` → stage-2 upload →
  `reg37 0x04` → `reg37 0x05` (engage) → 200 ms → the IIR-cave
  volume restore (§3's implementation note — the driver cache
  supplies the true volumes). v12.3 opening-release swallow +
  close rebuild title refresh as in every picker. **VER 52**: the
  apply is serialized under a process-wide mutex, and a failed
  script is a failed apply (the status is checked).
- *Standard pick* (206r2): through the same generated script —
  mute, raw `reg37 0x00` disengage inside the mute
  window, the closing IIR cave for the restore + reg 7 coherence
  (the 206 build's raw disengage ran unmuted). The raw engage never
  touched the driver cache (unlike the kernel's FIR_EN kcontrol
  path, which clears the cache's shape bits), so the cave re-asserts
  reg 7 from the user's own shape + iir state. **VER 52
  (report §29.13)**: this re-assert is no longer sufficient
  after a kernel-table-route character apply cleared the cache's
  shape bits — Standard now closes with the SAVED Digital Filter
  shape's cset (or `8` = kernel NOS when the saved filter is NOS)
  before the IIR cave, so the chip never silently sits at Fast
  Linear while the DF row claims the saved shape.
- *cross-row coherence* (shipped): picking anything in the Digital
  Filter picker (shapes 0–7 **and** its own NOS) resets the firchar
  state/title to Standard — the kernel re-routes oversampling, so
  the custom table is no longer what plays. The picker's NOS entry
  keeps its device-proven cave route; the firchar row's `NOS Pulse`
  is the userspace twin (identical words). ~~Known cosmetic edge:
  after the picker's own NOS, firchar Standard lands on shape 0 —
  re-pick the shape once~~ (VER 52 closed it: Standard's
  saved-shape reconciliation handles the transition both ways). IIR /
  DPLL / reg-13 rows are orthogonal (reg 7 [2:1], reg 12, reg 13)
  and work unchanged under any personality.
- *state*: `/data/.dpsmod/firchar` (index; **absent = Standard**,
  the image default — write on pick only, the A2l-defaults
  discipline).
- *boot reapply* (206r2, report §29.9): the reapply thread waits
  for the first audio DMA activity (`/proc/interrupts`,
  `pdma_desc`/`jz-asoc-aic` — the codec rails only power up at the
  first stream, so the 206 build's t+6 one-shot NACKed silently
  unless playback had already started: the round-5 "sometimes it
  applies seconds into the track" lottery), lets the stream-start
  re-sync land, re-runs the upload + engage, and **verifies** via
  the reg-37 readback, retrying at the next activity edge.
  ➠ **Corrected/extended in place (206r3, §29.12)**: the kernel
  prints the readback value with NO zero padding (`data:0x5`), so
  the 206r2 literal `data:0x05` never matched and the loop stomped
  picks for its full 24 h budget. The verify now value-parses the
  hex after `data:0x`; the loop (`fir_reapply_step`) re-reads the
  state every second (menu picks and the Digital Filter pick's
  firchar reset always win over the boot snapshot), cancels on
  Standard, bounds failed verifies at `FIR_REAPPLY_MAX` = 5
  applies, and the tick itself never rewrites the state file. The engagement is audible on the first track of every boot
  — inherent to a RAM-volatile FIR with a userspace-only apply
  route. The driver never touches reg 37 on its own except
  through the FIR Filter kcontrol (nobody drives it), so a Standard
  state needs no reapply.
- *row-1 route marker* (206r2, the owner's request): while a
  character is engaged the Digital Filter row's value label shows
  **"NOS"** (the reg-37 route, the same convention as the picker's
  own NOS entry) — re-pulled live on every settings-list repaint
  through the proven `my_get(33)`/`my_tv` label path, so the FIR
  picker's close rebuild refreshes the other rows' displayed state
  too.
- *suspend/resume*: unprobed (the probe round was skipped). Reg 37
  is RAM-volatile by expectation — after a resume the chip may
  silently fall back to the built-in shape until the next re-pick
  or cold boot (the row title keeps the personality; documented in
  `BUILD_206_DEBUG.md` §1, and the standing NOS-resume open item in
  report §31 covers the same question). Future options if the 206
  session confirms volatility: a resume-detection decode round, or
  the documented manual re-pick.

**Validation**: `nix flake check` (the harness gained the full 206
scenario set — picker instance #3 end-to-end, the upload-script
content audit, the cross-row reset — report §29.8; §29.10 added the
fake-chip end-state assertions and the golden compare's byte-register
regression branch; §29.11 added the real-shell fir.sh gate under dash
— `checks.fir-shell`, the actual `fir_write_script` output executed
against a FIFO node — and the independent dB response model in
`fir_gen_check.py`: the droop/image numbers of §2's table are now
machine-gated against the embedded Q31 tables, so this spec's numbers
and the shipped coefficients cannot drift apart) → flash → adb:
reg 37 readback `0x5` when engaged / `0x0` at Standard (the kernel
prints `%x`, no zero padding — the §29.12 lesson), the dmesg
upload-line audit, the stuck-muted recovery check, reg-7 iir bits
intact, picker round-trips → listening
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

## 8. Build 207 refactor impact (the refactor's Phase 1/3)

The personality tables and every audible semantics in this spec are
**unchanged** by the 207 refactor. What changes is the delivery
mechanics:

- **Transport:** the kernel FIR transaction ABI
  (`specs/fir_kernel_abi_spec.md`) replaces the `/dev/mem`
  kernel-table route as the primary path **when the kernel reports
  the ABI**; the legacy route documented in §3 remains as the
  fallback and emergency downgrade path until the ABI pair has its
  dedicated on-device validation on both clock variants. Shipping the
  ABI means new kernel images — the byte-identical-to-205 kernel
  guarantee is surrendered for that pair only.
- **The residual the ABI closes:** reg 37 cannot distinguish *which*
  coefficient table is engaged — a failed cave may have uploaded the
  failed pick's table while `reg37` still reads engaged. The legacy
  backend must mark table identity **unverified** in that state
  (`specs/audio_state_spec.md` §5); the ABI's `table_crc`/status
  makes the identity real kernel state.
- With the loaders repointed at a kernel-owned staging buffer, the
  stock rodata tables are never written — the identity preflight, the
  `kmemgate` dirty-table gate, and the unity-pulse restore all
  disappear at the design level (report §33.2).
- The §3 userspace script fallback (`fir.sh`) survives the refactor as
  the legacy backend's fallback, still golden- and real-shell-tested,
  now emitted within the **process budget**
  (`specs/audio_state_spec.md` §6): one script invocation per
  scripted sequence.

