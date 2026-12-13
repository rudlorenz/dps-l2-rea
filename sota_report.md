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

**Reading map.** Codec-side re-verification: V2–V9. Companion-chip
campaign: V11–V13. Gate-level clock decode: V14–V16. Experiment plan:
V17; cross-check, corrections and build: V18. **Final synthesis,
protocol, verification, reproduction: V19.** Running checklist: V10
(kept at the end by convention; numbering otherwise follows work
order).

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
| `Audio_Filter_stage1/2` | `0x8034bfd4`/`0x8034c128` | `0x8034bfa4`/`0x8034c0f8` | custom-FIR RAM loaders — **dead code** (V8) |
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

So if the IIR revert alone did not fix the perceived "rough / loud /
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
```

| tool (all `dps-l2/analysis/tools/`) | role |
|---|---|
| `build_exp_upt.py` | builds the four images; patch specs + ISO/uImage/UPDATE.TXT surgery + audit (§V18.5) |
| `upt_audit.py` | re-runs the §V18 proofs; audits/decodes images (§V19.5) |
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
- [ ] User: flash + listen per the §V19.3 protocol (stock V1.3
      re-anchor → expA → expB1 → expAB → expA_v11, ending on stock
      V1.1; plus the zero-flash V1.2 listen as the IIR isolate);
      revert = stock images. Report findings for interpretation.
- [ ] Open (low priority): lane-7 (this device's DSD lane) pad behavior
      in the V1.3 sim; the ÷12 tap (EXP-B1's 32k code) gate-level
      presence (frozen banks); scope capture of the SPI words + MCLK
      pin per mmsota §9 / V17 if device-side confirmation is wanted.
