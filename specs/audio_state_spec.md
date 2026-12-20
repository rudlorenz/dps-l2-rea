# DPS-L2 audio state & reconciler spec (settings v2 state layer — build 207)

Status: **draft — normative for the 207 refactor** (`dpsmod_refactor.md`
workstream 1 / Phase 1). Nothing shipped depends on this yet; it pins the
contract the implementation and the model tests are built against.
Sources: the plan §4 (architecture) + `dps_l2_report.md` §29.13 (the three
review rounds' failure semantics — this spec is the normative restatement)
+ §33 (kernel-side facts). Where this spec and the plan disagree, the owner
decides and this spec is corrected; the shipped v1 surface remains
documented by `settings_v1_spec.md`.

## 0. Scope and document map

| Concern | Lives in |
|---|---|
| Row/UI surface, patcher map, shipped v1 semantics | `settings_v1_spec.md` |
| FIR personality tables, audible semantics, legacy delivery routes | `fir_personality_spec.md` |
| Kernel FIR ABI (WS2 transport) | `fir_kernel_abi_spec.md` |
| Architecture, phasing, migration policy | `dpsmod_refactor.md` §4/§11/§12 |
| **This spec** | state schema, ownership, transaction and failure-commit rules, process budget, backend selection |

## 1. The state file

One versioned file, `/data/.dpsmod/state/audio.conf`, INI-style
`key=value`, little-endian target, ASCII:

```ini
schema=1
generation=42          # u32, incremented on every committed write
df_shape=4             # saved Digital Filter selection, 0..7; 7 = NOS
fir=0                  # 0 = Standard / no character; 1..6 = personality id
iir=1                  # bandwidth STATE 0..3; the cset value is 9+iir
dpll=15                # 0..15
jit=0                  # reg-13 toggle states; bit mapping per settings_v1
dither=0               #   spec / report §29.1; defaults = stock
thd=0                  #   (DPLL 15, reg13 0xC0, FIR Standard, JET Off)
```

Rules (normative):

- **`df_shape` is a write-through mirror of the player-owned `data33`
  sysdata key, never the owner.** Every DF pick writes both; boot reads
  `data33` as the source of truth; migration imports `data33` →
  `df_shape`. The stock player's label logic and boot reapply read
  `data33` directly and must keep working unchanged.
- **One write per logical change.** A pick or toggle persists exactly one
  atomic write covering all affected fields — never one file per field,
  never a scattered sequence. Write sequence: temp file in the same
  directory, `fsync`, `rename`, directory `fsync` (best available
  no-op-safe sequence on the target fs). The live file is never
  truncated.
- **Absent file** → the documented defaults above. **Corrupt/unreadable
  file** → back it up once, rewrite from defaults, log one warning.
  **Invalid individual fields** → clamp or reset per-field with a logged
  warning. **Schema newer than the reader** → never overwrite it; use
  in-memory defaults and log.
- **Legacy migration (once):** import `firchar`, `iir`, `dpll`, `jit`,
  `dith`, `thd` + `data33`; verify the written file; archive the old
  files under `state/legacy/`. Legacy read compatibility is kept for one
  release.

## 2. Ownership invariants

- No code outside the `audio_*` core writes audio state or invokes
  hardware-audio operations. UI handlers mutate nothing directly.
- `data33` is player-owned (§1); the reconciler treats it as a mirrored
  input.
- The reconciler is the single hardware writer; callers
  (`filt_apply`, picker, scale/DPLL/toggles, boot/edge paths) become
  adapters that issue `audio_request()`/`audio_reconcile()`.

## 3. Effective state and display resolution

- `fir != 0` → the personality is engaged; `fir == 0` → `df_shape`
  applies (including `df_shape == 7`, stock NOS with the unity table).
- UI rows, picker highlight, and labels derive **only** from
  `audio_display_resolve(config, observed)`. Saved vs effective vs
  pending must never be conflated; a pending boot retry shows an
  explicit pending/error marker, not an unqualified active label
  (plan §15 open decision 3 governs the exact presentation).

## 4. Transaction contract

Every operation that can touch state, chip registers, ALSA controls,
scripts, or `/dev/mem` runs under the one audio lock, synchronously
(stock click-thread behavior is preserved; no worker unless a later
phase produces an apply long enough to matter):

1. Take the lock; snapshot `committed`; capture the generation counter.
2. Re-read mutable inputs (`data33`, saved state) **inside** the lock.
   Stale requests (generation mismatch) are skipped, never applied.
   The boot reconcile re-reads `data33` at t+6 (the mid-boot-pick
   adoption, §29.13).
3. Build an idempotent plan (stock shape / cave / raw settings / FIR
   route; which transitions need mute/restore).
4. Execute; record per-step status.
5. Verify what is verifiable; commit `committed`/`observed` **only after
   verification**.
6. On failure: apply §5. UI refreshes only from the committed snapshot.

## 5. Failure-commit policy (normative — the round-3 semantics)

The rules below are the re-anchored post-VER-53 semantics
(§29.13 third review round). The refactor must implement exactly these;
the harness scenarios `review53_scenario`/`review54_scenario` assert them.

| Situation | Committed state must be |
|---|---|
| **FIR pick fails, `prev != 0` (a character was engaged)** | If the chip verifies still-engaged for `prev` — or `prev` is re-engaged and verified — commit `prev`. The kept-character fingerprint: `state == prev` AND chip reg 37 == 5 AND the cache shape bits at 000. |
| **FIR pick fails, prev's engagement lost and the disengage is reg-37-verified** | Commit **Standard** (the safe state matching the verified chip). Never claim a character that is not engaged. |
| **Verification inconclusive (legacy backend)** | The VER-53 fallback reconcile (§29.13): commit the state matching what is verifiable, and mark table identity **unverified**. |
| **Standard/DF apply fails, but the disengage is reg-37-verified** | Commit Standard. |
| **Standard/DF apply fails, disengage unverified** | Reconcile to the state matching the verified chip; never commit an unverified transition. |
| **Boot retry budget exhausted** | Give up with a state re-check **under the lock** (no stomp of a mid-window pick); retry budget resets when a new state is adopted. |
| **Any path** | Persisted state, committed UI state, and observed chip agree wherever the backend can verify; a legacy backend explicitly reports table identity as unverified when reg 37 cannot distinguish tables (the residual `fir_kernel_abi_spec.md` closes). |

## 6. Process budget (shell-command economy)

Normative for converted paths; asserted by the harness:

- **One `sh()` invocation per scripted logical sequence** (a pick, a
  boot apply, a scripted row step) — commands batched into a single
  script, not one fork+exec per command.
- **Zero spawned processes for operations the `.so` performs for
  itself**: state file I/O, the `/dev/mem` table identity read and
  digest, kernel-log scanning (direct kernel-log reads; the exact
  source — `/dev/kmsg` vs `syslog(2)` — is an implementation detail
  validated by the harness). All direct file access in the mod uses
  `syscall(SYS_…)` wrappers per the harness interposer contract.
- The fake-shell spawn counter and the real-shell `fir.sh` gate both
  assert the budget.

## 7. Backend selection

- `audio_hw_kernel` activates only when the kernel reports the expected
  ABI (`specs/fir_kernel_abi_spec.md`); otherwise `audio_hw_legacy`
  (the current identity-gated kernel-table route + script fallback,
  unchanged in behavior).
- The status snapshot exposes `fir_transport=kernel-abi1|legacy` so
  support logs state the active route.

## 8. Test anchors (what consumes this spec)

| Spec section | Test |
|---|---|
| §1 schema/defaults/migration | persistence unit tests (crash/corrupt/legacy import); factory-reset contract in the fresh-boot scenario |
| §4 transaction order | model tests: stale-generation skip, t+6 `data33` re-read |
| §5 failure table | the `prev × requested × failure-point` matrix; `review53/review54` scenarios stay green with their re-anchored assertions |
| §6 budget | fake-shell spawn counter; real-shell `fir.sh` gate |
| §7 selection | fake ABI backend model + legacy backend dual-run |

## 9. Inventory (once implemented)

| file | role |
|---|---|
| `dps-l2/mod/libdpsmod/audio_state.c/.h` | schema, load/save/migrate, display resolution |
| `dps-l2/mod/libdpsmod/audio_reconcile.c/.h` | lock/generation, transaction, §5 policy |
| `dps-l2/mod/libdpsmod/audio_hw_legacy.c` | the current route, behavior-preserving extraction |
| `specs/audio_state_spec.md` | this spec |
