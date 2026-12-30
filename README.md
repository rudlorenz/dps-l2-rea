# dps-l2-rea

Reverse-engineering workbench and homebrew firmware project for the
**Oriolus DPS-L2** portable audio player (HiBy "X30" hardware:
Ingenic X1000, MIPS32r2, ES9038PRO DAC).

Everything learned about the stock firmware lives in
**[`dps_l2_report.md`](dps_l2_report.md)** — the primary artifact of
this repository. Read its table of contents first; everything else is
tooling and material to reproduce or extend it. The campaign's
primary evidence records are preserved under
**[`docs/`](docs/)** (`sota_report.md`, `kernel_research.md`,
`kernel_research_results.md`, `mmsota_report.md`), and the
settings-firmware build spec lives at
**[`specs/settings_v1_spec.md`](specs/settings_v1_spec.md)**.


## Getting started

```sh
nix develop                 # provides git-lfs
git lfs install --local     # filters + hooks for this repo
git lfs pull                # fetch the firmware images
```

Cloning without `git-lfs` on `PATH` is fine: the firmware arrives as
pointer files and `git lfs pull` fixes it later.

## The workbench

```sh
nix develop              # REA + binwalk, unblob, rizin, yara, ubi_reader_*, objdump
nix develop .#ghidra     # adds Ghidra 12.2 + its JDK (deep decompilation)
```

REA is installed per machine: a fresh clone must re-run
`nix develop -c rea setup --client opencode --yes` once before the
workbench is usable — the checked-in client config points into the
local Nix store, so the REA tools will not answer on a new clone.

REA is registered per machine: `.opencode/opencode.json` pins absolute
`/nix/store` paths, so after cloning (and after every `flake.lock`
update) re-run:

```sh
OPENCODE_CONFIG=$PWD/.opencode/opencode.json nix develop -c rea setup --client opencode --yes
```

## dpsmod in one paragraph

Stock firmware is never modified on disk. A preload library
(`dps-l2/mod/libdpsmod/`, cross-compiled with `zig cc` for
`mipsel-linux-gnueabihf`) patches the running player in memory —
currently shipping a settings layer in the play-settings list:
a Digital Filter picker, IIR-bandwidth and DPLL-bandwidth scales
(stock DSD-Gain-style adjust dialogs), three ES9038PRO reg-13
toggles, all verified on silicon. Kernel-side changes ride code
caves written by `patch_kernel_v13.py`, which verifies every
patched word against stock before writing.

## Tests

`nix flake check` runs the regression wall:

- **The settings harness** ([`tests/scale_harness.c`](tests/scale_harness.c)):
  the real `libdpsmod_trace.c` under `qemu-mipsel` against a fake player
  framework — the scale dialogs, the settings rows, a register-level
  ES9038PRO model that executes the mod's generated chip scripts end to
  end, and the keymap runtime path.
- **The scrobbler semantics**
  ([`dps-l2/mod/scrobbler/host_test.sh`](dps-l2/mod/scrobbler/host_test.sh) +
  [`tests/scrobbler_qemu.sh`](tests/scrobbler_qemu.sh)): the daemon's full
  behavior on the host and under qemu, with unit fixtures for the tag and
  database parsers and an ASan+UBSan run of the whole battery.
- **The init scripts** ([`tests/init_scripts.sh`](tests/init_scripts.sh)):
  our S-scripts run unmodified under dash in a sandboxed root.
- **The FIR toolchain** ([`tests/fir_gen_check.py`](tests/fir_gen_check.py) +
  [`tests/fir_shell_check.py`](tests/fir_shell_check.py)): the embedded
  tables vs the generator (incl. the modeled dB response), and the emitted
  `fir.sh` executed under a real dash.
- **The image tools** ([`tests/repack_upt_test.py`](tests/repack_upt_test.py)):
  the ISO repack tool's unit battery.

Warning, shellcheck and static-analyzer gates cover all of the above
sources. `nix run .#scale-harness` prints the full framework-call log.

**Local** (the firmware images are Git LFS content, invisible to nix):
`nix develop -c bash tests/firmware_audit.sh` audits the built pair —
ISO integrity, the kernel pair, the rootfs delta, and both kernel
builders' reproducibility. `--rebuild` (under `nix develop .#fwbuild`)
additionally rebuilds the binaries and rootfs from source.

## The custom settings

The custom rows sit below the stock rows in the Playback Setting menu.
Choices persist in `/data/.dpsmod` (renamed from `/data/mod` in
build 206; S92 migrates the state on the first 206 boot) and are
re-applied at boot. With no saved state the device boots at the image
defaults.

### Custom settings rows

| Setting                    | Values                                                                        | What it is                                                                                                                                                  | How it may affect the sound                                                                                                                                                                                                                                                                 |
| -------------------------- | ----------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **IIR Bandwidth**          | **(50)** / 47.44 / 60 / 70 kHz                                                | cutoff of the 8×-oversampling IIR low-pass that follows the digital filter (ES9038PRO reg 7; fs-scaled — e.g. 51.6/54.4/65.6/76.2 kHz at 48 kHz), 18 dB/oct | the last filter before the modulator. Lower = less energy above the audible band and less imaging — 47.44 is the "V1.1 sound"; widening to 50 kHz was V1.2's *entire* reg-level sound delta (report §1); 60/70 keep more ultrasonic content                                                 |
| **DPLL Bandwidth**         | **(15)** / 10 / 5 / 1 / Off                                                   | lock bandwidth of the serial-audio input DPLL (reg 12; PCM only — DSD keeps its forced bandwidths)                                                          | lower = a narrower tracking loop = stronger rejection of incoming interface jitter, but it needs a cleaner transport to stay locked. 15 is the stock V1.3 value; **Off disables the DPLL — PCM goes silent while playback continues** (a deliberate diagnostic entry; DSD is unaffected)    |
| **Jitter Eliminator**      | On / **(Off)**                                                                | the ES9038PRO's serial-input jitter-elimination stage (reg 13 bit 5)                                                                                        | On adds the chip's jitter cleanup after the DPLL; Off passes interface jitter straight through to the modulator                                                                                                                                                                             |
| **Dither**                 | On / **(Off)**                                                                | delta-sigma modulator dither (reg 13 bit 7, active-low)                                                                                                     | On adds noise-shaped dither: a hair of noise for improved low-level linearity; Off is the chip default                                                                                                                                                                                      |
| **THD Compensation**       | On / **(Off)**                                                                | the chip's THD-compensation engine (reg 13 bit 6, active-low)                                                                                               | On reduces certain low-level modulator distortion components (ESS's THD+N measure); often heard as a slightly drier tonal character                                                                                                                                                         |
| **Filter Character** (206) | **(Standard)** / NOS Pulse / NOS Mild / NOS Soft / ZOH / Deep Soft / HiBy Ref | the ES9038PRO's programmable oversampling FIR with designed kernels (reg 37 route — the 206r4 kernel-table swap rides the stock NOS cave, §29.13; spec `fir_personality_spec.md`)                          | the leaky-hold family interpolates NOS (a narrow pulse, maximum imaging) toward ZOH (a smooth hold): Mild/Soft add one-pole smoothing of the NOS character, Deep Soft is the deepest safe-class kernel, HiBy Ref restores HiBy's own designed pulse. DSD bypasses the FIR — no effect there |
| **Scrobbler** (206)        | **(Off)** / On                                                                | the offline scrobbler's live toggle (daemon default-off, event-driven since 1.4)                                                                            | no audio effect; Off means no daemon, zero wakeups                                                                                                                                                                                                                                          |

The reg-13 rows write one composed byte and never mute — audio
keeps playing while they toggle. Changing IIR rides the stock
filter-apply path (a ~200 ms fade). DPLL and reg-13 state survive
suspend/resume and rate changes (re-applied from the kernel's
register cache).

### Digital Filters

ENTER opens the stock-style picker listing the seven
pre-programmed ES9038PRO oversampling filters plus dpsmod's NOS
entry. The shapes trade roll-off steepness (how much energy above
~20 kHz is let through) against time-domain ringing; minimum-phase
variants have no pre-ringing.

Stock firmware offers Fast Min-Phase and Slow Min-Phase filters, named as Fast Decay and Slow Decay.

| Filter             | Character                                                                                            |
| ------------------ | ---------------------------------------------------------------------------------------------------- |
| **Fast Min-Phase** | sharp cutoff, no pre-ringing, tight transients                                                       |
| **Slow Min-Phase** | gentle roll-off, no pre-ringing, softer treble edge                                                  |
| **Fast Linear**    | sharp cutoff, linear phase (symmetric impulse — has pre-ringing, the classic "digital filter" sound) |
| **Slow Linear**    | gentle roll-off, linear phase — the classic "slow" filter, slightly softened top                     |
| **Apodizing**      | suppresses pre-ringing and intersample-overs more than Fast Linear, slightly softer transients       |
| **Hybrid**         | ESS hybrid fast — a fast/slow compromise shape                                                       |
| **Brickwall**      | steepest passband edge / stopband rejection                                                          |
| **NOS**            | the raw, unshaped oversampling output                                                                |

Note on NOS: it bypasses the fixed filter shapes (reg 37 custom-FIR path). The IIR Bandwidth row still filters in this mode: with the shape gone, its cutoff *is* the frequency response.

You can find out more about digital filters in the ES9038PRO datasheet.

### Filter Characters

**Standard** is the stock sound. Every other entry uploads a designed 128-tap kernel into the
ES9038PRO's programmable oversampling FIR and engages it (the reg-37 route). 
A pick mutes only briefly and playback continues. The choice
persists and is re-applied at boot once playback starts. DSD bypasses
the FIR — no effect there — and the IIR Bandwidth row still filters behind every character.

| Character     | Description                                                                          |
| ------------- | ------------------------------------------------------------------------------------ |
| **Standard**  | disengages the custom FIR — the stock fast-shape filter sound                        |
| **NOS Pulse** | the narrowest kernel: maximum NOS character, the most imaging                        |
| **NOS Mild**  | NOS with one-pole smoothing — the rawness dialed back a step                         |
| **NOS Soft**  | softer still, the treble edge relaxed further                                        |
| **ZOH**       | uniform 7-phase hold — the classic staircase-DAC character                           |
| **Deep Soft** | linear-phase symmetric kernel, the smoothest top of the safe class (~−3 dB @ 20 kHz) |
| **HiBy Ref**  | HiBy's own designed minimum-phase pulse, restored                                    |

Design, measured droop/image numbers and the upload protocol:
[`specs/fir_personality_spec.md`](specs/fir_personality_spec.md).

## DPSMOD versions

### version 208 (the FIR_KTXN roll)

Current build: **208r1** (`.so` VER 56 / S92 VER 57 / `scrobbled` 1.7 /
`keymapd` 1.0 / About **2.1.0**).

New in 208: the kernel FIR ABI ships — the default-ABI flip (report
§36). BOTH clocks' kernels now carry the `FIR_KTXN` group: the
step-2 staging (the four loader repoints + the pristine-table copy
in the §27.3 gap — the kernel route's apply/revert source) and the
step-3 sysfs ABI (`fir_apply` / `fir_status` on the codec's i2c
kobject, ABI 1). The userspace auto-selects the kernel backend when
`fir_status` reports ABI 1 — and it is **byte-identical to the 207
pair's**: the `.so` stays VER 56, the scrobbler, the keymap daemon
and the UI moved nothing. S92 VER 57 is the on-device marker of the
kernel-changing pair and fires the one-time state reset (a clean
slate for the validation session). The roll surrenders the
byte-identical-kernel guarantee of the 205/206/207 pairs BY DESIGN
(§33.4): the audit's kernel gates are now the ktxn md5 pins + the
decompressed-payload composition reproducibility (sections E3/E4).

The 11-clock kernel needed a patcher port (§36.2): the C1 lineage
patched words the main patcher's stock sanity anchors pin, so
`--fir-ktxn-c1` applies ONLY the FIR_KTXN group on a fresh patch set
over the md5-pinned C1S base — every FIR_KTXN anchor site was
verified IDENTICAL in both lineages first (the port is tooling, not
new RE).

Firmware: `dps-l2/firmware/custom/update_13_208r1.upt` (md5
`58312a04f6e2d54c51cc482842603bbf`, 1.3 clock — the primary flash
target) and `update_11_208r1.upt` (md5
`05f513a197407e9e36816093c3927138`, 1.1 clock). Rolled three times
on the bench: round 2 fixed a pre-locked kernel mutex image (§36.5: the
3.10.14 `struct mutex` count must be 1, plus the entry-wrapper
arg-spill hardening) and still looped; round 3 (§36.6) found the
second boot killer by a device-side diagnostic ladder (D1 step-2
only boots / D2 no-gates loops / D3 i2c-wrapper-only boots / D4 the
one-word fix boots): the probe hook loaded its attr pointers as
`0x803E0060` — zeroed kernel memory — instead of the state block's
`0x803E0490`, and `sysfs_create_file` dereferenced the NULL name at
codec-probe time. Every instruction decoded correctly — only the
lui+addiu COMPOSITION was wrong, the class that now gates at two
layers (the patcher's emit-time audit + the decoded test gates).
Six feature-level sibling bugs (show formats, the store's
volume-save/REVERT sources, the register cache address ×2) rode
the same fix. Round 4 (§36.7, **208r1**) root-caused the two device
regressions on the owner's verbatim dmesg and fixed both with
one-liners: the store's CRC span is now **derived from
`dpsmod_fir_abi.h`** (the hand-typed 592 = 600−8 was computed
against a nonexistent 8-byte header and killed every apply with
`-EBADMSG`), and the shared exit stub **spills `v0`** across
`mutex_unlock` (the 3.10.14 unlock fastpath leaves `v0 = 1`, so
`set_es9038_test` reported one byte consumed and every writer
retried one byte at a time — re-parsing `"13 0xC0"` as `"3 0xC0"`
and writing the composed byte into the ES9038PRO's *reserved*
register 3, the one-channel toggle artifact). Both are gated now
(the header-derived contract gate + the word-exact stub gate, each
red-proved), and the review's gate-side items rode along (the
builder gate covers `build_208.sh`, the kept-record 207 builder
pins its own VER, the composition count is single-sourced as
`FIR_K_COMPOSE_N`, the ABI spec section matches the header again).
The 207 pair stays
tracked as the validated record — **the rollback for this session**
(same-image md5 reflash; the kernels and the userspace are both
proven on device). On-device validation markers: the codec's sysfs
dir gains `fir_apply` + `fir_status`; `cat fir_status` →
`abi=1, …`; a FIR pick's support line shows `fir_transport=kernel-abi1`;
a THD/jitter/dither toggle prints exactly ONE
`es9038_write write index:13,data:XX` line — no `index:3`
companion, no usage banners (§36.7's finding-2 confirmation).

### version 207 (the refactor pair flip)

Superseded by 208 (kept tracked as the validated record — the 208
session's rollback): **207** (`.so` VER 56 after the §35 re-roll /
S92 VER 56 / `scrobbled` 1.7 / `keymapd` 1.0 / About **2.1.0**).

New in 207: the `DPSMOD_RECONCILER`/`DPSMOD_UI_V2` seams are
**default-ON** — every audio write path (FIR/DF pickers, IIR/DPLL
scale rows, reg-13 toggles, the boot/edge machinery) rides the one
synchronous reconciler (byte-identical commands, commit-on-success,
the VER-54 coherence rules as reconciler properties); the structural
play-settings identification (no English-label match — localized UIs
work), the token-based scale swallow (a long ENTER hold can no longer
close a fresh dialog), the bounded-chunk HD reel (no 60-frame tick
stall, no mid-load leak), and the whole-binary **player fingerprint
gate** (the exact ELF size + sentinel words; on mismatch nothing is
patched, the stock player runs untouched). Also new: the uinput
**keymap daemon** (`/usr/bin/keymapd`, started by S92 before the
player, `nomapd` opts out, the `.so` hook remains the fallback), the
§7.2/§7.4 scrobbler sanitizers, and the fixed-font scale bars
(§33.6). The kernels are byte-identical to 206r4's (FIR_KTXN stays
default-off pending device validation).

The keymap pipeline is two halves with an explicit handoff: the
`keymapd` uinput daemon owns it while alive (it grabs the real
device and feeds the player its virtual one, the magic
`input_id` `0x4B4D:1`), and the `.so`'s read() hook is the
**fallback** — passive while the daemon lives, active again the
moment it dies (the daemon's marker is a live-held flock; a crash
releases it, a stale file can never keep the hook passive).

Firmware: `dps-l2/firmware/custom/update_13_207.upt` (md5
`e7b67fa0ad2d853819e6228729e13765`, 1.3 clock) and
`update_11_207.upt` (md5 `08d739f4436c0564ecdf0092527881b5`,
1.1 clock) — kernels byte-identical to the device-proven pair; the
206r4 pair stays tracked as the pre-refactor record (207's lineage
base). The 207 build
also dead-code-swept the retired v11.8 interceptor instrumentation
(report §34.5), and its pre-flash review round (§34.6) fixed the
scrobbler probe busy-spin, the keymap fallback's lockout hole, the
commit persist-retry, and staged the §8.1 shared-library script set
(boot-critical: S92 sources /usr/lib/dpsmod.sh unguarded).

Re-rolled after the first device round (report §35): a FIR pick with
playback STOPPED (the idle codec is unpowered and does not ACK) no
longer burns the apply sequence and dies — it parks as the pending
intent (`.so` VER 56): the row claims the pick, it persists across
reboots, and the first audio edge applies it automatically (report
§35.2, the round's finding 1).

### version 206

Superseded by 207 (kept tracked as the pre-refactor record):
**206r4** (`.so` VER 54 / S92 VER 55 / `scrobbled` 1.7).

New in 206: the FIR **Filter Character** picker (six personalities
incl. NOS), the **Scrobbler** row with the event-driven `scrobbled`
1.5 (watchdog-backed detection), the PREV-wrap fix, the
`/data/.dpsmod` state-dir rename (migrated on boot), and adb
default-off.

Fixed in the 206r2 rebuild (all pre-flash): the stuck mute on a FIR
pick during playback (the apply script now mutes the registers the
kernel's own restore writes), the FIR boot reapply (waits for the
codec rails, verifies engagement via the reg-37 readback), the NOS
marker on the Digital Filter row, the FIR data-byte register bug
(§29.10 — 206's personality uploads landed scrambled), and two
scrobbler edge fixes (automatic retry after a mounted SD write
failure; detection of same-change-counter DB replacements).

Fixed in the 206r3 rebuild (found by the 206r2 flash session): the FIR
boot-reapply loop re-applying the boot-time character every ~10 s of
playback (the reg-37 verify now parses the kernel's real no-padding
readback, the loop follows menu picks, cancels on Standard and bounds
its retries), factory reset now also resets the homebrew settings (the
new S38; the vendor wipe never saw dotfile state dirs), and the
absent-state defaults align to the stock image (IIR 50 kHz, DPLL 15,
Jitter Eliminator Off; every Digital Filter pick re-asserts the saved
IIR).

Fixed in the 206r4 rebuild (found by the 206r3 flash session, report
§29.13): the FIR personality apply now rides the kernel's own NOS
cave — the `.so` swaps its coefficient table into the kernel's rodata
via `/dev/mem` and fires `amixer cset …Digital Filter 8`, so a pick
applies in ~0.5–1 s with the kernel's full all-eight-reg volume mute
(the ~9 s test-node upload and its partial mute are gone); the
round-5 volume decode is corrected (every cave mutes and restores
all eight volume regs; the old 206 silence was the scrambled emit),
and the fallback script now mutes all eight regs. The stock DF→NOS
entry stays honest (the unity pulse is restored after each apply),
and the cache's reg-7 shape bits now sit at 000 while a character
is engaged (the true programmable-FIR position).

Re-rolled before the first flash after an external review (also
§29.13): FIR applies are serialized and the kernel-table swap is a
checked transaction (identity preflight, partial-write repair, a
dead-route latch); applies return real statuses and a menu pick
verifies the engagement (the saved Digital Filter shape is re-asserted
so the chip never silently sits at Fast Linear); Standard reconciles
the saved DF shape instead of leaving shape 000; the boot reapply
asserts the displayed DPLL 15 / reg-13 all-off defaults on every
fresh boot (the shipped kernels' cache defaults were the A2l set —
the rows used to lie until the first pick); `filt_apply` gained its
bounds guard and the DPLL scale dialog stopped leaking a bitmap per
open.

Re-rolled again after a SECOND review round (§29.13): the identity
check now refuses the exact STOCK kernel table (the HiBy Ref
personality is that table verbatim, so the round-1 allow-list
admitted an unpatched stock kernel); the FIR locking is fully
transactional and a failed pick rolls the firchar row back to what
actually plays; Standard's disengage is verified; a dirty kernel
table is a persistent self-healing state that gates every NOS-cave
path to the raw script; the boot give-up reconciles the saved shape
and an early FIR pick survives the t+6 boot cset; `fir.sh` is
fail-fast (`set -e`); `scrobbled` 1.7 fixes a reproduced ~100% CPU
busy-spin while a track was pending (indefinite after a pause), the
near-threshold 1 ms poll storm, the probe window blocked while
stalled, and the stalled active-cadence.

Re-rolled once more after a THIRD review round (§29.13): a failed
pick is state-aware — the reconcile re-reads reg 37 and an
engaged previous character is KEPT (the old stock-shape reconcile
disengaged it); a failed boot apply reconciles at the first failed
edge, not only at give-up; the kernel-table gate arms on identity
refusal/read failure too, persists to `/data/.dpsmod/kmemgate`
across player restarts, never blind-writes an untrusted table,
and the restore/repair loops are read-back-verified; the boot
give-up hands the chip to a mid-window pick, the t+6 guard also
protects an early Digital Filter pick, and the IIR/DPLL/reg-13/
scale rows commit their state only after a successful apply. The
scrobbler's STALL resume-discard was accepted as-is (the owner's
call — a resumed interval inside the 30 s idle-tick window is
lost; `scrobbled` stays 1.7).

Firmware: `dps-l2/firmware/custom/update_13_206r4.upt` (md5
`2e4eabcaf59f9e658ec47003340d2dbd`, 1.3 clock) and
`update_11_206r4.upt` (md5 `b06850bda0bf6e4a86d3373e117b24b8`,
1.1 clock) — kernels byte-identical to the device-proven 205 pair.
