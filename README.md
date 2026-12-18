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

`nix flake check` runs regression gates:

- **The settings harness**: [`tests/scale_harness.c`](tests/scale_harness.c)
  compiles the real `libdpsmod_trace.c` into a static MIPS binary and
  drives fake frameworks mapped at the real `hiby_player` addresses
  under `qemu-mipsel`: the scale dialogs, the play-settings list
  identity/rebuild contract and the build-206 rows end to end. Both gates
  cover every future change to the settings block.

- **The scrobbler semantics**:
  [`dps-l2/mod/scrobbler/host_test.sh`](dps-l2/mod/scrobbler/host_test.sh)
  runs `scrobbled` 1.4 on the host against a real SQLite DB and a fake
  interrupt file: the inotify event path, the fixed 30 s rule, early
  abandonment (no entry, no `S` line), pause accounting, the polling
  fallback, and greps proving the removed 1.3 clock machinery stays
  gone (report §29.8).

`nix run .#scale-harness` prints the full framework-call log.

## The custom settings

The custom rows sit below the stock rows in the Playback Setting menu.
Choices persist in `/data/.dpsmod` (renamed from `/data/mod` in
build 206; S92 migrates the state on the first 206 boot) and are
re-applied at boot. With no saved state the device boots at the image
defaults.

### Custom settings rows

| Setting | Values | What it is | How it may affect the sound |
|---|---|---|---|
| **IIR Bandwidth** | **(47.44)** / 50 / 60 / 70 kHz | cutoff of the 8×-oversampling IIR low-pass that follows the digital filter (ES9038PRO reg 7; fs-scaled — e.g. 51.6/54.4/65.6/76.2 kHz at 48 kHz), 18 dB/oct | the last filter before the modulator. Lower = less energy above the audible band and less imaging — 47.44 is the "V1.1 sound"; widening to 50 kHz was V1.2's *entire* reg-level sound delta (report §1); 60/70 keep more ultrasonic content |
| **DPLL Bandwidth** | 15 / 10 / 5 / **(1)** / Off | lock bandwidth of the serial-audio input DPLL (reg 12; PCM only — DSD keeps its forced bandwidths) | lower = a narrower tracking loop = stronger rejection of incoming interface jitter, but it needs a cleaner transport to stay locked. 15 is the stock V1.3 value; **Off disables the DPLL — PCM goes silent while playback continues** (a deliberate diagnostic entry; DSD is unaffected) |
| **Jitter Eliminator** | **(On)** / Off | the ES9038PRO's serial-input jitter-elimination stage (reg 13 bit 5) | On adds the chip's jitter cleanup after the DPLL; Off passes interface jitter straight through to the modulator |
| **Dither** | On / **(Off)** | delta-sigma modulator dither (reg 13 bit 7, active-low) | On adds noise-shaped dither: a hair of noise for improved low-level linearity; Off is the chip default |
| **THD Compensation** | On / **(Off)** | the chip's THD-compensation engine (reg 13 bit 6, active-low) | On reduces certain low-level modulator distortion components (ESS's THD+N measure); often heard as a slightly drier tonal character |
| **Filter Character** (206) | **(Standard)** / NOS Pulse / NOS Mild / NOS Soft / ZOH / Deep Soft / HiBy Ref | the ES9038PRO's programmable oversampling FIR with designed kernels (reg 37 route, userspace push; spec `fir_personality_spec.md`) | the leaky-hold family interpolates NOS (a narrow pulse, maximum imaging) toward ZOH (a smooth hold): Mild/Soft add one-pole smoothing of the NOS character, Deep Soft is the deepest safe-class kernel, HiBy Ref restores HiBy's own designed pulse. DSD bypasses the FIR — no effect there |
| **Scrobbler** (206) | **(Off)** / On | the offline scrobbler's live toggle (daemon default-off, event-driven since 1.4) | no audio effect; Off means no daemon, zero wakeups |

The reg-13 rows write one composed byte and never mute — audio
keeps playing while they toggle. Changing IIR rides the stock
filter-apply path (a ~200 ms fade). DPLL and reg-13 state survive
suspend/resume and rate changes (re-applied from the kernel's
register cache).

### Digital Filter (row 1 — stock control, dpsmod's picker)

ENTER opens the stock-style picker listing the seven
pre-programmed ES9038PRO oversampling filters plus dpsmod's NOS
entry. The shapes trade roll-off steepness (how much energy above
~20 kHz is let through) against time-domain ringing; minimum-phase
variants have no pre-ringing.

Stock firmware offers Fast Min-Phase and Slow Min-Phase filters, named as Fast Decay and Slow Decay.

| Filter | Character |
|---|---|
| **Fast Min-Phase** | sharp cutoff, no pre-ringing, tight transients |
| **Slow Min-Phase** | gentle roll-off, no pre-ringing, softer treble edge |
| **Fast Linear** | sharp cutoff, linear phase (symmetric impulse — has pre-ringing, the classic "digital filter" sound) |
| **Slow Linear** | gentle roll-off, linear phase — the classic "slow" filter, slightly softened top |
| **Apodizing** | suppresses pre-ringing and intersample-overs more than Fast Linear, slightly softer transients |
| **Hybrid** | ESS hybrid fast — a fast/slow compromise shape |
| **Brickwall** | steepest passband edge / stopband rejection |
| **NOS** | dpsmod's eighth entry: bypasses the fixed filter shapes (reg 37 custom-FIR path) — the raw, unshaped oversampling output. The IIR Bandwidth row still filters in this mode: with the shape gone, its cutoff *is* the frequency response |

You can find out more about digital filters in the ES9038PRO datasheet.
