# AGENTS.md

Oriolus DPS-L2 (HiBy "X30", Ingenic X1000 / MIPS32r2, ES9038PRO)
firmware-analysis workbench, plus the "dpsmod" homebrew project.
**Findings live in `dps_l2_report.md`** — read its TOC first; this
file is environment only. `docs/` holds the preserved evidence
records (`sota_report.md`, `kernel_research.md`,
`kernel_research_results.md`, `mmsota_report.md`) — read-only
history; new findings go into the report itself. `specs/` holds the
build specs (`settings_v1_spec.md`). `dps-l2/` holds firmware
images, extracted artifacts, mod sources and device log mirrors.

## Rules

- **Never commit without explicit approval.** Ask first, every time,
  including for files under `dps-l2/`.
- New firmware images go in `dps-l2/firmware/custom/` (e.g.
  `update_<version>.upt`). Tracked there: the current pair, the 205
  pair (the campaign lineage base the audit's rootfs delta is
  measured against + the C1 chain's output), and the vendor 204
  base (the C1 builder's input) — superseded pairs are untracked
  once their round ships (the report is the record).
- `dps-l2/` is mostly untracked by design, with tracked exceptions:
  `dps-l2/firmware/` (Git LFS for `.upt` images) and `dps-l2/mod/`
  (the dpsmod sources and build flow); `dps-l2/analysis/` is
  gitignored, as are the mod build outputs (`dps-l2/mod/out/`,
  `dps-l2/mod/scrobbler/out/`, `__pycache__/`). Other exceptions can
  exist per file (e.g. the ESS datasheet PDF) — check `git status`
  rather than assuming `?? dps-l2/` is correct.
- Nix flakes see only git-tracked files: `git add` new nix files
  before evaluating.
- **After a `flake.lock` bump, store paths change — re-run
  `OPENCODE_CONFIG=$PWD/.opencode/opencode.json nix develop -c rea setup --client opencode --yes`**
- **`nix flake check` runs the test wall**
  (`tests/scale_harness.c` under `qemu-mipsel`, via
  `modules/tests.nix`): the scale-dialog regression harness **with
  the fake-ES9038PRO model** (the mod's `sh()` scripts execute in
  full and their chip-level end state is asserted — report §29.9/
  §29.10; the readback model uses the DEVICE-captured no-padding
  format since §29.12, plus the boot-reapply step scenarios:
  adopt-a-pick / cancel-on-Standard / the bounded retry budget —
  and the keymap read() translation + SD-recheck runtime
  scenario, §29.11), the init-script battery (`tests/init_scripts.sh` —
  S38/S92/S93/S89adb/S95/hiby_player.sh unmodified in a rebased sandbox
  root; the battery derives S92's VER from the script itself), the
  generator golden check (`tests/fir_gen_check.py`,
  including the dB response model vs the spec table), the
  **real-shell fir.sh gate** (`tests/fir_shell_check.py`,
  `checks.fir-shell`: the emitted scripts run under real dash against
  a FIFO node), the **repack_upt.py unit battery**
  (`checks.repack-upt`), the scrobbler host/unit battery, and the
  MIPS/qemu scrobbler gate (`tests/scrobbler_qemu.sh`,
  `checks.scrobbler-mips`). Run it after touching
  `libdpsmod_trace.c`'s settings block **or its FIR emit** (a
  slot-call bug of the 2026-12-16 crash class fails the check; the
  §29.10 byte-register class is caught by the fake chip + the
  golden check; the §29.12 readback-literal class is caught by the
  fake chip's device-format strings).
- **Firmware images are LFS content — invisible to nix**: the
  shipped-pair audit is a LOCAL script,
  `nix develop -c bash tests/firmware_audit.sh` (ISO integrity,
  the kernel pair's byte-identity, the rootfs delta, the patcher
  reproducibility, and the C1 11-kernel builder reproducibility
  from the tracked `dps-l2/mod/` scripts). `--rebuild` (run under
  `nix develop .#fwbuild`) additionally rebuilds the `.so` and
  `scrobbled` from source — byte-compare vs the md5 ledger — and
  the full rootfs from the flashed-206 extraction, gated as a
  tree compare (mkfs.ubifs embeds a build-time-derived superblock
  sequence number, so SYSTEM.UBI bytes are NOT reproducible).
  A rebuild must re-run it and update its md5
  ledger at the top of the script (plus the report's §30.2).

## Shells

- **All nix invocations on this machine must pass
  `--accept-flake-config`** (e.g. `nix develop --accept-flake-config
  .#ghidra`): the global substituters are unreachable from this
  network and evals hang without the flake's Yandex-mirror
  substituter applied.
- `nix develop` — REA workbench: rea, binwalk, unblob, rizin, yara,
  objdump, `ubireader_*`
- `nix develop .#ghidra` — adds Ghidra 12.2 + its JDK (deep decompile)
- `nix develop .#fwbuild` — the dpsmod build environment: zig
  (mipsel cross via `zig cc`), mkfs.ubifs, python3+fontTools+Pillow;
  builds `libdpsmod.so`, scrobbled and the full update image
  (`dps-l2/mod/build_v13.sh` flow)

Files an agent may touch: `pkgs/rea-agents.nix` (REA from the npm
tarball; update = bump version+hash, rebuild, re-copy the skill into
`.opencode/skills/`, re-run setup), `pkgs/ubi-reader.nix`,
`scripts/add-mips-abiflags.py` — makes `.MIPS.abiflags` **analysis
copies** (originals untouched; fp-abi from `readelf -A`), required for
REA's Ghidra MIPS lane. The vendored skill is served from
`.opencode/skills/`; setup's `~/.agents` copy is bookkeeping — leave it.

## Traps (learned the hard way)

- `ubireader_extract_files` **drops file modes/ownership unless
  `-k`** (which needs root or fakeroot). A rootfs repacked from a
  plain extraction has *no executable files* — busybox init can't
  run `/etc/init.d/rcS` and the device boot-loops into the
  updater, reflashing forever. Extract with
  `fakeroot -s STATE -- ubireader_extract_files -k …` and run
  mkfs.ubifs under the same fakeroot state; verify by raw-scanning
  the image's inode mode histogram (magic `31 18 10 06`, node
  type 0, mode at common-header+92 via ubi_reader's
  `UBIFS_INO_NODE_FORMAT`) and comparing against the source image.
- `.upt` files are **ISO 9660**, not zip.
- Host binutils `objdump` cannot disassemble MIPS — use rizin.
- Kernel raw image loads at `0x80010000`:
  `rizin -q -a mips -b 32 -m 0x80010000`. Rizin's `-2` flag silences
  ALL output — never use it.
- `hiby_player` is cpic/non-PIE: **GOT slots are the liveness
  fingerprint** (no slot + no `jal` → dead code); string references are
  `lui+addiu`-computed, so raw `xrefs` misses them — use decompiler
  pseudocode or masked `search_bytes` (validate a new mask on a known
  reference first).
- The player's RW segment vaddr→file delta is **0x410000**, not
  0x400000 — use `address_to_file_offset` before raw `dd`/`od`.
- REA's binwalk/unblob prlimit sandboxing is already wired into the
  registration; the frida family is unavailable by design.

## Extraction ritual

```sh
# via Code Mode: offsets, lengths, digests
tools.rea.inspect_artifact({ path })
dd if=update.upt of=X bs=4096 iflag=skip_bytes,count_bytes skip=OFF count=LEN
dd if=UIMAGE.BIN bs=64 skip=1 | gunzip -c > vmlinux.bin
nix develop -c ubireader_extract_files SYSTEM.UBI -o rootfs
```

## Pointers

- dpsmod build system: `dps-l2/mod/` (kernel patchers verify every
  word against stock before writing; `libdpsmod/` = LD_PRELOAD hooks);
  device state mirror: `dps-l2/dpsmod/` (= `/data/mod`)
- ES9038PRO register semantics:
  `dps-l2/ES9038PRO_Datasheet_v3_6-*.pdf`
  (`nix shell ...#poppler-utils -c pdftotext`); verified table in
  report §15.5
- Boot map and key addresses: report §12 and §15.5
