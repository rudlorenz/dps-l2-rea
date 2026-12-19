# Build 206r2 — field debug guide (for a remote agent with adb access)

> The companion record: `dps_l2_report.md` §29.8 (the 206 build) and
> **§29.9 (device round 5 — the stuck-mute/scrobbler/reapply root
> causes this build fixes)**, `specs/fir_personality_spec.md`,
> `specs/scrobbler_spec.md`, `specs/settings_v1_spec.md`. This file
> is the *practical* debugging aid: expected states, the failure
> hypotheses in priority order, and the adb commands to decide
> between them. It assumes the repo is available (for
> `nix flake check` and source reading) but nothing else.

## What build 206r2 is

| item | value |
|---|---|
| `update_13_206r3.upt` | md5 `7ad4267176b6d49bf0b90fc2461ce311` (1.3-clock kernel `80012db2…`, device-proven since 205) |
| `update_11_206r3.upt` | md5 `915e9a63fff55340a06bf88ea58ec40a` (C1 1.1-clock kernel `032fdad1…`, device-proven since 205) |
| kernels | **byte-identical to the shipped v2/206 pair** — any boot-level failure is not this build's kernel |
| rootfs delta vs the flashed 206 | the 206r2 set — `.so` (VER 50), `scrobbled` 1.5, `S92_00_dpsmod` (VER 51), `S93_scrobbled`, `S89adb`/`S95_dpsmark` — **plus the new `S38_00_dpsmod_reset`** (report §29.12) — nothing else (audited) |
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
`scrobbled` 1.5's DB-watchdog poll + S93 liveness logging.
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

**The volume-register map (round-5 decode, report §29.9)**: the
ES9038PRO has eight volume regs, 16–23 = volume1–8 (0.5 dB steps,
`latch_vol`=1 — any volume-reg write re-latches the whole set). The
kernel's volume setters **chip-write only regs 20–23** (they cache
all eight) — that is the mute/restore set the kernel's own filter
caves ride, and the 206r2 script mutes exactly it. Regs 16–19 are
written only by the stream-boundary re-sync
(`resume_es9038_pro_status`, regs 1..23 from cache).

## 1. FIR Filter Character (row 14)

The row's pick runs `/data/.dpsmod/fir.sh` (regenerated per pick): mute regs
**20/21/22/23** raw (`0xFF` — the exact register set the kernel cave's own
volume setters write; the 206 build muted 16/17, which the cave's restore
never reaches: the round-5 stuck mute, report §29.9), 200 ms, upload 128+16
coefficients (the vendor loader sequence — reg 32 address / regs 33–36
LSB-first / reg 37 `0x02` pulse per word, both stages end `0x04`, engage
`0x05`), 200 ms, then restore volume via
`amixer cset 'ES9038_PRO Digital Filter' 9+iir` (the kernel's IIR cave
restores regs 20–23 **from the driver cache**, which the raw writes never
touched — now the exact inverse of the script's mute). The Standard pick
runs the same script with a `reg37 0x00` disengage instead of the upload.

**Expected audible behavior**: a pick during playback = ~1–1.5 s of silence
(the mute window), then the character. **The first track after every boot**:
the character engages ~1–2 s into it (the boot reapply waits for the codec
rails, which only power up at the first stream — a small dip, then the
character; report §29.9). While a character is engaged the Digital Filter
row's label shows **"NOS"** (the reg-37 route marker), re-pulled live.

**Symptom: stuck muted after a pick** (should be fixed in r2 — if it
recurs, the restore failed). Check + fix:

```sh
echo 20 > $T; dmesg | tail -n 2     # 0xFF = the restore did not run
echo 21 > $T; dmesg | tail -n 2
echo 16 > $T; dmesg | tail -n 2     # 0xFF here = something raw-muted 16/17 (the 206 bug class)
# restore by hand:
amixer cset name='ES9038_PRO PCM Volume' 100 2>/dev/null || \
amixer cset name='ES9038_PRO Digital Filter' 9   # the cave restores 20-23 from cache
# regs 16/17 only recover via a stream boundary (stop + new track) - resume_es9038_pro_status
# or just reboot: cold boot re-writes regs from the driver
```

The prepared fallback if the cave restore ever fails on chip is the dmesg
readback: `echo 20 > $T`, parse `data:0x..`, write it back raw — spec
`fir_personality_spec.md` §1.

**Symptom: pick sounds identical to before** — the upload didn't take. Check
reg 37 (`0x05`?), then look for the raw writes in dmesg (each `es9038_test`
write printks). If reg 37 = 0x05 but no audible change: coefficients didn't
land (address/byte order hypothesis) — capture `dmesg | grep -c es9038`
during a pick (expect ~866 write lines + 2 cave reads).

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

## 6. Ordered triage if 206r2 misbehaves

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
