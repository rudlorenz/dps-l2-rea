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
  `update_<version>.upt`). Tracked there: the current pair (208r1,
  the round-4 fix pair of the FIR_KTXN roll), the 207 pair (**KEPT as
  the validated record — the
  208 session's rollback, and the audit's S92-only roll-delta gate
  measures against it**), the 206r4 pair (**KEPT as the pre-refactor
  record per the owner's call — 207's lineage base, the audit's
  flip-delta gate measures against it**), the 205 pair (the campaign
  lineage base the audit's C2 delta is measured against + the C1
  chain's output), and the vendor 204 base (the C1 builder's input) —
  other superseded pairs are untracked once their round ships (the
  report is the record).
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
  format since §29.12; since §29.13 the model also carries the
  completed all-eight-reg setter/cave decode, the reg-13 MERGE13
  cache fold, **per-write sysfs semantics** (fopen/fclose
  interposers around the mod include — a scratch file models only
  ONE pending write; the real node processes every write at close),
  and the **kernel-table route end to end** — the `/dev/mem` seam
  file seeded with the unity pulse at phys offset `0x41d5a4`, the
  identity preflight, the fake NOS cave uploading from it, the
  unity-pulse restore, the `KM_TEST` partial-write seam, the
  dead-route latch — plus the flipped round-7 negative proof, the
  fallback scenario, the mid-tick pick, Standard's saved-shape
  reconciliation, the fresh-boot contract vs the A2l cache
  defaults, and the boot-reapply step scenarios: adopt-a-pick /
  cancel-on-Standard / the bounded retry budget — and the keymap
  read() translation + SD-recheck runtime scenario, §29.11; since the
  §29.13 SECOND review round it also carries the stock-table
  refusal (the real `fir_hiby_ref` fixture — the personality IS the
  stock V1.3 table, so the allow-list is the identity hole), the
  failure paths through a real per-command `waitpid` status seam
  (a forced cave-cset/script/Standard failure → rollback +
  reconcile), the boot give-up reconcile, the gated-table NOS
  routing (a latched dirty kernel table must never feed the NOS
  cave), the dead-route self-heal, the F8 early-pick guard, and the
  lock-window tick variant; since the §29.13 THIRD review round it
  also carries `ver54_fixes_scenario`: the state-aware failed-pick
  reconcile (a kept engaged character asserts state == prev AND
  chip[37] == 5 AND the shape bits at 000 — the disengaging
  reconcile's fingerprint; a verified disengage commits Standard),
  the per-failed-edge tick reconcile, the give-up handoff to a
  mid-window pick + the adopt-time budget reset (a mid-pick
  committed from inside the fake shell), the persistent two-cause
  kernel-table gate (armed on identity refusal/read failure,
  re-armed from `/data/.dpsmod/kmemgate` after a simulated
  restart, never blind-repaired in the untrusted arm, cleared by
  the read-only re-check, self-healed in the dirty arm), the
  read-verified post-cset restore (the stale-bytes seam
  `km_test_stale_repair` latches where a write() return saw
  success), the t+6 `data33` re-read, the gated raw-NOS failure
  volume restore, and the IIR/DPLL/reg-13/scale commit-on-success
  gates; the scrobbler STALL issue was ACCEPTED AS-IS at the
  owner's call (documented in §29.13 + the spec), the
  init-script battery (`tests/init_scripts.sh` —
  S38/S92/S93/S89adb/S95/hiby_player.sh unmodified in a rebased sandbox
  root; the battery derives S92's VER from the script itself), the
  generator golden check (`tests/fir_gen_check.py`,
  including the dB response model vs the spec table and the
  Standard-reconciliation tokens), the
  **real-shell fir.sh gate** (`tests/fir_shell_check.py`,
  `checks.fir-shell`: the emitted scripts run under real dash against
  a FIFO node, incl. Standard's saved-shape close), the
  **mini-shell conformance oracle** (build 207 Phase 0,
  `tests/oracle/run_oracle.py`, `checks.oracle`: every case runs
  through real dash + `tests/fakebin/` recording stubs AND the
  harness's `conformance` mode, compared per channel — commands,
  node writes, exit status; green iff the divergence set equals
  `tests/oracle/EXPECTED_FAILURES`, the three known fake-shell
  defects — `||` both-sides, per-script status, no `set -e` abort),
  the
  **repack_upt.py unit battery**
  (`checks.repack-upt`), the scrobbler host/unit battery (**incl.
  the CPU-budget scenario M: production-consistent ratios, ~0
  ticks while pending-paused/stalled/playing, the stall → resume
  → scrobble chain — the 1.5 busy-spin reproduced at ~300**,
  plus the live-form "removed machinery" greps on a
  comment-stripped preprocess), the
  scrobbler ASan battery, and the MIPS/qemu scrobbler gate
  (`tests/scrobbler_qemu.sh`, `checks.scrobbler-mips`). Run it after
  touching `libdpsmod_trace.c`'s settings block **or its FIR
  emit/kernel-table route** (a slot-call bug of the 2026-12-16 crash class fails the check; the
  §29.10 byte-register class is caught by the fake chip + the
  golden check; the §29.12 readback-literal class is caught by the
  fake chip's device-format strings; the §29.13 mute-set/route
  classes are caught by the fake chip's cave model + the kmem-seam
  scenario; the §29.13 busy-spin class is caught by the scrobbler
  CPU-budget scenario; the §29.13 round-2 classes — the
  stock-table admission, the non-transactional apply, the failed
  pick state, the dirty-table NOS routing, the `fir.sh` masking —
  are caught by the `ver53_fixes_scenario` + the status seam, and the
  scrobbler STALL residuals by the rebuilt scenario M; the §29.13
  round-3 classes — the disengaging failed-pick reconcile, the
  delayed per-edge reconcile, the un-armed/un-persistent gate, the
  stale restore, the give-up stomp, the t+6 data33 stomp, the
  worker state-committed-on-failure — are caught by
  `ver54_fixes_scenario` + the stale-bytes, mid-pick, and
  test-node-failure seams); since the 207 device round it also carries
  `ver56_fixes_scenario`: the rails-down FIR pick PARKS as the pending
  intent (report §35.2, the round's finding 1) — the probe (the
  value-pattern two-pass reg-37 readback), the park in `audio_request`
  (no mute writes against the dead bus, the pick persists, the row
  claims it), the re-park over a parked pick, the pending-intent
  legacy_sync guard + the mirror reconcile, the edge apply at the
  first audio DMA edge, the re-armable watcher's arm/exit lifecycle,
  the reboot re-park via the boot seed, and the idempotent Standard
  resolution; since the 208 FIR_KTXN roll the kernel-patch battery
  also drives `patch_kernel_v13.py`'s own `--fir-ktxn-c1` entry
  point synthetically (a monkey-patched pin): the fresh-patch-set
  application must equal the direct group application byte-for-byte,
  and a non-pinned base must be refused before any word moves; since
  the 208 round-2 re-roll it also asserts the step-3 state block's
  mutex **count == 1** (the 3.10.14 decrement-fastpath semantics —
  a zero count is LOCKED there and boot-looped the first 208 flash,
  report §36.5) and the entry wrappers' arg spill/reload sequences
  straddling the `mutex_lock` call (the contended slowpath clobbers
  everything caller-saved); since the 208 round-3 re-roll it also
  composes **every `lui`+`addiu`/`ori`/offset pair in the emitted
  cave code** and asserts each lands in the state block or the known
  set (the pair-composition class: the round-2 boot killer was the
  probe hook loading its attr pointers as `0x803E0060` — zeroed
  memory — instead of `0x803E0490`; every instruction decoded
  correctly, only the composition was wrong, report §36.6) —
  enforced at TWO layers: the patcher's emit-time
  `_fir_compose_audit` and the battery's decoded gate over the
  output bytes (`kernel_patch.compose_pairs`).
- **Firmware images are LFS content — invisible to nix**: the
  shipped-pair audit is a LOCAL script,
  `nix develop -c bash tests/firmware_audit.sh` (ISO integrity,
  the 208 ktxn kernel pins + the differs-by-design gate (the roll
  surrenders the byte-identical-kernel guarantee, §33.4), the
  208-vs-207 S92-only roll delta + the 207-vs-206r4 flip delta +
  the kept record's own 206r4-vs-205 campaign delta, the `--fir-ktxn`
  / `--fir-ktxn-c1` payload reproducibility + composition + the
  round-3 composed-cave-address gates on both shipped payloads, and
  the
  C1 11-kernel builder reproducibility from the tracked
  `dps-l2/mod/` scripts). `--rebuild` (run under
  `nix develop .#fwbuild`) additionally rebuilds the `.so`,
  `scrobbled` and `keymapd` from source via the tracked
  `build_208.sh` — byte-compare vs the md5 ledger + the ktxn kernel
  payloads — and the full rootfs from the 206r4 extraction, gated
  as a tree compare (mkfs.ubifs embeds a build-time-derived
  superblock sequence number, so SYSTEM.UBI bytes are NOT
  reproducible; the uImage header ts is per-build, so the ktxn
  kernel GATES are the decompressed payloads). A rebuild must
  re-run it and update its md5 ledger at the top of the script
  (plus the report's round chapter).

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
  builds `libdpsmod.so`, `scrobbled`, `keymapd` and the full update
  image (`dps-l2/mod/build_208.sh` — the tracked, from-sources-only
  builder of the 208 FIR_KTXN pair: the ktxn kernels (the stock-V1.3
  `--fir-ktxn` patch + the md5-pinned C1S base via `--fir-ktxn-c1`),
  the byte-identical-to-207 `.so`/`scrobbled`/`keymapd`, S92 VER 57,
  the 13-member rootfs delta, derived from the kept 206r4 pair;
  gated by `tests/firmware_audit.sh --rebuild`;
  `build_207.sh`/`build_206r4.sh` stay tracked as their pairs'
  builders — the old `build_v13.sh`/`adb_install.sh` are
  deprecated)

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
