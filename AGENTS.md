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
  `update_<version>.upt`).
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
- **`nix flake check` runs the scale-dialog regression harness**
  (`tests/scale_harness.c` under `qemu-mipsel`, via
  `modules/tests.nix`); run it after touching
  `libdpsmod_trace.c`'s settings block — a slot-call bug of the
  2026-12-16 crash class fails the check (report §19.5/§29.6).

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
