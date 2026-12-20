# Build 206r4 — field debug guide (for a remote agent with adb access)

> The companion record: `dps_l2_report.md` §29.8 (the 206 build) and
> **§29.9 (device round 5 — the stuck-mute/scrobbler/reapply root
> causes this build fixes)**, `specs/fir_personality_spec.md`,
> `specs/scrobbler_spec.md`, `specs/settings_v1_spec.md`. This file
> is the *practical* debugging aid: expected states, the failure
> hypotheses in priority order, and the adb commands to decide
> between them. It assumes the repo is available (for
> `nix flake check` and source reading) but nothing else.

## What build 206r4 is

| item | value |
|---|---|
| `update_13_206r4.upt` | md5 `2e4eabcaf59f9e658ec47003340d2dbd` (1.3-clock kernel `80012db2…`, device-proven since 205) |
| `update_11_206r4.upt` | md5 `b06850bda0bf6e4a86d3373e117b24b8` (C1 1.1-clock kernel `032fdad1…`, device-proven since 205) |
| kernels | **byte-identical to the shipped 205/206 pair** — any boot-level failure is not this build's kernel |
| rootfs delta vs the 205 base | the campaign set — `.so` (VER 54), `scrobbled` 1.7, `S92_00_dpsmod` (VER 55), `S93_scrobbled`, `S89adb`/`S95_dpsmark`, `adbserver.sh`, `hiby_player.sh`, `keymap-example.txt` — **plus the `S38_00_dpsmod_reset`** (report §29.12/§29.13) — nothing else (audited) |
| state dir | **`/data/.dpsmod`** (SD mirror `<SD>/.dpsmod`; the old `<SD>/dpsmod` is a harmless leftover, deliberately left in place — nothing has written it since 206) |
| adb | **OFF by default** (see below) |

206r2 = the 206 feature set (FIR "Filter Character" row 14, the
Scrobbler row 15 + the 1.4 event-driven rework, the §29.7 wrap fix,
the state-dir rename, the adb gate) **plus the round-5 fixes**: the
FIR apply script mutes regs 20–23 (the set the kernel cave's own
volume setters restore — the 206 script muted 16/17, which the
restore never reaches: the pick-during-playback stuck mute), the
Standard pick rides the same script, the FIR boot reapply waits for
the codec rails and verifies via the reg-37 readback (the t+6
one-shot NACKed silently unless playback had started — the
"sometimes applies seconds into the track" lottery), the Digital
Filter row shows "NOS" while a character is engaged, and
`scrobbled` 1.5–1.7's DB-watchdog poll + S93 liveness logging.
**Rebuilt before the first flash (§29.10)**: the fake-chip harness
caught the FIR data bytes going to regs 31–34 instead of the
datasheet's regs 33–36 (`"3%d"` with `j+1` in `fir_emit_word`), so
on the 206 build every personality's coefficients landed scrambled
(byte0 spammed THD-C3, byte1 overwrote the RAM address). Fixed to
regs 33–36 LSB-first = the kernel's own loader sequence; **the
characters are heard as designed for the first time on this
build** — a listen across the safe six is a meaningful check, not
a repeat of the earlier (scrambled) auditions.

## What 206r3 fixes over the flashed 206r2 (report §29.12)

Found by the 206r2 flash session:

- **The ~10 s reapply loop** — the reg-37 verify required the
  literal `data:0x05` but the kernel prints `data:0x5` (no zero
  padding), so the boot loop re-applied the boot-time character at
  every audio edge for up to 24 h, stomping menu picks. 206r3
  value-parses the readback, re-reads the picked state every
  second (picks and the Digital Filter pick's reset always win),
  cancels on Standard, bounds failed verifies at 5 applies, and
  never rewrites the state file. Expect: **one** apply ~1–2 s into
  the first track, confirmed via `data:0x5`, then silence from the
  loop.
- **Factory reset now resets the homebrew settings** — the new
  `S38_00_dpsmod_reset` watches the vendor `recovery_all` flag
  before S39 and wipes `/data/.dpsmod` (the vendor wipe's glob and
  `ls` both skip dotfiles, which is how the state survived resets
  at all). After a reset the rows land on the stock defaults:
  DF Fast Min-Phase, IIR 50 kHz, DPLL 15, JET/Dither/THD Off,
  FIR Standard, Scrobbler Off. The SD mirrors keep the logs.
- **Absent-state defaults = the stock image** on every fresh boot:
  the IIR row shows and applies 50 kHz (was forced 47.44), the
  DPLL row displays 15 (was 1), the JET row displays Off (was On).
  Every Digital Filter pick re-asserts the saved IIR (the kernel's
  NOS-exit path used to stomp it to 47.44 regardless of the row).

Quick round-6 checks: FIR pick during playback must *stick* (no
revert within ~10 s); pick a character → reboot → change the
Digital Filter before the first track → nothing applies at the
first stream and row 14 shows Standard; factory reset → all rows
at stock; `cat /data/.dpsmod/fir37` reads `data:0x5` while a
character is engaged.

## What 206r4 fixes over the flashed 206r3 (report §29.13)

Found by the 206r3 flash session (the round-7 probe):

- **The ~9 s apply** — one personality apply meant ~870
  individual `es9038_test` sysfs writes at ~7–10 ms each. 206r4
  routes the apply through the kernel's own NOS cave: the `.so`
  swaps its stage-1 table into the kernel's rodata table (phys
  `0x41d5a4`) via `/dev/mem`, fires `amixer cset …Digital Filter
  8` (the cave: kernel-speed upload, the full all-eight-reg
  mute, `FIR_EN(1)` engagement with the cache's shape bits
  cleared to 000), then writes the unity pulse back so the stock
  DF→NOS entry stays honest. A pick now applies in **~0.5–1 s**
  with one short mute — no seconds of the old filter playing at
  the wrong level.
- **The mute that wasn't** — the round-5 decode had the script
  muting only regs 20–23, which the round-7 probe showed are not
  even in the audible path mid-playback (reg 20 read `0xFF` for
  the whole upload while playback continued). The completed
  setter decode: every cave mutes and restores **all eight**
  volume regs. The fallback script now mutes 16–23 (exactly
  inverted by the closing cset); the primary route gets the
  kernel's own full mute for free.
- **Shape-bit coherence** — after a character apply the cache's
  reg-7 shape bits now sit at 000 (the true programmable-FIR
  position, what the kernel's own NOS route writes), so the
  state survives every stream-start resume. Side effect: the
  Digital Filter row shows **NOS** while a character is engaged
  — the truthful display for the prog-FIR position.

Round-7 quick checks: a mid-track pick applies in ~1 s (one
short mute, no 9 s of the old sound); the boot engagement is
equally fast; the stock DF→NOS still sounds like NOS Pulse after
any character apply; a character survives track changes. adb
confirmations: `dmesg | grep -a index:37` shows ONE apply line
per boot; reg 7 reads `data:0x2`-family (shape 000) while a
character is engaged.

## What the VER-52 pre-flash re-roll fixes (report §29.13, the first review round)

Found by the external review of the never-flashed r4 build:

- **FIR applies are serialized** (a process-wide mutex covers the
  kernel-table swap → cave cset → unity restore, the Digital Filter
  pick's cset, and the boot reapply's cset); the boot reapply's tick
  re-reads the state after its 500 ms wait, so a pick landing inside it
  is never stomped by the stale boot value.
- **The kernel-table swap is a checked transaction**: an identity
  preflight reads the table first and refuses to write anything if it
  is not the expected image (a wrong address or a crashed-apply
  leftover); a partial write always attempts the unity repair; a failed
  repair latches a session `dead` flag (script-only after that).
  *[Corrected in the round-2 re-roll below: the allow-list also
  admitted the exact STOCK kernel table via the HiBy Ref
  personality — a stock kernel is now refused too.]*
- **Applies return their real status** and a menu pick verifies the
  engagement — a pick taken while playback is stopped (codec rails
  down) does not pretend to have engaged; the saved Digital Filter
  shape is re-asserted so the chip is not left at Fast Linear.
  *[Round 2: such a failed pick now also rolls the firchar row BACK
  to what actually plays — re-pick during playback to land the
  character.]*
- **Standard reconciles the saved DF shape** — after character →
  Standard the chip plays the user's saved filter again (or kernel-NOS
  if that is what the DF row held), not silently Fast Linear.
- **The fresh-boot contract**: the boot reapply now asserts DPLL 15 and
  the reg-13 all-off pattern on every boot when no pick exists — the
  shipped kernels' cache defaults were the A2l set (DPLL 1, Jitter ON),
  so a fresh flash or factory reset used to run the chip at A2l values
  while the rows displayed stock. The rows and the hardware now agree
  from the first track.
- **Scrobbler 1.6**: the scheduler's poll timeout was a tautology
  whenever a track was pending — ~100% CPU for the whole pending
  period, **indefinitely** after a pause before the 30 s rule. Timeouts
  are absolute deadlines now, plus a stall state (a pending-but-silent
  track idles; resuming restarts the counting). Gated by a new
  CPU-budget scenario in the host battery.
- Small: `filt_apply` bounds-guards its index; the DPLL scale dialog no
  longer leaks a decoded bitmap per open; `sh()` decodes exit statuses
  and can no longer spin on a `waitpid` error.

Review checks for this round: everything above, plus a **paused-then-
resumed track still scrobbles** (the stall state), and on a factory
reset the **DPLL row shows 15 / JET row Off and the chip matches**
(`echo 12 > $T` → `data:0xFA`-family, `echo 13 > $T` → `data:0xC0`).
Known limitation (deferred): the settings rows are detected by the
English row-0 label — non-English languages don't get the custom rows
(the fix needs a device-verified structural signature; §29.13).

## What the VER-53 round-2 re-roll fixes (report §29.13, the second review round)

A second review of the VER 52 tree found ten more issues — the sharpest
was that **the round-1 claim "stock kernels are refused" was false**:

- **The STOCK kernel table is refused now.** The HiBy Ref personality
  IS the stock V1.3 stage-1 table verbatim (that is its point), so the
  round-1 identity allow-list admitted an unpatched stock kernel and
  would have corrupted its rodata. VER 53 excludes it; a crashed
  HiBy-Ref swap still ENGAGES via the script route, but the kernel
  table itself stays non-unity until reboot (VER 54's gate latches
  it and never writes it — see the round-3 card).
- **Locking is fully transactional**: the pick holds the mutex across
  the state read + write + apply + verify + the failure reconcile (no
  unlock window for a newer pick to be stomped); the boot tick locks
  before its state re-check and honors the apply's return; the
  Digital Filter pick commits its state only after a successful cset.
- **Failed picks roll back**: the firchar row returns to what actually
  plays (re-pick during playback to land the character); Standard's
  failures are handled too, and the disengage is verified
  (reg 37 = 0; saved-NOS Standard re-engages kernel NOS and verifies
  reg 37 = 5, with a volume-restore fallback if the cave cset fails).
- **A dirty kernel table is a self-healing state**: the unity restore
  is retried and read-verified (round 3 made the post-cset restore and
  the partial repair READ-verified too — round 2 checked only the
  write()'s return), the dead latch re-attempts one
  verified repair before every refusal, and while gated every NOS
  cave path engages NOS through the raw script instead (never upload
  an unknown table as "NOS"); the rails-down boot NOS cset is skipped
  with a log (re-pick NOS during playback).
- **The boot give-up reconciles** (after 5 failed tries the saved DF
  shape is re-asserted and the row drops back to Standard instead of
  claiming a character the chip never played), and a FIR character
  picked in the first 6 s survives the t+6 boot cset (F8 closed).
- **`fir.sh` is fail-fast** (`set -e`): a failed raw write or cset can
  no longer be masked by a successful closing amixer.
- **Scrobbler 1.7**: a paused track one sample short of the 30 s rule
  no longer polls every millisecond (the near-threshold storm); the
  60 s wall-clock probe works while a track is stalled; a stalled
  track rides the 30 s idle tick instead of 5 s forever.

Round-2 review checks: **a paused-then-resumed track right before the
30 s rule still scrobbles, with no heat/CPU spike while paused**
(scrobbler 1.7's full-gap re-arm); **a pick that fails (taken while
stopped) leaves the row at the previous character** — re-pick during
playback; **pick a character in the first seconds after boot, before
any track starts** — it must still be engaged after the first track
(the t+6 guard). The harness now gates all of this with REAL failure
seams (the round's own meta-finding was that the round-1 failure-path
tests could never fail).

## What the VER-54 round-3 re-roll fixes (report §29.13, the third review round)

A third review of the VER 53 tree found the remaining issues in
failure-state coherence. The scrobbler STALL item was **accepted as-is
(the owner's call)** — a resume inside the 30 s idle-tick window loses
that resumed interval; `scrobbled` stays 1.7:

- **A failed pick no longer disengages the engaged character.** The
  reconcile re-reads reg 37 under the lock: still engaged (0x5) → the
  row KEEPS the previous character and only the volumes/iir are
  restored; verified disengaged (0x0) → the row commits Standard plus
  the saved Digital Filter shape (the old code blindly re-asserted the
  saved shape, which DISengages the custom FIR — the row claimed a
  character the chip had stopped playing).
- **A failed boot apply reconciles at the FIRST failed edge** (the
  same state-aware reconcile, under the same lock hold), not only at
  the 5-try give-up — a one-failed-edge-then-pause session no longer
  sits shape-cleared or volume-muted until the next playback.
- **The kernel-table gate is persistent and two-cause**: an identity
  refusal or a `/dev/mem` read failure now ARMS it too (a stock/junk
  table is never one DF→NOS pick away from being uploaded as "NOS"),
  it persists to `/data/.dpsmod/kmemgate` across player restarts, the
  UNTRUSTED arm is never written (no blind unity write into a stock
  kernel's rodata — it re-checks read-only each apply and clears after
  a reboot resets the table), and the DIRTY arm (our own broken swap)
  still self-heals through the verified repair. The post-cset restore
  and the partial repair are read-back-verified now (a write that
  reports success but leaves stale bytes latches the gate).
- **The remaining races**: the boot give-up re-reads the firchar state
  under the lock and hands the chip to a newer pick (the retry budget
  also resets when a new character is adopted); the t+6 saved-filter
  guard re-reads data33 under the lock (an early DIGITAL FILTER pick
  survives it too, not just an early FIR pick); a gated NOS pick whose
  raw script fails still restores the volumes; and the IIR/DPLL/
  reg-13/scale rows commit their state files only after a successful
  cset (a failed cset no longer leaves the row claiming a value the
  chip never got).

Round-3 review checks: mostly invisible without forced failures — the
interesting new observable is `/data/.dpsmod/kmemgate`: it should NOT
exist on a healthy device (the identity check passes and the gate
never arms). If it appears, the kernel-table route went untrusted or
dirty, the script fallback carried the session (safe by design), and
the gate clears itself after the next verified repair or a reboot
with a clean table.

## Step 0 — turning adb on (do this BEFORE the first 206 boot)

adb is gated now. To have it during the validation session: put an **empty
file named `adbon` in the SD card root**, then boot (S92 consumes it, writes
`/data/.dpsmod/adb`, and starts adbd immediately — no second boot needed).
To turn it off again: `adboff` file the same way. Manual equivalent with a
shell already available:

```sh
mkdir -p /data/.dpsmod; echo 1 > /data/.dpsmod/adb
/sbin/adbserver.sh &        # the gate script spawns the respawn loop
```

If the player is crash-looping and adb never comes up: every boot mirrors
logs to `<SD>/.dpsmod/` (S95 + hiby_player.sh's tosd) — read `boot.log`,
`dpsmod.log` (only if the .so was built with logging — the FINAL build
logs nothing), and `results` off the card over USB storage. The player
wrapper reboots the box after every player exit; two exits < 90 s in a
row auto-disable the mods (`/data/.dpsmod/disable` appears, stock player
runs — if the boot-loop stops after 2-3 reboots, that was the safety net,
and the crash evidence is in the last pre-disable `boot.log` on the card).

## The register convention (all adb checks)

```sh
T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test
# read (single field): the value printks to dmesg
echo 7  > $T; dmesg | tail -n 3      # reg 7: shape [7:5] | iir [2:1] (+mute bit 0 in stop RMWs)
echo 37 > $T; dmesg | tail -n 3      # reg 37: 0x00 stock, 0x05 custom-FIR engaged
echo 20 > $T; dmesg | tail -n 3      # reg 20: volume5 (the driver's ch1 setter writes 20/22; 0xFF = muted)
echo 21 > $T; dmesg | tail -n 3      # reg 21: volume6 (the ch2 setter writes 21/23)
echo 16 > $T; dmesg | tail -n 3      # reg 16: volume1 (the driver caches it but never live-writes it)
echo 12 > $T; dmesg | tail -n 3      # reg 12: DPLL nibble
# write (two fields): raw I2C, bypasses the driver cache
echo "37 0x05" > $T
```

Chip answers only with the rails up — read during **idle playback muted**, or
expect NACK windows (`es9038_i2c_read` errors in dmesg are normal while
paused). Reg 7's stock baseline on this unit: `0x40`-family (iir 0, shape 2).

**The volume-register map (round-7 decode, corrected in §29.13)**: the
ES9038PRO has eight volume regs, 16–23 = volume1–8 (0.5 dB steps,
`latch_vol`=1 — any volume-reg write re-latches the whole set). The
kernel's volume setters chip-write **all eight** (per channel:
`0x8034b96c` → regs 20/22/16/18, `0x8034b8d8` → 21/23/17/19, each from
its driver-cache slot — the round-5 decode had stopped after the first
two calls and missed the post-epilogue pair) — that is the mute/restore
set every kernel filter cave rides, and the fallback script's raw mute
now matches it exactly (all eight ← `0xFF`). The audible pair mid-track
is regs 16/17; the old 20–23-only mute was inaudible during playback.

## 1. FIR Filter Character (row 14)

A pick normally takes the **kernel-table route** (206r4, §29.13): the `.so`
swaps its stage-1 table into the kernel's rodata table via `/dev/mem`
(identity-checked first — a wrong address, a foreign kernel, or an
unpatched STOCK kernel is refused, never blind-written; a dirty table
from a crashed swap self-heals: a verified unity repair re-attempts at
every apply, and while it stays gated the NOS cave is never fired), fires `amixer cset 'ES9038_PRO Digital Filter' 8`
(the kernel's own NOS cave: all-eight-reg mute, kernel-speed upload,
`FIR_EN(1)` engage with the cache's shape bits cleared, volume restore),
then writes the unity pulse back so the stock DF→NOS entry stays honest.
If `/dev/mem` cannot be used, the pick falls back to
`/data/.dpsmod/fir.sh` (regenerated per pick): mute regs
**16–23** raw (`0xFF` — all eight volume regs, the exact register set the
kernel cave's own volume setters restore, report §29.13), 200 ms, upload 128+16
coefficients (the vendor loader sequence — reg 32 address / regs 33–36
LSB-first / reg 37 `0x02` pulse per word, both stages end `0x04`, engage
`0x05`), 200 ms, then restore volume via
`amixer cset 'ES9038_PRO Digital Filter' 9+iir` (the kernel's IIR cave
restores **all eight** regs from the driver cache, which the raw writes
never touched — the exact inverse of the script's mute). The Standard
pick runs the same script with a `reg37 0x00` disengage instead of the
upload — and since VER 52 it then closes with the **saved** Digital
Filter shape's cset (or `8` = kernel NOS if the saved filter is NOS), so
the chip never silently falls back to Fast Linear while the DF row claims
the user's pick (report §29.13, the pre-flash review).

**Expected audible behavior**: a pick during playback = ~0.5–1 s (the
kernel-cave route: one short mute, then the character). **The first
track after every boot**: the character engages ~1–2 s into it (the
boot reapply waits for the codec rails, which only power up at the
first stream — one short mute, then the character; report §29.13).
While a character is engaged the Digital Filter row's label shows
**"NOS"** (the mixer value sits at 8 — the truthful display for the
programmable-FIR position), re-pulled live.

**Symptom: stuck muted after a pick** (the 206-era bug is re-attributed
in §29.13 to the scrambled emit, and the volume decode is corrected —
if a mute ever recurs, the cave restore failed). Check + fix:

```sh
for r in 16 17 18 19 20 21 22 23; do echo $r > $T; done; dmesg | tail -n 9
# any 0xFF = the cave's closing restore did not run
# restore by hand (the cave discipline restores ALL EIGHT regs from cache):
amixer cset name='ES9038_PRO Digital Filter' 9
# a failed restore recovers at the next stream boundary, or reboot: cold
# boot re-writes regs from the driver cache
```

The prepared fallback if the cave restore ever fails on chip is the dmesg
readback: `echo 16 > $T` (and `echo 17 > $T`), parse `data:0x..`, write
the values back raw — spec `fir_personality_spec.md` §1.

**Symptom: pick sounds identical to before** — the upload didn't take.
Check reg 37 (`0x05`?). On the 206r4 kernel-table route a pick shows
almost nothing in dmesg (the cave's own I²C writes don't printk —
that's the point), so verify the chain directly: after a pick the
kernel table must hold the unity pulse again (the restore), and the
*next* pick of a different character must audibly differ. If the
route fell back to the script (check for `es9038_write` lines in
dmesg during a pick — ~875 of them), the apply still works, just
slow; the triggers are an unopenable `/dev/mem`, an identity-check
refusal (the kernel table did not read back as the expected image),
or a latched dead route after a partial write whose repair failed.

**Symptom: artifacts/noise during playback** with a personality engaged —
the kernel's coefficient math disagrees with the model. Switch the row to
Standard (reg 37 `0x00` + the IIR cave), confirm the noise is gone, and
record which personality; the row is per-personality revertible and all
kernels are RAM-volatile (a reboot clears everything back to stock).

**Expected states:** personality engaged → reg 37 reads `0x05`; Standard →
`0x00`. Suspend/resume: reg 37 is RAM-volatile and **unprobed** — after a
resume expect possible silent fallback to the built-in shape (row title will
still claim the personality; re-pick to re-engage). DSD playback bypasses
the FIR entirely — do not "hear" personality differences on DSD.

**Cross-row rules (by design, not bugs):** any pick in the Digital Filter
picker (shapes 0–7, incl. its own NOS) resets the firchar row to Standard —
the kernel re-routes oversampling. After using the picker's own NOS, picking
firchar Standard lands on shape 0 (Fast Linear) because the kernel's NOS
engage cleared the cache's shape bits — re-pick the wanted shape once.

## 2. Scrobbler (row 15 + `scrobbled` 1.5)

Default **Off**: absent `/data/.dpsmod/scrobble` = no daemon at all. Row 15
toggles it live (killall / S93 start).

```sh
ps | grep scrobbled                       # absent after boot = correct default
cat /data/.dpsmod/scrobble               # 1 = On (user toggled)
cat /data/.dpsmod/scrobbled.log          # the daemon's status log
cat /mnt/sd_0/.scrobbler-timeless.log    # scrobbles (timestamp 0, #TZ/UNKNOWN)
grep scrobbled /data/.dpsmod/boot.log    # S93's per-boot branch lines (also on the SD mirror)
ls /data/.dpsmod/                        # state dir after migration
```

- **The round-5 report was "no scrobble log even when On"** — the shipped
  1.4 binary passes the full pipeline under qemu, so the failure was
  device-only. 1.5 answers both surfaces: a **watchdog** polls the DB at
  the housekeeping cadence (5 s active / 30 s idle) *even with inotify
  armed* — so a silently-dead inotify delivery only costs a one-tick
  detection lag, and the `watchdog caught a DB change the watch missed`
  status line is the on-device proof that the device filesystem's
  inotify is dead (keep it in the report if you see it).
- Two pre-flash edge fixes ride this build (host/qemu-gated, report
  §29.10): a transient SD write failure while the card stays mounted
  now schedules an automatic ~30 s (`RETRY_MS`) redelivery instead of
  waiting for the next scrobble or a card cycle, and a DB replacement
  carrying an identical SQLite change counter is detected (the watch
  cookie folds the page count in — relevant to cp-style replaces;
  normal player writes always bump the counter).
- S93 now logs the branch per boot in `boot.log` (readable off the SD
  mirror without adb): `scrobbled disabled (scrobble state Off)` /
  `scrobbled started rc=0` + `scrobbled alive after start` /
  `scrobbled NOT running 1 s after start` (the last = the daemon dies at
  startup — capture `/data/.dpsmod/scrobbled.log`'s last lines, if any).
- If inotify init fails outright it logs `db watch: polling fallback` and
  works as in 1.3 (5 s/30 s DB polls — scrobbles may lag ~30 s; that is
  spec behavior, not a hang).
- The rule is **30 s fixed** — no S lines, no half-length heuristic. A track
  abandoned at 29 s produces NO entry: intended.
- The status log mirrors to `<SD>/.dpsmod/scrobbled.log` at most every 300 s
  and only when changed — a stale mirror is normal.
- Manual exercise: `echo 1 > /data/.dpsmod/scrobble; /etc/init.d/S93_scrobbled start`,
  play a FLAC for 40 s, then read the log.

## 3. The menu fix (§29.7) — its first flash

With the scale dialogs validated on v2, 206's new device question is the wrap:
enter Playback Settings, PREV on the first row — it must land on the **last
row (15: the Scrobbler row)** with the window at rows 9..15, **on every
re-entry** (back out and return, several times — the old bug was sticky and
heap-lottery "sometimes"). ENTER on rows 9..15 must keep working after
re-entry. The old failure signature (wrap to Channel
Balance, rows 2..8, sticky) is reproduced in `nix flake check` — if it
reappears, the source regressed, not the device.

## 4. The rename (/data/mod → /data/.dpsmod)

S92's first-206-boot block migrates the surviving user files
(keymap.txt, iir/dpll/jit/dith/thd, fps, scrobble, the scrobble history
scrobbler.log/*.pending, the nod* flags) and removes `/data/mod`. If
anything still references the old path it breaks loudly (ENOENT), not
silently. Device-side audit:

```sh
ls -la /data/ | grep -E "mod|dpsmod"     # .dpsmod present, mod gone
grep -r "/data/mod" /etc/init.d/ /usr/bin/hiby_player.sh /sbin/adbserver.sh  # expect nothing
cat /data/.dpsmod/boot.log               # the migration line + version install line
```

Keymap: `<SD>/.dpsmod/keymap.txt` is the source of truth; S92 copies a
surviving old `<SD>/dpsmod/keymap.txt` across once. If remapping is dead,
check the SD mirror path first.

Rollback to any pre-206 firmware: the old S92 recreates `/data/mod` and
works there; the leftover `/data/.dpsmod` is ignored (harmless).

## 5. The adb gate

Everything funnels into `/sbin/adbserver.sh`, which exits 0 unless
`/data/.dpsmod/adb` exists. One caveat to watch: **with the flag present but
adbd unable to run**, the respawn loop (`while [1]; do adbd; sleep 1; done`)
burns a wakeup per second — `ps` for `adbserver.sh`+`adbd`; if you see the
loop without a working `adb devices`, kill the loop and debug adbd directly
(`killall adbserver.sh`). The `mass_storage,adb` gadget config stays armed,
so USB storage is never affected by the gate.

## 6. Ordered triage if 206r4 misbehaves

1. `cat /data/.dpsmod/boot.log` — S92's migration + version lines, player
   start/exit lines, the crashcount story, the scrobbler branch lines.
2. `nix flake check` in the repo — rules out a source/flash divergence
   (all three device-round failure classes of the campaign are emulated
   or unit-tested there, §29.6/§29.7/§29.9).
3. `/data/.dpsmod/mode` = 7 (all mods); `disable` present = the safety net
   fired (2 early exits) — the last crash's evidence is on the SD mirror.
4. Per-feature sections above.
5. Last resort: flash `update_13_205.upt` (v2, VER 45/46) — device-proven;
   the S92 version mismatch resets state, and `/data/.dpsmod` leftovers are
   harmless to it.

**The old `<SD>/dpsmod` folder** is a leftover of the pre-206 mirror
(verified: nothing in 206/206r2 writes it). It is deliberately left in
place — delete by hand if the clutter bothers; S92 migrates the keymap
out of it on the first boot and logs that to `boot.log`.
