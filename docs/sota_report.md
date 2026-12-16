# sota_report.md — independent re-verification & continuation (2026-12-12/13)

Companion to `dps_l2_report.md` (the original campaign, left untouched
per project decision) and cross-checked against the parallel session's
`mmsota_report.md` (§V18). This file re-verifies the original report's
load-bearing claims from artifacts re-extracted here, extends the
HBC2500/HBC3000 and V1.1→V1.3 work down to the gate level, and ends
with four **built and audited experiment firmware images** (§V18.5).

**The question.** Why does stock V1.1 sound best, while V1.3 and the
V1.3-based customs sound "too rough, too loud, too messy" in the highs?

**Where the evidence stands** (details in §V19):

1. The *complete* first-order V1.1→V1.3 audio delta is two items
   (§V13): the ES9038PRO's `iir_bw` register default (reg 7
   `0x40`→`0x42`, landed at V1.2) and the **DAC master-clock
   generator** — the GW1N-1 companion's configuration image and command
   protocol, landed entirely at V1.3.
2. The clock item decomposes into two testable mechanisms (§V14.5):
   V1.3's MCLK is **rPLL-synthesized** (VCO = 16× crystal) where
   V1.1's is a pure division of a doubled crystal; and V1.3 runs
   MCLK = **256fs** where V1.1 runs **128fs** — with the ES9038PRO's
   jitter eliminator/DPLL **disabled** (`reg 13 = 0xC0`) in every
   version, so whatever MCLK arrives reaches the modulator unfiltered.
3. Prior listening evidence already weak-exonerates the IIR bit
   (§V19.2: the customs the owner judged "still bad" carry
   `reg 7 = 0x40` — verified in their kernels).
4. Both mechanisms are addressable on real hardware with 1-byte and
   10-byte kernel patches (§V18.4); the four images are built
   (§V18.5), the listening protocol and flash-verification recipe are
   §V19.3/§V19.5.
5. **Device rounds 1–2 are in** (§V20–§V21): the IIR bit is a minor
   "details" knob, not the harshness driver; expB1/expB3 halve
   playback speed — V1.3's I2S interface itself is FPGA-divider-paced
   (M-IF confirmed, §V21.2) where V1.1 matches the datasheet's
   synchronous-128fs design; and the **phase-noise mechanism is
   confirmed** — enabling the DPLL at low bandwidth (A2l) recovers
   most of V1.1's smoothness. Round 3 (A3L/A2l47, §V21.3) probes the
   residual gap; the structural endgame is the V1.1 clock-chain
   transplant into the V1.3 kernel (C1, §V21.4).
 6. **C1 is built** (§V22): `update_c1.upt` = the 204 custom (V1.3 +
   dpsmod) with the V1.1 FPGA image transplanted, the expected-tag
   check repointed, V1.1's 9-bit `spi_write` + `set_samplerate`
   ported into two mechanism-proven dead homes with all call sites
   redirected, V1.3's init-word sends removed (enable now re-applies
   the saved rate like V1.1's own enable), and the validated A2l
   register set on top. Full verify-then-patch + audit trail in §V22;
   fingerprints §V22.5. **Rev 2** (§V22.7): the flagged (mid-session)
   enable now re-applies only the saved rate. **Rev 3** (§V22.8): the
   cluster moved out of the `Audio_Filter_stage1/2` bodies — the
   owner's dpsmod NOS filter entry reaches them via the stock
   `Audio_FIR_Init` trampoline, which is what actually hung v1/v2 on
   NOS select. **Rev 4** (§V22.9): the v3 home sat inside the
   `__copy_page` uasm runtime-patch reserve and was overwritten at
   boot (no playback); the cluster is now split between V1.3's own
   dead `hbc2500_set_samplerate` body and the dpsmod-proven rodata
   gap, with a kallsyms reserve guard in the builder.
 7. **C1 v4 is device-verified** (2026-12-14): playback, NOS and
   shutdown all clean — the clock transplant works, and the
   two-firmware settings plan is unblocked. Its foundation is
   **§V23**: the kernel control inventory (the DPLL selector needs
   zero kernel work — the stock `ES9038_PRO Set Dpll` control is
   live and cache-coherent; THD C2/C3 coefficient controls already
   exist), the 204 filter-menu audit (correct end-to-end; the stock
   app's linear/min-phase filter labels are crossed and the mod's
   picker already compensates), and the §V22.8 FIR-table correction
   (stock V1.3 ships a designed 8-phase pulse; the mod's NOS tables
   displaced it — recoverable as a personality).

**Reading map.** Codec-side re-verification: V2–V9. Companion-chip
campaign: V11–V13. Gate-level clock decode: V14–V16. Experiment plan:
V17; cross-check, corrections and build: V18. Final synthesis,
protocol, verification, reproduction: V19. **Device-test rounds and
the revised model: V20–V21; the C1 transplant build: V22 (start here
for the current state).** Running checklist: V10 (kept at the end by
convention; numbering otherwise follows work order).

Conventions: ⚠ marks are in-place corrections pointing at the section
that supersedes them; `§1`/`§16.x`/`§15.5` without a `V` prefix refer
to `dps_l2_report.md`; LUT/ALU/mux semantics were never hand-decoded
(§V14 methods note — the simulator evaluates everything).

Environment: all work is static analysis of `dps-l2/firmware/` (LFS)
images on the analysis box; nothing has been flashed. Outputs live in
`dps-l2/firmware/custom/` (untracked additions) and the gitignored
`dps-l2/analysis/` tree. Nothing committed anywhere.

---

## V1. Re-extraction baseline (all fresh, from LFS images)

| | V1.1 | V1.2 | V1.3 |
|---|---|---|---|
| ISO sha256 | `61ef3490a686720ea8e40215feb5efe3c79a0ba520ba5a6cb9092b6689c5c3ac` | `2c93d49d8f97bf35fec5b6ee1ef3b906d076c55441c0972487cb2ec5b9fc6504` | `e970a53064c2d75a474178c9fa277bb6e6fda7998e42cbfb0677cf4bea8e6524` |
| `UBOOT.BIN` | 371,484 | 371,580 | 371,580 |
| `UIMAGE.BIN` | 2,447,606 | 2,447,524 | 2,452,524 |
| `SYSTEM.UBI` | 43,171,840 | 43,171,840 | 43,171,840 |
| uImage entry | `0x803C9BE0` | `0x803CA000` | `0x803CA220` |
| vmlinux (gunzip) | 5,431,524 | 5,431,524 | 5,430,116 |
| vmlinux md5 | `26a2b11e8b81ff609971e67045734f2d` | `aad9284251a0f95e58834f1fa11b0223` | `377e88b2c5af4917b5b8011bca76588d` |

- V1.3 member sha256s match `dps_l2_report.md` §1 exactly (SYSTEM/UBOOT/UIMAGE).
- Rootfs extracted for V1.1 and V1.3 (`ubireader_extract_files`, vendored 0.8.16).
- All three kernels are distinct builds; V1.2's decompressed size coincides
  with V1.1's (content differs — different md5, different entry).

## V2. §16.1 register-cache diff — VERIFIED (independently, by pattern search)

Scanned all three kernels for the 24-entry `{u32 reg, u32 val}` table by
its content signature (not by the report's address):

- Found at **vaddr `0x804ee430` = file `0x4de430` in all three kernels**
  — the report's address is correct (an earlier pattern hit at +8 was my
  anchor, not a discrepancy).
- Table structure: entry 0 is `(reg 0, val 0)` — the "reg-0 entry never
  written" claim in §16.1 is consistent with the table literally starting
  with a reg-0 pair. Entries 1..23 match the report's dump byte-for-byte:
  `04 3c 00 00 36 4a ?? 88 88 00 80 fa c0 8a 0d 16 16 16 16 16 16 ff ff`
- **Only reg 7 differs**: V1.1 `0x40`, V1.2 `0x42`, V1.3 `0x42`. ✓
- reg 12 = `0xFA`, reg 13 = `0xC0` in all three. ✓
- The word immediately after the table (`0x804ee4f0`) = `1`, then `0` —
  see V4: the driver's write helper gates on this flag (new detail).

## V3. §16.2 IIR "force" instructions — VERIFIED at instruction level,
         with a corrected function identification (§V5) and a missing detail

Disassembled the code at the claimed sites (`rizin -a mips -b 32 -m 0x80010000`):

V1.1 @ `0x8034bb90..0x8034bbc4`:
```
0x8034bb90  lui   v1, 0x804f
0x8034bb94  addiu v0, v1, -0x1bd0      ; v0 = 0x804ee430 = reg cache
0x8034bb98  lw    v0, 0x3c(v0)         ; v0 = cache[7].val (entry 7 val @ +0x3c)
0x8034bb9c  beqz  s0, 0x8034bbb0       ; s0 == arg0
0x8034bba0  andi  v0, v0, 0x1f        ; arg != 0 branch: clear shape bits
0x8034bba4  addiu a0, zero, 5         ;   ... and reg37 byte = 5
0x8034bba8  b     0x8034bbb8
0x8034bbac  sb    a0, 0x10(sp)
0x8034bbb0  ori   v0, v0, 0x40        ; arg == 0 branch: force shape bits
0x8034bbb4  sb    zero, 0x10(sp)      ;   ... and reg37 byte = 0
0x8034bbb8  addiu v1, v1, -0x1bd0
0x8034bbbc  addiu a0, zero, 7         ; reg 7
0x8034bbc0  jal   0x8034b714          ; write-from-cache helper
0x8034bbc4  sw    v0, 0x3c(v1)        ; delay slot: cache[7].val = new
0x8034bbc8  lui   v0, 0x8059
0x8034bbcc  lw    a0, -0x4a9c(v0)     ; i2c client global 0x8058b564
0x8034bbd4  addiu a1, zero, 0x25      ; reg 37
0x8034bbd8  jal   0x802e508c          ; raw i2c write, byte at sp+0x10
```

V1.3 @ `0x8034bee8..0x8034bf70` — same structure, one changed branch:
```
0x8034bf20  lui   v1, 0x804f
0x8034bf24  addiu v0, v1, -0x1bd0
0x8034bf28  beqz  s0, 0x8034bf40
0x8034bf2c  lw    v0, 0x3c(v0)        ; DELAY SLOT — loads cache[7].val always
0x8034bf30  addiu a0, zero, 5         ; arg != 0 branch: reg37 = 5
0x8034bf34  andi  v0, v0, 0x1f        ;   cache[7].val &= 0x1f   (identical to V1.1)
0x8034bf38  b     0x8034bf4c
0x8034bf3c  sb    a0, 0x10(sp)
0x8034bf40  andi  v0, v0, 0x1d        ; arg == 0 branch: CHANGED — clear iir_bw
0x8034bf44  ori   v0, v0, 0x42        ;   force shape=2 + iir_bw=1
0x8034bf48  sb    zero, 0x10(sp)      ;   reg37 = 0
0x8034bf4c  addiu v1, v1, -0x1bd0
0x8034bf50  addiu a0, zero, 7
0x8034bf54  jal   0x8034b78c
0x8034bf58  sw    v0, 0x3c(v1)
0x8034bf68  addiu a1, zero, 0x25      ; reg 37 raw i2c write
```

Findings vs the report:

1. **The instruction claims are real**: V1.1 has `andi v0,v0,0x1f` and
   `ori v0,v0,0x40` at these sites; V1.2/V1.3 have `andi v0,v0,0x1d` +
   `ori v0,v0,0x42`. ✓
2. **But §16.2's reading is imprecise**: in V1.1 the `andi 0x1f` and
   `ori 0x40` are **two different branches of one `beqz`**, not a
   sequential pair. Both branches write reg 7 **and reg 37**:
   - `arg == 0`: reg7 RMW with shape-force, **reg 37 ← 0**
   - `arg != 0`: reg7 `&= 0x1f` (shape bits cleared), **reg 37 ← 5**
   The reg-37 pairing is absent from the report entirely. reg 37 is not
   cached (raw i2c write, bypasses the cache helper) — consistent with
   the live-log observation reg37=0 during PCM (§16.7).
3. **In V1.1's PCM path (`arg==0`), `ori v0,v0,0x40` only forces the
   shape bits; the iir_bw bit is inherited from the cache** (which is 0
   in V1.1 → 0x40). In V1.3, `(x & 0x1d) | 0x42` forces iir_bw=1
   explicitly. Net effect as the report concluded, but the mechanism is
   "inherit cache default" vs "hard-force" — relevant if anything else
   ever touches the cache entry.

## V4. The write helper (V1.3 `0x8034b78c`, V1.1 `0x8034b714`) — decoded

```
helper(a0 = reg):
    val = cache[a0].val            ; sll a0,3 + lw 4(...) — cache doubles as live shadow
    if (!*(u32*)0x804ee4f0) return 0   ; flag right after the table gates ALL such writes
    client = *(u32*)0x8058b564
    if (!client) return -0x13
    ret = i2c_write_byte(client, reg, val)   ; 0x802e50cc core call
    if (*(u32*)0x8058b560 /* debug flag */)
        printk(... "es9038_pro_i2c_write" ...)
    return ret
```

- Confirms the cache table at `0x804ee430` doubles as the live register
  shadow, and reproduces §16.6's debug-flag address `0x8058b560` ✓
  and the `es9038_pro_i2c_write` name string (at `0x8041d577`, V1.3).
- New: a second gate at `0x804ee4f0` (value 1 at rest) right after the
  table — presumably "cache valid / chip available"; all write-from-cache
  traffic no-ops when it's 0.

## V5. Function identification — RESOLVED (corrects §16.2's narrative)

The `andi/ori` function is **not** `set_es9038_pcm_dsd_fmt`. The
9-pointer "jumptable" hypothesis was wrong twice over: that array is
**kallsyms_addresses** (§20.0's own table, file `0x4115d0`, 17,541
entries — each a symbol head, ascending). Complete function map from
debug-name strings (`lui+addiu` xrefs, scanner in
`dps-l2/analysis/tools/kernel_xref.py`; note the sign-extension bug in
its first version missed every reference with low half >= 0x8000 —
validated on the known `Audio_FIR_Filter_Switch` site before use):

| function (driver debug name) | V1.3 print site | head | notes |
|---|---|---|---|
| `Audio_FIR_Filter_Switch` | `0x8034bf08` | `0x8034bee8` | the andi/ori fn — see V6 |
| `es9038_pro_i2c_write` | `0x8034b800` | `0x8034b78c` | cache-write helper (V4) |
| `Audio_Filter_stage1/2` | `0x8034bfd4`/`0x8034c128` | `0x8034bfa4`/`0x8034c0f8` | custom-FIR RAM loaders — dead in *stock* ⚠ (dpsmod's NOS entry calls them via `Audio_FIR_Init` — §V22.8) |
| `es9038pro_set_lrch_volume` | `0x8034c2c0` | — | volume |
| `es9038_pro_set_digital_filter` | `0x8034bc3c` | `0x8034bc14` | the Digital Filter `.put` |
| `es9038_pro_trigger` / `_shutdown` | `0x8034bd1c`/`0x8034bd5c` | — | **debug-print stubs, no-ops** |
| `es9038_pro_i2c_read` | `0x8034bddc` | `0x8034bd84` | |
| `es9038_pro_set_mute` | `0x8034c31c`,`0x8034c380` | — | reg-7 bit-0 RMW (the live 0x42->0x43) |
| `resume_es9038_pro_status` | `0x8034c4f0` | `0x8034c4cc` | **rewrites cache regs 1..23**, then reg54=0x00, ~11 ms, reg39=0x10 |
| `es9038_pro_input_sel` | `0x8034ba40` | — | |
| `es9038_pro_set_input_source` | `0x8034c5f0` | — | **V1.2+ only** (absent in V1.1) |
| `set_es9038_pcm_dsd_fmt` (the real one) | `0x8034ca94` | `0x8034c968` | writes **reg 54 only** |
| `set_es9038_dsd_bandwidth` | `0x8034caf4` | `0x8034cac8` | reg 12 low nibble by rate — **dead code** |
| `set_es9038_pcm_bandwidth` | `0x8034cc3c` | `0x8034cc0c` | reg 12 high nibble = arg |
| `jz_pcm_*` (open/hw_params/trigger/...) | `0x8034d31c`+ | — | the codec DAI ops |

V1.1 inventory is identical minus `set_input_source` (heads shifted
~-0x640): `set_es9038_pcm_dsd_fmt` @ `0x8034c594` (V1.3 `0x8034c968`),
called from its own `snd_output_put` region `0x80355524`/`0x8035558c`
(V1.3: `0x80355b64`/`0x80355bcc`).

The **real** `set_es9038_pcm_dsd_fmt`:

- prints `(DEBUG)set_es9038_pcm_dsd_fmt g_fmt%d val%d` (fmt string
  `0x804a4458`; `g_fmt` global = `0x8058b570`, sample-rate global =
  `0x8058b56c`, both set by `es9038_pro_hw_params` — which computes
  g_fmt with a priority encoder over the SNDRV_PCM format bits);
- `g_fmt < 0x30` (PCM): reads reg 54, and only if the *uninitialized*
  stack byte is nonzero writes **reg 54 <- 0x00** (the
  uninitialized-compare defect, §16.7 #1 — reconfirmed);
- `g_fmt == 0x80` (128): reads reg 54, writes **reg 54 <- 0x80** if
  different;
- **never touches reg 7** in either version (no `li a0,7` in the
  function; the only reg-7 writers are the cache helpers and
  `set_mute`'s bit-0 RMW).

## V6. The andi/ori function = `ES9038_PRO FIR Filter` kcontrol put

The 48-byte control-descriptor records at `0x8041d860`-`0x8041db0`
(`{name, info, get, put, private, ...}`), complete for both versions:

| control | `.put` V1.1 | `.put` V1.3 | driven by userspace? |
|---|---|---|---|
| Right Playback Volume | `0x8034b8d4` | `0x8034b94c` | (volume API) |
| ES9038_PRO Digital Filter | `0x8034b9e8` | `0x8034bc14` | **yes — hiby_player's only codec control** |
| ES9038_PRO THD C2 / C3 | `0x8034ca6c`/`0x8034cbcc` | `0x8034ce94`/`0x8034cff4` | no |
| **ES9038_PRO FIR Filter** | `0x8034bbf0` | `0x8034bf84` | **no** |
| System Registers | `0x8034b7b8` | `0x8034b830` | no |
| ES9038_PRO Set Dpll | `0x8034c930` | `0x8034cd58` | no |
| ES9038_PRO Enable Spdif In | — | `0x8034b330` | no (V1.2+) |

So the §V3 function is the **put body of `ES9038_PRO FIR Filter`** — a
control present in **both** V1.1 and V1.3 that the report never
mentioned. Datasheet (v3.6) decode of what it writes:

- reg 7: `[7:5] filter_shape` (010 = fast roll-off min-phase, 000 =
  fast roll-off linear), `[2:1] iir_bw`, `[0] mute` — 0x40/0x42
  decode **confirmed** (47.44k marked "PCM only; DSD: 50k/60k/70k").
- control value `0` (V1.1 `cache[7] | 0x40`; V1.3
  `(cache[7] & 0x1d) | 0x42`) + **reg 37 <- 0**: built-in filters.
- value `!= 0` (both: `cache[7] & 0x1f` -> shape 000) + **reg 37 <- 5**
  = `stage2_even=1` (cosine-symmetric stage-2, 28 coeff) +
  **`prog_en=1` (enable the programmable custom FIR)** — this control
  engages the *custom-FIR* machinery. `Register 32 = Programmable
  FIR RAM Address`; the (dead) `Audio_Filter_stage1/2` loaders write
  regs 32-36 with the RAM address/data protocol.
- **Nobody drives it**: no userspace binary in either rootfs contains
  the string (hiby_player carries only `ES9038_PRO Digital Filter`),
  and no kernel code calls the wrapper (single jal = the wrapper
  itself). The "second anchor" of §16.2 never fires in stock.
- Reinterpretation of dpsmod's NOS: `reg 37 = 5` = `prog_en` +
  `stage2_even` — the mod's "8x zero-order hold" rides on the
  custom-FIR enable path, not on `bypass_osf` (reg 37 bit 7, which
  would read 0x80+).

## V7. The cache-write gate choreography (all three versions — earlier
         "V1.3-only" reading CORRECTED)

The write helper gates every cache write on the flag at `0x804ee4f0`
(V4). A setter (`*0x804ee4f0 = a0`) is toggled from **4 machine-driver
sites, with identical arguments, in V1.1, V1.2 and V1.3** (V1.1's sites
map to V1.3's one-to-one at the +0x640 text shift):

| version | setter | sites (arg) |
|---|---|---|
| V1.1 | `0x8034bed8` | `0x80354cdc` (0), `0x8035550c` (1), `0x80355608` (0), `0x8035587c` (0) |
| V1.2 | `0x8034c26c` | `0x803550fc` (0), `0x8035592c` (1), `0x80355a28` (0), `0x80355c9c` (0) |
| V1.3 | `0x8034c26c` | `0x8035531c` (0), `0x80355b4c` (1), `0x80355c48` (0), `0x80355ebc` (0) |

Choreography on output-put (stream start): enable writes ->
`resume_es9038_pro_status()` (re-write **regs 1..23 from cache**, then
reg54=0x00, ~11 ms, reg39=0x10) -> enable HBC -> **lock the cache**;
one unlock site sits in the `snd_hw_params` region, one after
`msleep(10)`.

Correction note: an earlier pass of this report claimed V1.1 had no
setter ("no `sw a0,-0x1b10` anywhere"). That scan was built with a
mistyped immediate (`0xF4F0` instead of `0xE4F0` — the sign-extended
encoding of -0x1b10) and, per this project's own rules, had not been
validated on a known reference first. The gate choreography is **not**
a version delta; it pins down **when** reg 7 hits the silicon (at the
resume burst of every output re-put, not at boot) for all versions.

## V8. Dead code inventory (stock, both versions)

- `Audio_Filter_stage1/2` + their wrapper (`0x8034c250` V1.3 /
  `0x8034bebc` V1.1): zero callers — custom-FIR coefficients never
  loaded, `prog_en` never set.
- `set_es9038_dsd_bandwidth` (the `Automatic Set DPLL` trace): zero
  callers in both — explains §16.7's live observation that reg 12
  never moves during PCM *or* DSD playback.
- `es9038_pro_trigger` / `es9038_pro_shutdown`: debug-print stubs.
- `Set Dpll` / `THD C2` / `THD C3` / `System Registers` /
  `Enable Spdif In` kcontrols: present, never driven (matches §16.7's
  amixer evidence — values stuck at defaults).

## V9. Corrected codec-side verdict (supersedes §16.2's mechanism, keeps §16.5's substance)

Between V1.1 and V1.3, on the codec side:

1. **reg 7 default: 0x40 -> 0x42** (`iir_bw` 47.44k -> 50k) — written
   at the resume burst (every output re-put) via the cache loop.
   Effect identical to §16.5's claim; "doubly anchored" is wrong for
   stock (the second anchor is unreachable dead wiring; the cache
   anchor alone is what matters, and dpsmod's cache revert carries it).
2. **Everything else that ever runs is byte-identical or inert**: reg
   54 handling identical; reg 12 paths (kcontrol-only + dead)
   identical; volumes identical; mute RMW identical; V1.2+'s
   `set_input_source` / `Enable Spdif In` never driven.
3. New constants documented: resume writes reg54=0x00 + reg39=0x10 on
   every output-put; the flag-gate choreography around it is identical
   in all three versions (§V7).

So if the IIR revert alone did not fix the perceived "rough / loud /****
messy highs", the codec register plane is now fully cleared — the
remaining first-order suspects are the **clock chain** (HBC2500 vs
HBC3000) and whatever the SoC side (AIC/DMA) does differently.

## V11. HBC campaign — one FPGA, one JTAG lane, three firmware generations
         (corrects the report's "two different MCLK generators" model)

### V11.1 Same silicon in all three firmwares

All three kernels contain the **full HBC3000 JTAG machinery** — V1.1
already has `Thbc3000_set_jtag_io` (`0x80352da0`) and
`Thbc3000_program_ram` (`0x80352dd0`); V1.2/V1.3 at `0x803531c0`/
`0x803531f0`. The V1.2→V1.3 diff is mostly cosmetic: renames
`thbc2500_*`→`thbc3000_*` (probe/remove/driver_init) and replacing
`set_gpo`/`set_gpo_adv`/`set_pll` with `set_gpo_v2`/`set_codec_type`/
`set_signal_type`.

`program_ram` (all versions) decodes identically:

- JTAG op `0x11` → read ID → compare **`0x0900281b`**
  (part `0x9002`, JEP106 manufacturer `0x40D` = bank 8 / code `0x0D`);
  mismatch → "hbc3000 init fail." and retry.
- JTAG op `0x13` → read user-code register → the **firmware generation
  tag**: V1.1 and V1.2 both expect **`0x1c8e`** (skip upload if it
  matches — chip already programmed); V1.3 expects **`0xa66c`** and
  *re-reads it after upload to verify*.
- upload: IR sequence `3c,3c,15,05,05,3a,15,17`, 500 ms sleeps,
  **172 pages x 256 B = 44,032 bytes** pushed bit-by-bit over
  GPIO-JTAG (TCK/TDI/TDO/TMS pins, `[HBC3K] JTAG_GPIO_PORT_*`).

**Every version takes the JTAG lane**: each kernel's boot initcall
(`0x805035e0`, registered in the initcall table at `0x8053c168`
V1.1/V1.2, `0x8053bbe8` V1.3) calls `Tset_hbc_version(0xbb8 = 3000)`,
overriding V1.1's static driver-struct default `0x9c4 = 2500`
(the struct sits right after the blob: `{version, probe, remove, ...}`).
So the report's model — V1.1 = HBC2500 chip, V1.3 = HBC3000 chip — is
**wrong**: it is the *same companion chip* (one JTAG ID) in all
firmwares, just loaded with different configuration images. V1.1's
`HBC2500 power on.` log lines are legacy function names, not evidence
of different silicon. (The `enable()` version gate at V1.1
`0x80353690` compares this word — but the initcall has already
rewritten it to 3000 before any audio path exists.)

### V11.2 The three firmware images (extracted, `dps-l2/analysis/*/kernel/hbc3000_blob.bin`)

**The chip is a Gowin GW1N-1 FPGA** — confirmed twice over: apicula's
`doc/commandstructure.md` lists IDCODE `0x0900281B` as GW1N-1, and the
blobs themselves are Gowin `.fs`-format bitstreams: `GW1N` magic,
sync `FF FF A5 C3`, IDCODE-check command
`06 00 00 00 09 00 28 1b`, options cmd `10`, compress cmd `51`
(uncompressed), `0b`, SPI-address `d2`, `12`, then **load-config
`3b 80 01 12` = 274 frames**, each frame exactly **160 B**
(152 B data + 2 B CRC-16/ARC + 6 x 0xFF), then 18 x FF + end-CRC
`34 73`, then **set-USERCODE `0a 00 00 00 00 00 <tag>`**, `08`,
0xFF pad to 172 x 256 B.

| | blob vaddr / file off | md5 (44,032 B) | USERCODE tag |
|---|---|---|---|
| V1.1 | `0x804eee70` / `0x4dee70` | `3e1c9453dfc2a2e6dd402b4d3ef7130f` | `0x1c8e` |
| V1.2 | `0x804eee90` / `0x4dee90` | `3e1c9453dfc2a2e6dd402b4d3ef7130f` | `0x1c8e` |
| V1.3 | `0x804eee90` / `0x4dee90` | `9d73a4c04e792dbb9d07512110bbcc5e` | `0xa66c` |

**V1.2's image is byte-identical to V1.1's** (0 of 44,032 bytes
differ). An earlier note in this section claimed a 9,189-byte delta
and a different md5 for V1.2 — that was an extraction bug (wrong
pointer decode: the real `lui v0,0x804f` + `addiu v0,v0,-0x1170` at
`0x803532f0/0x803532f8` in V1.2's `program_ram` points at
`0x804eee90`, same as V1.3; the `sll s7,s0,8` between them had fooled
the scanner).

V1.1 vs V1.3, **frame-aligned** comparison (V1.3's header is 0x12
bytes longer — a naive byte diff overcounts):

- config-frame data: **10,282 bits / 333,184 = 3.09%** differ
  (5,378 of 41,648 data bytes; 235 of 274 frames touched, 39 frames
  completely identical)
- headers: identical command sequence except (a) V1.1 lacks the
  20 x `FF` preamble (early-vendor format; its 2 bytes before the
  sync are `1c 8e`, coincidentally the USERCODE value), and (b) cmd
  `10`'s loading-rate byte: V1.1 `00 78`, V1.3 `00 00`
- tails: identical except the USERCODE tag
- **neither image contains "slot" commands (`0x6a`/`0x6b`)** — but that does
  NOT mean "no PLL": on GW1N-1 the rPLL's fuses live in the main grid,
  and apicula decodes a fully configured rPLL in the V1.3 image (V12).
  V1.1/V1.2 have no PLL configured at all.

So the entire clock-chain change (image + protocol + tables) is a
single **V1.2→V1.3 step** — exactly the firmware step where the user
reports the sound degrading.

### V11.2a Reproducibility

`dps-l2/analysis/tools/gowin_fs_diff.py` converts each blob to the
`.fs` text format apicula parses (header split validated against the
stored CRC-16/ARC: the first frame's CRC covers everything from the
`0x06` IDCODE command, minus the `d2` SPI-address command, plus the
frame data — all **274 frame CRCs validate** in both images), and
`dps-l2/analysis/tools/hbc_netlist_analyze.py` works on the
`gowin_unpack` netlists. Toolchain: `../apicula` clone + the new
`../apicula/flake.nix` devshell (python3 + numpy + msgspec; flake
staged, not committed, per repo rules).

### V11.3 `set_samplerate` — the command protocol changed at V1.3

**V1.1 & V1.2** (`0x803534b4` / `0x803538d4`): 12-byte table entries,
**9-bit SPI words** (`thbc2500_spi_write`: bit test `andi 0x100`, 9
iterations, MSB-first). Two tables selected by the spdif-mode word at
`0x8058b848`:

- spdif==0 @ V1.1 `0x8041e200` (V1.2 `0x8041e240`), 16 entries:
  32k, 44.1k, 48k, 64k, 88.2k, 96k, 176.4k, 192k, 352.8k, 384k,
  **705.6k, 768k**, **2.8224M, 5.6448M, 11.2896M, 22.5792M (DSD512)**
- spdif!=0 @ V1.1 `0x8041e194` (V1.2 `0x8041e1d4`), 9 entries:
  32k..384k only.

Word = `e[4]<<8 | e[5]<<7 | e[6]<<6 | e[7]<<5 | e[8]<<4 | e[9]`
(all bytes single-bit flags + a 4-bit code in `e[9]`), no base word, no
stop/start. Sequence: GPIO, udelay(1000), `spi_write(word)`, GPIO,
print `[HBC2500] %s samplerate:%d %02x End`.

**V1.2's blob is byte-identical to V1.1's**, and so are its tables
and words — V1.1 and V1.2 drive the FPGA with the *same* image and
the *same* commands; their clock chains are indistinguishable.

**V1.3** (`0x80353a28`): 8-byte entries, **12-bit SPI words**
(`thbc3000_spi_write` `0x8035375c`: bit test `andi 0x800`, 12
iterations). A 6-way jump table (`0x8041e1a0`) indexed by a "codec
type" global (`0x804f9ae8`, static value **3**; `set_codec_type` has
zero callers) selects one of six 13-entry tables; a "signal type"
byte (`0x8058b845`, static 0; `set_signal_type` zero callers) selects
the base word; rates in [32000, 416000] override the base to 5 (PCM)
vs 6 for DSD. (⚠ corrected in §V18.3: the bound is [32000, **384000**],
and the ct=3 case loads table **A @0x8041e204** — the word table below
is the D-based counterpart of the active table; superseded by §V18.3.)
Effective word =
`base | (f4&3)<<10 | (s8)f5<<9 | (f6&3)<<7 | (f7&0xf)<<3`, with
f5 = 48k-family flag, f7 = divider code, f6 = oversampling bits
(nonzero only in the ct2 table). Sequence: `stop()` →
`spi_write(word)` → `start()` — where `start`/`stop` are just
`gpio(pdata->pin[0x34], 1/0)`, i.e. the SSPI **CS framing** around
the word, exactly what V1.1 does inline (V1.3 only factored it into
named functions; the `Thbc2500_start/stop` names are a red herring —
the generator is not gated on rate change). Print
`[HBC3K] %s samplerate = %d spdif:%s`.

**Per-rate commands actually transmitted (spdif==0 lane):**

| rate | V1.1/V1.2 (9-bit) | V1.3 (12-bit, ct3/sig0: PCM base 5, DSD base 6) |
|---|---|---|
| 44.1k | `0x07` | `0x01d` |
| 48k | `0x47` | `0x21d` |
| 88.2k | `0x03` | `0x00d` |
| 96k | `0x43` | `0x20d` |
| 176.4k | `0x01` | `0x005` |
| 192k | `0x41` | `0x205` |
| 352.8k | `0x00` | `0x025` |
| 384k | `0x40` | `0x225` |
| 32k | `0x4b` | `0x22d` |
| 64k | `0x45` | `0x215` |
| 2.8224M (DSD64) | `0x80` | `0x00e` |
| 5.6448M (DSD128) | `0x81` | `0x006` |
| 11.2896M (DSD256) | `0xa0` | `0x026` |
| 22.5792M (DSD512) | `0xa1` | **not in table** |
| 705.6k / 768k | `0x20` / `0x60` | **not in codec table** (spdif lane only) |

### V11.4 `enable()` choreography

V1.1 (`0x80353600`): power-on (51 x ~1 ms via pdata callback), retry
loop → `program_ram()` (power-cycling between attempts),
`gpio_config(0x24, 1)`, `set_samplerate(saved rate)`, then
`*(u32*)0x8058b844 = 1`.

V1.3 (`0x80353c2c`): if the enabled byte (`0x8058b844`) is set, take a
fast path: `spi_write(0xC00)` + `spi_write(last|0x400)` +
`set_samplerate(saved)`. Full path: same power-on + `program_ram()`
(now with post-upload tag verify), `gpio_config(0x24, 1)`, then **two
new commands**: `spi_write(0xC00)` and `spi_write(0x400)` (the "last
word" cache `0x8058b846` is only ever written by `set_gpo_v2`, which is
dead — so it is always `0x400`), then `set_samplerate(saved)`, then
`*(u8*)0x8058b844 = 1`.

### V11.5 Capability deltas (stock, spdif==0 lane)

- V1.3's codec-lane table **drops 705.6k, 768k and DSD512** (13 entries,
  max 11.2896M). V1.1/V1.2 had all 16 rates incl. DSD512.
- V1.3's spdif lane (11 entries, base 1) has 705.6k/768k but **they
  alias**: 705.6k and 352.8k have identical data bytes (word `0x021`),
  768k and 384k likewise (`0x221`) — the command cannot distinguish
  them, so 16x-rate spdif would get a 352.8k-class MCLK. Latent bug,
  unreachable unless something records 705.6k/768k spdif.
- DSD rates in V1.3 are only reachable via the codec lane (spdif word
  load at `0x8058b848` selects the 11-entry PCM-only table when set).

### V11.6 State block and dead code (HBC driver)

`0x8058b840` pdata ptr; `0x8058b844` enabled (V1.1: word store,
V1.3: byte store; disable/suspend clear it); `0x8058b845` signal type;
`0x8058b846` u16 "GPO word" cache; `0x8058b848` spdif mode
(`set_spdif_mode` — the one setter the machine driver actually uses,
6 call sites per version, always paired with `set_samplerate`).

Dead in stock (zero callers, both versions unless noted):
`set_gpo`, `set_gpo_adv`, `set_pll` (V1.1: `return -1` stub),
`set_gpo_v2` (V1.3; its string compare target is `"IOL11A"` — a Gowin
FPGA pad name, corroborating the chip family), `set_codec_type` /
`set_signal_type` (V1.3). V1.1's `Thbc2500_start` has no callers;
V1.3's `start`/`stop` are called only from `set_samplerate`.

### V11.7 What this means for the sound question

The clock generator is *not* "HBC2500 vs HBC3000 silicon" — it is one
chip whose **configuration firmware differs between V1.1 and V1.3**
(V1.2 shares V1.1's image byte-for-byte), with a **completely different
command protocol** at V1.3:

1. **V1.3's MCLK is PLL-synthesized; V1.1/V1.2's is not** (V12) — the
   single biggest structural difference in the whole comparison;
2. V1.3's enable adds `spi_write(0xC00)` and `spi_write(0x400)`
   commands the V1.1 protocol doesn't have (image-dependent init);
   the per-rate `stop()`/`start()` turned out to be CS-line framing
   identical to V1.1's inline toggles (corrected in §V11.3);
4. V1.3 dropped DSD512 and 16x-rate support from the codec lane.

A targeted experiment for the dpsmod project: transplant the V1.1
image + the V1.1 driver cluster (9-bit `spi_write`, 12-byte-entry
`set_samplerate`, plain `enable`) into the V1.3 kernel — the JTAG
lane, power sequencing and pin claims are identical, so this is a
self-contained swap (see V12.4 for what would need porting). If the
"rough/loud/messy highs" follow the image, the clock generator is the
culprit, not the codec IIR.

## V12. Inside the two FPGA images (apycula netlist recovery)

Converted both blobs to `.fs` and ran apicula's `gowin_unpack -d
GW1N-1` on them (all frame CRCs validate; netlists at
`dps-l2/analysis/V1.*/kernel/hbc3000.v`, 17,885 vs 50,487 lines).

### V12.1 Scale and primitives

| | V1.1 (= V1.2) | V1.3 |
|---|---|---|
| DFFs (all variants) | 174 | 600 |
| LUT4 | 42 | 319 |
| LUT2 | 1 | 47 |
| ALU | 7 | 15 |
| MUX2 (routing) | 232 | 800 |
| rPLL | **0** | **1** |

V1.3 is a ~3.4x larger sequential design — a redesign, not a tweak.

### V12.2 The rPLL — V1.3 only

apicula decodes a configured rPLL in the V1.3 image (fuses in the
main grid; V1.1's image configures none):

```
rPLL PLL_0:
  IDIV_SEL  = 0    -> input divide  1
  FBDIV_SEL = 1    -> feedback mult  2
  ODIV_SEL  = 8    -> output divide  8
  VCO = FCLKIN x 2 x 8 = 16 x FCLKIN;  CLKOUT = 2 x FCLKIN
  DYN_SDIV_SEL = 2  -> CLKOUTD dynamic (runtime-selectable) divider
  DUTYDA_SEL  = "1000"
  CLKFB = internal (R1C18_CLK2)
  CLKOUT -> global clock spine (`R6C11_TRPLL0CLK0 = R1C18_F4`)
  CLKOUTD/CLKOUTD3/CLKOUTP -> fabric LUTs; LOCK -> fabric logic
```

This explains V1.3's new 12-bit command word shape: the low fields
(base 0-5, the `f7` divider code in bits 3-6, `f6` oversampling bits
7-8, `f5` family bit 9) are exactly what a PLL + dynamic-divider +
fabric mux architecture needs at runtime, where V1.1's 9-bit word
just picked a divider chain and family bit (bit 6). The extra
`0xC00`/`0x400` enable commands are image-specific init (V14 decodes
them); the per-word `stop`/`start` is CS framing, not clock gating.

### V12.3 Pin claims (identical inputs, so the board wiring is fixed)

Both images use the same six input pads and the four SSPI/JTAG-adjacent
bidirectional pads (QFN48 pinout flags via apicula):

- `R5C20_A` = **IOR5A = `RPLL_T_IN` / `GCLKT_2`** — the dedicated
  PLL-input/global-clock pin: in V1.1 a plain global clock input
  feeding divider logic, in V1.3 the rPLL's reference;
- `R7C20_A` = IOR7A (`GCLKT_3`), `R11C11_A/B` = IOB11A/B (`GCLKT_4/
  GCLKC_4`), `R7C1_B` = IOL7B (`GCLKC_6`) — four more clock-capable
  inputs (multiple board clocks, e.g. dual-family XOs);
- `R6C1_C` = IOL6C (`SCLK`), `R6C20_F/G/H` = IOR6F/G/H (`SI`/`SO`/
  `MCS_N`) — the command slave interface the driver bit-bangs
  (`spi_write`: SDO->SI, CLK, CS; MSB-first, 9 vs 12 bits);
- JTAG `TCK/TMS/TDI/TDO` (IOL6B/E/C/D) are the driver's `program_ram`
  upload pins.

apicula's GW1N-1 clock-spine decode is partial (130/370 DFFs' slice
clocks resolve to VCC), so per-DFF clock-domain attribution beyond
the PLL/spine level is a tooling limit, not a design fact.

### V12.4 Interpretation

Between V1.1 and V1.3 the MCLK generator moved from **direct division
of board clocks** (ideal dividers add no jitter; each /2 gains 6 dB
of phase-noise margin) to **PLL synthesis** (VCO at 16x the reference,
loop-multiplied reference jitter + VCO noise, plus a dynamic divider
and stop/start gating on every rate change). For a DAC master clock
this is the classic recipe for degraded, "rough" treble relative to a
cleanly divided reference — and it is independent of (and in addition
to) the codec-side reg-7 IIR change that landed at V1.2. The two
changes the user can actually hear A/B'd (V1.1 vs V1.3) are therefore:
codec `iir_bw` 47.44k->50k (§V9) **and** MCLK generation
divider-logic -> PLL (this section). Restoring V1.1's image + driver
cluster (§V11.7) isolates the second one on real hardware.

## V13. SoC-side sweep: the Ingenic audio path is functionally
          identical V1.1 -> V1.3

Method: symbol-set diff (kallsyms) + instruction-level diff of every
audio-path function pair (normalizing absolute addresses), plus
callee-name verification for the control-flow-bearing diffs
(`dps-l2/analysis/tools` + `/tmp/opencode/fndiff.py` approach).

- Symbol inventory: identical except V1.2+'s
  `es9038_pro_set_spdif_in_put` / `es9038_pro_spdif_info_get` (§V6).
  All shared audio functions sit at a constant **+0x420 text shift**
  (and the early-text region — `i2s_start/stop`, CGU, GPIO port
  helpers — sits at identical addresses).
- Functionally identical after constant-normalization (only rodata
  string pointers, relocated `printk` addresses and the consistent
  **+0x20 globals-block shift** differ):
  `jz_i2s_hw_params` (BCLK/LRCK math), `jz_i2s_trigger`,
  `jz_i2s_startup/shutdown`, `jz_i2s_probe`, `aic_set_rate`,
  `aic_set_work_mode`, `jz_aic_irq_handler`, `x30_shutdown`,
  `cgu_audio_set_aic_mode`, `i2s_start`, `i2s_stop`, and the whole
  `jz_pcm_*` platform/DMA set (open/close/free/new/hw_params/
  prepare/pointer/trigger/set_dai_fmt/set_sysclk/startup/shutdown/
  probe/init — `pointer`, `set_dai_fmt`, `set_sysclk`, `probe`,
  `platform_remove` even byte-identical).
- Callee names for all `jal`s in `jz_i2s_trigger` (57) and
  `jz_i2s_startup` (28) match 1:1.
- The GPIO pin numbers in the HBC port helpers (0x35, 0x40, delays)
  are unchanged — same pin claims, same board wiring.

**Conclusion of the campaign**: the complete first-order delta list
between the V1.1 and V1.3 audio paths is exactly two items —

1. codec reg 7: `0x40` -> `0x42` (`iir_bw` 47.44k -> 50k; landed at
   V1.2; re-imposed at every output-put via the resume burst; the
   dpsmod cache revert addresses it — §V9);
2. the HBC3000 clock generator: V1.3 replaced V1.1's directly-divided
   MCLK (clean division of board clocks) with an rPLL-synthesized,
   dynamically divided, stop/start-gated MCLK driven by a new 12-bit
   command protocol — landed entirely at V1.3 (§V11, §V12).

Everything else on the data path, clock-control path and transport
is byte-equivalent or inert.

## V14. HBC3000 clock chains decoded — V1.1 MCLK = crystal/(code+1) = 128fs (gate-level validated); V1.3 = on-chip rPLL + 256fs

Methods note first, because this section's credibility rests on it:

- All primitive semantics are Yosys's (`techlibs/gowin/cells_sim.v`, fetched
  and verified): `LUT4 F=INIT[{I3,I2,I1,I0}]`, `MUX2 O=S0?I1:I0`, ALU
  `ADD/CUP` carry semantics, DFF S/R/P/C + N/E variants.
- Everything below was evaluated **programmatically** — a purpose-built
  event simulator (`dps-l2/analysis/tools/hbc_{netlist,sim,run,decode}.py`)
  over the apycula netlists — not by hand. Hand-decoding LUT INIT hex
  produced **three** wrong "decodes" this session before the simulator
  was trusted exclusively (each error changed the apparent comparator
  law; the corrected, validated one is below).
- Two simulator bugs were found and fixed during validation, both of
  which had produced plausible-looking wrong answers:
  1. *Mid-settle sampling*: unit-delay gates + a period-2 clock tick
     sampled 2-level next-state logic before it settled, giving a
     systematic off-by-one (`code+2` instead of `code+1`) and a frozen
     code 0. Fixed by settling combinational logic to fixpoint within
     each tick before DFFs sample (real synchronous semantics).
  2. *No power-on evaluation*: gates whose inputs never change (the
     T-FF's D-LUT at code 0) were never evaluated and stuck at 0.
     Fixed with a power-on fixpoint pass.
- apicula cannot decode the GCLKT-pad→spine and some LSR/enable pips, so
  the clock spines (`GB00/GB10/GT00`, V1.3's `TRPLL0CLK0`) are undriven
  in the netlists. The harness drives them as scenario parameters; the
  assignment below is the one validated against the firmware rate
  tables (and, for V1.3, corroborated by the rPLL parameters).

### V14.1 The V1.1 word register and bit roles

The SSPI 9-bit word lands in an 8-stage shift register (bit 8 is
sacrificial — never set in any table): `b0→R4C19_Q0`, `b1→R4C11_Q4`,
`b2→R5C13_Q2`, `b3→R4C11_Q5`, `b4→R4C11_Q3`, `b5→R4C11_Q2`,
`b6→R4C12_Q3`, `b7→R4C12_Q2`.

| bit | role | evidence |
|---|---|---|
| b0–b3 | divisor code (b3 MSB) | feeds both half-comparators (below) |
| b4 | SPDIF lane | gates `R2C20_OA`, reroutes `R7C1_B` out `R6C1_IOC` |
| b5 | 16×-rate lane (705.6/768k) | switches the output pad mux to crystal |
| b6 | 48k-family flag | drives ONLY `R11C11_OB`(=b6)/`R7C20_OB`(=~b6) → **crystal mux is off-FPGA** |
| b7 | DSD | T-FF hold (`D=~Q4|b7`), output-bank enable |

### V14.2 The V1.1 divider and its validated law

Core structure (all pin-level truth decoded from the netlist, then
confirmed in simulation):

- **R5C11 bank**, negedge-clocked by the `GT00` spine: 4-bit counter
  `Q0–Q3` + the T-FF `'a'` (`Q4`, `D=~Q4|b7`, CE-gated) + a phase
  capture bit `Q5`.
- The CE cone is a plain **4-bit equality comparator in two halves**:
  `R4C11_F4 = ~(Q3==b3 & Q1==b1)`, `R5C12_F6 = ~(Q2==b2 & Q0==b0)`,
  and `CE = R4C12_F3 = ~F4 & ~F6` → CE = (count == code).
- **`'a'` toggles once per counter wrap** → `'a' = GT00 / (2·(code+1))`.
- A resync epoch `R5C11_F6 = (RC==31) & ~R5C10_Q0 & …` resets the bank
  (and SETs `'a'`) every 64 `'a'`-periods, gated by the external 2×
  clock (`R5C20_F0`, GCLKT_2 fabric) sampled by a crystal-clocked DFF
  (`R5C10_Q0`) — i.e. the divider re-phases deterministically to the
  incoming 2× clock after every SSPI word load.
- Output pads `R10C1_OB = R1C10_OB = 'a'` in PCM (via the complementary
  LUT pair `R4C10_LUT4_2/3`); in the b5 lane the pad becomes
  `crystal & ~'a'`; in DSD it is DC-high.

**Validated scenario**: GB10-class spines = family crystal, `GT00` = 2×
family crystal. Simulator result across **all 12 codes** (codes 1–11
used by firmware + code 0): output period = `4·(code+1)` ticks exactly
(crystal = 4 ticks), including code 0 → `'a' = GT00/2` = crystal.

**V1.1 MCLK law: `MCLK = crystal / (code+1)` = 128fs for every PCM rate.**

| rate | word | code | crystal | MCLK | = |
|---|---|---|---|---|---|
| 44.1k | `0x07` | 7 | 45.1584 | 5.6448 | 128fs |
| 48k | `0x47` | 7 | 49.152 | 6.144 | 128fs |
| 88.2k | `0x03` | 3 | 45.1584 | 11.2896 | 128fs |
| 96k | `0x43` | 3 | 49.152 | 12.288 | 128fs |
| 176.4k | `0x01` | 1 | 45.1584 | 22.5792 | 128fs |
| 192k | `0x41` | 1 | 49.152 | 24.576 | 128fs |
| 352.8k | `0x00` | 0 | 45.1584 | 45.1584 | 128fs |
| 384k | `0x40` | 0 | 49.152 | 49.152 | 128fs |
| 32k | `0x4B` | 11 | 49.152 | 4.096 | 128fs |
| 64k | `0x45` | 5 | 49.152 | 8.192 | 128fs |

The crystal values are forced by the law + rate tables alone: 32k's
code 11 → crystal/12 = 4.096 MHz pins the 48-family crystal at 49.152;
44.1k's code 7 → crystal/8 = 5.6448 pins 45.1584. (This survives the
DCK retraction below — it no longer depends on it.)

**GT00 = 2× family crystal (90.3168/98.304 MHz) is triangulated three
ways**: (1) it is the only rate making the validated divide law equal
128fs at all six rates; (2) the GCLKT_2 pad's fabric (`R5C20_F0`) feeds
two crystal-clocked samplers — only meaningful for a clock
asynchronous to / faster than the crystal; (3) V1.3's rPLL generates
exactly ×2 (V14.4). In V1.1 the doubled clock must come from **off-
chip** (the HBC2500's output or a board doubler); V1.3 brings it
on-chip.

### V14.3 V1.1 per-rate pad table (validated scenario)

| rate | R10C1_OB/R1C10_OB (MCLK) | R2C20_OA | R10C1_OA/R1C10_OA | R11C11_OB / R7C20_OB | R1C11_OA |
|---|---|---|---|---|---|
| 44.1k–192k (codes 7/3/1) | crystal/(code+1) | crystal | a/64 = crystal/(64(code+1)) | b6 / ~b6 (levels) | 0* |
| 352.8/384k (code 0) | crystal | crystal | crystal/64 | b6 / ~b6 | 0* |
| 705.6/768k (b5) | crystal (=64fs) | crystal | crystal/64 (=fs) | b6 / ~b6 | 0* |
| 32k/64k (codes 11/5) | 4.096 / 8.192 | crystal | crystal/(64(code+1)) | 1 / 0 | 0* |
| DSD× (b7) | DC-high | crystal | — | b6 / ~b6 | see below |

\* `R1C11_OA` = `b7 ? (R7C20-clock mux) : (R7C1_B & ~b4)` — a pure
**external-clock router**: in PCM it passes the clock on input pad
`R7C1_B` (gated off in spdif mode, where the same clock is rerouted
out `R6C1_IOC = R7C1_B & b4`); in DSD it passes a pad-`R7C20` clock.
This is the "3000 sits series in the MCLK path" hardware of the
original report: an externally generated MCLK (HBC2500 in V1.1) enters
`R7C1_B` and exits `R1C11_OA`.

**DSD bank + a retraction.** The DSD/DCK machinery (R7C10–R7C13 +
`R4C10_Q0`, clocked by `F4 = b7·R7C10_LB11·~OF6` etc.) is gated by
enable nets (`R7C10_LB11`, `R7C13_LB11`) that are undriven in the
netlist — and the same net doubles as async PRESET on the source
register. With the corrected simulator, **no polarity of those enables
produces a toggling DCK**. The earlier reading "DCK = crystal/16,
/8, /4, /2 for DSD64/128/256/512 ⇒ 45.1584 MHz" is hereby
**retracted** as a mid-settle artifact. Consequences: (a) the
45.1584 MHz crystal inference now rests on the PCM law only (it
holds — V14.2); (b) in V1.1 the DSD clocks most plausibly come from
the HBC2500, with the 3000's DSD bank dormant (its enables likely
driven by the 2500/SoC — the V1.3 image should show how).

### V14.4 V1.3: the rPLL and the new word

V1.3's rPLL (`PLL_0`, defparams only — no dynamic ports):

- `IDIV_SEL=0` (÷1), `FBDIV_SEL=1` (×2), `ODIV_SEL=8`,
  `DYN_SDIV_SEL=2`, `DUTYDA_SEL=1000` → per apicula's formulas:
  **`CLKOUT = 2×FCLKIN`** (VCO = 16×FCLKIN), `CLKOUTD = FCLKIN`.
- `RESET` tied to VSS (never reset), `CLKFB=VCC`; `CLKOUT` drives the
  `TRPLL0CLK0` spine (`R1C18_F4`); all rPLL outputs have zero decoded
  loads (the spine pip gap again). `FCLKIN` is a GCLKT pad pip
  (undecodable) — by the V14.2 triangulation, the family crystal.

So V1.3 synthesizes on-chip the 2× clock V1.1 receives from outside.

V1.3's 12-bit word: `[2:0]` lane base (5 = PCM codec, 6 = DSD),
`[6:3]` = **f7 divisor code**, `[7]` = f6, `[9]` = **f5 = 48k-family
flag** (inside the word now, vs V1.1's b6 output pads), `[11:10]` = f4.
Active codec table (ct3, `f6=0`):

| rate | word | f5 | f7 | crystal/(f7+1) or 2×crystal | = |
|---|---|---|---|---|---|
| 44.1k | `0x01D` | 0 | 3 | 11.2896 | **256fs** |
| 48k | `0x21D` | 1 | 3 | 12.288 | 256fs |
| 88.2k | `0x00D` | 0 | 1 | 22.5792 | 256fs |
| 96k | `0x20D` | 1 | 1 | 24.576 | 256fs |
| 176.4k | `0x005` | 0 | 0 | 45.1584 | 256fs |
| 192k | `0x205` | 1 | 0 | 49.152 | 256fs |
| 352.8k | `0x025` | 0 | 4 | 90.3168 (2×) | 256fs |
| 384k | `0x225` | 1 | 4 | 98.304 (2×) | 256fs |
| 32k | `0x22D` | 1 | 5 | 8.192 | 256fs |
| 64k | `0x215` | 1 | 2 | 16.384 | 256fs |
| DSD64 | `0x00E` | 0 | 1 | 22.5792 | 8×fs |
| DSD128 | `0x006` | 0 | 0 | 45.1584 | 8×fs |
| DSD256 | `0x026` | 0 | 4 | 90.3168 (2×) | 8×fs |

**Every one of the 13 rates fits `MCLK = crystal/(f7+1)`, with f7=4
selecting the raw 2× clock** — zero exceptions. The spdif lane's f7
codes give 512fs for the standard rates (44.1k→/2, 88.2→/1,
176.4→2×, 32k→/3), and 705.6/768k exist only there (f7=4 → 128fs,
still integer). V1.3's codec lane drops 705.6/768k and DSD512
entirely (matches the §V11 protocol delta).

Gate-level caveat: this law is pinned by the rate table + the
rPLL/word-field decode (the 15-ALU loadable-counter chains at
R5C3/R5C9-10/R7C12-14 and the R7C16 output stage are the pending
validation — same exercise as V14.2, bigger netlist).

### V14.5 What this means for the sound question

Three concrete, version-anchored deltas now exist on the clock path,
all feeding an ES9038PRO running **clock-direct** (reg 13 = `0xC0`,
jitter eliminator disabled, all versions — original report §15.5):

1. **MCLK synthesis**: V1.1's MCLK is a pure division of a doubled
   crystal — division cannot add phase noise. V1.3's MCLK path runs
   through the GW1N-1's rPLL with **VCO = 16×FCLKIN** — a synthesized
   MCLK whose spectral quality is that of the FPGA's analog PLL, not
   of the crystal. With the jitter eliminator off, whatever the rPLL
   produces hits the modulator unattenuated. The rPLL's actual jitter
   is unmeasured here — this is a strong mechanism candidate for
   "rougher, messier highs" on V1.3/modded, not a proof.
2. **MCLK/fs ratio**: V1.1 codec lane = **128fs**; V1.3 codec lane =
   **256fs** (uniformly). The ES9038PRO's internal
   interpolation/modulator clocking depends on MCLK/fs — this is a
   deterministic operating-mode change, not a noise property.
3. **Both are integer dividers** — no fractional spur content in
   either version; the difference is source quality and ratio, not
   fractional mess.

The pad-level routing also changed wholesale (V1.3: `R10C1_OA/OB` and
`R1C10_OB` became IOBUFs, `R7C1_B` input path gone, `R1C11_OA` no
longer a passthrough) — V1.3 *generates* where V1.1 *routed*,
consistent with the HBC2500→HBC3000 generator handover.

### V14.6 Reproduction

```sh
python3 dps-l2/analysis/tools/hbc_decode.py V1.1 /tmp/v11.txt   # semantic dump
python3 dps-l2/analysis/tools/hbc_run.py                       # scenario runner
# validated scenario: GB10 spines = ("CLKH",0) = crystal (4 ticks),
# GT00 = ("CLK",0) = 2x crystal, R5C20_F0 = const1, CIN0 = crystal
```

Open within V14: ~~gate-validate the V1.3 divide law (the ALU chains)~~
— attempted and characterized in V16 (blocked by netlist-recovery
defects; the protocol/capture/lane layers above it are validated);
identify the rPLL reference pad; ~~pin which physical pad feeds the
ES9038PRO's MCLK pin~~ — V1.3's `R10C1_IOA` (registered
`R7C14_Q4`, PCM lane) is the positional counterpart of V1.1's
`R10C1_OB` `'a'` pad (V16.2), which retroactively confirms V1.1's
MCLK-pad identification; decode how the DSD enable nets are driven in
V1.3 (they should reveal V1.1's external driver too).

## V15. ES9038PRO operating-mode cross-check (datasheet) + the V1.1 word-program path (kernel xref)

### V15.1 What the firmware puts in the DAC's timing registers (both versions)

From the init-cache tables (`verify_regcache.py`, same file offset in both
kernels) and the ES9038PRO v3.6 datasheet:

| reg | V1.1 | V1.3 | datasheet meaning |
|---|---|---|---|
| 0 | (untouched) | (untouched) | `clk_gear=00` → **MCLK = XIN undivided** (init loop writes regs 1–23 only) |
| 10 | `0x00` | `0x00` | `128fs_mode=0`, `master_mode=0`, `lock_speed=0` — no special 128fs DPLL-bypass, chip is a timing slave |
| 12 | `0xfa` | `0xfa` | DPLL bandwidths — **inert**, because… |
| 13 | `0xc0` | `0xc0` | dither off, THD comp off, **`jitterelim_en=0`** — jitter eliminator + DPLL *disabled* (datasheet default = enabled) |

Datasheet cross-read (v3.6):

- The intended default operation is Jitter Eliminator mode: "a DPLL
  constantly updates the FSR/MCLK ratio… to remove any distortion caused
  by jitter", tolerating async MCLK. Every DPS-L2 stock firmware (and
  the mod) turns this **off** and never rewrites it → clock-direct.
- `128fs_mode` (reg 10 bit 4) is the documented DPLL-bypass for exactly
  MCLK=128fs, "in PCM normal or OSF bypass mode only" — **off in both
  versions**. So neither firmware uses the special 128fs path; both
  run the chip DPLL-less on integer×fs MCLK (128fs in V1.1, 256fs in
  V1.3 — §V14).
- Consequence of the ratio change: the 8× FIR + IIR interpolation runs
  at fs-derived rates either way; the **modulator is clocked from MCLK**
  → 128fs vs 256fs doubles the modulator's oversampling, shifting the
  shaped-noise spectrum. This is deterministic, not noise-related.
- Notably, 256fs is nominally the "better" OSR direction — which makes
  V1.3's reported roughness point more strongly at **which clock** the
  modulator is fed (rPLL-synthesized, §V14.4) rather than how fast.
  (⚠ V20.2: after device round 1, the *DAC-level* reading of this
  paragraph is conditional — the expB1 half-speed result shows the f7
  output paces the whole chain; under model M-256, V1.1's DAC ran a
  256fs-class MCLK and there was never a DAC-side ratio delta; under
  M-IF, V1.1's DAC may have run 128fs but V1.3's ratio is untestable
  via the f7 table. `128fs_mode` (B3) is the sanctioned 128fs path.)
- Device experiment A (re-enable `jitterelim_en`, reg 13 → `0xE0`) is
  datasheet-supported: it restores the chip's own default clock
  regeneration and should filter MCLK phase noise in either version.

### V15.2 The V1.1 word-program path (kernel xref)

One question left open by §V14: does the V1.1 kernel actually program
the HBC3000's word register, or only the HBC2500? Xref answer:

- **V1.1 has exactly one companion-chip driver**, with legacy
  `hbc2500_*` function names and `[HBC2500]` log tags — and that same
  driver reads the FPGA's JTAG ID and logs `hbc3000 id code:0x%x`
  (compares against `0x0900281b`, the GW1N-1 IDCODE) and verifies the
  image tag `0x1c8e`. The "2500" names are lineage, not topology.
- `hbc2500_set_samplerate(rate)` @ ~`0x803534b4`: a global spdif flag
  selects the spdif table (9 entries, `0x8041e194`) vs codec table
  (16 entries, `0x8041e200`), scans for the rate, composes
  `word = x0<<8 | x1<<7 | x2<<6 | x3<<5 | x4<<4 | x5` (exactly the
  §V14.1 format), then CS-low → **9 bits MSB-first** (SI, SCLK;
  ~10 µs/bit) → CS-high, logging
  `[HBC2500] %s samplerate:%d %02x End`.
- The driver init **programs 44100 once at boot** (after a ~1 s retry
  loop), so the 3000's word register is always live.
- **V1.3** reorganized: a proper `[HBC3K] hbc3000_*` driver (own JTAG
  pins TDI/TDO/TMS/TCK/RESET/SDO/CLK/CS, 12-bit words, own tables)
  with `hbc2500_*` names retained as interface wrappers; and in *both*
  kernels the HBC2500 chip gets **power-rail control only**
  (`GPIO_HBC2500_PWR_3V3`/`PWR_1V2` from early board code at the same
  addresses `0x80011d28…`).
- **No kernel ever sends separate rate words to a 2500**: the only
  word stream in any version goes to the bus the 3000 sits on. If the
  2500 participates in V1.1's clock chain, it is either wired to the
  same SSPI bus (multi-drop, hearing the same 9-bit word) or driven
  by the 3000's `'a'` output as a reference — kernel statics cannot
  separate the two (needs the board netlist or the V1.3 pad decode).
  Either way, V1.1's MCLK remains crystal-anchored (via the 2500's
  PLL locked to a divided crystal, or divided-crystal direct), and
  the §V14 conclusion stands.

## V16. V1.3 gate-level campaign — protocol + capture architecture validated in simulation; the MCLK-law path is severed by netlist-recovery defects (characterized)

Everything in this section is programmatic (no hand-decoded LUTs; the
simulator evaluates all INITs/ALU modes). Tools: `hbc_run13.py`
(new, V1.3 scenario runner), `hbc_sim.py` (settle loop now dedups its
work list — semantically identical, prevents duplicate blowup).

### V16.1 The V1.3 kernel word protocol — fully decoded and re-extracted

From the sender at `0x80353a80..0x80353c28` (xref of the ct3 table):

- **Table entries are 8 bytes**: `{u32 rate; u8 e4; u8 e5; u8 e6; u8 e7}`
  (loop stride `addiu v1, v1, 8` @ `0x80353bc0`). The earlier 12-byte
  reads were misaligned garbage.
- **Word composition** (`0x80353bc4..0x80353bf8`):
  `word = lane | (e7 & 0xF) << 3 | (e6 & 3) << 7 | (e5 & 0xFF) << 9
  | (e4 & 3) << 10` — i.e. `[2:0]` lane base, `[6:3]` f7 (divisor),
  `[7]` f6, `[8]` f5b8 (e6 bit 1), `[9]` f5 (48k-family flag, e5),
  `[11:10]` f4 (e4).
- **The lane is OR'd in from a 6-way mode switch**, not stored in the
  tables: jump table `0x8041e1a0` over the mode global selects one of
  seven tables — `0x8041e204, e26c, e2d4, **e33c (ct3, active
  codec/DSD, 13 entries)**, e3a4, e40c, **e474 (spdif, 11 entries)**`
  — plus counts (13 codec / 11 spdif) and lane values; a spdif-flag
  global flips the lane inside the codec case. (⚠ §V18.3: the **active**
  case is ct=3 → **A @0x8041e204**; @e33c belongs to the ct=4 case.
  The "ct3" extraction below is @e33c's content — byte-correct table,
  wrong case. The mode logic is also overridden in-range: mode 5/0 and
  count 13 unconditionally, per case-agnostic code at `0x80353b5c`.)
- **ct3 re-extracted at stride 8** — all 13 words match the V14
  derivation exactly (44.1k=0x01D … DSD256=0x026 with lane 6).
- **The spdif table is uniformly 512fs-consistent**: 44.1k/48k → f7=1
  (crystal/2), 88.2k/96k → f7=0, 176.4k/192k → f7=4 (2×-raw bypass);
  its 352.8k–768k entries reuse the 176.4k/192k words (SPDIF caps at
  192k anyway).
- **Bonus: `0x8041e3a4` is a firmware-internal 128fs table** — its e7
  bytes are exactly the f7 remap for MCLK = 128fs:
  32k→0xB(÷12), 44.1k→7(÷8), 48k→7, 64k→5(÷6), 88.2k→3(÷4), 96k→3,
  176.4k→1(÷2), 192k→1, 352.8k→0(÷1), 384k→0; its 352.8k/384k/DSD
  entries additionally set f6=1 (an output-config bit). **Experiment B's
  target values are firmware-sanctioned** (see V17).
- Send choreography: `0x80353904` = CS-low (GPIO +0x34),
  `0x8035375c` = bit-bang send (a0 = word), `0x803538dc` = CS-high.
  (The send loop's bit count wasn't re-verified; with a 12-stage
  register, 12- and 13-bit MSB-first sends land identically.)

### V16.2 Sim-validated: SSPI, word map, capture, lane decode

`hbc_run13.py` models the full protocol: GSR pulse (LB11 async
SET/CLEAR nets), CS strobes (GB70-class ×7 + GT10 + GB10 = family A;
LB01-class ×6 + GB20 + GB60 = family B) idle-high → low for the
transfer → high at the end, 12 bits MSB-first on the SI pad
(`R6C20_IOF`), SCLK = the six GB30 taps, then free-running GB00
(2 ticks = 2×crystal) / GT00 (4 ticks = crystal).

- **Shift register**: 12 GB30-clocked stages; chain order from the
  D-mux `I3` prev-links (all `INIT ff00`, pure shift; the register
  holds by SCLK quiet, not by a load mux):
  bit0=`R4C19_DFFE_0` (SI-fed) → bit1=`R4C17_DFFE_4` → bit2=`R4C17_DFFE_3`
  → bit3=`R3C16_DFFE_3` → bit4=`R3C17_DFFE_4` → bit5=`R3C17_DFFE_5`
  → bit6=`R4C17_DFFE_2` → bit7=`R5C16_DFFE_4` → bit8=`R7C16_DFFE_0`
  → bit9=`R8C15_DFFE_4` → bit10=`R7C15_DFFE_5` → bit11=`R7C15_DFFE_4`.
  **All 13 words load correctly** (bit k at stage k). Off-chain GB30
  DFFs: four const-D (inert), plus `R4C17_DFFE_5` (INIT 3303 — samples
  b0/b1/b2, a lane decoder whose Q has no loads) and `R7C16_DFFE_1`
  (INIT feae — its D-LUT *is* the `R1C10_OA` pad driver; the Q is
  unused, i.e. that pad is combinational).
- **Capture architecture** (sim-verified): the family-A strobes clock
  22 capture DFFs clustered around the chain — f7 1:1 into
  `R3C16_Q4 / R3C17_Q2 / R4C17_Q0 / R4C16_Q4`, the **f7==4 bypass
  detector** `R3C17_LUT4_1` (INIT 0004, single minterm at f7=4) →
  `R3C17_Q1`, lane bits into the LB01/GB20/GT10 domains. The same
  strobe nets drive the chain stages' *sync* RESETs (clear-on-capture;
  inert while SCLK is quiet — consistent with CS-high idle).
  `R3C17_Q1` (f7==4) is the **CE of the LB01-domain registers**
  (`R4C15_DFFE_2/3`, `R4C16_DFFE_0..3`) — the bypass-load gate.
  Verified per word: f7 bits capture correctly for f7=3/2/4; the flag
  rises exactly for 352.8k/384k/DSD256.
- **Lane decode** (sim-verified): `R4C15_LUT4_1` (INIT f0fc) decodes
  the lane bits and drives the `R10C1_IOA/IOB` output-enables. For
  lane 5 (PCM) the PCM pad is driven; for lane 6 (DSD) it tristates —
  **all three DSD words silence the PCM pads in sim** exactly as
  expected. (⚠ §V18.3: on this device DSD frames go out with **lane 7**
  (ct=3, signal_type=0, out-of-range); lane 6 never occurs at runtime.
  Lane-7 pad behavior is unsimulated — open item.)
- **Output pad census** (V1.3): `R10C1_IOA` = registered `R7C14_Q4`
  (PCM-lane MCLK output candidate); `R1C11_OA`/`R4C20_OA` = R7C16
  output-stage LUTs reading `R5C8_Q4` (GT00 bank — other lanes);
  `R10C1_IOB`/`R6C20_IOG` = config-slow LUT outputs; `R6C1_IOC` =
  `R8C13_F7`; `R7C1_OA` = the live word bit0 (PCM/DSD mode flag to the
  board). Retroactively: V1.1's `R10C1_OB` (the `'a'` PCM pad) is the
  positional counterpart of V1.3's `R10C1_IOA` **MCLK** output — V1.1's
  MCLK pad identification is thereby confirmed positionally.

### V16.3 The clock core, as far as the netlist recovers it

- One cascaded machine: `R7C12 → R7C13 → R7C14 → (R7C15_CIN0)`,
  GB00-clocked, built from ALU bit-slices + P/G-LUT bit-slices + MUX2
  carry muxes (the Yosys Gowin adder idiom), with **custom addend
  LUTs** (INIT 0001 = 4-input ANDs of state bits etc.) — not a plain
  counter. Its only non-state input as recovered: `R8C13_Q0/Q1`
  (lane-modulated registers).
- Measured tap periods (GB00 = 2 ticks): **T4, T8, T16, T32, T64, T128**
  (state bits) and **top carry `R7C15_CIN0` = T2** — a divisor menu
  {crystal/1, /2, /4, /8, /16, /32} + **the 2×-raw bypass on the top
  carry** — exactly the structure the law needs for
  f7 ∈ {0,1,3,4} (÷1, ÷2, ÷4, bypass). The ÷3/÷6 taps (f7=2/5: 64k,
  32k) are *not* in the live machine — they must live in the frozen
  banks (below).
- The GB00-state row (68 DFFs) and the GT00 bank (16 DFFs, feeding
  the `R1C11_OA`/`R4C20_OA` pads) are CE-gated by one master LUT
  `R3C8_F6` — the classic CE-gated programmable divider.

### V16.4 The recovery wall (precisely characterized)

A full gate-level validation of the V1.3 law is **not achievable from
the current netlist** — the bitstream decode loses exactly the pieces
the modulation needs:

1. **39 raw combinational SCCs**; filtering by per-LUT input
   significance (does the INIT actually depend on that pin?) leaves
   **4 functional cycles** — all from local-mux pip misdecodes that
   alias LUT/ALU inputs to tile-internal SUM nets. Three repaired,
   with evidence:
   - ALU `I0` addend pins of `R7C14_ALU_0..4` and `R5C10_ALU_0` read
     as same-tile `F1/F3` SUMs. Proof of decode artifact: at
     Q=0, CIN0=0 the system has **two** fixpoints (F1=F3=0 and 1) —
     bistable comb logic is impossible in a shipped clock generator.
     Repair: addend := 0 (the increment idiom; `I1` = the state bit
     is correctly decoded on every one).
   - `R8C11_ALU_1_P.I3` read as its own tile's `F2`; its sibling P-LUTs
     all take state-bit Qs on I3. Repair: `I3 := R8C11_Q1` — the Q of
     the DFF that the tile's bit-1 sum updates (traced through the
     OF mux tree programmatically).
   The remaining 35 SCCs are don't-care-only (their cyclic inputs are
   functionally dead in the INITs) — harmless.
2. **370 DFFs with undecoded clocks** (CLK decodes as VCC), including
   `R8C13_DFFE_2..5` — the modulation feedback registers.
3. **Four segment carry-ins are never driven** (`R5C3/R5C9/R7C12/
   R8C11_CIN0`); driving each with {0, 1, crystal, 2×crystal} changes
   nothing (the machine is addend-paced, not carry-paced).
4. **The f7 influence cone provably dead-ends**: differential sim
   (f7=3 vs f7=0, same lane) — the only differing nets are the chain
   stages, capture registers, and three decode LUTs
   (`R4C15_F5` CE-gate, `R4C16_F0/F3/F6`); the machine's active
   toggle set is bit-identical for both words. The word-independent
   pad period (always T128 in sim) is therefore a recovery artifact,
   not a design property.
5. The CE-gated banks have **no dynamic inputs at all** as recovered
   (their D-logic reads only static nets) → frozen under every strap
   assignment tried (LB51 ∈ {0,1}, all strobe polarities) — the ÷3/÷6
   generator taps are unreachable.

**Verdict**: the V1.3 MCLK law (MCLK = crystal/(f7+1), f7=4 → 2×crystal,
codec lane 256fs, spdif 512fs, DSD 8×fs) rests on the table-pinned
13/13-rate evidence, the spdif-table cross-check, the V1.1 gate-level
precedent, and the tap-menu/bypass-carry consistency above. Closing it
gate-level requires a better bitstream decode — concretely: fix
apycula's local-mux pip table for this device (the systematic
I0/I1-aliasing), the lost clock pips (370 DFFs), and the four lost
carry drivers. That is the single prerequisite for a V1.3 sim as
strong as V1.1's.

### V16.5 Reproduction

```sh
# all 13 words, default scenario (GB00=2x, GT00=1x, LB51=0):
python3 dps-l2/analysis/tools/hbc_run13.py
# differential proof (f7 cone): build13+circ.run for 0x01D vs 0x005,
#   diff final-value vectors (see V16.4.4)
# table extraction (stride 8): kernel_xref + struct at 0x8041e33c/-474
```

## V17. Staged device experiments (ready to execute on demand)

All three are **reversible** and need no FPGA bitstream work. A/B
isolate the two §V14.5 mechanisms (rPLL phase noise vs MCLK/fs ratio);
C is the nuclear option.

- **A — re-enable the ES9038PRO jitter eliminator (reg 13 → 0xE0).**
  One I2C register write via the dpsmod LD_PRELOAD hook, after the
  cache-init loop runs (stock writes 0xC0 once, never rewrites).
  Readback-verify 0xE0. Datasheet-supported (V15.1): restores the
  chip's own clock regeneration (DPLL), which by default tolerates
  async/jittery MCLK — if V1.3's roughness is rPLL phase noise
  reaching a clock-direct modulator, this filters it. Cheap, decisive
  either way: smoothing ⇒ phase-noise mechanism confirmed; no change
  ⇒ mechanism is the MCLK/fs ratio (→ B).
  (⚠ built in §V18.4/§V18.5 as a **flash patch of the cache value
  byte itself** (`0x4DE49C`, `0xC0`→`0xE0`) — the resume burst
  re-writes it to the chip at every output-put (V7), which is stronger
  than a one-shot runtime hook. Soundness: reg 13 has no other writer —
  the helper reads the cache (V4), the only kcontrols that could touch
  reg 13-class registers are never driven (V6/V8), and the original
  report's live reg-stream logs show reg 13 static at 0xC0. Bit decode
  (datasheet reg 13): `[7] ns_dither_enb`, `[6] thd_enb`,
  `[5] jitterelim_en` — 0xE0 flips only bit 5. Log-verification of the
  flash: §V19.5.)
- **B — move the codec lane to 128fs** (the V1.1 ratio), with the
  firmware's own sanctioned values (V16.1: the 0x8041e3a4 table):
  - **B1 (flashless, recommended)**: dpsmod kernel-data patch of the
    ten PCM e7 bytes in the active ct3 table
    (`0x8041e33c + 8·i + 7`, entry i as listed in V16.1) to
    `{32k:0x0B, 44.1k:0x07, 48k:0x07, 64k:0x05, 88.2k:0x03, 96k:0x03,
    176.4k:0x01, 192k:0x01, 352.8k:0x00, 384k:0x00}`. f6/lanes/DSD
    untouched — a pure f7 change, MCLK = crystal/(f7+1) = 128fs for
    all PCM rates. Uses the existing word-verify-then-write patcher
    infra; revert = restore 10 bytes. (⚠ **built** with the corrected
    active-table base `0x8041e204 + 8·i + 7` → file offsets
    `0x40e20b + 8i`, see §V18.4/§V18.5 — `update_expB1.upt`.)
  - **B2 (2-byte flash patch, alternative)**: flip the ct3-loading
    immediate at `0x80353b14` (`addiu v1, v1, -0x1cc4` → `-0x1c5c`)
    so the codec path reads the 0x8041e3a4 table instead. Caveat: that
    table's 352.8k/384k/DSD entries also set f6=1 (output-config
    change) — B1 isolates the variable cleanly. (⚠ §V18.4: corrected
    case load is at **0x80353ad8** (`-0x1dfc`→`-0x1c5c` swaps A→E;
    0x80353b14 is the ct=4 case), and a full A→E swap also changes the
    **DSD e7 codes** (E's {3,1,0} vs A's {1,0,4} → DSD DCK 4×fs
    regression) — B2 is disqualified; B1 was built instead.)
  - A/B decomposition: A on stock 256fs, B alone, then A+B — three
    listens separate "DPLL-off phase noise" from "256fs modulator
    OSR" from "both".
- **C — V1.1 clock-chain transplant** (unchanged from V14.6): needs a
  GW1N-1 bitstream rebuild; only worth it if A/B are inconclusive.

## V18. mmsota_report.md cross-check (full read) + the corrected runtime picture + the experiment images are BUILT

The parallel session's report was read end-to-end and every point of
contact re-verified against the binaries. It paid off: their §3.3 caught
a real error in my §V11.3/§V16.1 table attribution, and my rPLL reading
survived where theirs did not. The experiment patches below use the
**corrected** addresses.

### V18.1 Their §10.3 table extractions — byte-verified, adopted

All seven V1.3 rate tables were re-dumped from `vmlinux.bin`
(7 × 13 records, `{u32 rate; u8 e4,e5,e6,e7}`, stride 8, bases
`0x8041e204 + 0x68·i`); their §10.3 content rows match byte-for-byte
(they only listed each case's search-count; the physical tables carry
13 records each, G carries 11 + 2 string bytes). Key confirmations:

- **e7 (MCLK divisor) columns are IDENTICAL in tables A/B/C/D** for all
  shared rates: PCM {5,3,3,2,1,1,0,0,4,4}, DSD {1,0,4} → the tables
  differ only in the e6 output-config bits and which DSD entries exist.
- **Table E @0x8041e3a4 is the 128fs table** (e7 = {11,7,7,5,3,3,1,1,
  0,0} for 32k→384k) — the source of EXP-B1's values, now verified from
  the image, not just my earlier extraction.
- Their §3.3 **per-case mapping (codec_type → table/count/mode) is
  correct**: jump table @0x8041e1a0 = `[0x80353b50, e-0x1d94→B(13),
  adc→C, ac4→A, b00→D, b18→E, b38→F]`, index = codec_type−1, default
  (ct∉[1,6]) falls into the ct=3 case @0x80353ac4.
- Their rate-range bound **[32000, 384000]** is right (`addiu a1,s0,
  -0x7d00; sltu …, 0x55F01`); my §V11.3 "416000" was a misread.

### V18.2 What I had that their report got wrong (kept, with proof)

1. **The rPLL ratio.** Their §10.5 used `fCLKOUT = fCLKIN·FBDIV/(IDIV·
   ODIV)` → fCLKIN/4 with fVCO = 2·fCLKIN — and flagged the VCO as
   below the GW1N band (their own ⚠). apicula's code is the authority
   here (`gowin_pll.py:283-286`, enforced in `gowin_pack.py:2477-2483`):
   `CLKOUT = FCLKIN·(FBDIV_SEL+1)/(IDIV_SEL+1)`, `VCO = CLKOUT·ODIV_SEL`.
   With `IDIV_SEL=0, FBDIV_SEL=1, ODIV_SEL=8`: **CLKOUT = 2×FCLKIN,
   VCO = 16×FCLKIN** (§V14.4 stands). With FCLKIN = the family crystal,
   VCO = 722.5/786.4 MHz — in band — and CLKOUT = 2×crystal is exactly
   the fabric's GB00 domain that the stock-256fs table triangulation and
   the §V16 sim require.
2. **`set_codec_type`/`set_signal_type` "are called through the ops
   struct"** — no. A whole-image scan finds **zero references to the ops
   struct @0x8042f760** (no `lui 0x8043+addiu −0x8a0`, no `lui 0x8042+
   addiu 0xf760`, no data word pointing at it; the setters' only
   pointers are the dead slots at 0x8042f788/0x8042f78c). Both setters
   have zero `jal` callers. So **codec_type stays at its static `.data`
   value 3** (re-verified: `03 00 00 00` @ file 0x4e9ae8) and
   signal_type stays 0 (.bss). (Their own §11.8 found the same for the
   sa2k ops-table pointers.)
3. **Their per-case mode column is only the out-of-range behavior.**
   The `addiu a1, zero, 0xd` (count = 13) sits in the delay slot of a
   plain `beqz` — it executes on *both* paths, so **count is 13 for
   every codec-lane request**; and the in-range [32000, 384000] override
   forces **mode 5 (signal_type=0) / 0 (signal_type=1) regardless of
   codec_type**. Their "B: 5/0, C/D/F: 6/2, A/E: 7/3" values are what
   the case sets for *out-of-range* rates only.

### V18.3 The corrected V1.3 runtime picture

With codec_type = 3, signal_type = 0, spdif = 0 (all static, proven):

- **Active table = A @0x8041e204** (the ct=3 case @0x80353ac4; my
  §V11.3/§V16.1 "ct3 @e33c, 13 entries" was the *ct=4 case's* table —
  correct extraction, wrong case). Search count 13, so all 13 physical
  records are reachable — which is why 192k/352.8k/384k and DSD work.
- **PCM words = A-base | 5** (supersedes the §V11.3 D-based word
  table): 32k `0x2AD`, 44.1k `0x09D`, 48k `0x29D`, 64k `0x215`,
  88.2k `0x00D`, 96k `0x20D`, 176.4k `0x185`, 192k `0x385`,
  352.8k `0x1A5`, 384k `0x3A5`. The e7/MCLK columns are unchanged, so
  every §V14.4 MCLK conclusion (256fs PCM, 512fs spdif, 8×fs DSD)
  stands; only the e6/lane bits in the word values were wrong.
- **DSD** (out-of-range, signal_type never set → 0): **mode 7**, not my
  sim's lane 6. Table A carries DSD records (e7 = {1,0,4} → 8×fs), so
  DSD clocks correctly *without* any codec_type switch. Lane 6 = the
  ct∈{2,4,6} out-of-range/sig0 mode — **never sent on this device**;
  the §V16.2 "lane 5 drives / lane 6 tristates" pad findings stand as
  gateware facts, but lane 7 (this device's actual DSD lane) is
  **unsimulated** — open item.
- reg-7/12/13/10 values: their §17 independently confirms my §V15.1
  (0x42/0x40 IIR, 0xFA, 0xC0 jitter-elim off, 0x00 128fs_mode off).

Also adopted from their report (no conflicts found): userspace delta =
PEQ/pregain surface only, **dormant and flat after factory reset**
(§13-14) — removes a listening-test confounder; sa2k/MAX-V lane
unreachable in both kernels (§11.8); board pin map PB7-10 SPI /
PB12-15 JTAG (§12.2); CSR8811 BT correction; GW1N-1 in QFN32
(customer-marked `HBC3000-1`), GW1N-4 names are leftovers (§11).
Their toolkit artifacts (kallsyms, `litegui_map.py`, hiby_player
symbol maps) live in `dps-l2/analysis/tools/` and
`dps-l2/analysis/*/app/` — kept for future UI work.

### V18.4 Corrected experiment addresses (what was actually built)

- **EXP-A** — the reg-cache records are `{u32 reg_no; u8 value; pad[3]}`
  with reg_no = 1,2,… sequential, so **reg 13's value byte is at
  `0x804ee438 + 12·8 + 4` → file 0x4DE49C** (my earlier 0x4DE4A4 was an
  off-by-one onto reg 14 = 0x8A — caught by the verify-then-write
  discipline's stock-byte assert). `0xC0 → 0xE0` (jitterelim_en=1,
  dither/THD bits unchanged). The table sits at the same vaddr in both
  kernels (V1.1 shows reg7 = 0x40, V1.3 = 0x42 — a nice cross-check).
- **EXP-B1** — ten e7 bytes of **table A**: file offsets `0x40E20B + 8i`
  (i = 0..9 = 32k…384k), old {5,3,3,2,1,1,0,0,4,4} → new
  {11,7,7,5,3,3,1,1,0,0}. All ten PCM rates → **MCLK = crystal/(e7+1) =
  128fs**, the V1.1 ratio, with **no e7=4 anywhere** (the f7==4 bypass
  never fires for PCM; 352.8/384k drop from the 2×-bypass to plain ÷1).
  DSD records 10..12 and the spdif table untouched. Divisor risk note:
  ÷2/÷4/÷8/÷1 are measured live taps (§V16.3); ÷6 is stock-proven
  (stock 32k uses e7=5); **÷12 (32k) is only firmware-sanctioned**
  (table E's own 32k entry) — if 32k misbehaves under B1 that is why;
  44.1k–192k ride purely on measured taps.
- **B2 (alternative, now with correct address + a new disqualifier)**:
  the active-case table load is the `addiu v1, v1, -0x1dfc` at
  **0x80353ad8** (A), not 0x80353b14 (that is the ct=4 case). But a
  full A→E swap also switches the DSD records to E's e7 = {3,1,0} →
  DSD DCK 11.2896/22.5792/45.1584 = 4×fs regression (A gives 8×fs).
  B2 is therefore **disqualified** for clean isolation; B1 is the
  surgical form.
- **EXP-AB** = union of A+B1 on the V1.3 base. **EXP-A-V1.1 control** =
  the same reg-13 patch on the stock V1.1 kernel (crystal-divided
  MCLK, no rPLL — isolates the jitter-eliminator variable on the
  "good-sounding" baseline).

### V18.5 Build record (all four images built + verified)

Tool: `dps-l2/analysis/tools/build_exp_upt.py` — verify-then-patch on
the gunzipped stock kernel (stock kernel md5 asserted first), re-gzip
(python framing mtime=0/OS=255, matching the on-device-proven customs),
uImage header dsize/dcrc/hcrc rebuilt (hcrc formula self-tested against
stock), in-place ISO surgery: member rewritten at its LBA, ISO
directory-record size field patched (LE+BE), **UPDATE.TXT kernel md5**
recomputed over the exact new member (the updater's check — semantics
verified against all four customs), everything else byte-identical
(full-image diff audit + independent isoinfo re-verification, incl.
"no stray kernel diffs" and "slack untouched").

Outputs in `dps-l2/firmware/custom/` (total sizes identical to their
stock bases; all four VERIFY OK):

| image | base | patches | kernel-md5 line |
|---|---|---|---|
| `update_expA.upt` | V1.3 | reg13 → 0xE0 | a9c859f14e7949b44571984d9352f7a0 |
| `update_expB1.upt` | V1.3 | 10× e7 → 128fs | ecb8bda85ba652ad0ad5d655d8ae0f15 |
| `update_expAB.upt` | V1.3 | both | 8925b39ff20435ae99a5421ef24fcd1f |
| `update_expA_v11.upt` | V1.1 | reg13 → 0xE0 | 816b3e4361bb59306cd911a602e0bc6b |

Device-view decode of the built images (words the driver will send,
codec_type=3/sig0/spdif0): EXP-A = stock 256fs words + reg13 0xE0;
EXP-B1 = 44.1k `0x0BD`, 48k `0x2BD`, 88.2k `0x01D`, 96k `0x21D`,
176.4k `0x18D`, 192k `0x38D`, 352.8k `0x185`, 384k `0x385`,
32k `0x2DD`, 64k `0x22D` — all 128fs; DSD words unchanged
(`0x08F/0x007/0x1A7`, 8×fs); EXP-AB = B1 words + reg13 0xE0.

**Listening protocol, decision matrix and verification recipe:** §V19.

## V19. Final synthesis, listening protocol & verification (the operating manual for the experiment images)

### V19.1 The delta table, with evidence tiers

Everything static analysis can distinguish between stock V1.1 and
stock V1.3 on the audio path (V13 + V18.3; "tier" = how the claim is
established):

| # | delta | landed | tier |
|---|---|---|---|
| 1 | ES9038PRO `iir_bw` 47.44 kHz → 50 kHz (reg 7 `0x40`→`0x42`; cache + `Audio_FIR_Filter_Switch` force — V2/V3/V9) | V1.2 | instruction-verified, both kernels disassembled |
| 2a | MCLK generation: pure division of a doubled crystal (gate-level validated law, V14.2) → on-chip rPLL synthesis, VCO = 16× crystal, feeding the fabric (V12.2/V14.4) | V1.3 | V1.1 side gate-validated; V1.3 rPLL from netlist defparams + apicula's formula; fabric routing partially unverifiable (§V16.4 wall) |
| 2b | MCLK/fs: 128fs → 256fs, all ten PCM rates (V14.2 vs V14.4/V18.3) | V1.3 | V1.1 side gate-validated; V1.3 side pinned 13/13 rates by its own tables + spdif cross-check + measured tap menu (§V16.3); full gate validation blocked (§V16.4) |
| 2c | protocol/choreography: 9-bit → 12-bit words, `0xC00`/`0x400` init/commit frames, per-word CS framing (V11.3/V11.4) | V1.3 | instruction-verified |
| — | shared, all versions: jitter eliminator/DPLL **off**, dither **off**, THD comp **off** (`reg 13 = 0xC0` — three datasheet defaults disabled; V15.1 + datasheet reg 13) | — | cache-verified + datasheet-decoded — *not* a version delta, but the reason the clock deltas reach the modulator unfiltered |

Not deltas (verified): everything else — SoC AIC/I²S/DMA/CGU (V13),
machine driver, board GPIO map, userspace DSP (graphic EQ code-identical;
V1.3's new PEQ/pregain surface is dormant and flat after factory reset —
mmsota §13–14), the companion chip itself (one GW1N-1 in all versions,
V11.1), and V1.2's FPGA image = V1.1's byte-for-byte (V11.2).

### V19.2 Prior evidence already in hand (before flashing anything)

- **The customs the owner already listened to carry `reg 7 = 0x40`**
  (IIR reverted — verified in the `update_2.upt`/`update_2.0.3.upt`/
  `update_204.upt` kernels by `upt_audit.py`, together with the
  code-side `0x42→0x40` force-immediate patch). They were still judged
  "rough/loud/messy" ⇒ **`iir_bw` is not the sole culprit** — the V1.3
  clock chain carries (or hides) the signature.
- **V1.2 is a free IIR isolate**: it shares V1.1's FPGA image
  byte-for-byte (V11.2) but carries V1.2's `0x42` reg 7 (V2). A stock
  V1.2 listen needs no new flashing: V1.2 ≈ V1.1 ⇒ IIR bit benign
  (expected, consistent with the customs); V1.2 ≈ V1.3 ⇒ the IIR bit
  matters after all — then reconcile with the customs data (e.g. by
  building a V1.3+`0x40`-only image to re-check).
- Userspace/SoC exonerated statically (V13; mmsota §6/§14) — no
  confounder from EQ, pregain, resampler or volume handling.

### V19.3 The protocol and decision matrix

Fixed, familiar track set; one image at a time; note **character**
(rough/messy/sibilance, treble decay) and **loudness** separately —
none of the deltas predicts a level change, and roughness easily reads
as loudness, so volume-match by ear (or RMS) before judging character.
44.1k/48k/88.2k/96k/176.4k/192k material carries the B1 verdicts
(32k rides the not-gate-verified ÷12 tap; DSD is untouched by design).
Order: **stock V1.3 (re-anchor) → expA → expB1 → expAB → expA_v11**,
ending on stock V1.1 as the reference sound.

| result | conclusion | next |
|---|---|---|
| expA smooths the highs | rPLL phase-noise mechanism **confirmed** (the DPLL filters it) | refine with A2 (§V19.4); expAB shows the ratio's residual share |
| expA: no change | phase noise not dominant *as filtered by this DPLL* (asymmetric — not an absolute exoneration) | weigh expB1 |
| expB1 moves the character toward V1.1 | MCLK/fs ratio mechanism **confirmed** | expAB decomposes; consider making B1 permanent |
| expB1: no change | ratio exonerated | if expA also flat → clock path exonerated (last row) |
| expAB | the two effects in combination | — |
| expA_v11: little/no change (expected) | V1.1's clock is clean → little for the DPLL to filter; expA's effect on V1.3 is attributable to V1.3's MCLK | — |
| expA_v11: audible change | the DPLL's re-timing itself has a signature | interpret expA-on-V1.3 *relative* to this control |
| everything flat | clock path + IIR exonerated as audible factors | the delta lives outside the analyzed set (board/analog/PSU, or perception) — go to mmsota §9's scope capture (SPI words + MCLK pin) before believing any static claim |

### V19.4 Contingencies (not built; each is a 2-minute `build_exp_upt.py` edit)

- **A2 — DPLL bandwidth.** With the jitter eliminator on (expA), the
  serial-port DPLL runs at `dpll_bw_serial = 0xF` — the **maximum**
  bandwidth (stock `reg 12 = 0xFA`; the datasheet default is 5, and
  its guidance is "minimum bandwidth that keeps the DPLL reliably in
  lock"). If expA helps imperfectly or adds artifacts: patch the
  reg-12 cache byte at file **0x4DE494** (`0xFA` → `0x5A` = default,
  then step down `0x4A`, `0x3A`… while confirming lock/playback).
  (`dpll_bw_dsd` = low nibble `0xA` is already the datasheet default.)
- **A3 — full reg-13 defaults.** Stock `0xC0` also disables **dither**
  (`ns_dither_enb=1`) and **THD compensation** (`thd_enb=1`) —
  identical in all versions, so not a sound-question delta, but the
  datasheet default register value is `0x20` (all three enabled). As a
  separate quality knob: reg-13 byte `0xC0/0xE0` → `0x20`.
- **B2** is disqualified (V18.4: the full A→E table swap regresses
  DSD DCK to 4×fs); **C** (V1.1 clock-chain transplant) stays deferred
  behind A/B.

### V19.5 Flashing & post-flash verification

The images satisfy exactly the updater contract the already-flashed
customs satisfied: same ISO layout/LBAs, same UPDATE.TXT format with a
recomputed kernel md5 (the value the updater checks), stock
VERSION.TXT (same-version reflash proven fine by the customs), stock
rootfs and bootloader. Procedure: same as any previous update.
Revert: reflash the corresponding stock `update.upt`.

The patches change **no log output** (no printk bytes touched), so:

- **expA is log-verifiable**: the reg-write debug logging used for
  the `es9038log` corpus (debug flag `0x8058b560`, original report
  §16.6) will show `reg 13` written as **0xE0** in every resume burst —
  positive on-device proof the patch is live (stock shows `0xC0`).
- **expB1** has no log signature (the V1.3 samplerate print carries no
  word value); rely on the flash md5s below, or scope MCLK
  (mmsota §9) if a physical measurement is wanted.

Image fingerprints (also emitted by `upt_audit.py verify`):

| image | UIMAGE member md5 | gunzipped kernel md5 |
|---|---|---|
| stock V1.3 | `68cf94aa25d7be26e053856eb64aebe7` | `377e88b2c5af4917b5b8011bca76588d` |
| stock V1.1 | `b06f2f445a3315b7cb90ba78835f4bb4` | `26a2b11e8b81ff609971e67045734f2d` |
| `update_expA.upt` | `a9c859f14e7949b44571984d9352f7a0` | `92c97a83bfdc5c68bf41640e09ef63b8` |
| `update_expB1.upt` | `ecb8bda85ba652ad0ad5d655d8ae0f15` | `c22dfb458eeaa72dc46ced965c4bb043` |
| `update_expAB.upt` | `8925b39ff20435ae99a5421ef24fcd1f` | `41d508297e35bd506d4814726b7a3572` |
| `update_expA_v11.upt` | `816b3e4361bb59306cd911a602e0bc6b` | `0ded487897e3cf7e94726bb1da772e23` |

If shell access is available, a dump of the flashed kernel partition
(boot map: dps_l2_report §12) should hash to the kernel-md5 column.

### V19.6 Reproduction & tool inventory

```sh
# §V18 static proofs + experiment-image audit (jump tables, rate
# tables, codec_type global, ops-struct deadness, reg-cache, customs
# reg-7 prior-evidence check, then verify + fingerprint all images):
python3 dps-l2/analysis/tools/upt_audit.py all
# device-view decode of any .upt (words the driver would send):
python3 dps-l2/analysis/tools/upt_audit.py decode dps-l2/firmware/custom/update_expB1.upt
# (re)build the images (verify-then-patch + full ISO/uImage/MD5 audit):
python3 dps-l2/analysis/tools/build_exp_upt.py
# build update_c1.upt (V1.1 clock-architecture transplant onto 204; §V22):
python3 dps-l2/analysis/tools/build_c1_upt.py
```

| tool (all `dps-l2/analysis/tools/`) | role |
|---|---|
| `build_exp_upt.py` | builds the four images; patch specs + ISO/uImage/UPDATE.TXT surgery + audit (§V18.5) |
| `upt_audit.py` | re-runs the §V18 proofs; audits/decodes images (§V19.5) |
| `build_c1_upt.py` | builds `update_c1.upt` — the C1 transplant: blob swap + tag repoint + relocated V1.1 driver cluster + call redirects + enable edits + A2l regs, with the §V22.3/§V22.4 audits (§V22) |
| `kernel_xref.py` | `lui+addiu` xref scanner (V5; its sign-extension bug and validation are documented there) |
| `verify_regcache.py` | reg-cache extractor (V2/V15.1) |
| `hbc_netlist.py`, `hbc_sim.py`, `hbc_run.py`, `hbc_run13.py`, `hbc_decode.py`, `hbc_netlist_analyze.py` | netlist loader, event simulator, V1.1/V1.3 scenario runners (§V14/V16) |
| `gowin_fs_diff.py` | blob→`.fs` conversion + frame diff (V11.2) |
| `kallsyms_extract.py`, `litegui_map.py`, `ApplyLiteguiNames.java` | parallel session's toolkit, kept (symbol/UI maps) |

Artifacts: netlists `dps-l2/analysis/V1.*/kernel/hbc3000.v`, blobs
`hbc3000_blob.bin`, kernels `vmlinux.bin`, rootfs `rootfs/`,
hiby_player symbol maps `dps-l2/analysis/V1.*/app/`. apicula clone:
`../apicula` (devshell flake staged, not committed). Datasheet text:
`/tmp/opencode/es9038.txt` (from the §15.5 PDF; reg 12/13 semantics in
§V19.4 verified against it). Session scratch (`/tmp/opencode/v1{1,3}_
decode.txt` decode dumps) is ephemeral — regenerate with `hbc_decode.py`.

## V20. Device-test round 1 (2026-12-13): results, revised model, round-2 images

### V20.1 Results (owner's listening)

- **expB1 / expAB — untestable: playback runs at ~0.5× speed** (pitch
  dropped an octave). The B1 word change is the only common factor
  (expAB = A + B1 and also half-speeds ⇒ reg 13 exonerated).
- **expA** (V1.3 + DPLL on, *stock max* bandwidth): "not really
  audible — something changes, but it's still 1.3"; highs still harsh
  with "zing", grainy; lows/mids less defined/lush than V1.1.
- **expA_v11**: good, close to V1.1 (maybe a bit clearer — needs a
  longer A/B against V1.1).
- **V1.2 (stock listen)**: similar to V1.1 overall, differs in
  details — 47.44 kHz "a bit more pleasant", 50 kHz "ok, tiny bit more
  details"; highs fine in both (unlike V1.3).
- Overall verdict: **V1.1 is great; V1.3's only sound advantage is
  "more details"** — which matches the V1.2 finding (V1.3 carries the
  same 50 kHz IIR bit), so the "detail" delta and the "harsh" delta
  separate cleanly: **details ≈ IIR bandwidth; harshness/lushness ≈
  the clock chain.**

### V20.2 What the half-speed result establishes

1. The f7 divider output is **load-bearing for the playback rate
   itself**, not just a DAC-side MCLK/OSR knob — halving it halves the
   pace of the whole chain.
2. One model is eliminated: a DAC that blindly computed
   `FSR = MCLK/128` in the DPLL-off corner would make *stock* V1.3
   (256fs) play 2× **fast** — it plays correctly. Two models survive:
   - **M-256** — in the undocumented corner (`jitterelim_en=0`,
     `128fs_mode=0`) the chip's timing assumes `MCLK = 256·FSR`
     (stock correct; 128fs → half-speed). Corollary: V1.1, with the
     *same* reg 10/13 values, must feed the DAC a 256fs-class MCLK —
     i.e. **V1.1's DAC MCLK is not the `'a'` 128fs pad** but the
     external-clock path (`R7C1_B → R1C11_OA`, the "HBC2500"
     generator — V14.3), and the "128fs vs 256fs modulator OSR" delta
     evaporates (⚠ amends V15.1's consequence paragraph).
   - **M-IF** — the V1.3 chain paces the **I2S interface itself**
     (BCLK/LRCK generation derived from an FPGA-fed clock; the SoC's
     `cgu_audio` "ext1" parent and the board's `100m sel` mux are the
     candidates). Halving the FPGA output halves LRCK → the slave DAC
     plays half-rate cleanly. Under M-IF, V1.1's `'a'` 128fs output is
     plausibly the *SoC AIC's* master/reference clock, and the
     datasheet's synchronous condition (MCLK = 128·FSR + DPLL bypass)
     is exactly the V1.1 system design.
   Both models share the headline: **V1.3's redesign moved the entire
   audio chain's pacing into the FPGA's rPLL-derived divider domain** —
   a bigger architectural change than "MCLK synthesis" alone (and a
   new broadband-degradation candidate: with the chain clocked from
   the synthesized domain, *any* interface-clock noise, not just MCLK
   phase noise, reaches a stock-DPLL-off DAC).
3. Either way, **the B1-style ratio experiment is not directly
   runnable via the f7 table** (pacing follows it). The
   datasheet-sanctioned way to run 128fs is `128fs_mode` (reg 10 bit
   4, "synchronous mode: the DPLL can be bypassed if the incoming PCM
   audio is synchronous to MCLK with MCLK=128FSR") — **B3** tests that
   *and* discriminates the models:
   - B3 plays at **correct speed** ⇒ M-256 — and the first *true*
     128fs-vs-256fs listening comparison becomes possible (B3 vs
     stock V1.3).
   - B3 **still half-speeds** ⇒ M-IF — the interface is FPGA-paced,
     the ratio is untestable from software, and V1.1's `'a'` story
     needs the board netlist (or a scope) to settle.

### V20.3 Why expA's null does not exonerate phase noise

expA enabled the DPLL at the **stock** `reg 12 = 0xFA` →
`dpll_bw_serial = 0xF` = **maximum** bandwidth. Per the datasheet:
"For best performance, the DPLL bandwidth should be set to the minimum
setting that will keep the DPLL reliably in lock" — at maximum
bandwidth the DPLL tracks jitter almost transparently and filters
almost nothing. expA ≈ still-1.3 is therefore the *expected* result
under the phase-noise hypothesis, not evidence against it. Note also
that stock V1.3 runs the DAC in an **undocumented corner**
(`jitterelim_en=0`, `128fs_mode=0`, MCLK = 256fs — the documented
DPLL-bypass condition is 128fs only); both A2 and B3 move the chip
from that corner into *documented* operating modes (jitter-eliminator
mode / synchronous-128fs mode respectively).

### V20.4 Round-2 images (built + verified, same pipeline as round 1)

| image | patches (file offsets) | tests |
|---|---|---|
| `update_expA2d.upt` | reg13 `0x4DE49C` → 0xE0; reg12 `0x4DE494` `0xFA→0x5A` (bw 5 = datasheet default) | jitter eliminator ON at a *filtering* bandwidth |
| `update_expA2l.upt` | reg13 → 0xE0; reg12 `0xFA→0x1A` (bw 1 = lowest) | maximum jitter filtering (unlock → fall back to A2d) |
| `update_expB3.upt` | B1's ten e7 bytes + reg10 `0x4DE484` `0x00→0x10` (128fs_mode) | speed/pacing discriminator + sanctioned 128fs run |

Fingerprints (`upt_audit.py verify`): A2d kernel
`0abe1ea4f0dcf4d445b9fed62352b8a2`, member
`3229f28724c446c3a493b156aa1823f9`; A2l kernel
`c1c88c29b8870c784c07325c21d74d76`, member
`755efab02fda171f0ba869b7cb0be6ea`; B3 kernel
`f9d64b03567223f1f1eaa3fea028c439`, member
`4491edc8d4d41fcef85ed1db22e2cbdc`.
Unlock behavior note: reg 14 = `0x8A` → `soft_stop_on_unlock=0`, so
a DPLL unlock at A2l degrades audibly (clicks/dropouts) rather than
muting — that itself is a diagnostic (it means the input clock is too
jittery for bw 1; record it and use A2d).

### V20.5 Round-2 protocol

1. **expA2d** → listen (same tracks, volume-matched, character vs
   loudness separately). No dropouts and still harsh → **expA2l**.
   - A2 smooths the highs (either A2) ⇒ **phase-noise / undocumented-
     corner mechanism confirmed and tunable** — then a permanent fix
     is reg13+reg12 in the shipped kernel (a 2-byte flash patch), and
     an A2+B3 combo is a 3-minute build if B3 also runs at speed.
   - Both A2s flat (and locked) ⇒ the harshness is *deterministic*,
     not noise — the suspects narrow to the chain's operating point
     (ratio/OSF behavior at 256fs, or interface-pacing effects) →
     B3's outcome becomes decisive.
2. **expB3** once, any content: correct speed?
   - Correct speed + sounds different from stock V1.3 ⇒ M-256 **and**
     the ratio/OSR mechanism becomes measurable (B3-vs-stock is the
     clean comparison; also try B3+A2).
   - Correct speed + sounds the same as stock ⇒ ratio exonerated
     entirely (⇒ with A2 flat too, the whole clock-register plane is
     exonerated → architecture/board level or C/scope next).
   - Still half-speed ⇒ M-IF confirmed — the V1.3 chain is
     interface-FPGA-paced; ratio untestable from software; next step
     is the scope capture (mmsota §9: MCLK pin + BCLK/LRCK) or C
     (V1.1 image transplant, which now gains priority as the
     endgame).
3. Revert path unchanged (stock images); the round-1 images expA /
   expA_v11 remain valid reference points.

### V20.6 Amendments to earlier sections

- V14.2/V14.3: the `'a' = crystal/(code+1) = 128fs` law is
  gate-validated, but **whether `'a'` is the DAC's MCLK (vs a
  SoC-side/2500-path clock) is now conditional** on B3/scope (V20.2).
- V15.1's "128fs vs 256fs modulator OSR" consequence: ⚠ conditional
  (V20.2) — under M-256, V1.1's DAC ran 256fs-class MCLK and there
  was never a DAC-side ratio delta; under M-IF, V1.1's DAC may have
  run 128fs but the V1.3 ratio is untestable via f7.
- V19.1 row 2b: the *chain-level* fact (f7 output = 256fs in V1.3,
  128fs-class in V1.1) stands; its *DAC-level* interpretation is now
  doubtful pending B3.
- V19.3's matrix: round-1 outcomes recorded here (expA ≈ flat at max
  bw — see V20.3; expB1/AB half-speed — V20.2; expA_v11 ≈ V1.1 ✓
  control clean; V1.2 ≈ V1.1 + detail delta ⇒ IIR = minor detail
  knob, not the harshness driver).

## V21. Device-test round 2 (2026-12-13): mechanisms confirmed, round-3 knobs, and the path to "1.1 sound with 1.3 details"

### V21.1 Results (owner's listening)

- **expA2d** (DPLL on, bw 5): sounds good — treble a bit better, not
  as thin or as bright as stock V1.3.
- **expA2l** (DPLL on, bw 1): even better — more bass, treble
  controlled much better, background more detailed, sounds smooth.
  **Both A2 configs stayed locked.** Residual: still some harshness
  on treble-heavy tracks that V1.1 doesn't show.
- **expB3** (B1 + `128fs_mode`): **still slowed down** — "a bit
  differently", still not listenable.

### V21.2 Interpretation — the model is settled

1. **Phase-noise mechanism CONFIRMED.** The improvement is monotone
   in DPLL bandwidth (stock 15 → 5 better → 1 better still), with no
   unlock at bw 1. Stock V1.3's harshness/thinness/brightness is
   substantially **jitter from the synthesized clock domain reaching
   a DPLL-off modulator** — and it is filterable. The mitigation is a
   confirmed, tunable **2-byte kernel patch** (reg 13 → 0xE0, reg 12 →
   low `dpll_bw_serial`).
2. **M-IF CONFIRMED.** B3 told the DAC "MCLK = 128fs" and the
   playback rate stayed halved (with a changed artifact character —
   the DAC's internal ratio handling shifted while the interface
   stayed half-paced). So in V1.3 **the I2S interface itself is paced
   by the FPGA's divided, rPLL-derived clock**, and the datasheet's
   synchronous-128fs DPLL-bypass design describes the **V1.1 system
   architecture**. Consequences: (a) the MCLK/fs ratio is not
   testable or changeable from V1.3 software; (b) V1.3's *entire*
   audio chain — interface clocks included — runs in the synthesized
   domain (broadband exposure, consistent with the grainy/less-defined
   character); (c) the **V1.1 clock-chain transplant (C)** is the
   structural fix, now with confirmed motivation.
3. **The residual gap** (A2l still harsher than V1.1 on treble-heavy
   content): the part the DPLL cannot filter. Candidates: the disabled
   dither/THD-comp (stock `0xC0`; datasheet defaults = on), the 50k
   IIR's interplay with a cleaned-but-not-clean clock, and the
   DPLL's own floor. The DPLL is a bandage on a synthesized domain —
   it fixes most of the symptom, not the source.

### V21.3 Round-3 images (built + verified)

| image | patches (file offsets) | probes |
|---|---|---|
| `update_expA3L.upt` | reg13 `0x4DE49C` `0xC0→0x20` + reg12 `0x4DE494` `0xFA→0x1A` | A2l + full datasheet reg-13 defaults (dither ON, THD comp ON, jitter elim ON) |
| `update_expA2l47.upt` | reg13 `0xC0→0xE0` + reg12 `0xFA→0x1A` + reg7 `0x4DE46C` `0x42→0x40` | A2l + V1.1's 47.44 kHz IIR — the "pleasant vs details" knob on the cleaned clock |

Notes: A2l/A2l47 keep V1.1's dither/THD *state* (off) — matching the
reference sound; A3L deviates toward datasheet defaults. The reg-7
patch is cache-byte-only: the code-side `0x42` force lives in the
never-driven `ES9038_PRO FIR Filter` put (V6/V8) — the live writer is
the resume cache loop (V7), so the cache byte alone carries it
(the customs' extra code-side immediate patch was belt-and-braces on
a dead path). Fingerprints (`upt_audit.py verify`): A3L kernel
`421a128fad87de707a19f2802b809b53`, member
`ebc0538c354545b57be331222f6bd4e0`; A2l47 kernel
`1c62402aaefe0031a1328242dd26fd08`, member
`468d6c3e47d98e7012ab519c980aeab3`. (Round-1 images were removed from
`custom/` after testing — every image is reproducible from its spec:
`python3 dps-l2/analysis/tools/build_exp_upt.py <name>`; their
fingerprints stay recorded in §V18.5/§V19.5.)

### V21.4 The path to the stated goal

Goal (owner): **"1.1 sound with the details of 1.3"**. Decomposed:

- *1.3 details* = the 50 kHz IIR bit (V1.2 finding: 50k = "tiny bit
  more details"; V1.3 carries it) + V1.3 userspace (identical DSP
  anyway — V13).
- *1.1 sound* = the V1.1 clock-chain architecture: interface + MCLK
  from divided crystals, chip in its documented synchronous mode —
  currently approximated by A2l's DPLL bandage (close, residual
  harshness remains).

Two paths, in order:

1. **Keeper selection (now)**: listen A2l vs A3L vs A2l47 on the
   treble-heavy tracks that still bother you. Whichever wins becomes
   the "keeper" — a permanent 2–3-byte patch on stock V1.3. If none
   fully closes the gap:
2. **C1 — V1.1 clock-chain transplant into the V1.3 kernel** (the
   structural fix; keeps everything else V1.3): overwrite the FPGA
   blob with V1.1's (same 44,032 B at the same vaddr), patch
   `program_ram`'s expected tag `0xa66c → 0x1c8e`, and port V1.1's
   `spi_write`/`set_samplerate`/`enable` bodies (relocated, hosted in
   the provably-dead sa2k code region) with the call sites
   redirected. Statics support feasibility (identical JTAG lane/power
   sequencing/pin claims — V11.7); risk profile: failure mode is
   audio-path-only (probe-time, not boot), recoverable by reflashing
   stock; effort: a careful multi-hour build with the full verify-
   then-patch + audit pipeline. If undertaken, it supersedes the DPLL
   bandage entirely (both A2 registers would go back to stock).
   A scope capture (MCLK + BCLK/LRCK on V1.1 vs V1.3, mmsota §9)
   before or after C1 would pin the residual's source definitively.

### V21.5 Amendments

- V20.2's two surviving models: **resolved to M-IF** (B3 unchanged
  rate). M-256 is dead.
- V19.1 mechanism ranking, updated: **phase noise = the dominant,
  now-confirmed harshness mechanism** (V21.2.1); IIR = the "details"
  knob (confirmed minor); ratio/OSF = architecture-level, not
  reachable from V1.3 software; C (architecture) = the remaining
  structural lever.

## V22. C1 built: the V1.1 clock architecture transplanted into the 204 custom (update_c1.upt)

### V22.1 Scope and 204 IIR audit (the request's verification half)

- **204's IIR switch is correct.** With the round-2 writer map (live
  writer = the resume cache burst, V7; the code-side `0x42` forcer is
  the never-driven FIR Filter put, V6/V8; `set_mute` RMWs only bit 0
  from the cache): 204's reg-7 cache byte = **0x40** (shape 010,
  iir_bw = 00 → 47.44 kHz — V1.1's setting; verified live-writer-side),
  the dead-path immediates were also patched belt-and-braces
  (`andi 0x1d→0x1f` @0x8034bf40, `ori 0x42→0x40` @0x8034bf44 —
  matching V1.1's own values), and the full reg-cache diff vs stock
  V1.3 shows **only one other delta: reg 6 = 0x4e** (bits [2:0]
  `volume_rate` 2→6 — the dpsmod volume-ramp speedup, ≈375 → ≈6000
  dB/s at 48 kHz; audio-neutral in steady state, deemph bits
  untouched). Verdict: the 204 image carries exactly what it should.

### V22.2 What the recon changed vs the §V21.4 sketch

1. **The "expected tag" is not an `ori 0xa66c` constant.** V1.3's
   `program_ram` (0x803531f0..0x8035346c) reads the FPGA image tag via
   a register read `f(0x13)` and compares it as **two byte
   immediates** (`>>8 == 0xa6`, `&0xff == 0x6c`) — at the *pre-upload*
   "skip if already running this image" check (0x80353270/0x80353278)
   and again at the *post-upload* verify (0x803533d4/0x803533e0). The
   tags live in the images themselves at offset 0xab90 (V1.3: `a6 6c`,
   V1.1: `1c 8e`; V1.1 also carries it in its header word @4). C1
   patches the four byte-immediates `0xa6→0x1c`, `0x6c→0x8e`. Both
   directions stay correct: cold boot → no tag match → upload → verify
   0x1c8e; warm reboot → FPGA still reports 0x1c8e → skip upload. (The
   first check, `f(0x11) == 0x0900281b`, is the FPGA's IDCODE —
   version-independent, untouched.)
2. **The dead region ends earlier than remembered.** The dead
   `Audio_Filter_stage1/2` span is 0x8034bfa4..**0x8034c26c** — live
   snd-layer functions at 0x8034c26c and 0x8034c290 (jal'd from
   0x803553xx/0x80355bxx/0x80355exx) bound it. Zero outside references
   into the true span (branch/jal scan); the earlier "~0x8034c2c0"
   estimate would have clipped a live function's head.
   ⚠ **Superseded (§V22.8)**: "dead" was judged from *stock* liveness
   only — the owner's dpsmod NOS entry resurrects the stock
   `Audio_FIR_Init` trampoline @0x8034c250, whose two targets sit
   inside this span, so v1/v2 wedged the player on NOS select. v3
   moved the cluster to 0x80024c2c/0x80024d38 and left the span
   stock.
3. **V1.3's enable has an already-enabled short path** (flag
   @0x8058b844) that tail-jumped to `spi_write(0xC00)` — a V1.3-blob
   re-init word — and skipped the saved-rate re-apply. Simply NOPing
   it (as sketched) would lose the rate on resume; instead the short
   path's `beql` is turned into an unconditional `b` to the full
   power-up path, so enable re-runs `program_ram` (upload *skipped*
   via the patched tag check when the FPGA already runs the V1.1
   image) and re-applies the saved rate — **exactly V1.1's own enable
   semantics** (V1.1's enable sends no FPGA init words at all; it is a
   pure power sequence + `set_samplerate(saved)`). ⚠ **Superseded
   (§V22.7)**: replaying the full path mid-session was a latent design
   error (neither stock version runs program_ram mid-session) — since
   v2 the flagged path re-applies only the saved rate. It was *not*,
   however, the NOS hang's cause (§V22.8).
4. **V1.1's enable sends no FPGA words** (verified by disassembly:
   its only spi_write callers are `set_samplerate` and a separate
   "set_gpo" helper @0x803531f4), confirming the design's premise that
   the V1.1 image needs no enable-time init frames. The three V1.3
   init sends (the 0xC00 tail-jump — now dead code — and the two jals
   at 0x80353dc8/0x80353ddc) are neutralized; `set_signal_type`'s
   site 0x80353ebc stays untouched (dead function, V18).
5. **Compatibility facts established by disassembly**: pdata layout
   identical (pins at +0x28/0x2c/0x30/0x34, power fn-ptr at +0x8,
   pdata global 0x8058b840, spdif-flag global 0x8058b848 — the latter
   *written by a live setter* @0x80353edc with 6 jal callers, so the
   ported table-select works for SPDIF too); helpers 0x801f9850
   (gpio), 0x801e6c10 (udelay 10), 0x801e6be0 (udelay 1000)
   **byte-identical** in V1.1 and 204 (their jals copy unchanged);
   V1.3's saved-rate global is 0x804f9aec (V1.1 used 0x804f9ac8) —
   the ported store's offset is remapped; ops struct @0x8042f760
   confirmed dead with the window-based pointer scan (re-verified
   after fixing the adjacent-pairs-only scanner bug that also hid the
   blob pointer: `lui 0x804f + addiu -0x1170`).
6. **Tables**: V1.1's two 12-byte-entry rate tables (16-entry PCM/DSD
   @0x8041e200, 9-entry SPDIF @0x8041e194; word = `rec[8]<<4 |
   rec[7]<<5 | rec[9] | rec[6]<<6 | rec[5]<<7 | rec[4]<<8`) are hosted
   verbatim in the dead V1.3 codec-table rodata @0x8041e26c/0x8041e32c
   (tables B..G die with V1.3's set_samplerate; table A left intact
   anyway; the only other reference in the span — the spdif setter's
   printk string @0x8041e4cc — lies outside the hosted range and is
   preserved). The V1.1 table's own e7-codes confirm the chain law at
   a glance: e.g. 352.8 kHz carries divisor code 0 (xtal/1 ≈ 128·fs)
   where V1.3's table A carries 4 (2× bypass = 256fs).

### V22.3 The patch manifest (all verify-then-write; builder =
`dps-l2/analysis/tools/build_c1_upt.py`)

| # | change | where |
|---|---|---|
| 1 | FPGA image ← V1.1's (44,032 B, md5 `3e1c9453dfc2a2e6dd402b4d3ef7130f`) | file 0x4dee90 |
| 2 | expected image tag 0xa66c→0x1c8e (4 byte-immediates) | 0x80353270/78, 0x803533d4/e0 |
| 3 | V1.1 `spi_write` (9-bit, 268 B, 0 remaps needed) relocated (v1/v2; ⚠ v3 → 0x80024c2c, §V22.8) | → 0x8034bfa4 |
| 4 | V1.1 `set_samplerate` (332 B) relocated, 12 word-remaps: table ptrs → 0x8041e26c/0x8041e32c, saved-rate sw → 0x804f9aec, jal spi_write → cluster, jal printk ×2 → 0x803cb4c8, 3 string ptrs → hosted rodata (v1/v2; ⚠ v3 → 0x80024d38, §V22.8) | → 0x8034c0b0 |
| 5 | V1.1 tables + printk strings hosted in dead rodata | 0x8041e26c..0x8041e3fa |
| 6 | `set_samplerate` callers redirected (enable/snd/spdif) | 0x80353de8, 0x803550d4, 0x80356088 |
| 7 | enable: init-word jals NOPed; short path → full path (v1; ⚠ v2: flagged path → rate re-apply only, §V22.7) | 0x80353dc8, 0x80353ddc, 0x80353c60 |
| 8 | A2l register set: reg13 0xC0→0xE0, reg12 0xFA→0x1A | file 0x4de49c, 0x4de494 |

Kept from 204: reg 7 = 0x40 (V1.1's 47.44 kHz IIR), reg 6 = 0x4e
(dpsmod volume ramp), rootfs/userspace, all other dpsmod kernel hunks
(the hunk map proves none intersect C1's write regions).

### V22.4 Audit performed

- Pre-write: every patched word asserted against the 204 kernel
  (values recorded in the builder); cluster/hosting/blob destinations
  asserted **byte-identical to stock V1.3** (proving no dpsmod hunk
  intersects); source anchors asserted (prologues, tail delay slots,
  string contents, blob md5s).
- Post-write: kernel diff vs 204 = **0 bytes outside the 15 declared
  spans**; ISO diff = member span + dir-record size + md5 line only;
  slack untouched; uImage hcrc/dcrc recomputed; the relocated cluster
  disassembled from the built image and read back instruction-by-
  instruction (9-bit loop, hosted table pointers with counts 9/16,
  the 0x804f9aec store, the internal `jal 0x8034bfa4`, printk retarget);
  tag sites read back as `addiu ..., 0x1c / 0x8e`; enable region read
  back (`b`, two `nop`s, `jal 0x8034c0b0` with the saved-rate delay
  slot); reg bytes read back 0x1a/0xe0/0x40/0x4e.
- One build-time assert fired and was fixed before any write: V1.1's
  `set_samplerate` is 83 words (332 B), not 84 — the tail check
  caught the off-by-one against enable's prologue.

### V22.5 Fingerprints & reproduction

```
update_c1.upt  (v4, playback + NOS fix)  kernel md5 f9e7e7df2948a8f44495cb39a6a70d3e
                                       member md5 654f46785d058a4eb1be06818e354461
(v1: kernel 8982ffe693f4b69a4b8a3a6a7089da74, v2: bac2b4035f9ad133574f9923fd5dc621
 — both hang on NOS select, §V22.7/§V22.8; v3: 2ae0cf2014d38e9c0aa1544cf8b8c618 —
 NOS fixed but playback dead, §V22.9)
rebuild: python3 dps-l2/analysis/tools/build_c1_upt.py
```

Post-flash device log check (§16.6 debug flags): expect V1.1-style
`[HBC2500] hbc2500_set_samplerate ...` lines from the ported code, and
program_ram's "already this image" skip path on warm reboots.

### V22.6 Expected behavior, failure modes, and variants

- **Expected**: boot as 204/V1.3 does (all userspace identical);
  FPGA programmed with the V1.1 divided-crystal chain; PCM and SPDIF
  rate words in V1.1's 9-bit format; DPLL on at bw 1 (A2l) as a
  belt-and-braces filter on top of the clean chain; IIR 47.44 kHz.
  Failure mode is audio-path-only (probe-time, not boot); stock or
  204 reflash recovers.
- ~~Enable-with-flag now re-runs the power-up sequence (~0.2 s, same
  class as V1.1's own always-full enable) instead of V1.3's short
  path — the cost of guaranteed rate re-apply.~~ ⚠ **Wrong — caused
  the NOS hang; superseded by the v2 short path (§V22.7).** A flagged
  enable now re-applies only the saved rate (fast, no FPGA config-bus
  traffic, no power calls).
- **Variants on request** (each a 2-byte change to the builder):
  - *pure C1* — reg13/reg12 back to 0xC0/0xFA (V1.1's own DPLL-off
    state; isolates the transplant's effect from the A2l filter);
  - *C1 + 50 kHz IIR* — reg7 0x40→0x42 (the "1.3 details" bit, if
    round 3 shows 50k is preferred on the clean chain).
- Known residual unknowns: whether the FPGA retains its runtime word
  across suspend (handled either way by the full-path enable), and
  the A2l-on-top question above — both are listening questions, not
  correctness questions.

### V22.7 Device round 1 (C1 v1): NOS hang — the v2 enable hardening (initial diagnosis wrong)

**Finding (owner's device, C1 v1):** selecting NOS (the custom
programmable-FIR filter position — §V22.8) froze the player — UI
unresponsive, no button reaction, but the backlight timeout still
fired (kernel alive; one app thread blocked forever). IIR selections
did not hang; NOS hung identically with IIR 50 and 47.44.

**Root cause — initial diagnosis.** ~~NOS is the reg-7
`filter_shape = 000` position, written live by the FIR-Filter put
handler (byte-identical on 204 and C1) — but the NOS *selection*
forces an audio-pipeline restart (IIR changes apply via a single
control write; NOS re-opens the stream). The restart re-enters
`enable()` with the already-enabled flag set — and v1's merged short
path (§V22.2.3) then replayed the FULL cold sequence mid-session:
`program_ram`'s GPIO tag-readback and 44 KB re-upload against a
*streaming* FPGA. On 3 verify failures the retry loop even powers the
codec down — the restarted stream never comes up and the app blocks
forever in its PCM ioctl. Frozen UI + live system is exactly the
reported symptom.~~ ⚠ **Wrong — the NOS path never calls `enable()`
at all; superseded by §V22.8** (the real cause: the v1/v2 cluster
overwrote the `Audio_Filter_stage1/2` bodies that dpsmod's NOS entry
calls via `Audio_FIR_Init`). The mechanism below was never exercised.

The design error that *was* real in v1: **neither stock version ever
runs program_ram mid-session.** V1.3's flagged path sends a single
12-bit word (that is why the short path exists); V1.1's enable never
calls program_ram at all (its only spi_write callers are
set_samplerate and the set_gpo helper). V1.1's "always re-apply the
rate" does not require replaying the boot upload. The v2 rework below
fixes that latent hazard and stays in v3 even though it turned out
not to be the NOS hang's cause.

**Hardening (built as v2, kept in v3):** restore the original `beql` flag
check (cold path untouched: power-up + program_ram + rate) and rewire
the flagged path — the old restore block at 0x80353c68 — to jump
directly to the saved-rate re-apply:

```
0x80353c60  beql v1, zero, 0x80353c90   (original, restored)
0x80353c68  move s3, v0                 (epilogue flag-store needs s3)
0x80353c6c  b    0x80353dc8             (-> nop, nop, jal set_samplerate(saved))
0x80353c70  nop                         (delay slot)
```

A flagged enable now does exactly one thing: re-apply the saved rate
— V1.3's short-path philosophy with V1.1's rate re-apply, zero FPGA
config-bus traffic. The rest of the old restore block
(0x80353c74..0x80353c8c, incl. the dead `j spi_write(0xC00)` tail)
is unreachable (verified: no branch targets into it). Verified in
the built image by disassembly; cold path byte-identical to v1's.

Along the way the settings layer was mapped for the audit trail: the
live ALSA controls (`ES9038_PRO FIR Filter` put @0x8034bee8 — the
reg-7 shape/IIR setter, ending in an immediate
`es9038_pro_i2c_write` @0x8034b78c = cached value pushed via the
real I2C stack at 0x802e50cc; `Set Dpll` put @0x8034cd58; `Enable
Spdif In` get @0x8034bea0 reads the read-only reg 73/74; the DoP
transcoder toggle @0x8034c968 = RMW of reg 54 bit 7 "DoP Bypass",
called from the snd layer on format changes), the control table at
0x8041d980+, and the "Automatic/Manual Set DPLL" strings are dead
(zero live references — no DPLL polling anywhere).

### V22.8 The real NOS root cause: dpsmod decoded, cluster relocated (v3)

**Trigger for this round.** The owner corrected the record: stock
V1.3-base images (incl. A2l) show only "Sharp Decay"/"Slow Decay" in
the filter menu — **NOS and every extra filter entry are the owner's
own dpsmod additions** (present only in 204-based images), so the
proposed A2l-fallback test was impossible. The mod sources
(`dps-l2/mod/`, per AGENTS.md) are absent from the tree, so the mod
was decoded from its artifact: a full byte-diff of the 204 kernel vs
stock V1.3.

**The complete dpsmod kernel patch set** (first full enumeration:
10 hunks, 436 bytes):

| # | site | change |
|---|---|---|
| 1 | 0x8034b704 | `lw a0, i2c_client` → `j 0x803d5c74` — IIR-merge stub: on reg-7 writes, merge the caller's `iir_bw` bits [2:1] into the cached value |
| 2 | 0x8034bc58 | `beqz` → `j 0x803d5bac` — filter-menu value dispatch (below) inside `es9038_pro_digital_filter_put` |
| 3 | 0x8034bcb8 | `jal i2c_write(7)` → `j 0x803d5c44` — stub: raw-write reg 37 = 0 (programmable FIR off), then push cached reg-7 |
| 4 | 0x8034bf40 | `andi 0x1d` → `andi 0x1f` — the FIR-put "NOS off" restore path keeps the IIR bits (stock clears them) |
| 5–6 | 0x8034c9dc..0x8034ca18, 0x8034ca57..0x8034ca8b | DoP handler reworked: reg 54 written as an RMW of the read-back byte with bit 7 (DoP Bypass) forced clear in one branch, set in the other (V1.3 wrote a fixed 0) |
| 7 | 0x8034cb30 | `b +0xd` → `j 0x803d5ba0` — DoP tail inserts `v1 = (v1 & 0xf) \| 0x50` |
| 8 | 0x803d5ba0..0x803d5d2f | **400 B of new code** (+ a scratch byte @0x803d5f00) in the dead zero gap 0x803d5b9c..0x803d6000 — past `_etext` (0x803d4144), i.e. in rodata territory, but executable (MIPS kernel image, no NX) and device-proven |
| 9 | 0x8041d608..0x8041d623 | ⚠ misdecoded when written — these 7 words are the **stage-1 FIR table rewrite** (the table lives @0x8041d5a4; these are taps 25–31), not a control max: idx 25/28–31 zeroed, idx 26/27 ← 0x7fffffff (= Q31 +1.0 taps). No max-raise exists or was needed — the Digital Filter control's amixer max was 15 all along and the mod's dispatch masks the value to 4 bits (§V23.1/§V23.6) |
| 10 | 0x804ee464/0x804ee46c | reg-cache bytes: reg 6 0x4a→0x4e (volume ramp), reg 7 0x42→0x40 (47.44 kHz IIR) |

**The mod's filter menu, decoded** (`es9038_pro_digital_filter_put`,
control value 0–10):

- **0–4, 6, 7** — the stock shape dance, unchanged: reg 7 =
  (reg 7 & 0x1f) \| (value << 5), with the mod's stub #3 also
  raw-writing reg 37 = 0 on the way; mute (reg 16/17 = 0xff) →
  201 × udelay(1000) ≈ 200 ms → write → 200 ms → unmute.
- **5** — skipped (stock gap).
- **8 = NOS** — save reg 16/17, mute, 200 ms, **`jal Audio_FIR_Init`
  @0x8034c250**, **`jal 0x8034bee8` with value 1** (the FIR-put
  body), 200 ms, unmute. Two stock functions do the real work:
  - `Audio_FIR_Init` = { `Audio_Filter_stage1(); Audio_Filter_stage2(); }`
    — uploads the 128-word and 16-word coefficient tables (stock
    rodata @0x8041d5a4 / 0x8041d7b8 — the data of the never-wired
    `Audio_FIR_Filter_Switch`/`stage1/2` controls) into the ES9038's
    programmable-FIR RAM: codec I2C regs 32–36 = address + 4 data
    bytes per word, reg 37 = `prog_we` per word, final reg 37 = the
    even-latch value;
  - the FIR-put body with value 1 clears the reg-7 shape bits
    (shape 000 = the programmable-FIR position) and writes
    **reg 37 = 5 = `prog_en` \| `stage2_even`** (datasheet, Register
    37 fields).
  So dpsmod "NOS" is the ES9038's **custom 144-tap programmable FIR**
  — not raw OSF bypass (the datasheet's `bypass_osf` requires
  8×fs-oversampled input, which this transport cannot supply). Pure
  codec I2C: no FPGA words, no spi_write, no enable.
  ⚠ **"tables the stock firmware already carried" was wrong** — the
  degenerate 2-tap tables read here were 204's, i.e. the dpsmod's own
  rewrite (hunk #9 above). Stock V1.3's stage-1 is a *designed*
  8-phase minimum-phase pulse; both tables and the layout convention
  are decoded in §V23.6.
- **9/10** — IIR corner 47.44 / 50 kHz: reg 7 bits [2:1] ← 00/10,
  the same mute/write/unmute dance (these jump to 0x8034bcc0 and
  never touch the old cluster span — which is why they worked on
  v1/v2 while NOS hung, with either IIR value).

**Why v1/v2 hung.** The C1 cluster was placed at
0x8034bfa4..0x8034c1fc — exactly the bodies of `Audio_Filter_stage1`
(0x8034bfa4..0x8034c0f7) and the head of `Audio_Filter_stage2`
(0x8034c0f8..). "Dead" was judged from stock liveness (no stock
caller) — but dpsmod's value-8 path resurrects `Audio_FIR_Init`,
whose two targets are precisely those bodies. On v1/v2, selecting NOS
therefore (1) called the relocated V1.1 `spi_write` with the NOS
path's leftover register state as arguments — a garbage runtime word
to the FPGA, reconfiguring the clock chain mid-stream — and (2)
tail-jumped to 0x8034c0f8 = set_samplerate+0x48, executing the V1.1
function from an arbitrary interior entry with garbage registers.
Both inside the amixer ioctl (process context) → the app thread
blocked forever: frozen UI, live kernel (backlight timeout still
fired) — exactly the reported symptom. A second channel exists — a
dead, unreferenced function-address array at 0x8042f580..0x8042f7bc
also lists stage1/2/`Audio_FIR_Init` — inert (0 refs), and correct
again once the bodies are restored. v2 could not have fixed this:
the NOS path never calls `enable()`.

**Fix (C1 v3).** Relocate the cluster to the dead **.text** span
0x80024c2c..0x80025170 — bounded below by the neutralized `copy_page`
stub (`j .` @0x80024c28) and above by `tlb_do_page_fault_0`
(@0x80025170); all-zero, byte-identical to stock V1.3, zero
references under the full six-lens scanner (jal/j/branch/data-word/
lui+arith/lui+memop windows — the lens class that catches exactly
this failure mode):

⚠ **Wrong home — superseded by §V22.9.** The span is
`__copy_page_start..__copy_page_end`: a MIPS uasm **runtime-patch
reserve** that `build_copy_page()` fills at boot, overwriting the
relocated functions. The zero-reference scan missed it because the
patcher references the function *entry* (0x80024c28), one word
outside a span starting at +4, and because "dead" was again judged
from the artifact's static bytes rather than the boot-time code
generation. §V22.9 has the device evidence and the v4 homes.

```
spi_write       0x8034bfa4 -> 0x80024c2c  (268 B)
set_samplerate  0x8034c0b0 -> 0x80024d38  (332 B)
Audio_Filter_stage1/2 + Audio_FIR_Init: left stock (now builder-asserted)
```

Only one remap changed (set_samplerate's internal `jal spi_write` →
0x80024c2c); the three external redirects now target 0x80024d38.
Rejected homes: the rodata gaps past `_etext` (0x803e0430 etc. sit
inside const-table arrays — 0x803e042c even holds a continuation
pointer 0x803e0a2c — their zeros may be live table slots), and the
0x803d5d34 tail of dpsmod's own gap (fits one function; constrained
by the mod's `j`-delay slot at 0x803d5d30 and scratch byte at
0x803d5f00). Verified in the built image by disassembly: both homes,
the internal jal, the three redirects, the v2 enable region, and the
restored trampoline/stage1/stage2 prologues.

**Expected v3 NOS behavior = exactly 204's**: a ~0.4 s mute gap, then
the custom FIR running. Fingerprints §V22.5.

### V22.9 Device round 2 (C1 v3): playback dead — the copy_page reserve (v4)

**Findings (owner's device, C1 v3):** on every digital filter, press
play → the progress bar stays at 00:00, the playing animation runs,
no sound, no progress. NOS itself applied (mute gap + custom FIR
engaged) but playback stayed dead. Shutdown after any play attempt
hung at the SEE YOU screen — without a play attempt, shutdown was
clean. Flashing another firmware crashed the updater.

**Root cause.** The v3 home 0x80024c2c..0x80024e84 sits inside
`__copy_page_start..__copy_page_end` — kallsyms: `copy_page` =
`__copy_page_start` @0x80024c28, `__copy_page_end` @0x80025170 (the
twin `clear_page` reserve is 0x80024b00..0x80024c28). Those bracket
symbols exist precisely so the MIPS uasm patchers can fill the region
at boot: `build_clear_page()`/`build_copy_page()` (@0x80527b28 /
0x8052808c in kallsyms; both form the entry addresses via lui+addiu —
visible once the *entry* is included in the reference span) generate
the real page-copy routine into the placeholder (`j .` =
spin-if-called-before-patch, then the reserved nop tail) during early
CPU init — every boot. Boot-time patching therefore overwrote the
relocated `spi_write` and the head of `set_samplerate` before the
audio driver ever ran. Symptom mechanics: the rate word never reached
the FPGA → no I2S clocks → DMA never advances → 00:00/no sound with
the animation running; every audio-touching path then wedged (the
SEE YOU shutdown hang after a play attempt, the clean shutdown without
one, and the flash crash downstream of the same state). NOS still
applied because that path is pure codec-I2C and never touches the
cluster.

**The scanner lesson (cost: one device round).** A `j .` entry + a
long nop tail + a kallsyms name is not a "neutralized removed
function" — it is **reserved scratch for runtime code generation**.
Static dead-space claims must additionally check (a) kallsyms for
`__x_start..__x_end` bracket pairs and `build_*` patcher functions,
and (b) references to the *entry* address, not just into the span.
Both are now permanent builder invariants (an explicit reserve check
from kallsyms, applied to every home).

**Fix (C1 v4).** Two homes whose deadness is mechanism-level, not
scan-level:

```
spi_write       -> 0x80353a28  (268 B)
  inside V1.3's own hbc2500_set_samplerate body (0x80353a28..0x80353c28)
  — dead *because C1 redirects its only three callers*; the switch
  jump-table @0x8041e1a0 and the dead ops-array word @0x8042f7a4 are
  the only other references, both inert. Real compiled .text;
  204 == stock V1.3 there; ends 0x80353b34, clear of enable (0x80353c2c).
set_samplerate  -> 0x803d5d34  (332 B)
  the tail of the dpsmod's own hosting gap (0x803d5b9c..0x803d6000):
  all-zero in 204 and stock V1.3, zero references under the full
  six-lens scanner, no kallsyms symbol inside (not a patch target),
  and device-proven executable — the mod's own code runs at its head
  (0x803d5ba0). Ends 0x803d5e80, clear of the mod's delay slot
  (0x803d5d30) and scratch byte (0x803d5f00).
```

Everything else is unchanged from v3 (the v2 enable hardening, the
stage1/2 restoration, tag repoint, blob swap, A2l regs, rodata
hosting). Verified in the built image by disassembly: both homes'
prologues, the internal `jal 0x80353a28`, the three redirects →
0x803d5d34, the copy_page reserve left stock, the `Audio_FIR_Init`
trampoline + stage1/2 prologues, and the v2 enable region.
Fingerprints §V22.5.

**Expected v4 behavior:** playback as v1/v2 had it (the homes are
plain function bytes with no runtime writer), NOS as 204 has it,
shutdown/update clean.

**v4 verified on device (2026-12-14):** playback clean on every
filter, NOS applies with the expected two-stage ~0.5 s gap (mute →
stage-1 upload → brief sound → stage-2 upload + engage → sound
restored) and plays normally, shutdown clean. **C1 v4 is the working
base for the settings layer.**


## V23. The settings-surface deep dive + the 204 filter-menu audit (2026-12-14)

Before building the settings layer (the two-firmware plan, §V21.4),
three decode jobs: the kernel's ALSA control surface (what is already
reachable without kernel work), the app-side filter-menu wiring (the
"done properly?" audit of the shipped 204), and the FIR-table truth
(corrections to §V22.8 above). Everything here is static analysis of
the stock V1.3 kernel/`hiby_player` plus the artifacts extracted from
`update_204.upt` itself (ISO members → `SYSTEM.UBI` → rootfs).

### V23.1 The kernel control inventory

Registered by `es9038_pro_probe` @0x8034bbd4:
`snd_soc_add_codec_controls(codec, 0x8041d824, 9)` — the array is
9 records × **48 B** (this kernel's `struct snd_kcontrol_new`:
`iface`@+0 (=2, MIXER), `name`@+0xC, `info`@+0x1C, `get`@+0x20,
`put`@+0x24, `private_value`@+0x2C). `private_value` points at a
`struct soc_mixer_control {min, max, platform_max, …}` at
0x804ee690 + 0x20/control — that is where amixer's element info
bounds come from. The count 9 is an immediate at 0x8034bc00.

| control | put | semantics | amixer max |
|---|---|---|---|
| Left/Right Playback Volume | set_volume_left/right | volume | 255 |
| **ES9038_PRO Digital Filter** | digital_filter_put @0x8034bc14 | shapes 0–4/6/7, 8=NOS, 9/10=IIR (dpsmod dispatch) | **15** |
| ES9038_PRO THD C2 / C3 | thd_c2_put @0x8034ce94 / thd_c3_put @0x8034cff4 | 32-bit THD-compensation coefficient → regs 28/29 (C2), 30/31 (C3) | 65535 |
| ES9038_PRO FIR Filter | fir_filter_put @0x8034bf84 | the programmable-FIR engage (§V22.8) | 2 |
| System Registers | system_registers_put @0x8034b830 | value<<2 → **reg 0 [3:2] `clk_gear`** (cache-mediated + read-back) | 4 |
| **ES9038_PRO Set Dpll** | set_dpll_put @0x8034cd58 | see V23.2 | 15 |
| ES9038_PRO Enable Spdif In | set_spdif_in_put | spdif input | 5 |

**The Digital Filter control's amixer max was 15 all along** — values
9/10 (IIR) and the future 11/12 pass the stock info bound untouched,
and the mod's dispatch masks the value to 4 bits anyway. No
"max-raise" patch exists or was ever needed (§V22.8 hunk #9 ⚠ above
was that misdecode).

The reg cache: base 0x804EE438, 8 B/register, value byte at +4;
`es9038_pro_i2c_write(reg)` = "write cache[reg] to the chip"
(`sll a0,3; lw 4(v0)` from 0x804EE430); the resume burst
(`resume_es9038_pro_status` @0x8034c4cc) rewrites **regs 1–23**.
Anything that writes through the cache is suspend/resume-safe;
anything written raw to the chip beyond reg 23 persists only while
the codec keeps power.

### V23.2 `ES9038_PRO Set Dpll` decoded — the DPLL selector is (nearly) free

`set_dpll_put(value)`: stores the global at 0x8058b568, then if
`value−1 < 15` (i.e. **1–15**) calls
`set_es9038_pcm_bandwidth(value)` @0x8034cc0c. **Value 0 is stored
but never applied.**

`set_es9038_pcm_bandwidth(value)`: RMWs the **reg-12 cache byte**
(0x804EE494): `reg12 = (value << 4) | (reg12 & 0x0f)` — the serial
DPLL nibble — plus a reg-1 [3:0] mode-fixup (cleared for PCM, `|=3`
in DSD), then `i2c_write(1)` + `i2c_write(12)` → **cache-coherent →
the resume burst carries it; suspend/resume-safe by construction**.
No mute (the vendor doesn't mute for DPLL changes). Two rate gates:

- current rate < 0x2B1100 (≈DSD64): the serial nibble = the value —
  the manual setting applies;
- rate ≥ DSD64 (DSD playback): the serial nibble is **not** applied;
  instead the vendor's automatic ladder lands on the DSD nibble:
  `0xa` at DSD64(44.1k), `0xe` below DSD128, `0xf` at/above.

Caller scan: **nothing else calls it** — no `hw_params`/automatic
path exists to stomp a manual setting. Dead siblings:
`set_dpll_val`/`get_dpll_val` @0x8034c278/84 (their only "callers"
are kallsyms-address-array words — not references), the empty
`set_es9038_bandwidth_reg`, and `set_es9038_dsd_bandwidth` (never
called; its ladder lives inside `pcm_bandwidth`). The control's
*get* is `dummy_get` — `amixer cget` always reads 0, so a UI must
track its own state (exactly the IIR-row pattern, §17).

**The DPLL "Off" position (value 0 = datasheet dpll_bw_serial 4'd0)
is one kernel word**: at 0x8034cd94 `sltiu v0, v0, 0xf`
(0x2C42000F, testing value−1) → `sltiu v0, s0, 0x10` (0x2E020010,
testing the value) — value 0 then applies serial nibble 0 =
DPLL off, cache-coherent like the rest.

**Re-verified 2026-12-14** (before it goes into the settings spec):
the datasheet text confirms the scale — `4'd0: DPLL Off`, `4'd1:
Lowest Bandwidth`, … 15 highest (datasheet default 4'd5). And the
word is delay-slot-safe by construction: `addiu v0, s0, -1` sits in
the `beqz` delay slot at 0x8034cd78, so both paths reach 0x8034cd94
with v0 = value−1 and s0 = the control value — replacing the
compare source is the only change.

### V23.3 THD C2/C3, System Registers, and what they mean for settings

- **THD C2/C3 are real tuning surfaces**: the puts split the 32-bit
  control value into hi/lo bytes and write **regs 28–31** via raw
  `i2c_smbus` byte writes (0x802e50cc) — *not* cache-mediated. They
  are outside the resume burst (regs 1–23), so persistence across
  suspend depends on the codec keeping power; a cold-boot reapply
  would be needed for UI persistence. (The gets are `return 0`
  dummies.)
- **System Registers** = `clk_gear` (reg 0 [3:2]) — cache-mediated.
  Not needed by the settings plan, but noted: the kernel exposes it.
- Stock V1.3's reg-12 cache byte = **0xFA** (serial bw 15 = highest,
  dsd 10) — i.e. stock HiBy overrides the datasheet default (serial
  5) with the *widest* DPLL bandwidth. The A2l experiments' 0x1A
  (serial 1) is the round-2-validated sweet spot (§V21).
- **reg 13: stock HiBy inverts the ESS defaults.** Field names
  confirmed from the datasheet: [7] `ns_dither_enb`, [6] `thd_enb`,
  [5] `jitterelim_en`; ESS default = **0x20** (jitter eliminator ON,
  dither/THD-enb OFF), but HiBy ships **0xC0** — jitter elim OFF,
  dither + THD ON. The A2l set's 0xE0 restores the ESS jitter
  default on top of HiBy's two. No isolated listening test exists
  for any single bit — the planned reg-13 rows provide it (V23.7).

### V23.4 The stock app's filter wiring — the crossed labels

`system_if_set_digital_filter` @0x48a4a0 builds a stack-local
`labels[]` (the seven datasheet descriptions in order — the 7th,
"fast roll-off, minimum phase filter", is a string-suffix of the
hybrid label at 0x6883a0) and `values[] = {2, 3, 0, 1, 4, 6, 7}`,
validates 0 ≤ index < 7, logs `labels[index]`, and tail-calls
`ot_set_analog_ctrl("ES9038_PRO Digital Filter", values[index])`.

**The stock table crosses the linear/min-phase pairs against the
chip.** `values[0] = 2` carries the label "fast roll-off, *linear*
phase", but mixer 2 = shape 010 = "fast roll-off, *minimum* phase"
(chip truth: the kernel writes reg7[7:5] = value, the datasheet
defines the shapes, and §16.7/§17.9's silicon readbacks confirm:
mixer 2 → 0x4X base, mixer 1 → 0x2X). Likewise idx 1 (label
"slow…linear") → mixer 3 = slow *min*-phase, idx 2 (label
"fast…minimum") → mixer 0 = fast *linear*, idx 3 → mixer 1 = slow
*linear*. The stock cycler (`lg_system_data_get(33)` →
`next = (cur+1) & 0x80000001` — a 0↔1 toggle with a bit-31 guard)
cycles data33 {0,1} → mixers {2,3} = the **min-phase pair,
displayed with linear labels**.

204's `hiby_player` is **byte-identical** to stock V1.3's
(md5 `da4e9940…`) — every app-side change is an in-memory `.so`
patch (§19.0's design).

### V23.5 The 204 filter-menu audit — verdict: done properly

The shipped `libdpsmod.so` (21,160 B, stripped, `DPSMOD_FINAL`) was
extracted from `update_204.upt`'s rootfs and decoded:

- **Patch discipline intact**: the patch descriptors are
  `{app_addr, stock_word, mod_word}` triples; **54/54 orig words
  match the stock binary exactly** — verify-then-patch, the same
  discipline as the kernel patcher.
- **The picker mapping is 100% correct.** The label array (.so
  vaddr 0x245e0) is in data33 order: {Fast Min-Phase, Slow
  Min-Phase, Fast Linear, Slow Linear, Apodizing, Hybrid,
  Brickwall, NOS} → the stock values {2, 3, 0, 1, 4, 6, 7} + the
  mod's 8. Because the list is ordered min-phase-pair-first, every
  label lands on its datasheet-correct shape — the mod
  **compensated the stock crossing by list order** instead of
  patching the value table. Silicon-corroborated: 'Fast Min-Phase'
  = mixer 2 = 0x4X (§16.7), 'Slow Linear' = mixer 1 = 0x2X (§17.9).
- **The NOS slot trick**: the patch at 0x48a4b4 turns
  `addiu v0,v0,−0x7d04` (labels[0] := "fast roll-off, linear
  phase") into `addiu v0, zero, 8` — labels[0]'s stack slot
  doubles as `values[7] = 8` (NOS); the index bound widens
  `sltiu a0, 7 → 8` @0x48a54c. Safe: `labels[]` is stack-local and
  its only other reader, the log's label fetch @0x48a570, is pinned
  to a constant (`lw a3, 0x38(sp)`). Consequence: the *stock* log
  line now prints one label for every apply — cosmetic; DPSMOD_FINAL
  gates the mod's own logging anyway.
- The click machinery matches the §19.4 inventory exactly (dispatch
  relocation with `sll s0, t0, 2` kept and the stock table-base
  load neutralized @0x4a66b0; row bound `sltiu s1,v1,8 → 0xa`
  @0x4a667c; the tr_count/tr_lbl/tr_create hook sites), and the
  `lg_system_data_get` (0x4212c0) / `prep_list_clear` (0x41fa40)
  prologues are pinned to the app gp constant 0x772060 — the
  "call app code from the .so" enabler.

**Warts (all non-blocking, in rough order of worth-fixing):**

1. The cycler patches (0x4a6864–74 — the author's original 8-filter
   cycle math, restored at v11) are still applied, but the v12
   picker owns the Digital Filter row (case[1] = the picker
   trampoline). **Confirmed dead on device (2026-12-14)**: the row
   opens the picker on ENTER, no button combination does one-press
   stepping (the UI is the 5 front buttons + 5 top buttons, no
   touchscreen), and other rows (Update Library: Manual/Auto) still
   cycle fine — the stock case machinery is healthy; only the
   filter row's entry was repointed. The three patched words are
   dead patch surface: a cleanup candidate, or a future "step mode"
   by repointing case[1] back.
2. The stock crossed table remains underneath everything — the
   `my_tv` display hook is load-bearing; any unhooked display path
   would show crossed names.
3. The app-log label is now constant (above).
4. The IIR row labels ("47.44 / 50 kHz") don't note the fs/44100
   scaling — at 48k-family rates the corners are 51.6 / 54.4 kHz.
5. Architectural: shapes + NOS + IIR multiplex one control's value
   space. It works and is silicon-verified, but the *settings layer*
   should use dedicated surfaces (Set Dpll exists; reg13 — below).

**About-rebrand history — closed (2026-12-14).** The display-time
matcher (`my_tv`) never fired for the About screen's version string
(that screen renders through a different litegui call than the
`lg_lv_set_textview` GOT slot the hook wraps), and the owner's
earlier direct overwrite of the value source crashed the firmware
outright — it never worked, and is parked by owner decision (skip
until everything else is done). The leftover '2.0.3' UTF-16 string
in the `.so` is inert. If ever revived: find the About screen's
actual render call first; do not patch the value source.

**Kernel side** (already §V22.8): the dispatch (0–4/6/7 shapes,
8 = NOS, 9/10 = IIR fold), the volume-save/mute/write/unmute
discipline, the reg-7 cache coherence, and the reg-0x25 stub are
all correct; the reg-cache diff vs stock is exactly reg 6 (volume
ramp) + reg 7 (the mod **restored the datasheet-default 47.44 kHz
IIR — stock V1.3 ships 50 kHz as its default**).

### V23.6 ⚠ The FIR-table truth (supersedes §V22.8's table attribution)

The "stock tables are degenerate" claim in §V22.8 read the tables
from **204** — i.e. after the dpsmod's hunk #9. The real stock V1.3
stage-1 (0x8041d5a4, 128 words) is a **designed 8-phase
minimum-phase pulse**, and the mod's hunk #9 replaced it with the
2-tap unity pulse to build NOS:

| | stock V1.3 | 204 (dpsmod) |
|---|---|---|
| stage-1 nonzero taps | idx 25–31 (7) | idx 26, 27 (2) |
| values (Q31) | +0.2118, +0.6521, +0.7116, +0.3357, +0.0812, +0.0122, −0.0046 | +1.0, +1.0 |
| structure | one coefficient per output phase (1–7), tap position 3 | phases 2–3 only, tap position 3 |
| DC gain | 2.000000 | 2.000000 |
| passband (44.1k) | −0.14 dB @10k, −0.57 dB @20k, −0.68 dB @22.05k | −0.03 dB @10k, −0.17 dB @22.05k |
| first image (10k tone → 34.1k) | −1.52 dB re carrier | −0.37 dB re carrier |

Stage-2 is identical in both: idx 12/13 = +0.9359 (0x77ca8d00) ×2.

- **The stage-1 layout convention, revealed by both tables**:
  idx = tap_position × 8 + phase (16 tap positions × 8 phases). Both
  known-good tables are single-position pulses at position 3 with
  DC gain exactly 2.0 → **any 8-sample pulse at position 3 summing
  to 2.0 is a valid stage-1**, and the mod's authors evidently
  decoded this from the vendor table. The personality probe plan
  shrinks to one confirmation image (normalization + whether
  multi-position kernels work as the polyphase math says).
- The mod's NOS pulse is *narrow* (2/8 of a period): almost no
  droop (−0.17 dB @22.05k) but near-full-strength images at every
  44.1k spacing — textbook NOS character, matching the owner's
  listening impression.
- Image rejection at the pulse level is weak in *both* tables
  (vendor −1.5 dB at the first image) — in custom-FIR mode the
  anti-imaging burden sits on the IIR corner and downstream stages.
  Where exactly is a topology question for the personality phase.
- **Consequence**: the vendor's designed FIR personality is
  displaced on 204 — the stock `ES9038_PRO FIR Filter` control now
  engages the degenerate kernel. It is trivially recoverable as a
  table pair + a personality dispatch (the same mechanism the
  settings layer will use), which also gives the personality lineup
  a vendor-designed reference filter for free.

### V23.7 What this means for the settings layer (two-firmware plan)

- **DPLL selector: zero kernel work** for levels 1–15 —
  `amixer cset 'ES9038_PRO Set Dpll' N` is live, cache-coherent and
  resume-safe on both clock bases (C1 never touched this driver
  region). The Off position = the one-word bound patch above, if
  wanted. Cold-boot persistence = state file + boot reapply (the
  IIR-row pattern) or the image's reg-12 cache byte as the default
  (the A2l pattern).
- **reg 13 (jitter eliminator [5], dither [7], THD-enb [6])**: no
  existing control writes it. Two clean routes: (a) **new
  kcontrols** — host 48-B records + `soc_mixer_control`s in the
  mod's kernel space and add a second
  `snd_soc_add_codec_controls` call at the probe tail (codec = s0
  there; ~5 instructions) — amixer-visible, orthogonal names, the
  elegant route; (b) the **es9038_test + merge-cave pattern**
  extended to reg 13 (fold-only-own-bits), reusing the IIR
  persistence infrastructure — less kernel surgery, no new
  controls. Both are cache-coherent if written like the IIR cave.
- **IIR 60/70 kHz**: values 11/12 through the established dispatch
  (same 4-word cave pattern as 9/10); the row cycles 4 states.
- **THD C2/C3** are already exposed — future advanced rows; note
  the raw-write persistence caveat (V23.3).
- **Kernel-space budget**: the settings v1 additions (IIR cases
  ~32 B, reg-13 work ~48–64 B, the optional DPLL word) fit
  comfortably in the gap fragments left above C1's
  `set_samplerate` home (0x803d5e80..0x803d5f00 = 128 B and
  0x803d5f04..0x803d6000 = 252 B) — **C1's home need not move for
  settings v1**. New kcontrols (route a) also fit: the records are
  data, and the extra registration call is a few instructions.
- **Two-firmware invariance**: `hiby_player` is byte-identical on
  both images, so every `.so` patch address is valid on both; the
  kernel caves sit in regions C1 never touched — one `.so` + one
  kernel hunk set serve both clock bases.

**Owner decisions (2026-12-14):** the DPLL row ships as a **picker**
(the stock DSD-Gain row's UI style) with states **{15, 10, 5, 1,
Off}**, default 1 (the A2l value) — the Off word (V23.2) is in.
**All three reg-13 rows** ship (Jitter Elim / Dither / THD Enable).
Still pending: the reg-13 write route — merge-cave recommended
(≈64 B, fits C1's 380 B with ~316 B to spare, a clone of the
device-proven reg-7 fold) vs new kcontrols (≈850 B — needs a C1
home relocation, but gives amixer-visible names). Cheap optional
line item either way: **readback gets** — `Set Dpll`'s put already
stores its value at 0x8058b568, so a 3-instruction get plus one
control-record word patch (get field @0x8041d994, currently
`dummy_get`) yields a real `amixer cget`; the Digital Filter could
read the truth from the reg-7 cache the same way.

## V24. Kernel space survey + source-hunt groundwork (2026-12-14)

Trigger: the settings layer's "proper ALSA" route (~850 B) exceeds
the 380 B of proven-safe gap left on C1, and v2 (FIR personalities,
512 B/table) needs far more — so the free-space problem and the
source question (sources+config would give the dead-space map
wholesale) were both attacked. The source hunt itself is delegated
to a host-machine agent (V24.4); the binary-side survey ran here.

### V24.1 The kernel build, identified from its own banner

`Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic
2015.02) ) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021` — Ingenic SDK
lineage, single-core PREEMPT, board-file style (`x1000_pm_enter`
@0x80019150, `x1000_pm_init` @0x80504b3c), no appended DTB, no
embedded `.config` (IKCFG absent). Image layout: `_stext`
0x80010400 (first 0x400 bytes = exception vectors), `_etext`
0x803d4144, `__init_begin` 0x80502000 (freed at boot), file ends
0x8053db64 (bss beyond file end); 17,541 kallsyms symbols; the
kallsyms address array is at **0x8042f500..0x80440714** (must be
excluded from any liveness scan — it references everything). The
MIPS `sys_call_table` lives at a text-range address, **0x800219a8**,
with `{function, arg-shift}` entry pairs.

### V24.2 New symbol discoveries

- **`set_es9038_test` @0x8034b51c — decoded** (the `es9038_test`
  sysfs node's store handler; it had only been truncated out of
  earlier scan output, not absent). The attribute struct
  @0x804ee680 = {name "es9038_test" @0x804a487c, mode 0x80
  (S_IWUSR — **write-only**), show = NULL, store = 0x8034b51c}:
  `cat` is impossible; reads ride the store's one-field mode.
  Format: **`"<reg-decimal> [<value-hex>]"`** — the vendor's own
  usage strings are in the image ("example1: echo 10 0x1A >
  es9038_test", "example2: echo 10 > es9038_test"). Two fields →
  printk + **raw** write via 0x802e50cc(client, reg, 1, &val) —
  the same primitive the THD puts use; the cache is bypassed by
  design, and **the dpsmod's hunk #1 hooks exactly this write's
  client-load at 0x8034b704** — the merge-cave mechanism
  confirmed at the instruction level. One field → raw read via
  0x802e5144(client, reg, 1, &val) + printk of reg/value →
  **read-back via dmesg, any register** — no range restriction in
  the parse, so FIR RAM (regs 32/33… + 37) is userspace-reachable:
  a pure-userspace v2 personality push is viable as a fallback.
- **`es9038_pro_i2c_read` @0x8034bd84 / `es9038_pro_dump_reg`
  @0x8034be0c — live, not dead**: jal callers sit in
  `spdif_info_get` (the one stock control with a real get — it
  reads the chip's SPDIF status) and `set_input_source`
  (input-switch reads + register dumps). The read-back channel
  is wired into live paths.
- **`sa2k_program` @0x80354630 (~1,568 B)** and **`switch_report`
  @0x803564a0 (~268 B)** — HiBy-specific functions **proven dead
  at the full reference-class standard** (zero j/jal, branch,
  pointer-word — anywhere in the image, text-located tables
  included — and computed-address references): 1,836 B of text,
  and no custom hunk touches them (the builders' site assertions
  cover the customs). Identify what they were before reuse
  (likely mate-chip protocol/diag variants — the source hunt
  would say); deadness-for-hosting is established regardless.
- reg 37 fields pinned from the datasheet: [7] `bypass_osf`, [4]
  `filter_length`, [3] `prog_ext`, [2] `stage2_even`, [1] `prog_we`,
  [0] `prog_en`; reg 32 = "Programmable FIR RAM Address" [7:0] —
  the v2 personality upload protocol.

### V24.3 Free-space survey, first pass

Tool: `dps-l2/analysis/tools/deadspace_scan.py` (full listing
embedded in `kernel_research.md` Appendix A). Reference model:
j/jal targets, branch/bal targets, pointer words outside text and
the kallsyms array, lui+addiu/ori-computed addresses; uasm
runtime-patch reserves excluded via the C1 builder's guard
(`__clear_page`, `__copy_page`, `cgroup_iter`, `blk_queue_bypass`,
`tty_port_close`, `dpm_resume`, `dpm_suspend`, `sfc`, `__sched_text`,
`__lock_text`, `__kprobes_text` brackets).

- **Zero runs ≥64 B — per-gap proof complete**: 1,135 runs,
  ~219.8 KB total, ~31.5 KB inside `__init` (freed — unusable),
  most of the rest past the kallsyms data (live zero-filled
  variables). The nine rodata-class gap candidates were proofed
  individually ("no reference points into the gap": computed
  references from text-located instructions — j/jal, branches,
  lui+addiu/ori, lui+mem — plus pointer-words anywhere outside
  the kallsyms array): **four gaps are CLEAN** — 0x803e0430
  (1,020 B), 0x803e0dc8 (872 B), 0x803ff934 (1,020 B), 0x80410274
  (664 B) = **3,576 B**, proven to the same static standard the
  device-proven gap met (the checker reproduces 0x803d5b9c's
  cleanliness as its sanity check). Five gaps are **excluded —
  live**: 0x803e19d4 (a live code reference targets 0x803e1a30
  inside it), 0x803f3058 / 0x803fe37c / 0x803fe88c
  (pointer-table words at 0x803e20c0 / 0x803e23a0 / 0x803e2428
  reference objects inside them), 0x803ff034 (a .data word at
  0x804f6a40 points inside) — live zero-filled data
  (sparse-table tails / empty strings), exactly the trap class.
- **Dead-function candidates — refined scan**: pointer words are
  now counted at any image location (including text-located
  tables such as `sys_call_table` @0x800219a8), which pruned
  only 2 of 226: **224 candidates ≥24 B, ~44.5 KB**, each
  pointed at by nothing anywhere in the image. Validation: the
  method reproduces every session-proven dead function
  (`hbc2500_set_samplerate`, `set_es9038_dsd_bandwidth`) and
  correctly keeps `i2c_read`/`dump_reg` off the list (live jal
  callers). Residual risk classes are the flagged runtime-wired
  names and exception vectors.
- **Free-space outlook (the strategic result)**: proven-class
  space now totals ≈ **6.3 KB** — the known gap's 380 B free +
  3,576 B of newly proven-clean gaps + the 536 B left of the
  dead rate-table region + the 1,836 B of
  `sa2k_program`/`switch_report` — before touching the remaining
  ~42 KB of leads. The "new-kcontrols" settings route (~850 B)
  fits without relocation, and several resident FIR personalities
  (512 B/table) fit too. Caveat: the new regions are proven to
  the same *static* standard the 0x803d5b9c gap met before its
  device proof — device-confirm each region at first use (the
  builders' staged assertions cover this).
- Next: per-function confirmation for whichever further
  candidate is actually needed; fold in the source-hunt results
  (V24.4) when they arrive — a matching config + source
  cross-reference replaces the heuristics wholesale.

### V24.4 The source hunt, delegated

`kernel_research.md` (repo root, 2026-12-14) is the self-contained
brief for the host-machine research agent: kernel banner/toolchain
fingerprints, the full `es9038_pro_*` / `hbc*` symbol lists and
ALSA control-name fingerprints for matching ESS reference-driver
dumps, the tiered source hunt (HiBy GPL request → sibling DAP
dumps → Ingenic SDK + 2015.02 toolchain), a source-verification
checklist, the survey methodology + traps, the survey script, and
the two decode to-dos above. Results flowed back as **§V25**.

## V25. Source-hunt results (host agent, 2026-12-15) — verified locally

Full results doc: `kernel_research_results.md`. Everything checked
locally (2026-12-15) passed:

- **All three kernel banners verified verbatim** — V1.1:
  `xjh@HiBy-Linux`, #2 PREEMPT, 2021-01-22; V1.2: `fkp@HiBy-Linux`,
  2021-05-12; V1.3: `fkp@HiBy-Linux`, 2021-06-04; all gcc 4.7.2
  (Ingenic 2015.02). **V1.1 — the best-sounding, clock-architecture
  donor — was built by a different engineer than V1.2/V1.3.**
- **The active codec table's rate fields re-derived and verified
  13/13**: entry = `{u32 rate_hz, u32 fields}` at 0x8041e204 (13
  entries: 10 PCM + DSD64/128/256 — the rate words read back as the
  exact Hz values), fields **byte-aligned** as `xtal<<8 | mode<<16 |
  div<<24` — the e5/e6/e7 values the §V16.1 sender repacks into the
  12-bit SPI word. Every crystal/mode/divider value in the host's
  table matches, including the 48k-family crystal split.
- kallsyms is all-text/weak (no data symbols) ✓ — explains why no
  `_sdata`/`__bss_start` boundaries exist for section mapping.
  `sa2k_*` = 3 symbols ✓; the HiBy cluster addresses agree with our
  symbol inventory ✓.

Findings, in order of consequence:

1. **No public HiBy kernel source exists** (any model; a HiBy R2
   owner and a Rockbox developer independently report the same). The
   **written GPLv2 request is the only route** — a letter covering
   all three banners is drafted in the results doc. **Cayin**
   (N3Pro: HiByOS on the same X1000, same companion pin names per
   the Rockbox port) is a second manufacturer with the same
   obligation and a second chance at the same driver family.
2. **The exact build toolchain is found** — Ingenic's git server
   (git.ingenic.com.cn:8082, anonymous read) hosts every X1000 SDK
   kernel version and the official gcc 4.7.2 "Ingenic 2015.02"
   toolchain in 32- and 64-bit Linux builds. **A rebuild-from-source
   path now exists** (the v3+ endgame; not needed for v1/v2).
   HiBy's base is an SDK of the v3.0–v6.0 era with a few later
   pieces merged (88.5% of the 17,394 text-symbol names explained;
   the April-2016 tree is closest for PM/USB).
3. **The HBC3000 word layout is independently confirmed** by two open
   re-implementations written for the HiBy R3 Pro II
   (`hiby-modding/hiby-custom-kernel` `sa_sound_hbc3000.c` +
   `seilent/funeos` `hbc3000.v`, Gowin primitives): same five
   fields, same positions/masks as §V16.1; the register map (clock
   word / GPO0 / GPO1 / misc, bits 11:10) matches; the Verilog
   model has the FPGA as I2S master, supporting the V1.3 interface
   finding. Values remain firmware-specific (the R3 Pro II tables
   differ, as expected — different FPGA config and crystals).
4. **The `sa_*`/`hbc*` interface originates in Ingenic's own
   reference BSP**: an OEM X1000 dump (github `YuanhuanLiang/X1000`)
   contains an Ingenic "smart audio" board (`idriver`) with the
   same `sa_sound_*` naming and an AK4490 codec file calling
   `hbc2500_set_samplerate()` — so even the V1.1-era HBC2500
   interface is Ingenic reference code that HiBy built on. More
   OEM dumps may contain the actual `hbc2500` driver source — a
   concrete round-2 lead. It also contextualizes our dead leads:
   `sa2k_program` and `switch_report` sit inside HiBy's
   companion/output-switch cluster (0x80352e00..0x80356ad0, 96
   symbols: all `hbc2500/3000_*`, `jtag_*`, `switch_*`, `sa_*`,
   `sa2k_*`) — output-switch/companion code, matching
   `sa_sound_switch`, which hiby-modding re-implemented for the
   newer players (an open semantic reference for identifying them).
5. **HiBy's own code is localized to 9 clusters** (~11.6% of the
   unexplained names): the ES9038PRO codec driver
   (0x8034b2f0..0x8034d080, 7.5 KB, 56 symbols), the
   companion/switch cluster (15.5 KB), exFAT (~57 KB), the AXP PMIC
   driver (16.7 KB), `sa_config`/PWM-LED, earpods ADC, `uac_sa`,
   `sau_*`, and the `__init` block (47.8 KB, freed at boot). No
   module support — everything is built in, which corroborates the
   zero-reference candidate list (compiled-in, unreachable
   subsystems; the config inference names cgroups, VT/TTY, raw
   MIDI, RFKILL and several USB gadget functions as plausibly
   unused — removable only by rebuild, not by binary patching).
6. Naming corrections: the FPGA is **Gowin** GW1N-1 (the brief said
   Lattice — fixed there; this report never did); iBasso DX200 is
   Rockchip (brief fixed); the local kallsyms file is
   `kallsyms.txt` (the host's `kallsyms_v13.txt` was their-side
   naming).

Round-2 leads (not yet done by the host agent): fetch the HiBy R2
`r2.upt` (a 2022 `fkp`-built X1000 kernel) and diff its symbol table
against the X30's; clone the full `idriver` OEM dump and hunt for
`hbc2500`/`hbc3000` sources across Ingenic's git branches, gitee and
other OEM dumps; pull hiby-modding's re-implemented
`sa_sound_switch`/`sa_sound_setting` modules to identify
`sa2k_program`/`switch_report` exactly; the X1000 software manual's
audio/BSP chapters; gitee and non-GitHub code search; a trial SDK
build with the official toolchain (reproducibility probe for the
v3 rebuild endgame).

## V26. Settings layer v1 — spec complete (2026-12-15)

Deliverable: **`settings_v1_spec.md`** (repo root, ferryable) —
Part 1 kernel words for both bases, Part 2 .so rows, Part 3 build/
flash/test plans, Appendix A the V1.1-kernel port table. Word
generator preserved: `dps-l2/analysis/tools/gen_settings_v1_words.py`.

What this session verified to write it:

- **The patcher discrepancy is resolved — there was none.**
  `mod/patch_kernel.py` is the **V1.1-kernel** patcher and
  `mod/patch_kernel_v13.py` the **V1.3** one (same patch set, two
  firmware bases; the v13 header documents the +0x78..+0x3f8 port
  deltas and its constants are the 204-audit addresses). Proof:
  importing `patch_kernel_v13.py` and assembling its cave program
  reproduces the shipped **204 and C1** cave bytes word-for-word —
  101 words, 0 mismatches. `patch_kernel_v13.py` *is* the patcher
  that built 204.
- **The .so source inventory**: repo has v9 (`libdpsmod.c`, V1.3
  player: 8 filters + NOS + reel + keymap — no rows/picker) and v5
  (`libdpsmod_v11.c`, V1.1 player, 3-entry filter menu). The
  shipped 204 .so is **DPSMOD_FINAL v12.9** (picker + IIR row +
  es9038_test apply) — its source is in the WSL tree, not the repo;
  sync it before Part 2. `build_all.sh` currently builds the
  V1.1 stack (v13-clock builds must retarget it; spec §3.1).
- **Every kernel contract pinned by disassembly**: put value at
  `ucontrol+0x48`; the put epilogue's `move v0,zero` → v0 dead at
  both exits (the IIR ladder rewrite is unconstrained); the DPLL
  put's stored-value global 0x8058b568 (→ the readback get);
  `pcm_bandwidth` writes reg12 = (reg12&0x0F)|(v<<4) for rates
  < 2.826 MHz and forces 0xE/0xF above (DPLL Off is a PCM state);
  kcontrol `.get` at entry+0x14, Set Dpll field 0x8041d994 =
  dummy_get; the es9038_test buffer byte = sp+0x11 (0x8034b714).
- ⚠ **reg-13 polarity correction** (datasheet v3.6 p.27): bits [7]
  `ns_dither_enb` / [6] `thd_enb` are *disable* bits. **A2l 0xE0 =
  jitter eliminator ON, dither OFF, THD OFF** — the earlier "all
  three on" shorthand was wrong (ESS default 0x20 is all-on; HiBy
  ships 0xC0 = all-off). The spec keeps the listened-and-chosen
  0xE0 default and fixes the UI labels to tell the truth.
- **C1-S**: the reg-13 merge stub + readback get fit the C1
  image's last free fragment **exactly** (0x803d5e80..0x803d5f00,
  128 B: 26-word MERGE13 + 6-word get, scratch byte untouched); the
  IIR ladder rewrite is in-place (10 words at 0x803d5cb4, external
  branch targets preserved). Full 45-word table with
  verified-against-image originals is in the spec §1.1–1.4.
  **v205**: same hunks as patcher-source edits; new cave layout
  ends 0x803d5d64 (412 B still free).
- Stock defaults re-verified on all three kernels: V1.3 and V1.1
  both ship reg12=0xFA / reg13=0xC0 (→ the 2-byte A2l patch);
  **C1 v4 already carries the full A2l set** (0x40/0x1A/0xE0,
  checked in the image today).

State of the plan: the spec is complete and machine-checked —
nothing kernel-side is left to research. Next: you implement
Part 2 (the v12 .so rows) and build v205 in your tree; here,
`build_c1_upt.py` takes the spec's C1-S table (optionally staged:
C1-S v0 kernel-words-only with the shipped DPSMOD_FINAL .so first).
The staged hiby_player.sh self-test + S92 VER bump are the
first-flash safety net for both.

**Addendum (2026-12-16, commit 131ccf6):** the missing piece is
closed — the v12 .so source is in the repo
(`libdpsmod/libdpsmod_trace.c`, VER 42, DPSMOD_FINAL 1, rebuilt
byte-identical to the shipped 2.0.4 binary), together with
`build_v13.sh` (the V1.3-stack build flow). Spec Part 2 was
rewritten as line-level edits against the real source: IIR 4-state
(four small edits; the row click applies via `amixer cset 9..12`,
only boot reapply uses es9038_test), a parameterized second picker
for DPLL (row 10), three reg-13 cycle rows via es9038_test (rows
11–13, full [7:5] byte compose), the row plumbing generalization
(6 places: wrap-count 13, click bound 13, labels, case stubs,
ENTER dispatch, the row-create handler install), reapply order,
and the VER/S92 bump discipline. One build-flow catch found:
`build_v13.sh` still compiles `libdpsmod.c` (v9) — retarget it to
`libdpsmod_trace.c` or the new rows won't exist in the image.

**Addendum 2 (2026-12-16): this machine now builds the firmware.**
A `fwbuild` devshell was added to the flake
(`modules/devshells.nix`: zig 0.17.1, mkfs.ubifs via mtd-utils
2.3.1, python3+fontTools+Pillow; all nix invocations on this host
must pass `--accept-flake-config` — documented in AGENTS.md).
Proven on the first try:

- **`libdpsmod.so` builds here byte-identical** to the shipped
  2.0.4 binary (`zig cc -target mipsel-linux-gnueabihf.2.16
  -mcpu=mips32r2 -Os -shared -fPIC -s libdpsmod_trace.c -ldl` →
  md5 `10b954da8928518d6aa74023581b2e0e` — nixpkgs' zig 0.17.1
  bundles the same clang 22.1.8/LLD the WSL build used, per the
  `.comment` fingerprint). (Side finding: `libdpsmod.c` v9 no
  longer compiles standalone — the shared `keymap.inc` evolved
  with the v12 source and references `tr_enter_down`.)
- **The kernel side reproduces 204 byte-for-byte here**:
  `patch_kernel_v13.py` on the stock V1.3 UIMAGE (extracted from
  `dps-l2/firmware/L2-V1.3/update.upt`) → vmlinux md5
  `fe0507feace92327e8bf0b72b4038146`, 5,430,116 B, **0 differing
  bytes vs the shipped 204 kernel**. (The committed
  `out/v13_mod/` artifacts are an older patcher state — not a
  mismatch.)
- That whole-image proof also settles a default-behavior nuance:
  **204's cold cache defaults are stock** — reg12 = 0xFA (DPLL 15),
  reg13 = 0xC0 (jitter/dither/THD all off), reg7 = 0x40 (the one
  patcher fix). The A2l set (reg12 0x1A, reg13 0xE0) exists only
  in the expA/C1 lineage — v205 genuinely needs the spec's H5
  byte patches, and the settings v1 firmware will (by design)
  change cold-boot behavior from DPLL 15/0xC0 to DPLL 1/0xE0.
- Remaining gap for full-build parity: the theme tree
  (`dps-l2/litegui` — `build_v13.sh`'s fit_theme/theme_tweaks/
  theme_font/seg7 steps) is not in the repo. **Closed the same
  day**: `update_204.upt`'s SYSTEM.UBI extracts to the complete
  themed rootfs (62 MB: fitted theme, SST font, 60 HD reel
  frames, V1.1 English strings, DPSMOD_FINAL .so md5-verified,
  S92 VER 42 "2.0.4 final", scrobbled) — v205 builds from 204's
  rootfs directly, so the theme source is only needed to re-design
  the theme, never to build firmware. Recipe in spec §3.1.

Consequence: the settings-layer implementation loop (edit the .c →
`zig cc` → verify → drop into the rootfs → repack) can run
entirely on this machine, with the same byte-identical toolchain
as the shipped firmware.

**Addendum 3 (2026-12-16): Part 1 implemented; v205p1 built.**
Spec §1.1–1.5 applied to `mod/patch_kernel_v13.py` (the
`beq`/`sll`/`jr` kinds, the 7-word arithmetic IIR ladder, MERGE13
replacing MERGE, DPLL_GET + the `W(0x8041D994, …)` get-field repoint
in `build()`, the DPLL-Off word, the A2l default bytes, three new
ANCHORS; docstring updated). Verified on the built kernel:

- vmlinux diff vs shipped 204 = **exactly 62 words**: 58 in the
  cave (the reshuffled program; FIX1+NOS prefix unchanged) and 4
  outside — 0x8034cd94 (DPLL check → `sltiu v0,s0,0x10`),
  0x8041d994 (get → 0x803d5d50), 0x804ee494 (0xFA→0x1A),
  0x804ee49c (0xC0→0xE0). Nothing else.
- Cave disassembly checked block by block: MERGE13 @0x803d5c74
  (27 words — reg-13 fold, reg-7 fold, shared tail), ladder
  @0x803d5ce0 (`sltiu v0,s0,13` / delay `addiu v1,s0,-9` /
  `sll v1,v1,1` / `j :iir_do` @0x803d5cf8), DPLL get stub
  @0x803d5d50; cave ends 0x803d5d68, 372 B clear of CAVE_BUF.
- **`update_205p1.upt`** (dps-l2/firmware/custom/, 46,360,576 B,
  md5 `fc564f55be4b3a9a163cc1021768bb0f`): 204's exact themed
  rootfs (DPSMOD_FINAL .so, untouched) + S92 VER 42→43 (arms the
  staged self-test + `/data/mod` reset on first boot) + the
  part-1 kernel. SYSTEM.UBI rebuilt locally (mkfs.ubifs under
  fakeroot, 340 LEBs, superblock flags 0 = stock, exactly the ISO
  slot cap); UIMAGE 2,450,365 B; both ISO members verified
  byte-exact after repack.

⚠ **CORRECTION + INCIDENT (2026-12-16, post-flash):** two claims
above were wrong. (1) The shipped S92 v8 does **not** arm the
staged self-test on a VER bump — on mismatch it writes
`stage=done` and just resets state; the self-test is manual-only
(`echo 1 > /data/mod/stage; reboot`). (2) **v205p1 does not
boot**: first flash lands in a recovery reflash loop — updater
flashes OK → reboot → DPS-L2 logo → click → straight back to the
updater. Any boot that fails to reach S99 (`echo clear >
/proc/jz/reset/reset`) leaves the reset cause armed, and the SPL
re-enters recovery, where the .upt on the SD reflashes the same
broken image — an infinite loop.

**Evidence (dps-l2/logs205 = SD mirror, all pre-205p1 sessions):**
no `mod version 43` line, no 6th `=== boot ===` section in
dpsmod.log, no player-exit lines → **no 205p1 boot ever started
hiby_player.sh**; death is in early init or the kernel, before
S92_03. boot.log/dpsmod.log/diag.log otherwise healthy 204-era
listening sessions.

**Everything statically checkable was verified clean:** rootfs
extraction fidelity (content + metadata, 0 diffs, no lost device
nodes — stock has none; init path is `/linuxrc`); UBIFS superblock
fields identical (leb_cnt 340, max_leb 1024, fanout 8, compr 1,
flags 0, fmt 4); cave disasm re-verified and our cave ends *inside*
204-proven cave extent; kernel cold defaults byte-identical to
**C1 v4's** (reg6 0x4E, reg7 0x40, reg12 0x1A, reg13 0xE0 —
device-proven boots/plays); uImage headers valid (CRCs, load/ep,
same struct as shipped). Two artifacts remain that the device has
never seen: **(a) the locally-packed SYSTEM.UBI** — local
mtd-utils 2.3.1 packs the same content with **332/340 LEBs
different** from the WSL-built image; **(b) the locally-wrapped
uImage** (same vmlinux, different gzip stream: 204-orig md5
86a60706 vs local 4d602e08, same dsize).

**Bisect ladder built (all in dps-l2/firmware/custom/, members
byte-verified):** `update_test2_205p1k.upt` (part-1 kernel +
204's WSL SYSTEM.UBI, md5 38c6cc29…) — boots ⇒ local ubifs
packing guilty AND the settings kernel works (run §3.3 tests);
loops ⇒ kernel-side. Then `update_test3_localkwrap.upt`
(byte-identical 204 vmlinux, local wrapper + WSL rootfs, md5
e8b09e08…) — boots ⇒ the part-1 hunks are guilty; loops ⇒ the
local uImage wrapper (gzip stream) is guilty.
`update_test1_localfs.upt` (204-orig kernel + local ubifs clone,
md5 3f1b0b84…) isolates the local packer the other way around.
Recovery at any time: reflash `update_204.upt`, then
`adb shell cat /data/mod/boot.log` (the data partition survives
reflashes) for the definitive loop post-mortem.

**Addendum 5 (2026-12-16): RESOLVED — root cause found, fixed,
and test2 flashed OK.** The user flashed `update_test2_205p1k.upt`
(part-1 kernel + the shipped 204 rootfs): **it boots and plays**
— the part-1 kernel, the locally-wrapped uImage and the ISO
repack path are all device-proven now (test3 unnecessary).
Combined with the earlier elimination work this left only the
repacked SYSTEM.UBI and the VER-bump — and a raw inode scan of
both images found it:

- **`ubireader_extract_files` without `-k` drops every file's
  mode and ownership** (all regular files → 0644, dirs → 0755,
  symlinks → 777). My rebuilt 205p1 image therefore contained a
  **non-executable `/etc/init.d/rcS`** (and busybox, and every
  script/binary) — busybox init could not exec rcS, nothing ran,
  S99 never cleared the reset flag → SPL re-entered recovery →
  the .upt on the SD reflashed the same broken image → the
  observed infinite loop. Mode histograms (raw UBIFS inode
  scan): 204's image has 744×486, 775×323, 777×312, 664×80,
  755×72 …; my 205p1 had 644×805 — night and day. The earlier
  "extraction fidelity" check missed it because it compared two
  identically-broken extractions.
- **Fix:** `fakeroot -s STATE -- ubireader_extract_files -k
  204_SYSTEM.UBI -o tree` (fakeroot satisfies the "as root"
  requirement for the chown/chmod), edits in the tree, then
  `fakeroot -i STATE -s STATE -- MAXLEB=1024 build_ubifs.sh` —
  recorded under the trap in AGENTS.md and in spec §3.1.
- **`update_205p1r.upt`** built (dps-l2/firmware/custom/,
  46,360,576 B, md5 `241e9bbf39b6545335be6b3f92c40982`): the
  corrected pipeline, 204's content + S92 VER 43 + **`S89adb`**
  (adb re-enabled — HiBy had killed it in V1.2 by renaming
  S90adb → K90adb; V1.1's start recipe + a storage-mode watcher
  that re-adds the adb gadget function) + the part-1 kernel.
  Verification: the new image's raw mode histogram equals
  204's **plus exactly one 0755 file** (S89adb); content diff =
  S92 + S89adb only; ISO members byte-verified.
- adb discovery: stock V1.1 ships `S90adb` (started at boot —
  that's how the original modder used adb); V1.2+ ship it as
  `K90adb`, never started. Host side (NixOS):
  `nix shell nixpkgs#android-tools` (+ a udev rule for
  18d1:d002 or run adb as root if permissions block).

Pending: flash `update_205p1r.upt` → verify boot + `adb shell`
→ §3.3 acceptance tests → then Part 2 rows. The test1/test3
bisect images are now moot (keep or delete).

**Addendum 6 (2026-12-16): 205p1r flashed — BOOTS, adb works,
§3.3 acceptance PASS.** The corrected-pipeline firmware boots
normally, S89adb gives shell access (`adb devices` sees it),
and the live acceptance run (spec §3.3) validated the kernel
hunks on hardware:

- **H1 IIR ladder** ✅ — reg7 reads: 70k → `0xE6` (bits [2:1]=3),
  60k → `0xE4` (=2), 47k → `0xE0` (=0); value 13 ignored (no
  write, no mute — stock behavior, as designed).
- **H3 DPLL Off** ✅ — value 0 accepted; electrically it *is*
  DPLL-off for PCM → silence (expected; a diagnostic/DSD
  setting, not a listening one). 1/5 resume audio.
- **H5 cold default** ✅ — reg12 = `0x1A` (A2l: DPLL 1).
- **H2 folds** ✅ — reg13: write 0x20 → reads `0x20` (other
  bits cleared = verbatim [7:5] fold, [4:0] preserved);
  write 0xE0 → `0xE0`. reg7: 0xE0|0x06 → `0xE6` (shape
  preserved).
- **UI regression** ✅ — NOS via picker and the shipped IIR row
  work unchanged with the new kernel.
- **H4 readback** ✅ — confirmed later via adb:
  `cget 'ES9038_PRO Set Dpll'` → `values=1` (true last-set
  value via the 0x8058b568 global).
- **S92 first-boot** ✅ — boot.log shows the full chain:
  "mod version 43 installed", "player start (preload, mode 7)",
  "init reached S95" at up=5–6 s.
- Remaining to confirm: the cold-boot reg13=0xE0 read, and
  suspend/resume + rate-change coherence (expected to pass —
  resume burst re-writes the cache).

Firmware set: `update_205p1.upt` (broken, deleted from the
tree), test images (deleted), `update_205p1r.upt` staged via
LFS; `.gitattributes` cleaned to the single `*.upt` rule.
Next: Part 2 (the .so rows in `libdpsmod_trace.c`, spec
§2.1–2.6) on the now-proven pipeline, then C1-S.

**Addendum 7 (2026-12-16): Part 2 IMPLEMENTED — `update_205.upt`
built.** Spec §2.1–2.6 drafted into
`libdpsmod_trace.c` (335 insertions / 47 deletions, all
clone-of-proven-pattern edits; VER 42→43 in the .so):

- §2.1 IIR 4-state: `iir_lbl[4]` (+60/70 kHz), state clamp 0..3,
  cycle worker `(state+1)&3` → `amixer cset 9+v`, boot reapply
  `v<<1`, readback window generalized.
- §2.2 plumbing: **spec off-by-one corrected** — 14 rows
  (stock 0..8 + rows 9..13), so `tr_wrap_cnt`→14, click bound
  `sltiu v1,s0,14` = `0x2e03000e` (the spec's "13" would have
  left row 13 undispatchable), tables `[14]`, `tr_create`
  handler install generalized to every row ≥ 9 (debug dump
  gated), unified `row_enter_dispatch` behind all three ENTER
  paths (widget record / wrapped interceptor / LV tail).
- §2.3 DPLL picker: the v12 picker parameterized into
  `picker_inst_t` instances — filter (row 1) + DPLL (row 10,
  `{15,10,5,1,Off}` → `amixer cset '…Set Dpll'`, state file
  `/data/mod/dpll`, absent = 1); close restores the opener row.
- §2.4 reg-13 rows 11–13 (Jitter/Dither/THD): cycle workers via
  one composed byte through es9038_test (`reg13_apply`:
  `(dith?0:0x80)|(thd?0:0x40)|(jit?0x20:0)`, defaults compose
  to 0xE0; correct disable-bit polarity), 300 ms debounce,
  live title updates.
- §2.5 reapply: filter → IIR → DPLL (only if the state file
  exists) → reg-13 (only if any of the three exist).
- §2.6: .so VER 43; **S92 VER 44** in the image (43 already
  shipped on the device via 205p1r).

Verification: compiles clean with the byte-identical toolchain
(`zig cc … -Os -shared -fPIC -s`, 26,504 B); all 14 UTF-16 row
labels present in the binary; the four new row stubs
(case10..13, patched-worker + gp-restore + exit-epilogue shape)
resolve; no dangling references. Rootfs: `-k` pipeline +
explicit all-root fakeroot chown — **mode histogram identical
to the booting 204 image plus exactly one 0755 file (S89adb),
all 1278 inodes uid/gid 0**; `update_205.upt`
(46,360,576 B, md5 `0eaf827a39443aaad64d8dacef3d746a`) =
part-1 kernel + this .so + S92 44 + S89adb, ISO members
byte-verified.

**Addendum 8 (2026-12-16): v205 FLASHED — the settings layer is
live end-to-end.** User report: `update_205.upt` flashed
cleanly, all four new rows render and toggle correctly (IIR
cycle, DPLL picker, Jitter/Dither/THD). Two behaviors
confirmed as designed: (a) the reg-13 rows cause **no mute
pause** — they apply as single i2c writes via es9038_test (only
the IIR row rides the cset/cave mute discipline); (b) DPLL
Off = silence with playback continuing (serial-audio DPLL
disabled for PCM — no recovered clock; the diagnostic entry,
restores instantly on 1/5/10/15). adb verification recipe
(reg-13 composed-byte table: 0xE0 default / 0xC0 jit-off /
0x60 dith-on / 0xA0 thd-on / 0x20 all-on; reg12 upper nibble =
the DPLL pick) — same live-read idiom as §3.3. Remaining
open: suspend/resume + rate-change coherence with settings
applied, then C1-S (spec §1.1–1.4, `build_c1_upt.py` +
45-word table) and the commit round.

**What v205p1 is for** (pending the bisect): validating the kernel
hunks on the 1.3-clock base before any .so work; then the §3.3
acceptance tests via `adb shell` (each new state audible live
while a track plays); cold-boot behavior changes by design
(DPLL 15→1, reg13 0xC0→0xE0 vs 204). Existing UI is
byte-identical to shipped 204 and keeps working (reg-7 fold
semantics unchanged; the IIR row's 0/1 state files stay valid).
The C1-S twin (same hunks, 45-word table, spec §1.1–1.4) builds
via `build_c1_upt.py` after this validation.

**Addendum 9 (2026-12-16): the DSD-Gain dialog decoded — scale
dialogs shipped; `update_13_205.upt` + `update_11_205.upt` BUILT.**
User request: both IIR Bandwidth and DPLL Bandwidth get "the
DSD Gain picker style (a scale with values)", plus the two-firmware
set (11_205 = 1.1 clock, 13_205 = 1.3 clock). The stock mechanism,
decoded to the instruction/asset level this session:

- The DSD Gain "scale" = `lg_adjust_dialog_create` @0x4730e0
  (opened by the play-set key router 0x4a6d20's case table
  @0x695294: case 2 → DSD gain (type 1), case 8 → Channel Balance
  (type 0), case 4 → the Equaliser activity). The creator:
  `lg_create_object(8, "lg_dialog_msg" @0x680c6c)`; build/close
  callbacks stored at dlg+0x7c/+0x80 via vtable +0x70 (0x478b80);
  a 0x88-byte struct at dlg+0x48 (+0x80 = type → per-type thumb
  image/tick-x-table/sysdata key, +0x84 = step count: 21/7/6);
  the +0x5c vtable call (0x478e20) = full open — `lg_dialog_init`
  child window on the activity's window (geometry (0, 0xd2,
  0x140, 0xf0) — the bottom strip), frame views (bg image 0x17),
  then the build callback runs INSIDE it; +0x74 (0x478dc0) =
  `lg_view_set_key_listen(content, fn)`; +0x78 (0x478d60) = the
  ring listener; `lg_dialog_set_timeout(dlg, 3000)` = idle
  auto-close.
- The build (0x472d20): content bg = `adjust\bg.png` (id 0xc3);
  ONE bar imageview at (0,0) with the type's 320x30 scale image
  (type 1 = `dsd_scale.png` — the ticks AND the value text
  ("0dB…") are drawn INTO the PNG; pixel-dumped to confirm);
  N 8x10 pointer imageviews (`adjust\pointer.png` = id 0xc9) at
  x = tick_x−3 (type-1 tick table @0x686c10: 0x38+40i, matching
  the PNG's ticks at image x=59+40i), y=5; a value-label
  TEXTVIEW (class "lg_textview" @0x680664, bg image id 0x91 =
  `playing\menu\list_play1.png`) at (5,5,44,20), text set via
  its +0x74 slot with UTF-16.
- Key handler (0x472a60, gets (dlg, event)): release-phase
  ENTER/0x1000/0x2000/RETURN → `(*(dlg+0x40))(dlg)` (the default
  close 0x476fa0 — flags it; the list manager tears it down and
  calls the close callback 0x472c80, which frees the struct and
  RESTARTS the activity to repaint); PREV/NEXT (4/8) → the move
  0x4725a0; phases 3/4 (repeat) also move.
- Move (0x4725a0, per type): read sysdata (type 1 = key 0x35),
  clamp, `lg_system_data_set`, apply live
  (`system_if_set_dsd_gain`), then the pointer-visibility update
  0x472160 — show ptr[cur−1] + ptr[cur+1], HIDE ptr[cur]: steady
  state = all pointers visible EXCEPT the current step (the
  current shows the bar's own thin tick — the "notch"), then the
  label update 0x4723e0 ("+%ddB" via `lg_bytes_to_unicode`), then
  timeout reset.
- Image-id → path: `lg_image_load(id)` → `lg_get_res_str` (0x41e020)
  = the string table @0x729344 (stride 0x108, ids 0..0xca, prefix
  `z:\litegui\themeN\`); **but `lg_image_load` (0x45e5e0) also has
  a PATH mode** — the clone loads its own files by path, zero
  table edits.

**The .so clone** (`libdpsmod_trace.c` "settings v1.1" block,
VER 44): same dialog class, same slots, same images/geometry,
our data — step counts 4 (IIR) / 5 (DPLL), our own bar PNGs
`iir_scale.png` (ticks 59/139/219/299, values 47.44/50/60/70)
and `dpll_scale.png` (ticks 59/119/179/239/299, 15/10/5/1/Off),
derived from `dsd_scale.png` by `mod/gen_scale_pngs.py` (left
bracket/track block copied verbatim; canvas/tan-line/tick/text
colors from the stock pixels); our state files + apply paths;
NO sysdata writes; close refreshes the row title via the proven
`TR_GET_CHILD`/`orig_tv` idiom instead of stock's activity
restart (which would lose the v12 adapter poke). Guards: the
opening ENTER's release swallowed (v12.3 lesson, 400 ms),
`lv_passthru` returns handled while the dialog owns the screen,
400 ms open debounce, fallback to the old cycle/picker on any
open failure. `row_enter_dispatch` cases 9/10 now open the
scales. Zero binary patches — everything is direct calls.

**Firmware pair** (both 46,360,576 B, ISO members byte-verified,
rootfs identical — mode histogram = 204 + 1×0755 (S89adb) +
2×0644 (the scale PNGs), all 1280 inodes root:root; S92 VER 45
→ first boot resets /data/mod):

- **`update_13_205.upt`** (md5 `2cfb06e90abb949dee792fcc707a1421`):
  the proven part-1 1.3-clock kernel (uimage_205p1) + the new
  rootfs. The direct successor of update_205.
- **`update_11_205.upt`** (md5 `18e3f9ec827cc4b1b927c23503704dfb`):
  the C1 1.1-clock kernel (rebuilt via `build_c1_upt.py`, all
  audits green, kernel md5 f9e7e7df…) + the 45-word settings
  table applied by the new `build_c1s_upt.py` (verify-then-write
  per word, audit: 0 stray diffs vs the C1 kernel outside the 5
  declared settings spans) + the same rootfs. H1 ladder rewrite
  in place, H2 MERGE13 @0x803d5e80 + hook repoint, H3 DPLL-Off
  word, H4 readback get — the fragment ends exactly at the
  0x803d5f00 scratch byte, as spec'd.

The 11_205 kernel differs from 13_205's ONLY in the clock
machinery (C1's FPGA image/transplants/redirects + the settings
table's addresses); the UI is identical. adb verification per
§3.3 unchanged; the scale dialogs are additionally verifiable by
watching reg7/reg12 via `$T` while stepping the scales.

## V10. Open items / next steps

- [x] Codec driver map + control table (V5-V9)
- [x] HBC campaign: silicon identity, blobs, command protocols, rate
      tables, enable choreography, capability deltas (V11)
- [x] Identify the FPGA from the bitstream (V12): **Gowin GW1N-1**
      (IDCODE `0x0900281b`, "GW1N" magic; apicula's
      `doc/commandstructure.md` lists that IDCODE as GW1N-1). Both
      images decoded to netlists via apycula (`gowin_unpack -d GW1N-1`);
      V1.3 adds an rPLL (VCO = 16x ref) that V1.1/V1.2 don't have.
- [x] Confirm the JTAG lane ran on the real device: user grepped the
      workstation's `dps-l2/es9038log/` corpus — `hbc3000 id code:0x900281b`
      appears throughout (all firmware sessions log the GW1N-1 ID read),
      and `hbc2500_set_samplerate samplerate = 44100 spdif:disable` /
      `... 2822400 spdif:disable` match the decoded V1.3 print format
      (`[HBC3K] %s samplerate = %d spdif:%s`, spdif flag choosing the
      `enable`/`disable` string) — PCM 44.1k and one DSD64 (2.8224M)
      rate change observed. Lane + upload + rate-command path all live.
- [x] SoC-side deltas: **none that matter** (§V13) — AIC/I2S/PCM-DMA/
      CGU/GPIO-port paths are functionally identical between V1.1 and
      V1.3; the only sound-relevant deltas in the whole comparison are
      codec reg 7 (V1.2) and the HBC FPGA image + protocol (V1.3).
- [x] Deeper netlist work (V14): **V1.1's MCLK divider chain fully
      decoded and gate-level validated** — `MCLK = crystal/(code+1)` =
      128fs for all ten PCM rates, crystals pinned at 45.1584/49.152
      MHz, GT00 = 2× crystal from off-chip; per-rate pad table done.
      V1.3: rPLL decoded (`CLKOUT = 2×FCLKIN`, VCO 16×), 12-bit word
      fields decoded, and its rate table pins **MCLK = 256fs codec /
      512fs spdif / 8×fs DSD** (gate-validation of the ALU chains
      pending). The earlier "DSD DCK = crystal/16" claim is
      **retracted** (simulator artifact); see §V14.3. Clock-spine
      pad→BUFS pips remain apicula-undecodable (upstream gap).
      Remaining open bits are listed at the end of §V14.6.
- [x] V1.2 bisect: codec-side `set_input_source`/`Enable Spdif In`
      landed by V1.2 (§V6); the HBC FPGA image is **byte-identical
      V1.1↔V1.2** (tag `0x1c8e`, md5 `3e1c…`); the new image (tag
      `0xa66c`), 12-bit protocol, new tables and `0xC00`/`0x400`
      choreography are **V1.3-only**. The cache-write gate dance is
      identical in all three (§V7 correction).
- [x] V1.3 gate validation campaign (V16): **SSPI protocol, word→stage
      map, capture architecture, f7==4 bypass flag, and lane decode all
      sim-validated** (full-protocol model, all 13 words load
      correctly); kernel word format re-decoded from the sender
      (8-byte table entries, lane OR'd from a 6-way mode switch, seven
      tables incl. a firmware-internal **128fs variant at
      0x8041e3a4**); the R7C12→R7C14 cascaded machine measured with
      taps {÷1,2,4,8,16,32 of crystal} + the 2×-raw bypass on the top
      carry. **Full law validation blocked by netlist-recovery
      defects** — precisely characterized (V16.4): 3 functional comb
      loops repaired with evidence, 370 lost-clock DFFs, 4 lost
      carry-ins, f7 cone provably severed, generator banks frozen.
      Prerequisite for closure: an apycula fix for the local-mux pips.
- [x] Device-experiment plan staged (V17): A = jitter-eliminator
      re-enable (reg 13 → 0xE0, one I2C write); B1 = flashless ct3
      patch to 128fs (ten e7 bytes, values copied from the firmware's
      own 0x8041e3a4 table); B2 = 2-byte table-switch patch
      (`0x80353b14`); C = V1.1 transplant (deferred).
- [x] mmsota_report.md cross-check (V18): full read; their table
      contents + case mapping adopted (fixed my active-table error);
      my rPLL reading + dead-ops-struct finding kept (theirs wrong);
      corrected EXP addresses derived (V18.4).
- [x] **Experiment images built + verified** (V18.5):
      `dps-l2/firmware/custom/update_expA.upt`,
      `update_expB1.upt`, `update_expAB.upt` (V1.3 base),
      `update_expA_v11.upt` (V1.1 control) — verify-then-patch,
      ISO-repack audit, independent re-verification all green.
- [x] Report self-sufficiency pass (V19): orientation header, delta
      table with evidence tiers, prior-evidence section (customs
      reg-7 = 0x40 verified; V1.2 as a free IIR isolate), listening
      protocol + decision matrix, A2/A3 contingency register knobs,
      flash-verification recipe with md5 fingerprints, tool inventory
      (incl. the new `upt_audit.py` reproducibility tool); restored
      the V10 header lost in the V18 edit.
- [x] **Device-test round 1 executed** (V20.1): expB1/expAB half-speed
      (chain-pacing discovery, V20.2); expA ≈ flat **at stock max DPLL
      bandwidth** (V20.3 — not an exoneration); expA_v11 ≈ V1.1
      (control clean); V1.2 ≈ V1.1 + detail delta ⇒ IIR = minor detail
      knob, harshness ≈ clock chain; V1.3's "more details" ≈ the 50k
      IIR bit it shares with V1.2.
- [x] **Round-2 images built + verified** (V20.4): `update_expA2d.upt`,
      `update_expA2l.upt` (DPLL at datasheet-default / lowest
      bandwidth — the real phase-noise test), `update_expB3.upt`
      (B1 + `128fs_mode` — the M-256/M-IF discriminator and the
      sanctioned 128fs run).
- [x] **Device-test round 2 executed** (V21.1): **phase-noise mechanism
      CONFIRMED** (monotone improvement bw 15→5→1, no unlock at bw 1 —
      the 2-byte A2 patch is a validated mitigation); **M-IF
      CONFIRMED** (B3 still half-speeds → the V1.3 interface itself is
      FPGA-divider-paced; V1.1 = the datasheet's synchronous-128fs
      architecture); residual gap remains (A2l vs V1.1 on treble-heavy
      content).
- [x] **Round-3 images built + verified** (V21.3): `update_expA3L.upt`
      (A2l + dither/THD-comp per datasheet defaults),
      `update_expA2l47.upt` (A2l + V1.1's 47.44 kHz IIR — the
      "pleasant vs details" knob).
- [ ] User: round 3 per §V21.4 — A2l vs A3L vs A2l47 on the
      treble-heavy tracks; pick the keeper (a 2–3-byte permanent patch
      on stock V1.3).
- [x] **204 IIR audit** (§V22.1): reg-7 cache = 0x40 (47.44 kHz,
      V1.1's bit) on the live-writer path, dead-path immediates patched
      belt-and-braces, set_mute preserves it; the only other cache
      delta vs stock is reg 6 = 0x4e (dpsmod volume-ramp — intended).
- [x] **C1 built + verified** (§V22, rev 4): `update_c1.upt` — the 204
      base with the V1.1 FPGA image, tag check repointed (0xa66c→0x1c8e),
      V1.1's 9-bit spi_write + set_samplerate relocated into two
      mechanism-proven dead homes (v4: 0x80353a28 = V1.3's own dead
      set_samplerate body; 0x803d5d34 = the dpsmod-proven gap tail; 12
      word-remaps, tables+strings hosted in dead codec rodata), 3 callers
      redirected, V1.3's init words neutralized + flagged enable
      re-apply-only (v2), A2l registers on top, and a new builder
      invariant: no home may intersect a `__x_start..__x_end`
      runtime-patch reserve. Kernel diff vs 204 = 0 bytes outside
      declared spans; cluster read back via disassembly;
      Audio_Filter_stage1/2 + Audio_FIR_Init asserted stock;
      fingerprints §V22.5.
- [x] **C1 device round 1** (§V22.7/§V22.8): NOS selection hung v1/v2
      (IIR entries fine). Initial diagnosis (enable program_ram replay)
      was wrong — the real cause: the v1/v2 cluster overwrote the
      `Audio_Filter_stage1/2` bodies that the owner's dpsmod NOS entry
      calls via the stock `Audio_FIR_Init` trampoline (dpsmod decoded,
      §V22.8).
- [x] **C1 device round 2** (§V22.9): v3's cluster home sat inside the
      `__copy_page` uasm runtime-patch reserve → overwritten at boot →
      no rate word → playback frozen at 00:00 on every filter, NOS
      still applying, shutdown-after-play hang, flash crash. **C1 v4
      rebuilt**: split homes with mechanism-level deadness proofs +
      the kallsyms reserve guard.
- [x] User: **C1 v4 retest passed** (2026-12-14): playback clean on
      every filter, NOS applies exactly like 204's (the two-stage
      ~0.5 s gap, then normal sound), shutdown clean. **C1 v4 is the
      working base.** Remaining user-side: the listening round —
      C1 v4 vs V1.1 (transplant fidelity) and C1 v4 vs A2l47
      (register-identical clock-only A/B); plus the zero-build
      NOS-suspend/resume volatility test (personality resume hook?).
- [x] **Settings-surface deep dive + 204 filter-menu audit** (§V23):
      kernel control inventory (9 controls; Digital Filter amixer
      max was 15 all along), `Set Dpll` decoded (live, cache-coherent,
      no automatic stomper; Off = one kernel word), THD C2/C3 = real
      coefficient controls (regs 28–31, raw-write persistence
      caveat), the stock app's crossed linear/min-phase label table
      found + the mod's picker verified correct (8/8 datasheet-right,
      54/54 patch orig-words verified), §V22.8's FIR-table misdecode
      corrected (stock = designed 8-phase min-phase pulse; layout
      convention idx = position×8 + phase; vendor personality
      recoverable).
- [ ] **Settings layer v1** (spec §V23.7 + owner decisions → the
      user's dpsmod tree): IIR 60/70 kHz (values 11/12 + the row's
      4-state cycle), DPLL **picker** {15, 10, 5, 1, Off} (DSD-Gain
      style; the Off word is in; default 1), all three reg-13 rows
      (Jitter Elim / Dither / THD Enable) — write route still to
      lock (merge-cave recommended ≈64 B; new kcontrols ≈850 B needs
      C1 relocation), optional readback gets (Set Dpll ≈20 B), all
      with the IIR-row persistence/reapply pattern; ship on both
      bases (1.3-clock lineage + C1 rebuild). Then custom-FIR
      personalities (§V23.6 shrinks the probe plan to one
      confirmation image).
- [x] **Kernel space survey + proofs** (§V24): banner/toolchain
      identified (3.10.14, Ingenic 2015.02 gcc 4.7.2); scan tool
      built (`dps-l2/analysis/tools/deadspace_scan.py`);
      reference model completed (text-located pointer tables
      counted) → 224 zero-reference functions (~44.5 KB); per-gap
      proof done → **4 new clean rodata gaps (3,576 B)** + 5
      excluded as live; `sa2k_program`/`switch_report` proven dead
      (1,836 B); `es9038_test` decoded (write-only attr,
      `"<reg> [<hex val>]"`, raw writes = the merge-cave hook
      point, read-back via dmesg, no reg-range restriction);
      reg-37 FIR protocol pinned. **Proven-class space ≈ 6.3 KB**
      — the kcontrols route now fits; device-confirm each new
      region at first use.
- [x] **Host-machine research delegation, round 1** (§V25, results
      2026-12-15): Mission A done — no public HiBy source (GPL
      request = the only route; letter drafted; Cayin N3Pro as a
      second target), the exact Ingenic 2015.02 toolchain + all SDK
      kernel versions found (rebuild path now possible), HBC3000
      word layout independently confirmed by two open
      re-implementations, `sa_*`/`hbc*` traced to Ingenic's
      `idriver` smart-audio reference BSP, HiBy's own code localized
      to 9 clusters, all three kernel banners extracted (V1.1 =
      different engineer). Verified locally: banners ✓, rate-table
      decode ✓ 13/13, kallsyms all-text ✓, cluster addresses ✓.
- [ ] **Host round 2** (cheap, high value): HiBy R2 `r2.upt` →
      kallsyms diff vs the X30; full `idriver` OEM dump + hunt
      `hbc2500`/`hbc3000` sources (Ingenic git branches, gitee,
      other OEM dumps); hiby-modding's `sa_sound_switch`
      re-implementation to identify `sa2k_program`/`switch_report`;
      X1000 software manual's audio chapters. Plus: user sends the
      GPL request(s).
- [x] **Settings layer v1 spec** (§V26, 2026-12-15):
      `settings_v1_spec.md` — IIR 4-state ladder, reg-13 merge
      cave (MERGE13), DPLL Off word, Set Dpll readback get, A2l
      defaults; v205 patcher-source edits + the 45-word C1-S
      table (all originals verified against the C1 image) + the
      V1.1-stack port table; .so Part 2 rows (IIR 4-state, DPLL
      picker, 3 reg-13 toggles with corrected polarity labels);
      build/flash/acceptance-test plans. Patcher discrepancy
      resolved (patch_kernel.py = V1.1, v13 = V1.3/204 — encoder
      proof 0 mismatches); reg-13 polarity corrected from the
      datasheet; v12 .so source identified as missing from the
      repo (sync it).
- [x] **Build the two firmwares — DONE (2026-12-16)**:
      Part 1 + Part 2 applied, **`update_205.upt` flashed and
      device-validated** (all rows render and toggle; reg-13 rows
      mute-free by design; DPLL Off silences PCM by design —
      §V26 addenda 3–8), then **settings v1.1**: the DSD-Gain-style
      scale dialogs for IIR/DPLL + **`update_13_205.upt` (1.3 clock)
      and `update_11_205.upt` (C1 1.1 clock, the 45-word table)**
      built and byte-verified (§V26 addendum 9). Pending: flash +
      on-device validation of the two images.
- [ ] Open (low priority): lane-7 (this device's DSD lane) pad behavior
      in the V1.3 sim; the ÷12 tap (EXP-B1's 32k code) gate-level
      presence (frozen banks); scope capture of the SPI words + MCLK
      **and BCLK/LRCK** pins (mmsota §9, extended per V20.2 — now also
      the direct M-256/M-IF discriminator, and the definitive C1
      before/after record) if device-side confirmation is wanted.
