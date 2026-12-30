# DPS-L2 kernel FIR transaction ABI spec (FIR_KTXN — build 207 Phase 3)

Status: **draft — design-ready, normative for the three implementations**
(the patcher's kernel hunks, the userspace `audio_hw_kernel` backend, and
the fake-ES9038PRO harness's ABI model). Nothing shipped depends on this
yet. Evidence base: `dps_l2_report.md` §33 (pre-work gate: loader decode,
single-layout finding, lock audit) + the transaction policy
(specs/audio_state_spec.md §5). Node names are
provisional; the record formats below are the contract.

## 0. Pinned kernel facts this spec builds on (report §33)

- Both shipped kernels share **one** ES9038 codec-driver layout; the
  loaders compose their table bases in-body (`lui+addiu` ×2 per stage),
  so repointing is a **four-word anchored patch** — no code cave.
- The codec driver takes no locks on its register paths; the only
  serialization is per-message (i2c core) and the ALSA card control
  mutex across `kctl->put()`. The ASoC cache path is verified inert
  for this codec (driver `reg_cache_size = 0`; zero `snd_soc_write`
  callers) and needs no fencing.
- Staging/mutex/status state goes in one of the four §27.3/§33.2
  proven-clean gaps (byte-identical, zero-filled in both kernels); the
  prototype must assert the complete footprint fits with slack and that
  the region is writable under the kernel's own mapping.
- Per-variant patch parameters: the known cave addresses only.

## 1. Nodes (provisional names)

On the codec i2c device (next to the existing `debug`/`es9038_test`
attributes):

| Node | Mode | Role |
|---|---|---|
| `fir_apply` | write-only binary attribute | one complete transaction request (§2) |
| `fir_status` | read-only text attribute | snapshot/status (§3) — the replacement for every `dmesg` verify |

There is **no** separate revert node — `REVERT` is a flag inside
`fir_apply` (§2). The smaller the surface, the less to validate on both
clock variants.

## 2. Request record (`fir_apply`, little-endian, packed, 600 bytes)

```c
#define DPSMOD_FIR_MAGIC          0x44464952u  /* "DFIR" */
#define DPSMOD_FIR_ABI            1u
#define DPSMOD_FIR_F_APPLY        0x0001u     /* upload + engage          */
#define DPSMOD_FIR_F_REVERT       0x0002u     /* disengage + restore unity;
                                                payload IGNORED (zeros)   */
#define DPSMOD_FIR_STAGE1_WORDS   128u
#define DPSMOD_FIR_STAGE2_WORDS   16u

struct dpsmod_fir_req {          /* off  size */
    uint32_t magic;              /*  +0   4   must be DPSMOD_FIR_MAGIC */
    uint16_t abi;                /*  +4   2   must be 1 */
    uint16_t flags;              /*  +6   2   F_APPLY or F_REVERT */
    uint32_t stage1_words;       /*  +8   4   128 (checked on APPLY) */
    uint32_t stage2_words;       /*  +12  4   16  (checked on APPLY) */
    uint32_t crc32;              /*  +16  4   over the payload bytes only */
    uint32_t personality_id;     /*  +20  4   1..6 APPLY, 0 REVERT - the
                                            kernel reports it back in
                                            fir_status (closes the
                                            §29.13 identity residual) */
    int32_t  stage1[128];         /*  +24  512 */
    int32_t  stage2[16];          /*  +536 64  */
};                               /* total 600 */
```

*(This listing mirrors `dps-l2/mod/libdpsmod/dpsmod_fir_abi.h` - the ONE
copy both code sides include.  Since round 4 the patcher DERIVES the
emitted kernel constants from that header and the battery asserts the
decoded store against it: the contract is the header, and this section
must agree with it.)*

Write semantics (normative):

- Exact total length required: **600 bytes for both APPLY and REVERT**
  (the store checks the write length before decoding anything).  Page
  padding is tolerated only if sysfs semantics demand it, and then
  trailing bytes must be zero.
- Validation rejects: wrong magic, unknown `abi`, unknown flag bits,
  `stage*_words` inconsistent with `flags` (APPLY only), wrong total
  length, CRC mismatch (APPLY only).  Every rejection returns an error
  and changes nothing (no partial table state).
- The CRC covers exactly the payload: `(stage1_words + stage2_words)*4`
  = **576 bytes at record+24**.  (Round 4's root cause for dead applies
  was a hand-typed 592 = 600−8 span computed against a nonexistent
  8-byte header - report §36.7; the span is now header-derived and
  gate-asserted.)
- `REVERT` means: restore the stock baseline table/shape and disengage
  the custom engage - it is "apply unity + disengage" expressed as one
  request: `flags = F_REVERT`, `personality_id = 0`, payload zeros,
  crc unchecked.  Stock `Digital Filter` values 0..7 and stock NOS
  (`cset 8`) always use the preserved baseline table; they never
  upload a custom table (§4).

## 3. Status record (`fir_status`, ASCII `key=value` lines)

```text
abi=1
active=0|1                # custom FIR engaged right now
personality_id=<id>       # last applied request id, or crc32 of the
                          # active table when no id was supplied
reg37=<cached or readback value>
table_crc=<crc32 of the active stage-1 table>
last_error=<0 or negative errno>   # last transaction's result
volumes_restored=0|1      # last transaction's volume restore outcome
generation=<u32>          # kernel transaction counter, bumped per
                          # completed transaction
```

All values come from driver state — **userspace never parses kernel
logs for success**. Unknown keys must be ignored by readers (forward
compatibility); `abi` mismatch ⇒ the reader falls back to legacy
(`specs/audio_state_spec.md` §7).

## 4. Transaction semantics

On a valid APPLY request the kernel, under the **driver mutex**:

1. Save the current logical mode and cached volume state.
2. Mute all eight volume regs (16..23) with the verified setter
   semantics; wait the documented settle period (sleeping under the
   driver mutex is accepted — stock precedent: the NOS cave sleeps
   ~400 ms under the ALSA card control mutex, §33.3).
3. Upload stage-1 and stage-2 through the FIR RAM programming path
   (the repointed loaders), then run the reg-37 engage sequence.
4. Restore all eight volumes from cache, checking each write result.
5. On any step failure: restore the previous active table/mode and
   volumes as far as hardware permits; record `last_error` and accurate
   `volumes_restored`/degraded status; **never report success unless
   every required write succeeded/verified**.
6. Bump `generation` only on a completed transaction.

If rails are down and I2C fails, return an error; cached volume values
remain authoritative for the next stream resume burst; userspace keeps
pending/retry status and re-verifies at the next audio edge rather than
assuming success.

## 5. Locking and fencing rules (normative)

- **Lock ordering: ALSA card control mutex → driver mutex, never the
  reverse.** The `.put` choke points take both in that order; the sysfs
  apply takes only the driver mutex; nothing may acquire the card mutex
  while holding the driver mutex. The harness's ABI backend model
  encodes this rule.
- The driver mutex is taken by: `fir_apply`, the `.put` choke points,
  `set_es9038_test`'s write path (extending the existing MERGE seam),
  and the four machine-driver cache-gate sites — so no raw write or
  cache re-flush interleaves a transaction.
- The i2c-adapter-bus-lock alternative is **rejected**: the loaders
  re-take the adapter rt_mutex via `i2c_smbus_write_i2c_block_data` →
  non-recursive deadlock (§33.3).

## 6. Kernel-side placement constraints

- Staging buffer (512 B) + stage-2 (64 B) + status word + the
  synthesized `struct mutex` + alignment live in **one** of the four
  proven-clean gaps (`0x80410274` 664 B, `0x803e0430`/`0x803ff934`
  1,020 B, `0x803e0dc8` 872 B — all byte-identical and zero-filled in
  both kernels), or a documented split across two. The prototype's
  first milestones assert (a) the complete footprint fits with slack and
  (b) the region is writable under the kernel's own mapping.
- The stock vendor rodata tables (`0x8041d5a4`/`0x8041d7b8`) are **never
  written** by the ABI path — the loaders are repointed (four words,
  §33.2) at the staging copy. This deletes the `/dev/mem` identity
  preflight, the dirty-table gate (`kmemgate`), the unity-pulse
  restore, and the dmesg verify at the design level.
- Patch group `FIR_KTXN`: one descriptor set for both shipped kernels;
  per-variant parameters are the existing cave addresses; every anchor
  verify-every-word; the FIR ABI version appears in the built kernel
  manifest and the firmware audit checks both kernels expose the ABI.

## 7. Userspace selection and downgrade

- `audio_hw_kernel` activates only when `fir_status` reports the
  expected `abi`; otherwise the legacy backend runs, unchanged
  (`specs/audio_state_spec.md` §7; one clear status line logged).
- The legacy route stays until the ABI pair has its dedicated
  on-device validation session on both clock variants; it then remains
  available for emergency downgrade. Shipping the ABI means new kernel
  images — the byte-identical-to-205 guarantee is surrendered for that
  pair only; the previously-validated pair stays flashable as rollback.

## 8. Test anchors (what consumes this spec)

| Spec section | Test |
|---|---|
| §2 record validation | unit tests of the parser in the harness fake ABI model (wrong magic/abi/flags/length/CRC) |
| §3 status keys | the harness's fake `fir_status` answering exactly these records; the reconciler's kernel-ABI path exercised under qemu like the legacy path |
| §4 transaction | forced-failure injection (I2C error at each step) → status accuracy, no false success |
| §5 locking | lock-ordering encoded in the model; concurrency with playback start/pause, volume, DPLL/reg-13 writes |
| §6 placement | patcher reproducibility (both kernels); firmware audit ABI-marker checks; footprint/writability prototype gates |

## 9. Inventory (once implemented)

| file | role |
|---|---|
| `dps-l2/mod/patch_kernel_v13.py` (+ C1 builder) | `FIR_KTXN` patch group: staging home, loader repoint, sysfs nodes, driver mutex + seams |
| `dps-l2/mod/libdpsmod/audio_hw_kernel.c` | the ABI backend |
| `tests/scale_harness.c` | the fake ABI backend model (§8) |
| `specs/fir_kernel_abi_spec.md` | this spec |
