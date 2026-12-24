# Scrobbler settings toggle + efficiency spec ("settings v3" candidate)

Status: **shipped in build 206, hardened in build 206r2, the §7.2/§7.4
sanitizer work shipped in 207** (report
§29.8 + the round-5 root-cause §29.9; the 206r4 pair `.so` VER 54 /
S92 VER 55 is KEPT TRACKED as the pre-refactor record — the current
pair is 207's `update_13_207`/`update_11_207`, report §34; the
superseded 206/206r2/206r3 image pairs
were untracked from git at the owner's call);
`scrobbled` 1.3 → 1.4 → **1.7** — 1.5's scheduler busy-spun at ~100%
CPU while a track was pending and indefinitely after a pause (found
pre-flash, reproduced on host; 1.6's absolute-deadline
poll + stall state fix it, gated by the CPU-budget scenario); 1.7
fixes the remaining STALL residuals (the near-threshold
1 ms poll storm, the probe window blocked while stalled, and the
stalled active-cadence). Part A
and Part B both landed in
the 206 delta; the host semantic battery is
`dps-l2/mod/scrobbler/host_test.sh` (wired as `nix flake check`'s
`checks.scrobbler-host`, grown by the 1.5 watchdog scenario). Row 14
is occupied by Filter Character as this spec assumed. The first 206
flash's field report: no scrobble log even when toggled On — the
shipped MIPS 1.4 binary passes the full pipeline under
`qemu-mipsel`, so 1.5 adds the inotify-dead-filesystem safety net
(§5) plus the S93/boot.log liveness diagnostics; the owner's
pre-r2 SD-mirror logs remain the requested branch confirmation.

**The 206 rename applies to this spec's paths**: the state dir moved
`/data/mod` → **`/data/.dpsmod`** and the SD mirror `<SD>/dpsmod` →
**`<SD>/.dpsmod`** (the original §1 "state/log locations must not
change" clause predates the rename decision; the locations below are
written with the 206 names, and S92's first-206-boot block migrates
the surviving files — report §29.8).

Part A is a new settings row that turns the offline scrobbler on/off
live and persistently; **the scrobbler defaults to Off** (nothing starts
until the user enables it). Part B makes `scrobbled` event-driven and
far less wakeup/SD-I/O hungry, deliberately simplifies the scrobble
rule to **"a track played for 30 s is logged"** (no half-length/240 s
heuristic, no `S` skip lines), and writes **timeless logs only**
(`#TZ/UNKNOWN`, timestamp `0`; no clock-trust requirement), while
keeping its log format and delivery semantics unchanged within a small
documented timing tolerance. The scrobbler's own clock-setting
machinery (`settime.txt`, `clock_ok`, `/data/.dpsmod/clock`, RTC writes and
`-n` clock-only mode) is **removed**: it is scrobbler-only and the
stock player already owns system-time/RTC setting via
`system_if_set_system_time` + `hwclock -w --utc` (kernel `rtc hctosys`
at boot stays untouched).

## 1. Current state (sources)

- Daemon: `dps-l2/mod/scrobbler/scrobbled.c` (1.3), `minisql.c`,
  `tags.c`; built by `dps-l2/mod/scrobbler/build.sh` (zig cc, glibc
  2.16, `-Os -s`); installed as `/usr/bin/scrobbled`.
- Init: `dps-l2/mod/overlay/etc/init.d/S93_scrobbled` — starts
  `nice -n 19 /usr/bin/scrobbled`; if `/data/.dpsmod/noscrobble` exists it
  starts with `-n` (**clock-only**, not off); skipped when
  `/data/.dpsmod/stage` is 2..5.
- Control today: no UI row. To stop scrobbling you must `killall
  scrobbled` (not persistent across reboot) or touch
  `/data/.dpsmod/noscrobble` (persistent, but leaves the daemon running in
  clock-only mode).
- State/log locations (206 names; S92 migrates the survivors on the
  first 206 boot):
  - internal copy `/data/.dpsmod/scrobbler.log` (trim ~512 KB)
  - pending queues `/data/.dpsmod/scrobbler.pending`,
    `/data/.dpsmod/scrobbler-timeless.pending`
  - status log `/data/.dpsmod/scrobbled.log` (64 KB rotation), mirrored to
    `<SD>/.dpsmod/scrobbled.log`
  - SD output `<SD>/.scrobbler.log` / `<SD>/.scrobbler-timeless.log`
    (legacy 1.3 timed queues still deliver to `.scrobbler.log`; Part B
    writes timeless only, see §3.3)
  - clock files `/data/.dpsmod/clock`, `/data/.dpsmod/clock_ok`, SD
    `settime.txt` → `settime_done.txt` / `settime_error.txt` — a usage
    audit (see below) confirms these were scrobbler-only; Part B removes
    them.
- **Clock usage audit:** `settime.txt` / `clock_ok` / `/data/.dpsmod/clock`
  are referenced only by `scrobbled.c` (and its comments/scripts).
  Stock `hiby_player` has its own `system_if_set_system_time` and runs
  `hwclock -w --utc`, and the kernel's RTC driver reads the clock at
  boot (`rtc hctosys`); no stock script reads `settime.txt`. Removing
  the scrobbler clock code therefore does not remove the device's
  time-setting feature or RTC support — it only drops the scrobbler's
  duplicate SD-file convenience.
- Current scrobble rule (1.3, replaced by Part B): a track is
  scrobbled after `min(length/2, 240 s)` of counted playback (240 s if
  length is unknown), tracks with known length <30 s are rejected, and
  a track abandoned after ≥5 s gets an `S` (skipped) line that
  uploaders ignore. Part B replaces this with the fixed 30 s rule and
  drops `S` lines entirely.
- Current 1 Hz loop cost:
  - every second: `time()`, `ms_newest_row()` (stats `-journal`,
    opens DB, `pread`s 100 B header even when the SQLite change counter
    is unchanged), and while a track is pending reads
    `/proc/interrupts`;
  - every 5 s: `check_settime()` tries two `fopen()`s on the SD root
    even when `settime.txt` is absent; `flush_pending()` stats both
    pending files and may stats the mount; `sd_mounted()` does 2 stats +
    `access()`;
  - every 60 s: `mirror_status()` stats the status log and rewrites the
    whole file to SD when changed;
  - each scrobble: three `append_lines()` calls (internal, pending, SD),
    each doing `fflush` + `fsync`, plus a global `sync()` after SD
    delivery;
  - hourly: `save_clock()` writes `/data/.dpsmod/clock`.

## 2. Part A — settings row 15 "Scrobbler: On/Off"

### 2.1 State model

- New file **`/data/.dpsmod/scrobble`**: `1` = On, `0` = Off; **absent =
  Off** (the image default; on upgrade an existing device with no file
  boots with the scrobbler disabled). Written only when the user
  toggles.
- Legacy `/data/.dpsmod/noscrobble` is **obsolete**: with scrobbling off
  by default and the `-n` clock-only mode removed, it has no effect.
  `S93_scrobbled` only consults `/data/.dpsmod/scrobble`; S92 already
  deletes `$M/noscrobble` on a version bump, and no new code keeps or
  honors it. A UI toggle to Off stops the daemon completely; toggling
  On starts the normal daemon. The UI label is the two-state
  `Scrobbler: On` / `Scrobbler: Off`.
- **Do not** add `/data/.dpsmod/scrobble` to the S92 version-reset delete
  list — it is a user setting like `iir`/`dpll`/`jit`/`dith`/`thd`.
- Off is fully stopped: no daemon process, zero wakeups; pending
  queues and the internal log are preserved for the next On.

### 2.2 Row UI and plumbing (16-row list)

Row 15 is a stock-style cycle toggle, cloned from the rows 11..13
pattern (`reg13_case_worker` shape: 300 ms debounce, state file, apply,
live title via `TR_GET_CHILD`/`orig_tv`).

- Labels (UTF-16LE, `static const char16_t *`):
  - `u"Scrobbler: On"` (flag 1)
  - `u"Scrobbler: Off"` (flag 0 / absent — default)
- `row_label()` case 15 returns the live label from
  `flag_state("/data/.dpsmod/scrobble", 0)`.
- Worker `scrobble_case_worker()`:
  1. debounce 300 ms (one tap = one toggle);
  2. read current state (absent = 0), toggle, write
     `/data/.dpsmod/scrobble` with `v\n`;
  3. apply live with a spawned shell (`sh()` pattern already used by
     the reg-13/IIR workers):
     - Off: `killall scrobbled 2>/dev/null`
     - On: `killall scrobbled 2>/dev/null; /etc/init.d/S93_scrobbled start`
       (idempotent; the init script re-checks the state file and starts
       `nice -n 19` daemonized);
  4. refresh row 15's title with the new label.
- Row plumbing (all relative to the FIR row-14 state; verify against
  the actual tree when implementing):
  - `tr_wrap_cnt()`: `n == 9 → n = 16` (FIR sets 15).
  - `tr_count()`: `n = 16` (FIR sets 15).
  - `row_patches[]` click bound @`0x4a667c`: `sltiu v1,s0,16` =
    **`0x2e030010`** (current repo has `0x2e03000e` for 14; FIR sets
    `0x2e03000f`).
  - `my_click_table[16]` / `my_click_saved[16]` and the save/restore
    loops: 16 entries (indices 0..15).
  - Add **`tr_case15_stub`** (the proven asm stub/trampoline pattern
    used by `tr_case10_stub..tr_case13_stub`: enter
    `scrobble_case_worker`, restore app `gp`, leave via `TR_EXIT_STUB`),
    install it in `row_init()` poking its immediates, and set
    `my_click_table[15] = tr_case15_stub - GP_APP`.
  - `row_enter_dispatch()`: add `case 15: scrobble_case_worker(); break;`.
  - Widen every custom-row range check from `sel >= 9 && sel <= 14`
    (FIR state) to **`sel >= 9 && sel <= 15`**: `row9_enter_wrap`,
    `wrap_enter`, `lv_passthru` (act gate and log gate). Check
    `tr_create()`'s `row < 16` guard and `tr_row_vg[16]` already fit
    row 15 with no change.
  - The row-create handler install (`row >= 9 && vg`) is already
    open-ended; no change.
  - Row order: row 14 = FIR Filter Character, row 15 = Scrobbler.

### 2.3 Init script changes (`S93_scrobbled`)

- `start` / `restart`: before launching, check the state file:
  - unless `/data/.dpsmod/scrobble` is exactly `1`, log `scrobbled disabled`
    (to `/data/.dpsmod/boot.log` or existing style) and `exit 0` **without
    starting** — absent/0 is the default Off state;
  - only when it is `1`, preserve the stage 2..5 skip and start
    `nice -n 19 /usr/bin/scrobbled` with no legacy flags (drop the
    `noscrobble` → `-n` / clock-only branch).
- `stop` unchanged (`killall scrobbled`).
- The script must always exit 0 (rcS trap noted in S92 header).
- Boot flow: firmware flash resets state only on S92 VER mismatch and
  keeps `/data/.dpsmod/scrobble`; a user-set Off survives flashes/reboots.

### 2.4 Part A validation

- Build: `.so` VER 47 / S92 VER 48; scrobbled unchanged or Part B
  build; `nix flake check` passes (harness compiles the real source —
  add coverage only if the worker introduces new framework idioms; this
  worker uses the proven reg-13/toggle path and shell-call pattern).
- adb checks:
  - absent file → row title `Scrobbler: Off`, no scrobbled daemon in
    `ps` after boot (default Off);
  - press row 15 → title switches to On, file contains `1`, daemon
    starts via S93;
  - press again → title Off, file contains `0`, `killall` succeeds, no
    daemon in `ps`;
  - reboot → no daemon started, title stays Off;
  - pending/internal scrobble logs survive both off/reboot/on; a new
    track after re-enable is detected and baseline logic does not
    scrobble the pre-existing newest row;
  - row 14 (FIR) and rows 9..13 keep working; menu count is 16 and row
    15 is reachable/scrollable.

## 3. Part B — scrobbled efficiency rework

Goal: the same observable scrobble output with **no per-second
wakeups**, **no periodic `settime.txt` SD lookups** (the clock feature
is removed), and **no global `sync()`**. The daemon must remain
dependency-free C (glibc 2.16, zig cc) and keep the relevant output
files, formats and CLI flags (`-d/-o/-a/-i/-s/-m/-f/-v`); the
clock-only `-c`/`-n` options are removed with the clock subsystem.

### 3.1 Event-driven DB watching (inotify + fallback)

- Create `inotify_init1(IN_CLOEXEC)` (plain `inotify_init()` fallback if
  the syscall/flag is unavailable on the target; host tests may use
  it).
- Watch `/data/usrlocal_media.db` with
  `IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB` and watch its parent
  `/data` with `IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE`
  filtered by basename, so DB replacement/journal activity and
  `IN_IGNORED`/`IN_DELETE_SELF` can re-arm the watch.
- Main loop does **not** open/pread the DB every second. It sleeps in
  `poll()` on the inotify fd with a computed timeout; on any DB event
  it calls `newest()` (the change-counter check still skips no-op
  reads, but since the 206r2 rebuild the cookie folds the DB's page
  count into the counter — `change ^ npages`, top bit forced set so it
  can never equal the "no baseline" 0 — because a cp-style replacement
  or a factory-reset DB recreation can land on an identical SQLite
  transaction counter; a replacement differing in size or counter is
  therefore always detected. Known limit: a same-counter AND
  same-page-count replacement still reads as unchanged — real
  replacements differ in size, and detecting those would require a
  full re-read per poll. Busy/journal retry uses a short backoff,
  e.g. 200–500 ms).
- If inotify init/watch fails (ENOSYS, ENOSPC, EACCES, read-only
  fallback conditions), degrade to periodic DB polling: every 5 s
  while a track is pending, every 30 s while idle. Log one status line
  `playback/db detection mode: inotify` or `polling fallback` to
  `scrobbled.log`.
- Preserve baseline semantics: newest row present at daemon start is
  ignored; only a later new rowid starts tracking a track.

### 3.2 Coarse playback accounting and the 30 s rule

- Replace the 1 s cadence with a monotonic-time scheduler using
  `clock_gettime(CLOCK_MONOTONIC)` and `poll()` timeouts (no `sleep(1)`
  drift; no new library dependency — `clock_gettime` is already used).
- **New scrobble heuristic (deliberate simplification):** a track is
  logged once it has accumulated **30 s of counted playback**
  (`played >= 30`), regardless of track length. All length-based
  decisions are removed:
  - no `min(length/2, 240 s)`;
  - no known-length `< 30 s` pre-rejection (shorter tracks simply never
    reach 30 s);
  - no unknown-length `240 s` fallback.
- **No `S` (skipped) lines:** if the track changes, pauses forever, or
  is abandoned before 30 s of counted playback, write nothing for it
  (only the normal status-log diagnostics stay). Remove the `S` write
  path (`write_entry(..., 'S')` and the "≥5 s" skip rule). A scrobbled
  track is marked `done` so it can never be written twice; once it is
  done, the next new history row starts the next track.
- Artist/title requirement stays: a track without both (after tags /
  filename fallback) cannot form a valid line and is logged as skipped
  in `scrobbled.log` only. Track length is still read best-effort at
  track start solely to fill the log's `length` column; if unknown use
  the played time (or `0`) — it no longer gates anything.
- Constants: `SAMPLE_MS = 5000` (5 s) playback sample while a track is
  pending; idle waits are event-driven (no periodic playback poll when
  no track is pending). Keep the existing detection priority: ALSA
  status globs if present, else audio IRQ counters in `/proc/interrupts`
  (candidates `jz-asoc-aic`, `pdma_desc`, `pdma`), else wall-clock
  fallback after 60 s.
- On each 5 s sample, read the selected IRQ counter; if the delta is
  `> 0`, consider the elapsed interval played and add elapsed whole
  seconds (clamped to the elapsed monotonic time; if the interval was
  interrupted early by a DB event, add the shorter elapsed). When the
  next 30 s deadline is less than 5 s away, shrink the timeout so the
  scrobble fires at the threshold, not up to 5 s late.
- Accuracy contract: `played` may differ from a 1 s counter by at most
  ±`SAMPLE_MS` around pauses/starts, so the 30 s scrobble fires within
  ±5 s (30–35 s of counted playback; pause/resume still accumulates
  only real playback time). A track change is processed immediately
  on the inotify wake: if the previous track had <30 s it produces no
  log entry; if it already crossed 30 s its `L` line was written when
  it crossed.
- Track length/tag reads still happen only when the newest row
  changes. The `SAMPLE_MS` interval is a compile-time constant (not a
  new CLI flag unless needed for host tests).

### 3.3 Timeless scrobble output (always)

- **Every new scrobble is timeless:** write line timestamp `0` and use
  the `#AUDIOSCROBBLER/1.1` + `#TZ/UNKNOWN` header. The exact clock
  is never used to choose the destination or the timestamp; uploaders
  that support timeless logs assign times themselves (estimated
  backwards from the upload using track lengths). Last.fm and similar
  services may or may not accept timeless logs — this is the intended
  behavior regardless, with the tradeoff documented in §5.
- Destination is always `<SD>/.scrobbler-timeless.log`, queued through
  `/data/.dpsmod/scrobbler-timeless.pending`; the internal copy
  `/data/.dpsmod/scrobbler.log` also stores timestamp `0` lines (fresh
  file gets the timeless header). Drop the `clock_trusted` branch from
  `write_entry()`'s output selection entirely; no new lines go to
  `scrobbler.pending` or `.scrobbler.log`.
- **Legacy compatibility:** existing `.scrobbler.log` files on SD and
  already-queued `/data/.dpsmod/scrobbler.pending` (from 1.3) remain valid
  and are still delivered by `flush_pending()`; nothing is rewritten or
  migrated. New entries always use the timeless path. The old v1.0
  `/data/.scrobbler.log` migration (`old_log` / `migrate_old_log()`) is
  obsolete and **removed** — no other code references it.
- **Clock subsystem removed:** delete `parse_time`, `set_clock`,
  `save_clock`, `restore_clock`, `check_settime`, `clock_trusted` /
  `clock_ok_flag`, `CLOCK_VALID`, `clock_save`, the hourly `save_clock`
  call, the jump-back detection, `settime_done.txt` /
  `settime_error.txt` handling, and the `-n` clock-only mode. The
  daemon never calls `settimeofday` or opens `/dev/rtc*`. The status
  log may keep `time()`-formatted diagnostic timestamps (they are
  display-only; wrong clock just shows wrong status times).
- The stock player's own time setting (`system_if_set_system_time` /
  `hwclock -w --utc`) and the kernel RTC (`rtc hctosys` at boot) are
  untouched — the device keeps its normal system-time feature; only
  the scrobbler's `settime.txt` duplicate is gone.

### 3.4 SD card, delivery, status mirror

Use explicit event/deadline housekeeping instead of the fixed 5 s
block:

- **Mount state**: keep a cached `sd_present`; refresh it only in
  housekeeping (see below). Rising edge (absent → present):
  immediately run `flush_pending()` and mark status mirror due. Falling
  edge: mark absent, no I/O.
- **Pending delivery**: `flush_pending()` is called immediately on a
  new scrobble (`write_entry`) and on card rising edge; periodic retry
  only while pending files are known non-empty (in-memory
  `pending_dirty` set by `write_entry`/migration and kept until a
  successful `flush_one`), at most every 30 s. Do not stat the pending
  files every 5 s when nothing is queued. If a prior SD write failed,
  retry at 30 s while mounted — since the 206r2 rebuild `write_entry()`
  itself arms the `t_retry` deadline on a mounted flush failure
  (`d < 0`), so redelivery does not wait for the next scrobble or a
  card cycle; the no-card path (`d == 0`) deliberately arms nothing
  (delivery there stays edge-driven to preserve the 1.4
  no-polling-wakeup fix).
- **Mount polling**: keep a lightweight housekeeping tick at 5 s for
  mount-edge detection (2 stats + access on `/mnt/sd_0` and its
  parent; no SD file opens), or 10–30 s if profiling shows even that
  matters. The rising edge must still flush pending promptly.
- **Status mirror**: set `status_dirty` inside `slog()` instead of
  having `mirror_status()` stat every 60 s. Mirror at most once per
  **300 s** (and on mount rising edge) only when dirty and mounted;
  keep the same destination and content. This removes periodic SD
  stat/read/write churn.

### 3.5 I/O durability reductions

- Split `append_lines()` by durability:
  - internal `/data/.dpsmod/scrobbler.log`: write + `fflush` + `fclose`,
    **no fsync per entry** (trim/rotation still atomic via rename);
  - pending queue: write + `fflush` + **fsync only when the entry
    remains queued** (i.e. no SD delivery happened immediately); if it
    was delivered and unlinked in the same operation, no extra fsync is
    needed;
  - SD `.scrobbler-timeless.log`: keep `fflush` + `fsync` + `fclose`
    before unlinking the pending queue (legacy `.scrobbler.log`
    delivery path unchanged when an old queued timed entry exists).
- Remove the global `sync()` calls after SD delivery (`flush_one`),
  after `migrate_old_log()`, and (formerly) after `check_settime()`;
  use targeted file `fsync()` where durability matters (SD log only).
  A global sync flushes unrelated playback/SD data and is the most
  expensive legacy action.
- Keep `slog()` as-is (append+fclose, no fsync) and keep `nice -n 19`.

### 3.6 Budget (expected)

| path | current | after |
|---|---|---|
| idle wakeups (no pending track) | 60/min | 0/min with inotify (poll fallback: 2/min) |
| active-track wakeups | 60/min | ~12/min (5 s samples) + DB events |
| DB stat/open while idle | 60/min | only on inotify events |
| `settime.txt` SD lookups | 12/min | 0 (clock subsystem removed) |
| status mirror SD stat | 1/min | 0 periodic (dirty + ≥5 min) |
| fsync/sync per scrobble | 3 fsync + global sync | SD fsync + at most pending fsync, no sync |

### 3.7 Part B validation

- Host build (`build.sh` host target) with unit-ish checks:
  - inotify event → DB change → track start, pause/resume accounting
    over fake IRQ file (`-i`), 30 s threshold fires within ±5 s;
  - a track changed before 30 s produces no scrobble and no `S` line;
    a short (<30 s) file never scrobbles; unknown length still
    scrobbles at 30 s; a paused track resumed resumes counting;
  - fallback polling path (disable inotify in a test hook or run where
    init fails);
  - an SD write failure while the card stays mounted, then restored
    writability **without a card edge**, redelivers the queued entry
    within `RETRY_MS` automatically (scenario H; then a card-cycle
    recovery on a second entry);
  - a DB replacement carrying an **identical change counter** but a
    different page count is caught by the watch, not the watchdog
    (scenario I3), and the unit battery covers same-counter collision
    fixtures directly;
  - every new scrobble goes to `.scrobbler-timeless.log` with the
    `#TZ/UNKNOWN` header and timestamp `0`; no new `.scrobbler.log` or
    `scrobbler.pending` entries; legacy timed pending/log delivery still
    works;
  - no `settime.txt`, `clock_ok`, `/data/.dpsmod/clock`, `settimeofday`,
    `/dev/rtc*`, `-n` or `-c` code paths remain in the daemon (source
    grep + `strace` on host if available); status-log timestamps still
    use `time()` for diagnostics only;
  - no `migrate_old_log`/`/data/.scrobbler.log`, `S`-line writer,
    `length/2`/`240` threshold, or `cur.start` references remain
    (source grep);
  - no `sync()` syscall path left (source grep + `strace` on host if
    available).
- Device adb checks on the flashed firmware:
  - daemon starts under S93 only when state On; `pid` stable, `top`/
    `/proc` CPU-time negligible;
  - play a FLAC: `scrobbled.log` shows `now playing` immediately (DB
    event), `audio playing (… irq)` within one sample, and the
    scrobble `L` line at 30 s of playback (±5 s); pause mid-track
    stops counting at the next sample and resume continues; a track
    changed before 30 s produces no log line (no `S` line); a <30 s
    track never scrobbles;
  - remove/reinsert SD: pending delivered on insertion; scrobbles land
    in `.scrobbler-timeless.log` (`#TZ/UNKNOWN`, timestamp `0`); a
    `settime.txt` left on the card is ignored (no `settime_done/error`
    files written, system clock/RTC unchanged by scrobbled);
  - toggle row 15 off stops the daemon; on starts a fresh daemon and
    logs the new baseline; enable/disable across reboot persists;
  - stock player's own system-time setting still works (RTC untouched
    by scrobbled).

## 4. Implementation order

1. Part B daemon rework in `scrobbler/scrobbled.c` (+ `minisql.c`
   unchanged; optional small helpers): 30 s fixed scrobble rule, drop
   `S` lines and length-based decision logic, always write timeless
   entries (`.scrobbler-timeless.log`, timestamp 0, `#TZ/UNKNOWN`),
   remove the entire clock subsystem (`settime.txt`/RTC/`clock_ok`/
   `clock`/`-n`/`-c`) while retaining legacy timed-pending delivery,
   update the header comment and status text; bump internal version
   string `scrobbled 1.3` → `1.4` in status/header text where it
   appears (the `#CLIENT/` line may stay format-compatible; document
   the chosen string in the commit).
2. Part A init script (`S93_scrobbled`) state-file gate + build-tree
   plumbing row 15 in `libdpsmod/libdpsmod_trace.c` (VER 47, S92 VER
   48), using the FIR row-14 base.
3. Rebuild both firmware images with the standard `-k` fakeroot UBIFS
   pipeline (report §29.3/§29.5), audit all hunks, flash, run the adb
   checks above; listening/audio paths untouched (no kernel changes in
   this feature).

### 4.1 Removed/dead-code checklist (do not leave old scrobbler behind)

Delete from `dps-l2/mod/scrobbler/scrobbled.c`:
- **Clock subsystem**: `#include <linux/rtc.h>` and `<sys/time.h>`
  (if no other use remains), `clock_save` (`/data/.dpsmod/clock` path),
  `CLOCK_VALID`, `two()`, `parse_time()`, `set_clock()`,
  `save_clock()`, `restore_clock()`, `check_settime()`,
  `clock_ok_flag`, `clock_trusted`, all `settime_done`/`settime_error`
  writes, the jump-back check, the hourly save-clock branch,
  `last_now`, `clock_only`, and the `-c`/`-n` getopt cases/usage text.
- **Old heuristic / S lines**: the `need = min(length/2, 240)` branch,
  the `cur.start` field and assignment, the `rating` parameter of
  `write_entry()` (hard-code `'L'` in the line), the
  `write_entry(..., 'S')` call and its "≥5 s" condition and log text.
- **v1.0 migration**: `old_log`, `migrate_old_log()`, its startup call,
  and its `sync()`; no other code reads `/data/.scrobbler.log`.
- **Header/docs**: rewrite the big file header comment (30 s rule,
  timeless-only, default Off, no clock/-n); remove clock/noscrobble
  comments from `S93_scrobbled` and the `build_v13.sh` line describing
  "clock setting (settime.txt)".

Keep deliberately (still used):
- `minisql.c` (`ms_newest_row`) and `tags.c`/`read_tags` /
  `len_ogg` plus all `len_*`/`track_length` code — still fills the
  log's length column best-effort (and `read_tags` supplies
  artist/title); never let length gate scrobbling.
- Playback detection (`alsa_running`, `irq_count`, `playing_now`,
  interrupt-name probing), `clean()`, `slurp()`, `trim_int_log()`,
  `flush_one`/`flush_pending` (timed branch retained only for legacy
  1.3 `scrobbler.pending` delivery), `HDR_TIMED` (legacy header),
  `pend_timed` (legacy queue), `slog()` and status mirror.
- CLI `-d/-o/-a/-i/-s/-m/-f/-v`; remove `-c/-n` from `getopt` usage.

## 5. Risks / notes

**206 implementation deviations from this spec** (all caught or
verified by `host_test.sh`, report §29.8):

- **1.5 (report §29.9, round 5): the DB-watch watchdog.** §3.1's
  event model assumed inotify delivery works; the first 206 flash
  showed the daemon running but never noticing tracks. The shipped
  MIPS binary passed the full pipeline under `qemu-mipsel` (inotify
  → detection → 30 s rule → SD delivery), so the failure surface was
  device-only (the `/data` filesystem's inotify silently dead, or
  the daemon dying on startup). 1.5 therefore polls `newest()` at the
  housekeeping cadence (5 s active / 30 s idle) **even with inotify
  armed** — piggybacking the existing ticks, so the wakeup budget is
  unchanged and the worst-case detection lag is one tick; a
  `watchdog caught a DB change the watch missed` status line settles
  the inotify question on-device. Host testable via
  `SCROBBLED_WATCHDOG_ONLY` (+ `SCROBBLED_WDOG_MS`) — the scenario
  arms inotify but never reads it, so only the watchdog can catch
  the insert. The start slog also moved before the watch setup
  (proof the daemon got past `daemon()`), and S93 gained a `pidof`
  liveness line in `boot.log` (the branch evidence readable off the
  SD mirror without adb).

- **1.6 (report §29.13): the scheduler
  busy-spin.** 1.5's poll-timeout "wake early for the threshold"
  condition (`now + want >= t_sample`, with
  `want = min(remaining, SAMPLE_MS)`) is a **tautology** whenever
  `remaining >= SAMPLE_MS` — the first 25 s of every pending track
  — so `poll(…, 0)` returned immediately in a tight loop: ~100% CPU
  for the whole pending period, and **indefinitely** after a
  pause/stop before the 30 s rule (reproduced on host at 302/300
  ticks per 3 s wall, both states; 0 idle; the host battery masked
  it by compiling with `-DSAMPLE_MS=500`). 1.6 arms the next sample
  as a plain absolute deadline (`last_sample +
  min(SAMPLE_MS, remaining)` — the crossing itself) and adds a
  **STALL state**: a pending track with no playback progress for
  `STALL_MS` (default 15 s) stops being sampled entirely and rides
  the housekeeping tick until `playing_now()` resumes it, the
  counting restarting from the resume moment (the pause is not
  counted, same as the sample path). Gated by the host battery's
  scenario M (production sample cadence: the CPU budget over 3 s
  must be ~0, pending-paused and pending-playing; 1.5 burns ~300
  ticks) and by a `track stalled` status line.

- **1.7 (report §29.13): the STALL
  residuals.** (a) 1.6's threshold-crossing re-arm applied to
  NOT-COUNTING samples too: a paused track one sample short of the
  30 s rule was re-armed at `now + remaining` — a 1 ms poll loop
  with a `playing_now()` /proc read per millisecond until the
  stall deadline. Only a COUNTING sample fires at the crossing
  now; a not-counting one re-arms at the full `SAMPLE_MS`.
  (b) `probe_expired` was refreshed only inside the sample path, so
  a stalled candidate-mode track never entered the 60 s wall-clock
  fallback — it is refreshed in the housekeeping path too (the
  resume check rides the same tick).  (c) A stalled track no
  longer holds the 5 s ACTIVE housekeeping cadence forever — it
  rides the 30 s idle tick.  **[Corrected in place, §29.13 round 3:
  the round-2 note here claimed the lag "costs nothing but
  detection latency" — FALSE: the resume branch runs only at the
  next tick, then sets `cur.last_sample_ms = now`, so the entire
  resume→tick interval is DISCARDED — up to ~30 s of real
  playback is lost per stall, a track whose remaining threshold
  sits inside that window is dropped, and the ±5 s spec window is
  violated at the wide end.  This residual stall-window loss was
  ACCEPTED AS-IS by the owner (2026-12-20) as a known
  cadence tradeoff: the alternatives (bounded resume probes or
  accounting from the pre-stall deadline) were judged not worth
  the wake-up cost on this single-core device.  `scrobbled` stays
  1.7 with this behavior.  The affected behavior: a paused
  (<30 s in) track that resumes mid-idle-tick loses the resumed
  interval; tracks well past the threshold scrobble normally.]**
  Resume accounting stays deliberately CONSERVATIVE in the same
  direction: the stall and the resume-to-tick interval are never
  counted (an undercount only — the resume instant is unknowable
  at tick granularity).  Scenario
  M was rebuilt at production-consistent ratios (scrobble/sample
  6:1, stall/sample 3:1) with a sustained-stall window, a
  resume-to-scrobble confirmation, and sanitizer flags; the
  "removed machinery" greps run on a comment-stripped preprocess.

- **Housekeeping tick**: §3.4's flat "5 s" became 5 s while active
  (track pending or entries queued) / **30 s while idle** —
  `status_dirty` with no card can never be cleared, so letting it
  drive the tick rate would have meant 12 wakeups/min forever (the
  budget table's "0/min idle" is the intent; the mirror keeps its
  own 300 s deadline). The polling fallback's idle DB poll (30 s)
  needed its own deadline for the same reason.
- **The inotify fd is non-blocking** (§3.1's "drain events"): a
  blocking second `read()` in the drain loop hung the daemon until
  the next DB write — the host test caught it.
- **`minisql.c` was changed** despite §6's "unchanged": a genuinely
  empty HISTORY_TABLE returned −1 (busy), so the caller's baseline
  loop swallowed the first-ever row — an empty-history device would
  never scrobble its first track. An empty leaf root now returns
  the valid "nothing new" (rc 0).
- The `-o` test override still delivers through `log_path +
  ".timeless"` (1.3 legacy naming); the device path is unaffected.

- inotify on UBIFS/Linux 3.10 must be confirmed on device; the polling
  fallback keeps functionality if not available. Event coalescing is
  fine because `newest()` always checks the real DB change-counter
  cookie (the counter folded with the page count, §3.1).
- SQLite journal writes may produce transient busy (`-journal` exists)
  and multiple events; retry backoff + change counter prevent double
  counting.
- ±5 s playback accounting is intentional; the fixed 30 s rule means a
  scrobble lands at 30–35 s of counted playback. This is a deliberate
  simplification and deviates from Last.fm's official "half the track
  or 4 minutes" rule; the log lines remain standard Audioscrobbler
  format. `S` lines are dropped entirely (uploaders ignore them), so
  early track changes produce no entry. If stricter timing is ever
  wanted, lower `SAMPLE_MS` (cost: more wakeups) or calibrate IRQ delta
  rate later.
- **Timeless logs only:** Last.fm and similar services may reject or
  mis-handle `#TZ/UNKNOWN`/timestamp-0 logs; uploaders that support
  timeless lists (e.g. tools that assign times from track lengths at
  upload) are expected to work. This is an accepted product decision:
  the device clock is unreliable and the log is written timeless
  unconditionally.
- Detecting card mount still needs a periodic stat unless a future
  mdev/netlink hook notifies S93; the 5 s/30 s housekeeping tick is
  cheap compared to the removed SD file lookups.
- Legacy `/data/.dpsmod/noscrobble` is obsolete (clock-only mode removed)
  and ignored; only `/data/.dpsmod/scrobble` controls scrobbling (§2.1).
  Do not delete user state on version bumps.
- Removing the scrobbler's clock feature is safe because usage audit
  found no other consumer of `settime.txt`/`clock_ok`/`/data/.dpsmod/clock`;
  the stock player's `system_if_set_system_time`/`hwclock -w --utc`
  and kernel RTC `hctosys` remain the device's time-setting path.
- No kernel audio/DAC code is touched by either part; the settings
  toggle only controls a userspace daemon.

## 6. Inventory

| file | role |
|---|---|
| `dps-l2/mod/scrobbler/scrobbled.c` | daemon: Part B scheduler, inotify, housekeeping, durability (1.4 in 206, 1.5 in 206r2 — the §5 watchdog; **1.6 in 206r4** — the §5 busy-spin fix + stall state; report §29.9/§29.13) |
| `dps-l2/mod/scrobbler/minisql.c` / `tags.c` | the DB/tag readers (minisql gained the empty-table fix, §5) |
| `dps-l2/mod/scrobbler/host_test.sh` | the host semantic battery (inotify, 30 s rule, abandonment, pause, fallback, the 1.5 watchdog + removal greps) — `nix flake check`'s `checks.scrobbler-host` |
| `dps-l2/mod/overlay/etc/init.d/S93_scrobbled` | state-file gate for On/Off (default Off); legacy `noscrobble` / `-n` removed (shipped); 206r2 logs post-start `pidof` liveness to `boot.log` |
| `dps-l2/mod/overlay/etc/init.d/S92_00_dpsmod` | VER 50; the `/data/.dpsmod` migration + SD `adbon`/`adboff` flags; keeps `/data/.dpsmod/scrobble` on reset |
| `dps-l2/mod/libdpsmod/libdpsmod_trace.c` | row 15 toggle worker, 16-row plumbing, label/state, VER 49 |
| `dps-l2/mod/scrobbler/build.sh` | unchanged build command (new includes are libc-only) |
| `specs/scrobbler_spec.md` | this spec |

## 7. Build 207 refactor impact (the refactor's Phase 4)

This section records what the 207 refactor may and may not change. The
shipped contract above is unaffected until a 207 build ships.

- **Frozen (owner's decision, report §29.13): the STALL resume
  policy.** A resume landing inside the 30 s idle-tick window loses
  that resumed interval. The refactor may make the policy explicit and
  deterministically tested, but must not change the observable
  accounting without a separate product decision.
- **Phase 4 scope (minimal):** deadline-edge/DB-watch/metadata fixes,
  the plain-text pending queue hardened (framed, shell-inspectable
  format), parser hardening + fuzz, and a simple pidfile service
  lifecycle. "Keep scrobbler as simple as possible" is the guiding
  constraint — the module split is churn that rides behind the Phase-0
  test oracle, not a goal.
- **§7.3 queue hardening — the documented policy (implemented
  2026-12-20, host battery green):** the queue stays a plain-text line
  queue; three edges are fixed directly.
  - *Bound:* past `PEND_MAX_BYTES` (256 KiB ≈ several hundred scrobble
    lines, several weeks of card-less play) the OLDEST half is dropped
    — whole lines only, one status line per trim (`drop-oldest`; the
    newest history is the valuable end). A queue with no line boundary
    within its newest half is logged and left alone, never cut
    mid-line.
  - *Torn trailing line:* a power loss mid-append can leave a partial
    line; it is discarded ONCE at startup (before any delivery — an
    undeliverable half-line must never ride into the SD log) and never
    delivered by a running flush.
  - *Streaming delivery:* `flush_one` reads line-by-line (never a
    full-queue allocation; a queue is bounded but legacy ones are not).
    Durability is decided by the final `fflush`+`fsync`: on any write
    failure the card side is rolled back to the last whole-line
    position (a torn partial line must never ride into the delivery
    log) and nothing is claimed durable — the queue is re-delivered
    whole. At-least-once on power loss is unchanged; duplicates are
    the accepted cost. The whole-file slurp and re-append on retry is
    gone.
- **Verified device constraint:** the shipped busybox has **no
  `flock`** — single-instance locking must use a mkdir-atomic lock
  directory, `start-stop-daemon -p`, or a tiny C helper; one mechanism
  for every daemon.
- **§7.1 scheduler deadline fixes — the documented policy (implemented
  2026-12-21, red-proven with a phase-locked harness):** the poll wait
  includes the wall-clock probe deadline, and the housekeeping gate opens
  for a stalled track's expiry, so a stalled candidate-mode track falls
  back to wall-clock counting AT the deadline instead of at the next
  idle housekeeping tick (up to `HOUSE_IDLE_MS` = 30 s late in
  production). A stalled track also releases the watchdog and
  polling-fallback DB cadences to the idle rate. The STALL resume
  policy is untouched. The near-threshold `run == 0` "lost interval"
  was investigated and left as a documented no-change: a paused
  crossing OVER-counts coarsely, never loses; the only true loss is
  the frozen STALL residual.
- **§7.2 DB watcher + metadata (implemented 2026-12-21):** the DB watch
  re-arms when the parent directory shows the DB created/moved in while
  its own watch is down; if no watch could be armed the mode line says
  so (honest polling fallback, never a false "inotify" claim). Tags
  fill ONLY gaps — never overwrite valid DB metadata (the folder case:
  a real tag title beats the DB's file-name title). The formatting
  boundary sanitizes whitespace (collapse runs, trim edges) and
  rewrites invalid UTF-8 — stray continuations, truncations,
  overlongs, lone surrogates, > U+10FFFF — to ONE U+FFFD per maximal
  bad subsequence, in a bounded scratch (never in place: U+FFFD
  expands and the write cursor would overtake the read cursor).
- **§7.4 parser hardening (implemented 2026-12-21, red-proven):**
  minisql validates every on-page count/offset before the read it
  guards (cell-count pointer arrays, interior/leaf cell pointers,
  `usable >= 480`, the overflow-pointer read) — the red side was a real
  ASan heap overread in the cell-pointer-array read. tags.c: MP4
  `dl < 16` and 64-bit largesizes, ID3v2.3/v2.4 frame flags (grouping
  and data-length prefixes skipped, compressed/encrypted frames
  skipped, per-frame and whole-tag unsynchronisation de-escaped), lone
  UTF-16 surrogates → U+FFFD, Ogg lacing truncation, DSF/DFF 64-bit
  seek bounds.
- **§7.5 lifecycle — the documented policy (implemented 2026-12-21,
  red-proven):** single-instance is enforced BY THE DAEMON through a
  mkdir-atomic lock directory, `/data/.dpsmod/scrobbler.lock` holding
  the pid (the no-`flock` constraint above). A crashed or SIGKILLed
  daemon leaves a dead lock that the next start detects and cleans;
  pid-reuse is separated from a live lock by comparing the lock pid's
  `/proc/<pid>/comm` against the daemon's OWN comm (not the literal
  "scrobbled" — a literal compare lets any differently-named copy of
  the same binary treat a live lock as stale and take it over). S93 is
  one shared `start|stop|restart|status` path: stop TERMs and waits
  BOUNDED (3 s, 0.1 s steps) on the lock pid, keeping the lock if the
  pid will not go (the daemon removes it at its own exit) and cleaning
  a dead lock; start applies the stage/scrobble gates first, then TERMs
  a live leftover (the UI toggle's `killall` may still be mid-exit in
  the old daemon) with the same bounded wait before launching — a
  running instance at start means "ensure restarted", never a silent
  no-op; status reports the lock pid (exit 3 when not running). The
  206r2 liveness probe is backgrounded — the UI toggle's `S93 start`
  returns without the 1 s sleep. The shipped `.so` toggle
  (`killall; S93 start`) is unchanged; its double-start race is closed
  inside S93 and the daemon. Honest scope: prompt SIGTERM exit was
  ALREADY guaranteed (signal(7) never restarts poll(2), even with
  `SA_RESTART` — the first draft's "SA_RESTART linger" claim was
  measured wrong against HEAD); the sigaction install makes the
  property explicit and the battery pins it.
- The framed, shell-inspectable queue format is what could later
  enable the factory-reset flush option (S38 runs pre-mount/pre-player
  and cannot parse today's format; the loss is documented, §29.13).
- Boot ordering (start scrobbled before the player) is an **observable
  behavior change**, not part of the cleanup: it ships as its own
  flagged change with a dedicated device check, only if separately
  approved.
- The virtual-clock scrobbler test skeleton is a Phase-0 deliverable;
  the existing host/qemu/ASan batteries and the CPU-budget scenario M
  stay green throughout.

