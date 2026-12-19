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
| **IIR Bandwidth**          | **(47.44)** / 50 / 60 / 70 kHz                                                | cutoff of the 8×-oversampling IIR low-pass that follows the digital filter (ES9038PRO reg 7; fs-scaled — e.g. 51.6/54.4/65.6/76.2 kHz at 48 kHz), 18 dB/oct | the last filter before the modulator. Lower = less energy above the audible band and less imaging — 47.44 is the "V1.1 sound"; widening to 50 kHz was V1.2's *entire* reg-level sound delta (report §1); 60/70 keep more ultrasonic content                                                 |
| **DPLL Bandwidth**         | 15 / 10 / 5 / **(1)** / Off                                                   | lock bandwidth of the serial-audio input DPLL (reg 12; PCM only — DSD keeps its forced bandwidths)                                                          | lower = a narrower tracking loop = stronger rejection of incoming interface jitter, but it needs a cleaner transport to stay locked. 15 is the stock V1.3 value; **Off disables the DPLL — PCM goes silent while playback continues** (a deliberate diagnostic entry; DSD is unaffected)    |
| **Jitter Eliminator**      | **(On)** / Off                                                                | the ES9038PRO's serial-input jitter-elimination stage (reg 13 bit 5)                                                                                        | On adds the chip's jitter cleanup after the DPLL; Off passes interface jitter straight through to the modulator                                                                                                                                                                             |
| **Dither**                 | On / **(Off)**                                                                | delta-sigma modulator dither (reg 13 bit 7, active-low)                                                                                                     | On adds noise-shaped dither: a hair of noise for improved low-level linearity; Off is the chip default                                                                                                                                                                                      |
| **THD Compensation**       | On / **(Off)**                                                                | the chip's THD-compensation engine (reg 13 bit 6, active-low)                                                                                               | On reduces certain low-level modulator distortion components (ESS's THD+N measure); often heard as a slightly drier tonal character                                                                                                                                                         |
| **Filter Character** (206) | **(Standard)** / NOS Pulse / NOS Mild / NOS Soft / ZOH / Deep Soft / HiBy Ref | the ES9038PRO's programmable oversampling FIR with designed kernels (reg 37 route, userspace push; spec `fir_personality_spec.md`)                          | the leaky-hold family interpolates NOS (a narrow pulse, maximum imaging) toward ZOH (a smooth hold): Mild/Soft add one-pole smoothing of the NOS character, Deep Soft is the deepest safe-class kernel, HiBy Ref restores HiBy's own designed pulse. DSD bypasses the FIR — no effect there |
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

### version 206

Current build: **206r3** (`.so` VER 50 / S92 VER 51 / `scrobbled` 1.5).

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

Firmware: `dps-l2/firmware/custom/update_13_206r3.upt` (md5
`7ad4267176b6d49bf0b90fc2461ce311`, 1.3 clock) and
`update_11_206r3.upt` (md5 `915e9a63fff55340a06bf88ea58ec40a`,
1.1 clock) — kernels byte-identical to the device-proven 205 pair.
