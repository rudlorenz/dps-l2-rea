# dps-l2-rea

Reverse-engineering workbench and homebrew firmware project for the
**Oriolus DPS-L2** portable audio player (HiBy "X30" hardware:
Ingenic X1000, MIPS32r2, ES9038PRO DAC).

Everything learned about the stock firmware lives in
**[`dps_l2_report.md`](dps_l2_report.md)** — the primary artifact of
this repository. Read its table of contents first; everything else is
tooling and material to reproduce or extend it.

## Layout

| path | contents |
|---|---|
| `dps_l2_report.md` | the master report: boot map (§12), ES9038PRO register semantics (§15.5), the litegui UI hacking guide (§19), the HBC clock-chip kernel map (§20) |
| `dps-l2/firmware/` | stock + custom firmware images (V1.1–V1.3, the `update_2` base, shipped builds) |
| `dps-l2/mod/` | **dpsmod** — the homebrew: `libdpsmod/` (the LD_PRELOAD mod + its sources), `patch_kernel_v13.py` (word-verified kernel patches), `repack_upt.py` (packaging), `overlay/` (init scripts) |
| `dps-l2/analysis/` | extracted artifacts, decompile exports, kernel symbol maps + extraction tools (gitignored) |
| `dps-l2/dpsmod/`, `dps-l2/sdcard-dpsmod/` | mirrors of the device's `/data/mod` state and logs |
| `pkgs/`, `modules/`, `flake.nix` | the Nix workbench (REA tooling) |
| `scripts/` | helper scripts (`.MIPS.abiflags` analysis-copy maker) |
| `AGENTS.md` | environment quirks, hard-won traps, the extraction ritual — read before working here |

## Getting started

```sh
git clone <url> && cd dps-l2-rea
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
currently shipping an IIR-bandwidth settings toggle and a
Music-Library-style Digital Filter picker, both verified on silicon.
Kernel-side changes ride code caves written by `patch_kernel_v13.py`,
which verifies every patched word against stock before writing.
Packages are rebuilt from the `update_2` base (stock V1.3 + the
cave-patched kernel) and flash from the SD card as `update.upt`.

## Ground rules

- **Never commit without explicit approval** — ask first, every time.
- `dps-l2/` is untracked by design, with exceptions:
  `dps-l2/firmware/` is tracked (Git LFS for `.upt` images),
  `dps-l2/analysis/` is gitignored — check `git status`, don't assume.

**Status:** `2.0.4` is the production firmware (md5 `ac37892d…`,
staged on the device's card). Active campaign: the v14 HBC2500
clock-lane port — report §20 for the full kernel map and the plan.
