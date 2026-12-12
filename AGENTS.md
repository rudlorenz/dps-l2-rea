# AGENTS.md

Oriolus DPS-L2 (HiBy "X30", Ingenic X1000 / MIPS32r2, ES9038PRO)
firmware-analysis workbench, plus the "dpsmod" homebrew project.
**Findings live in `dps_l2_report.md`** — read its TOC first; this file
is environment only. `dps-l2/` (untracked) holds firmware images,
extracted artifacts, mod sources and device log mirrors.

## Rules

- **Never commit without explicit approval.** Ask first, every time,
  including for files under `dps-l2/`.
- New firmware images go in `dps-l2/firmware/custom/` (e.g.
  `update_<version>.upt`).
- `dps-l2/` is untracked by design, with exceptions: `dps-l2/firmware/`
  is tracked (Git LFS for `.upt` images) and `dps-l2/analysis/` is
  gitignored. Other exceptions can exist per file (e.g. the ESS
  datasheet PDF) — check `git status` rather than assuming `?? dps-l2/`
  is correct.
- Nix flakes see only git-tracked files: `git add` new nix files
  before evaluating.
- After a `flake.lock` bump, store paths change — re-run
  `OPENCODE_CONFIG=$PWD/.opencode/opencode.json nix develop -c rea setup --client opencode --yes`

## Shells

- `nix develop` — REA workbench: rea, binwalk, unblob, rizin, yara,
  objdump, `ubireader_*`
- `nix develop .#ghidra` — adds Ghidra 12.2 + its JDK (deep decompile)

Files an agent may touch: `pkgs/rea-agents.nix` (REA from the npm
tarball; update = bump version+hash, rebuild, re-copy the skill into
`.opencode/skills/`, re-run setup), `pkgs/ubi-reader.nix`,
`scripts/add-mips-abiflags.py` — makes `.MIPS.abiflags` **analysis
copies** (originals untouched; fp-abi from `readelf -A`), required for
REA's Ghidra MIPS lane. The vendored skill is served from
`.opencode/skills/`; setup's `~/.agents` copy is bookkeeping — leave it.

## Traps (learned the hard way)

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
