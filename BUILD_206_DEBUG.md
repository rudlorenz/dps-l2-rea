# Build 206 — field debug guide (for a remote agent with adb access)

> The companion record: `dps_l2_report.md` §29.8 (the build), §29.6/§29.7
> (the two previous device-round root causes), `specs/fir_personality_spec.md`,
> `specs/scrobbler_spec.md`, `specs/settings_v1_spec.md`. This file is the
> *practical* debugging aid: expected states, the failure hypotheses in
> priority order, and the adb commands to decide between them. It assumes
> the repo is available (for `nix flake check` and source reading) but
> nothing else.

## What build 206 is

| item | value |
|---|---|
| `update_13_206.upt` | md5 `de9fe7a1046423aebdd04ceb040ed63a` (1.3-clock kernel `80012db2…`, device-proven since 205) |
| `update_11_206.upt` | md5 `f7c63eac9308c1d508c8f258ae8cf035` (C1 1.1-clock kernel `032fdad1…`, device-proven since 205) |
| kernels | **byte-identical to the shipped v2 pair** — any boot-level failure is not 206's kernel |
| rootfs delta vs v2 | `.so` (VER 47, both hardlinked copies), `scrobbled` 1.4, `S92_00_dpsmod` (VER 48), `S93_scrobbled`, `S95_dpsmark`, `S89adb`, `hiby_player.sh`, `/sbin/adbserver.sh`, `keymap-example.txt` — nothing else (audited) |
| state dir | **`/data/.dpsmod`** (renamed from `/data/mod`; SD mirror `<SD>/.dpsmod`) |
| adb | **OFF by default** (see below) |

206 contains: the FIR "Filter Character" row 14 (picker, safe six kernels,
userspace push), the Scrobbler row 15 toggle (daemon off by default, 1.4
event-driven rework), the §29.7 PREV-wrap fix (VER 46's slot-verification
re-poke — this is its first flash), the state-dir rename with migration,
and the adb gate.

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
echo 16 > $T; dmesg | tail -n 3      # reg 16: channel-1 volume (0xFF = muted)
echo 12 > $T; dmesg | tail -n 3      # reg 12: DPLL nibble
# write (two fields): raw I2C, bypasses the driver cache
echo "37 0x05" > $T
```

Chip answers only with the rails up — read during **idle playback muted**, or
expect NACK windows (`es9038_i2c_read` errors in dmesg are normal while
paused). Reg 7's stock baseline on this unit: `0x40`-family (iir 0, shape 2).

## 1. FIR Filter Character (row 14) — the highest-risk item (unprobed on chip)

The row's pick runs `/data/.dpsmod/fir.sh` (regenerated per pick): mute regs
16/17 raw (`0xFF`), 200 ms, upload 128+16 coefficients (the vendor loader
sequence — reg 32 address / regs 33–36 LSB-first / reg 37 `0x02` pulse per
word, both stages end `0x04`, engage `0x05`), 200 ms, then restore volume via
`amixer cset 'ES9038_PRO Digital Filter' 9+iir` (the kernel's IIR cave
restores regs 16/17 **from the driver cache**, which the raw writes never
touched). The protocol words are decoded verbatim from the vendor loader
(§26.3) but were never run on the chip — the planned v2 probe was skipped by
the owner's decision (straight-to-build).

**Symptom: stuck muted after a pick** (the #1 risk — the volume restore
failed). Check + fix:

```sh
echo 16 > $T; dmesg | tail -n 2     # both channels 0xFF?
echo 17 > $T; dmesg | tail -n 2
# restore by hand (two-step: the put skips same-value writes):
amixer cset name='ES9038_PRO PCM Volume' 100 2>/dev/null || \
amixer cset name='ES9038_PRO Digital Filter' 9   # the cave restores from cache
# or just reboot: cold boot re-writes regs from the driver
```

If the cave restore is found to not restore regs 16/17 (the hypothesis is
wrong), the fallback fix is the dmesg readback: `echo 16 > $T`, parse
`data:0x..`, write it back raw — spec `fir_personality_spec.md` §1 (the
probe path we didn't take).

**Symptom: pick sounds identical to before** — the upload didn't take. Check
reg 37 (`0x05`?), then look for the raw writes in dmesg (each `es9038_test`
write printks). If reg 37 = 0x05 but no audible change: coefficients didn't
land (address/byte order hypothesis) — capture `dmesg | grep -c es9038`
during a pick (expect ~864 write lines + 2 cave reads).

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

## 2. Scrobbler (row 15 + `scrobbled` 1.4)

Default **Off**: absent `/data/.dpsmod/scrobble` = no daemon at all. Row 15
toggles it live (killall / S93 start).

```sh
ps | grep scrobbled                       # absent after boot = correct default
cat /data/.dpsmod/scrobble               # 1 = On (user toggled)
cat /data/.dpsmod/scrobbled.log          # the daemon's status log
cat /mnt/sd_0/.scrobbler-timeless.log    # scrobbles (timestamp 0, #TZ/UNKNOWN)
ls /data/.dpsmod/                        # state dir after migration
```

- 1.4 wakes on **inotify** (the media DB watch). If inotify fails on this
  kernel/UBIFS (unproven on device), it logs `db watch: polling fallback`
  and still works (5 s/30 s DB polls — scrobbles may lag ~30 s after the
  fallback first notices a track; that is spec behavior, not a hang).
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

## 6. Ordered triage if 206 misbehaves

1. `cat /data/.dpsmod/boot.log` — S92's migration + version lines, player
   start/exit lines, the crashcount story.
2. `nix flake check` in the repo — rules out a source/flash divergence
   (both device-round crash classes of the campaign are emulated there).
3. `/data/.dpsmod/mode` = 7 (all mods); `disable` present = the safety net
   fired (2 early exits) — the last crash's evidence is on the SD mirror.
4. Per-feature sections above.
5. Last resort: flash `update_13_205.upt` (v2, VER 45/46) — device-proven;
   the S92 version mismatch resets state, and `/data/.dpsmod` leftovers are
   harmless to it.
