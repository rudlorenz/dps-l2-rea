#!/bin/bash
# Init-script semantic tests (host, no device): S92_00_dpsmod, S93_scrobbled,
# S89adb, S95_dpsmark and usr/bin/hiby_player.sh run UNMODIFIED inside a
# sandbox root, with their absolute device paths rebased to that root and
# stub binaries placed at the rebased paths.  Everything the device rounds
# depend on is asserted: the scrobble gate variants, the self-test stage
# skip, the post-start liveness lines (a fake pidof; backgrounded in 207
# §7.5, so the battery polls for them), the 207 §7.5 lock lifecycle
# (status via the lock pid, start over a live lock = TERM + bounded wait +
# launch, a stuck pid = start leaves it / stop keeps the lock, a dead lock
# cleaned), S92's version reset
# preserving user settings while cleaning old diagnostics, the /data/mod
# migration, the adbon/adboff/modon SD flags, the SD keymap migration (the
# old SD dpsmod/ left in place), S89adb's arm recipe, S95's boot marker +
# log trim + SD mirror, and hiby_player.sh's stage/disable/crashcount
# branches - plus `dash -n` on every script.  207 Phase 5 adds: the shared
# shell library's own section, the verified S92 migration + the deferred
# (reset-surviving) boot lines, the adb service (singleton lock, stale-lock
# retake, owned flag-gated watchdog, clean adboff exit, the S92 pidfile
# stop), the mount predicate (S95 + tosd, both with no-card negatives),
# log ownership (the daemon-owned scrobbler.log never mirrored by the
# boot scripts), the honored noscrobble, the S38 factory-reset SD-keep
# policy - and an ORPHAN SWEEP: nothing this battery starts may outlive it
# (the old S89adb watchdog leaked an infinite spinner per run; 15 were
# found alive on the host, the oldest 3 days).
#
# The rebase is the one trick: the nix build sandbox has a writable / but
# no writable /usr, and the device paths are absolute, so each script copy
# gets its known device paths rewritten to $ROOT and stub binaries are
# placed at the rebased paths.  A guard then asserts no un-rebased device
# path remains (the /proc and /dev reads are deliberately left real - the
# sandbox has them), so any future edit that adds a new device path fails
# this test until it is consciously added to the rebase inventory.
#
# usage: tests/init_scripts.sh <sandbox-root>   (exit 0 + PASS line = green)
set -u

# the orphan guards/drain polls need ps - never run blind (a ps-less sandbox
# turned the drains into no-ops and flaked the gate on the helper race)
command -v ps >/dev/null 2>&1 || { echo "FATAL: ps not found - the orphan guards need procps"; exit 1; }

ROOT="${1:?usage: init_scripts.sh <sandbox-root>}"
# The overlay source dir: from the flake (nix) or relative to the script (hand run)
SRC="${OVERLAY_DIR:-$(cd "$(dirname "$0")/../dps-l2/mod/overlay" && pwd)}"
D="$ROOT"
FAILS=0

ok()   { printf '  ok   %s\n' "$*"; }
fail() { FAILS=$((FAILS + 1)); printf 'FAIL   %s\n' "$*"; }
check() { # check <description> <command...>
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then ok "$desc"; else fail "$desc"; fi
}
check_eq() { # check_eq <description> <actual> <expected>
    local desc="$1" a="$2" e="$3"
    if [ "$a" = "$e" ]; then ok "$desc"; else fail "$desc (got '$a', want '$e')"; fi
}
check_file()   { [ -f "$1" ] && ok "$2" || fail "$2 ($1 missing)"; }
check_nofile() { [ ! -e "$1" ] && ok "$2" || fail "$2 ($1 exists)"; }
bootlog()      { cat "$M/boot.log" 2>/dev/null; }
last_rc()      { cat "$D/last_rc"; }
poll_boot() { # poll_boot <tries> <needle> - the 207 §7.5 liveness lines are
    # written by a BACKGROUND subshell (the toggle must not block on the
    # 1 s sleep), so a plain grep races it; poll with the real sleep
    local i=0
    while [ "$i" -lt "$1" ]; do
        bootlog | grep -q -- "$2" && return 0
        "$REAL_SLEEP" 0.2; i=$((i + 1))
    done
    return 1
}

rm -rf "$D"
mkdir -p "$D"

# ---------------- stubs ----------------
# The device binaries land at their rebased device paths; the shell-out
# helpers (pidof, killall, reboot, ...) go on PATH.  cp/cat/date/cut/wc/
# tail/grep/mkdir/rm/nice/sync are real (coreutils).
REAL_SLEEP="$(command -v sleep)"
MLOG="$D/stub-calls"; mkdir -p "$MLOG"
BIN="$D/device-bin"; mkdir -p "$BIN/sbin" "$BIN/usr/bin" "$BIN/usr/lib" "$BIN/usr/share/dpsmod"

stub() { # stub <path-under-$BIN> <body...>
    local path="$BIN/$1"; shift
    mkdir -p "$(dirname "$path")"
    printf '%s\n' "$@" > "$path"
    chmod +x "$path"
}

# pidof: controlled by $D/pidof_ok (the liveness-line scenarios)
stub usr/bin/pidof '#!/bin/sh' \
    'if [ -f "'$D'/pidof_ok" ]; then echo 4321; exit 0; fi' \
    'exit 1'
stub usr/bin/killall '#!/bin/sh' 'echo "killall $*" >> '"$MLOG"'/killall.log' 'exit 0'
stub sbin/killall '#!/bin/sh' 'echo "killall $*" >> '"$MLOG"'/killall.log' 'exit 0'
stub sbin/reboot '#!/bin/sh' 'echo "reboot $*" >> '"$MLOG"'/reboot.log' 'exit 0'
stub usr/bin/renice '#!/bin/sh' 'exit 0'
stub usr/bin/dmesg '#!/bin/sh' 'echo "dmesg tail (stub)"'
# sleep: instant, except the self-test 90 s watch (the script kills it; it
# only has to outlive the player stub deterministically)
stub usr/bin/sleep '#!/bin/sh' \
    'case "$1" in 90) exec "'"$REAL_SLEEP"'" 10 ;; *) exit 0 ;; esac'
# adbserver.sh: the arm marker
stub sbin/adbserver.sh '#!/bin/sh' 'echo "adbserver.sh $*" >> '"$MLOG"'/adbserver.log'
# adbd: the service's respawn target (logs + exits instantly - the loop
# iterates at stub-sleep speed in the service tests)
stub sbin/adbd '#!/bin/sh' 'echo adbd >> '"$MLOG"'/adbd.log' 'exit 0'
# scrobbled: logs its start; exit code via $BIN/../scrob_die
stub usr/bin/scrobbled '#!/bin/sh' \
    'echo "scrobbled argv=$*" >> '"$MLOG"'/scrobbled.log' \
    '[ -f "'"$D"'/scrob_die" ] && exit 1' \
    'exit 0'
# the player: instant exit, logs the run + whether LD_PRELOAD was set
stub usr/bin/hiby_player '#!/bin/sh' \
    'echo "player argv=$* preload=${LD_PRELOAD:-none}" >> '"$MLOG"'/player.log' \
    'echo "player stdout line"' \
    'exit 0'
stub usr/bin/batd '#!/bin/sh' 'echo "batd $*" >> '"$MLOG"'/batd.log' 'exit 0'
# keymapd (207, the pair flip): logs each start; the daemon's own
# precondition exits are device behavior - here only the START contract is
# under test (S92 starts it exactly once, unless nomapd opts out)
stub usr/bin/keymapd '#!/bin/sh' \
    'echo "keymapd argv=$*" >> '"$MLOG"'/keymapd.log' \
    'exit 0'
: > "$BIN/usr/lib/libdpsmod.so"
: > "$BIN/usr/share/dpsmod/keymap-example.txt"
: > "$MLOG/killall.log"; : > "$MLOG/reboot.log"; : > "$MLOG/adbserver.log"; : > "$MLOG/keymapd.log"

export PATH="$BIN/usr/bin:$BIN/sbin:$PATH"
SHELL_DASH="$(command -v dash)"

# ---------------- the rebase ----------------
OVR="$D/overlay"; mkdir -p "$OVR/etc/init.d" "$OVR/usr/bin"
rebase() { # rebase <src-rel> <prefixes...>
    local src="$SRC/$1" rel="$1" dst; shift
    dst="$OVR/$rel"
    mkdir -p "$(dirname "$dst")"
    local -a sedargs=()
    local p
    for p in "$@"; do sedargs+=(-e "s|$p|$BIN$p|g"); done
    sed "${sedargs[@]}" "$src" > "$dst"
    chmod +x "$dst"
    # the guard: no un-rebased device path may remain.  Rewritten paths
    # contain $BIN (filtered out); /proc and /dev reads stay real on
    # purpose.  A new absolute device path in a script edit fails here
    # until it is added to this inventory.
    local left
    left=$(grep -nE '(^|[^A-Za-z0-9_$.])/[a-z]' "$dst" | grep -v "$BIN" \
           | grep -vE '/proc/|/dev/|/sys/' \
           | grep -vE '^[0-9]+:([[:space:]]*#|#!)' || true)
    if [ -n "$left" ]; then
        fail "rebase guard ($rel): absolute path(s) survived the rebase:"
        printf '  %s\n' "$left" | head -3
    fi
}

rebase etc/init.d/S38_00_dpsmod_reset /data
rebase etc/init.d/S92_00_dpsmod /data /mnt/sd_0 /sbin/adbserver.sh /proc/sys/vm/min_free_kbytes /usr/lib/dpsmod.sh /usr/bin/keymapd
rebase etc/init.d/S93_scrobbled /data /usr/bin/scrobbled /usr/lib/dpsmod.sh
rebase etc/init.d/S89adb /data /sys/class/android_usb /sbin/adbserver.sh
# 207 step 3: the REAL adb service, tested directly (the stub below serves
# the S89/S92 call-site tests)
rebase sbin/adbserver.sh /data /sbin/adbd /sys/class/android_usb /usr/lib/dpsmod.sh
rebase etc/init.d/S95_dpsmark /data /mnt/sd_0 /usr/lib/dpsmod.sh
rebase usr/bin/hiby_player.sh /data /mnt/sd_0 /usr/bin/hiby_player /usr/bin/batd /usr/lib/libdpsmod.so /usr/lib/dpsmod.sh /usr/share/dpsmod
# 207 §8.1: the shared shell library (sourced by S93; the /data default and
# /proc/mounts follow the same rebase/real-read rules as the scripts)
rebase usr/lib/dpsmod.sh /data

S38="$OVR/etc/init.d/S38_00_dpsmod_reset"
S92="$OVR/etc/init.d/S92_00_dpsmod"
# the S92 version gate's expectations follow the script's own VER (206r3
# made the battery version-agnostic instead of re-pinning it each round)
S92VER="$(sed -n 's/^VER=//p' "$S92" | head -1)"
S93="$OVR/etc/init.d/S93_scrobbled"
ADBS="$OVR/sbin/adbserver.sh"
S89="$OVR/etc/init.d/S89adb"
S95="$OVR/etc/init.d/S95_dpsmark"
PLAYER="$OVR/usr/bin/hiby_player.sh"
LIB="$OVR/usr/lib/dpsmod.sh"
# the sourcing scripts' rebased `. /usr/lib/dpsmod.sh` resolves into $BIN -
# place the (already rebased) library there too
mkdir -p "$BIN/usr/lib"
cp "$LIB" "$BIN/usr/lib/dpsmod.sh"
M="$BIN/data/.dpsmod"
SD="$BIN/mnt/sd_0"

run() { # run <script> [arg] - always under dash; the exit code lands in $D/last_rc
    "$SHELL_DASH" "$1" "${2:-}"
    echo "$?" > "$D/last_rc"
}
rebooted() { grep -q reboot "$MLOG/reboot.log"; }

printf '== dash -n (every script parses) ==\n'
for s in "$S38" "$S92" "$S93" "$S89" "$S95" "$PLAYER" "$LIB" "$ADBS"; do
    check "dash -n $(basename "$s")" dash -n "$s"
done

# ---------------- §8.1: the shared shell library ----------------
printf '== the shared shell library (§8.1) ==\n'
LIBT="$D/libtest"; mkdir -p "$LIBT/m" "$LIBT/sd"
check "the library parses under dash (dash -n)" dash -n "$LIB"
# the helpers, driven under real dash with overridden roots
cat > "$D/libtest.sh" <<'LIBEOF'
#!/bin/sh
. "$1"
DPSMOD_M="$2"
DPSMOD_MOUNTS="$3"
case "$4" in
  log)
    dpsmod_log "library test line"
    [ -f "$DPSMOD_M/boot.log" ] && grep -q "library test line" "$DPSMOD_M/boot.log" || exit 1
    exit 0 ;;
  trim)
    i=1; while [ $i -le 20 ]; do echo "line $i" >> "$DPSMOD_M/boot.log"; i=$((i+1)); done
    dpsmod_log_trim 5
    [ "$(wc -l < "$DPSMOD_M/boot.log")" -eq 5 ] || exit 1
    exit 0 ;;
  atom)
    dpsmod_atomic_write "$DPSMOD_M/flag" "1" || exit 1
    [ "$(cat "$DPSMOD_M/flag")" = "1" ] || exit 1
    dpsmod_atomic_write "$DPSMOD_M/flag" "2" || exit 1
    [ "$(cat "$DPSMOD_M/flag")" = "2" ] || exit 1
    ls "$DPSMOD_M"/.tmp.* >/dev/null 2>&1 && exit 1   # no stray temp
    exit 0 ;;
  mounted_yes)
    dpsmod_is_mounted "$DPSMOD_M" && exit 0; exit 1 ;;
  mounted_no)
    dpsmod_is_mounted "$LIBT_NONMNT" && exit 1         # the dir exists, no card: the §8 false positive
    exit 0 ;;
  mounted_ro)
    dpsmod_is_mounted "$DPSMOD_M" && exit 1             # in mounts, not writable
    exit 0 ;;
  lock)
    dpsmod_lock_new "$DPSMOD_M/t.lock" || exit 1
    dpsmod_lock_new "$DPSMOD_M/t.lock" && exit 1       # mkdir-atomic: the second create fails
    printf '%s\n' "$$" > "$DPSMOD_M/t.lock/pid"
    dpsmod_pid_alive "$$" || exit 1
    sleep 0.3 &                                   # a real child to wait on
    c=$!
    dpsmod_wait_gone "$c" 40 || exit 1            # bounded: it exits by itself
    dpsmod_wait_gone "" 2 || exit 1               # an empty pid counts as gone (not alive)
    exit 0 ;;
  enabled)
    echo 1 > "$DPSMOD_M/scrobble"
    dpsmod_service_enabled scrobble || exit 1
    printf ' 1\n' > "$DPSMOD_M/scrobble"
    dpsmod_service_enabled scrobble && exit 1      # exactly "1", no padding
    rm -f "$DPSMOD_M/scrobble"
    dpsmod_service_enabled scrobble && exit 1      # absent = off
    exit 0 ;;
esac
exit 1
LIBEOF
librun() { "$SHELL_DASH" "$D/libtest.sh" "$LIB" "$LIBT/m" "$D/fakemounts" "$1"; }
printf '/dev/mmcblk0p1 %s ext4 rw 0 0\n' "$LIBT/m" > "$D/fakemounts"
check "dpsmod_log: the timestamped boot-log line" librun log
rm -rf "$LIBT/m"; mkdir -p "$LIBT/m"
check "dpsmod_log_trim: the log caps at the bound" librun trim
check "dpsmod_atomic_write: content, overwrite, no temp left" librun atom
check "dpsmod_is_mounted: a real mountpoint (writable) is true" librun mounted_yes
mkdir -p "$LIBT/nonmnt"
check "dpsmod_is_mounted: an unmounted directory is FALSE (the §8 false positive)" \
    env LIBT_NONMNT="$LIBT/nonmnt" "$SHELL_DASH" "$D/libtest.sh" "$LIB" "$LIBT/m" "$D/fakemounts" mounted_no
chmod 555 "$LIBT/m"
check "dpsmod_is_mounted: a read-only mount is FALSE" librun mounted_ro
chmod 755 "$LIBT/m"
check "the mkdir-atomic lock: one owner, liveness, the bounded wait" librun lock
check "dpsmod_service_enabled: exactly 1, no padding, absent = off" librun enabled
rm -f "$D/fakemounts"

# ---------------- S93: the scrobble gate ----------------
printf '== S93: starts only on an exact scrobble=1 ==\n'
for variant in absent 0 garbage space; do
    mkdir -p "$M"
    case "$variant" in
      absent)  rm -f "$M/scrobble" ;;
      0)       echo 0 > "$M/scrobble" ;;
      garbage) echo abc > "$M/scrobble" ;;
      space)   printf ' 1\n' > "$M/scrobble" ;;
    esac
    : > "$M/boot.log"; rm -f "$MLOG/scrobbled.log"
    run "$S93" start
    check_eq "S93 $variant: exit 0" "$(last_rc)" 0
    check_nofile "$MLOG/scrobbled.log" "S93 $variant: the daemon NOT started"
    if bootlog | grep -q "disabled (scrobble state Off)"; then ok "S93 $variant: the disabled boot line"; else fail "S93 $variant: the disabled boot line"; fi
done

printf '== S93: noscrobble (the player crash net) suppresses the daemon ==\n'
rm -rf "$BIN/data"; mkdir -p "$M"
echo 1 > "$M/scrobble"; touch "$M/noscrobble"
: > "$M/boot.log"; rm -f "$MLOG/scrobbled.log"
run "$S93" start
check_eq "S93 noscrobble: exit 0" "$(last_rc)" 0
check_nofile "$MLOG/scrobbled.log" "S93 noscrobble: the daemon NOT started"
if bootlog | grep -q "suppressed (noscrobble"; then ok "S93 noscrobble: the suppressed boot line"; else fail "S93 noscrobble: the suppressed boot line"; fi
rm -f "$M/noscrobble"   # the later tests reuse this state dir

mkdir -p "$M"; echo 1 > "$M/scrobble"
: > "$M/boot.log"; : > "$MLOG/scrobbled.log"
run "$S93" start
check_eq "S93 scrobble=1: exit 0" "$(last_rc)" 0
check_file "$MLOG/scrobbled.log" "S93 scrobble=1: the daemon started"
if bootlog | grep -q "scrobbled started rc=0"; then ok "S93: the started line (rc=0)"; else fail "S93: the started line"; fi

printf '== S93: the self-test stages skip ==\n'
for st in 2 3 4 5; do
    echo "$st" > "$M/stage"; : > "$M/boot.log"
    run "$S93" start
    check_eq "S93 stage $st: exit 0" "$(last_rc)" 0
    if bootlog | grep -q "skipped (self-test stage)"; then ok "S93 stage $st: the skip line"; else fail "S93 stage $st: the skip line"; fi
done
rm -f "$M/stage"

printf '== S93: the 206r2 liveness lines (the fake pidof, now backgrounded) ==\n'
: > "$M/boot.log"
touch "$D/pidof_ok"
run "$S93" start
if poll_boot 10 "scrobbled alive after start"; then ok "S93: the alive line when pidof succeeds"; else fail "S93: the alive line when pidof succeeds"; fi
rm -f "$D/pidof_ok"
: > "$M/boot.log"
run "$S93" start
if poll_boot 10 "scrobbled NOT running 1s after start"; then ok "S93: the NOT-running line when pidof fails"; else fail "S93: the NOT-running line when pidof fails"; fi
check_eq "S93 liveness run: exit 0" "$(last_rc)" 0

printf '== S93: a daemon that dies at startup (rc=1) ==\n'
touch "$D/scrob_die"; : > "$M/boot.log"
run "$S93" start
if bootlog | grep -q "scrobbled started rc=1"; then ok "S93: the started line records rc=1"; else fail "S93: the started line records rc=1"; fi
rm -f "$D/scrob_die"

printf '== S93: stop / restart / bad arg ==\n'
: > "$MLOG/killall.log"
run "$S93" stop
check_eq "S93 stop: exit 0" "$(last_rc)" 0
if grep -q "killall scrobbled" "$MLOG/killall.log"; then ok "S93 stop: killall scrobbled"; else fail "S93 stop: killall scrobbled"; fi
: > "$MLOG/scrobbled.log"
run "$S93" restart
check_eq "S93 restart (scrobble=1): exit 0" "$(last_rc)" 0
check_file "$MLOG/scrobbled.log" "S93 restart (scrobble=1): the daemon re-started"
run "$S93" badopt
check_eq "S93 bad arg: exit 1 (usage)" "$(last_rc)" 1

printf '== S93: the live-toggle sequence (killall then S93 start) ==\n'
: > "$MLOG/scrobbled.log"; : > "$M/boot.log"
killall scrobbled
run "$S93" start
check_file "$MLOG/scrobbled.log" "the toggle re-start sequence reaches the daemon"

# ---------------- S93 §7.5: the lock lifecycle ----------------
# scrobbled 207 enforces single-instance via a mkdir-atomic lock dir; S93
# coordinates through its pid file.  The stub daemon never makes a lock,
# so the battery drives the lock side directly with REAL host processes.
printf '== S93 §7.5: status - the lock pid speaks ==\n'
run "$S93" status
check_eq "S93 status (no lock): exit 3" "$(last_rc)" 3
out=$("$SHELL_DASH" "$S93" status); rc=$?
check_eq "S93 status (no lock): exit 3 (direct)" "$rc" 3
if [ "$out" = "scrobbled not running" ]; then ok "S93 status (no lock): the not-running line"; else fail "S93 status (no lock): got '$out'"; fi
"$REAL_SLEEP" 30 & SPID=$!
mkdir -p "$M/scrobbler.lock"; echo "$SPID" > "$M/scrobbler.lock/pid"
out=$("$SHELL_DASH" "$S93" status); rc=$?
check_eq "S93 status (live lock): exit 0" "$rc" 0
if [ "$out" = "scrobbled running (pid $SPID)" ]; then ok "S93 status (live lock): the running line"; else fail "S93 status (live lock): got '$out'"; fi
kill "$SPID" 2>/dev/null; wait "$SPID" 2>/dev/null

printf '== S93 §7.5: start over a live lock - TERM, bounded wait, launch ==\n'
: > "$M/boot.log"; : > "$MLOG/scrobbled.log"
"$REAL_SLEEP" 30 & SPID=$!
echo "$SPID" > "$M/scrobbler.lock/pid"
run "$S93" start
check_eq "S93 start (live lock): exit 0" "$(last_rc)" 0
if kill -0 "$SPID" 2>/dev/null; then fail "S93 start (live lock): the old pid was not TERMed"; else ok "S93 start (live lock): the old pid TERMed and exited"; fi
wait "$SPID" 2>/dev/null
check_file "$MLOG/scrobbled.log" "S93 start (live lock): the daemon launched after the exit"
if bootlog | grep -q "stopping the old instance (pid $SPID)"; then ok "S93 start (live lock): the stopping line"; else fail "S93 start (live lock): the stopping line"; fi

printf '== S93 §7.5: a stuck lock pid - start leaves it, stop keeps the lock ==\n'
( trap '' TERM; exec "$REAL_SLEEP" 30 ) & SPID=$!
mkdir -p "$M/scrobbler.lock"; echo "$SPID" > "$M/scrobbler.lock/pid"
: > "$M/boot.log"; rm -f "$MLOG/scrobbled.log"
run "$S93" start
check_eq "S93 start (stuck pid): exit 0" "$(last_rc)" 0
check_nofile "$MLOG/scrobbled.log" "S93 start (stuck pid): NO daemon launched"
if bootlog | grep -q "did not exit in 3 s - leaving it running"; then ok "S93 start (stuck pid): the leaving-it line"; else fail "S93 start (stuck pid): the leaving-it line"; fi
run "$S93" stop
check_eq "S93 stop (stuck pid): exit 0" "$(last_rc)" 0
if [ -d "$M/scrobbler.lock" ]; then ok "S93 stop (stuck pid): the lock KEPT (the daemon removes it at its own exit)"; else fail "S93 stop (stuck pid): the lock was dropped under a live pid"; fi
if bootlog | grep -q "leaving it (it exits on its own)"; then ok "S93 stop (stuck pid): the bounded give-up line"; else fail "S93 stop (stuck pid): the bounded give-up line"; fi
kill -9 "$SPID" 2>/dev/null; wait "$SPID" 2>/dev/null
run "$S93" stop
check_nofile "$M/scrobbler.lock" "S93 stop: a dead lock is cleaned for the next start"

# ---------------- S38: the factory-reset wipe (206r3, §29.12) ----------------
printf '== S38: no flag - the state dir survives ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD"
for f in firchar iir dpll scrobble keymap.txt; do echo keep > "$M/$f"; done
run "$S38" start
check_eq "S38 no flag: exit 0" "$(last_rc)" 0
for f in firchar iir dpll scrobble keymap.txt; do
    check_file "$M/$f" "S38 no flag: $f preserved"
done

printf '== S38: the recovery_all flag - the state dir is wiped, the flag kept ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD/.dpsmod"
for f in firchar iir dpll scrobble keymap.txt ver mode; do echo keep > "$M/$f"; done
echo sdmap > "$SD/.dpsmod/keymap.txt"; echo sdlog > "$SD/.dpsmod/boot.log"
echo recovery_all > "$BIN/data/recovery_all"
run "$S38" start
check_eq "S38 flag: exit 0" "$(last_rc)" 0
check_nofile "$M" "S38 flag: the whole state dir is wiped"
check_file "$BIN/data/recovery_all" "S38 flag: the vendor flag file kept (S39 consumes it)"
# 207 step 5 (the factory-reset policy, documented): the SD mirror is USER
# DATA, not settings - the keymap and the mirrored logs survive the wipe
# (the scrobble history's durable copy IS on the card - the daemon delivers
# every scrobble to SD)
check_file "$SD/.dpsmod/keymap.txt" "S38 flag: the SD keymap kept (user data)"
if grep -q sdmap "$SD/.dpsmod/keymap.txt"; then ok "S38 flag: the SD keymap content kept"; else fail "S38 flag: the SD keymap content kept"; fi
check_file "$SD/.dpsmod/boot.log" "S38 flag: the mirrored SD logs kept"

printf '== S38: the flag with no state dir (fresh) - a clean no-op ==\n'
rm -rf "$BIN/data"; mkdir -p "$BIN/data"
echo x > "$BIN/data/recovery_all"
run "$S38" start
check_eq "S38 fresh: exit 0" "$(last_rc)" 0
check_file "$BIN/data/recovery_all" "S38 fresh: flag still kept"

printf '== S38: stop / bad arg - no-op, exit 0 ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD"; echo keep > "$M/firchar"
run "$S38" stop
check_eq "S38 stop: exit 0" "$(last_rc)" 0
check_file "$M/firchar" "S38 stop: nothing touched"

printf '== S38: rcS ordering - sorts before S39_recovery ==\n'
if [ "$(basename "$S38")" \< "S39_recovery" ]; then ok "S38: runs before S39_recovery"; else fail "S38: must sort before S39_recovery"; fi

# ---------------- S92: the version gate ----------------
printf '== S92: version match - user settings survive, no reset ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD" "$BIN/proc/sys/vm"; echo 630 > "$BIN/proc/sys/vm/min_free_kbytes"
echo "$S92VER" > "$M/ver"
for f in scrobble iir dpll jit dith thd fps keymap.txt; do echo keep > "$M/$f"; done
echo keep > "$M/scrobbler.log"; echo old > "$M/disable"; echo 3 > "$M/crashcount"; echo r > "$M/results"; echo junk > "$M/other.log"
run "$S92" start
check_eq "S92 ver match: exit 0" "$(last_rc)" 0
for f in scrobble iir dpll jit dith thd fps keymap.txt; do
    check_file "$M/$f" "S92 ver match: $f preserved"
done
check_file "$M/scrobbler.log" "S92 ver match: scrobbler.log preserved"
check_file "$M/disable" "S92 ver match: disable preserved (no reset ran)"
check_file "$M/other.log" "S92 ver match: old logs kept on a version match"
check_eq "S92: min_free_kbytes written" "$(cat "$BIN/proc/sys/vm/min_free_kbytes")" 1024
if bootlog | grep -q "version .* installed"; then fail "S92 ver match: no version-install line expected"; else ok "S92 ver match: no version-install line"; fi

printf '== S92: version mismatch - reset cleans diagnostics, keeps settings ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD" "$BIN/proc/sys/vm"; echo 630 > "$BIN/proc/sys/vm/min_free_kbytes"
echo 48 > "$M/ver"
: > "$MLOG/keymapd.log"
for f in scrobble iir dpll jit dith thd fps keymap.txt; do echo keep > "$M/$f"; done
echo keep > "$M/scrobbler.log"; echo pend > "$M/scrobbler.pending"; echo tpend > "$M/scrobbler-timeless.pending"
echo old > "$M/disable"; echo 3 > "$M/crashcount"; echo r > "$M/results"; echo diag > "$M/diag.txt"; echo 1 > "$M/stage"; echo junk > "$M/dpsmod.log"; touch "$M/noscrobble"
run "$S92" start
check_eq "S92 ver mismatch: exit 0" "$(last_rc)" 0
check_eq "S92: ver bumped to $S92VER" "$(cat "$M/ver")" "$S92VER"
check_eq "S92: mode set to 7" "$(cat "$M/mode")" 7
check_eq "S92: stage set to done" "$(cat "$M/stage")" done
for f in disable noscrobble crashcount results diag.txt dpsmod.log; do
    check_nofile "$M/$f" "S92 reset: $f removed"
done
check_file "$M/scrobbler.log" "S92 reset: scrobble history kept"
check_file "$M/scrobbler.pending" "S92 reset: legacy pending queue kept"
check_file "$M/scrobbler-timeless.pending" "S92 reset: timeless pending queue kept"
for f in scrobble iir dpll jit dith thd fps keymap.txt; do
    check_file "$M/$f" "S92 reset: user setting $f kept"
done
if bootlog | grep -q "mod version $S92VER installed"; then ok "S92 reset: the version-install boot line"; else fail "S92 reset: the version-install boot line"; fi
# 207 (the pair flip): the keymap daemon starts with the boot,
# exactly once, with its own boot line
if bootlog | grep -q "keymapd started (pid "; then ok "S92 reset: the keymapd start boot line"; else fail "S92 reset: the keymapd start boot line"; fi
check_eq "S92 reset: keymapd started exactly once" "$(wc -l < "$MLOG/keymapd.log")" 1

printf '== S92: nomapd opts out of the keymap daemon ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD" "$BIN/proc/sys/vm"; echo 630 > "$BIN/proc/sys/vm/min_free_kbytes"
echo "$S92VER" > "$M/ver"; echo keep > "$M/nomapd"
: > "$MLOG/keymapd.log"
run "$S92" start
check_eq "S92 nomapd: exit 0" "$(last_rc)" 0
check_file "$M/nomapd" "S92 nomapd: the opt-out file is kept"
check_eq "S92 nomapd: the daemon is NOT started" "$(wc -l < "$MLOG/keymapd.log")" 0
if bootlog | grep -q "keymapd started"; then fail "S92 nomapd: no keymapd start boot line"; else ok "S92 nomapd: no keymapd start boot line"; fi

printf '== S92: nosysctl skips the sysctl write ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD" "$BIN/proc/sys/vm"; echo 630 > "$BIN/proc/sys/vm/min_free_kbytes"
echo "$S92VER" > "$M/ver"; echo 1 > "$M/nosysctl"
run "$S92" start
check_eq "S92 nosysctl: min_free_kbytes untouched" "$(cat "$BIN/proc/sys/vm/min_free_kbytes")" 630

printf '== S92: the /data/mod migration ==\n'
rm -rf "$BIN/data"; mkdir -p "$BIN/data/mod" "$M" "$SD"
echo "$S92VER" > "$M/ver"      # version match: no reset, so the migration line survives
echo legacy > "$BIN/data/mod/keymap.txt"; echo v > "$BIN/data/mod/iir"; echo s > "$BIN/data/mod/scrobbler.log"
echo p > "$BIN/data/mod/scrobbler.pending"; echo t > "$BIN/data/mod/scrobbler-timeless.pending"
run "$S92" start
check_file "$M/keymap.txt" "the migration copied keymap.txt"
if grep -q legacy "$M/keymap.txt"; then ok "the migrated keymap content"; else fail "the migrated keymap content"; fi
check_file "$M/iir" "the migration copied iir"
check_file "$M/scrobbler.log" "the migration kept the scrobble history"
check_file "$M/scrobbler.pending" "the migration copied the legacy pending queue"
check_file "$M/scrobbler-timeless.pending" "the migration copied the timeless pending queue"
check_nofile "$BIN/data/mod" "the old /data/mod dir removed"
if bootlog | grep -q "migrated"; then ok "the migration boot line"; else fail "the migration boot line"; fi

printf '== S92: migration failure keeps the old tree (failure injection) ==\n'
rm -rf "$BIN/data"; mkdir -p "$BIN/data/mod" "$M" "$SD"
echo "$S92VER" > "$M/ver"
echo legacy > "$BIN/data/mod/keymap.txt"; echo extra > "$BIN/data/mod/unlisted.cfg"
REAL_CP="$(command -v cp)"
printf '%s\n' '#!/bin/sh' \
    '[ -f "'"$D"'/cp_fail" ] && exit 1' \
    'exec "'"$REAL_CP"'" "$@"' > "$BIN/usr/bin/cp"
chmod +x "$BIN/usr/bin/cp"
: > "$D/cp_fail"
run "$S92" start
check_eq "S92 migfail: exit 0" "$(last_rc)" 0
check_file "$BIN/data/mod/keymap.txt" "migfail: the old tree KEPT (copy failed)"
check_file "$BIN/data/mod/unlisted.cfg" "migfail: the unlisted file kept"
if bootlog | grep -q "copy FAILED"; then ok "migfail: the failure boot line"; else fail "migfail: the failure boot line"; fi
rm -f "$D/cp_fail"
run "$S92" start
check_nofile "$BIN/data/mod" "migfail retry: the old tree migrated on the retry"
check_file "$M/keymap.txt" "migfail retry: the file landed"
if grep -q legacy "$M/keymap.txt"; then ok "migfail retry: the content verified"; else fail "migfail retry: the content verified"; fi
if bootlog | grep -q "migrated"; then ok "migfail retry: the success boot line"; else fail "migfail retry: the success boot line"; fi
rm -f "$BIN/usr/bin/cp"

printf '== S92: the migration line survives a same-boot version reset ==\n'
rm -rf "$BIN/data"; mkdir -p "$BIN/data/mod" "$M" "$SD"
echo 48 > "$M/ver"
echo legacy > "$BIN/data/mod/keymap.txt"
run "$S92" start
check_eq "S92 migreset: ver bumped" "$(cat "$M/ver")" "$S92VER"
check_nofile "$BIN/data/mod" "migreset: the old tree migrated"
if bootlog | grep -q "migrated"; then ok "migreset: the migration line SURVIVED the reset"; else fail "migreset: the migration line lost to the version reset"; fi
if bootlog | grep -q "mod version $S92VER installed"; then ok "migreset: the version-install line"; else fail "migreset: the version-install line"; fi

printf '== S92: the adbon / adboff SD flags ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD"
echo "$S92VER" > "$M/ver"; : > "$MLOG/adbserver.log"
touch "$SD/adbon"
run "$S92" start
check_eq "S92 adbon: exit 0" "$(last_rc)" 0
check_eq "S92 adbon: the adb flag armed" "$(cat "$M/adb")" 1
check_nofile "$SD/adbon" "S92 adbon: the flag consumed"
check_file "$MLOG/adbserver.log" "S92 adbon: adbserver.sh started"
if bootlog | grep -q "adb enabled"; then ok "S92 adbon: the boot line"; else fail "S92 adbon: the boot line"; fi

rm -rf "$BIN/data"; mkdir -p "$M" "$SD"
echo "$S92VER" > "$M/ver"; echo 1 > "$M/adb"; : > "$MLOG/killall.log"
# 207 step 3: a LIVE service owner in the lock - adboff must stop it by pid
"$REAL_SLEEP" 30 & WPID=$!
mkdir -p "$M/adb.lock"; echo "$WPID" > "$M/adb.lock/pid"
touch "$SD/adboff"
run "$S92" start
check_nofile "$M/adb" "S92 adboff: the adb flag cleared"
check_nofile "$SD/adboff" "S92 adboff: the flag consumed"
if grep -q "killall adbd" "$MLOG/killall.log"; then ok "S92 adboff: adbd killed"; else fail "S92 adboff: adbd killed"; fi
if ! kill -0 "$WPID" 2>/dev/null; then ok "S92 adboff: the service stopped by its lock pid"; else fail "S92 adboff: the lock-pid service survived"; fi
if [ ! -e "$M/adb.lock" ]; then ok "S92 adboff: the lock removed"; else fail "S92 adboff: the lock left behind"; fi
if bootlog | grep -q "adb service stopped"; then ok "S92 adboff: the service-stop boot line"; else fail "S92 adboff: the service-stop boot line"; fi
if bootlog | grep -q "adb disabled"; then ok "S92 adboff: the boot line"; else fail "S92 adboff: the boot line"; fi

printf '== S92: the modon SD recovery (the crash net cleared without adb) ==\n'
rm -rf "$BIN/data"; mkdir -p "$M" "$SD"
echo "$S92VER" > "$M/ver"; touch "$M/disable" "$M/noscrobble"
touch "$SD/modon"
run "$S92" start
check_eq "S92 modon: exit 0" "$(last_rc)" 0
check_nofile "$M/disable" "S92 modon: disable cleared"
check_nofile "$M/noscrobble" "S92 modon: noscrobble cleared"
check_nofile "$SD/modon" "S92 modon: the flag consumed"
if bootlog | grep -q "crash net cleared"; then ok "S92 modon: the boot line"; else fail "S92 modon: the boot line"; fi
# without the flag the crash net is left alone
touch "$M/disable" "$M/noscrobble"
: > "$M/boot.log"
run "$S92" start
check_file "$M/disable" "S92 no-modon: the crash net left alone"
check_file "$M/noscrobble" "S92 no-modon: noscrobble left alone"

printf '== S92: the SD keymap migration (old dpsmod/ left in place) ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD/dpsmod"
echo "$S92VER" > "$M/ver"      # version match: no reset, so the migration line survives
echo oldmap > "$SD/dpsmod/keymap.txt"; echo also > "$SD/dpsmod/other.txt"
run "$S92" start
check_file "$SD/.dpsmod/keymap.txt" "the SD keymap migrated to .dpsmod/"
if grep -q oldmap "$SD/.dpsmod/keymap.txt"; then ok "the SD keymap content"; else fail "the SD keymap content"; fi
check_file "$SD/dpsmod/keymap.txt" "the old SD dpsmod/ dir NOT deleted (owner's call)"
check_file "$SD/dpsmod/other.txt" "the old SD dpsmod/ content untouched"
if bootlog | grep -q "SD keymap migrated"; then ok "the SD keymap boot line"; else fail "the SD keymap boot line"; fi
: > "$M/boot.log"
run "$S92" start
if bootlog | grep -q "SD keymap migrated"; then fail "S92: the migration line repeats"; else ok "S92: the migration logged once"; fi

# ---------------- S89adb ----------------
printf '== S89adb: the gate and the arm recipe ==\n'
rm -rf "$BIN/data" "$BIN/sys"; mkdir -p "$M"
: > "$MLOG/adbserver.log"
run "$S89" start
check_eq "S89 no flag: exit 0" "$(last_rc)" 0
if [ -s "$MLOG/adbserver.log" ]; then fail "S89 no flag: adbserver not started"; else ok "S89 no flag: adbserver not started"; fi

echo 1 > "$M/adb"
run "$S89" start
check_eq "S89 flag but no sysfs: exit 0" "$(last_rc)" 0
if [ -s "$MLOG/adbserver.log" ]; then fail "S89 no sysfs: adbserver not started"; else ok "S89 no sysfs: adbserver not started"; fi

rm -rf "$BIN/data" "$BIN/sys"; mkdir -p "$M" "$BIN/sys/class/android_usb/android0"
echo 1 > "$M/adb"; : > "$MLOG/adbserver.log"
run "$S89" start
check_eq "S89 armed: exit 0" "$(last_rc)" 0
check_eq "S89: idVendor" "$(cat "$BIN/sys/class/android_usb/android0/idVendor")" 18d1
check_eq "S89: idProduct" "$(cat "$BIN/sys/class/android_usb/android0/idProduct")" d002
check_eq "S89: functions" "$(cat "$BIN/sys/class/android_usb/android0/functions")" mass_storage,adb
check_eq "S89: enabled" "$(tail -n1 "$BIN/sys/class/android_usb/android0/enable")" 1
check_file "$MLOG/adbserver.log" "S89 armed: adbserver.sh started"
# the orphan guard: S89adb must not spawn ANY unowned subshell - the old
# inline watchdog had no flag check and no owner, and with this battery's
# stubbed instant sleep it leaked an infinite spinner PER RUN (15 were
# found alive on the host, the oldest 3 days, before the 207 fix)
orph=$(ps -eo args | grep -F "$OVR/etc/init.d/S89adb" | grep -v grep | wc -l)
if [ "$orph" -eq 0 ]; then ok "S89 armed: no orphan process left behind"; else fail "S89 armed: $orph orphan process(es) left behind (the watchdog leak)"; fi

# ---------------- the adb service (207 step 3) ----------------
printf '== the adb service: the gate, singleton, stale lock, owned watchdog, clean exit ==\n'
rm -rf "$BIN/data" "$BIN/sys"; mkdir -p "$M" "$BIN/sys/class/android_usb/android0"
: > "$MLOG/adbd.log"

# a) the flag gate: absent -> exit 0, nothing started
"$SHELL_DASH" "$ADBS" >/dev/null 2>&1
check_eq "adbs no flag: exit 0" "$?" 0
if [ ! -s "$MLOG/adbd.log" ]; then ok "adbs no flag: adbd never launched"; else fail "adbs no flag: adbd launched"; fi
if [ ! -e "$M/adb.lock" ]; then ok "adbs no flag: no lock left behind"; else fail "adbs no flag: a lock was left behind"; fi

# b) the singleton: a LIVE owner pid -> immediate exit 0, adbd not launched.
#    (bounded + backgrounded so a regressed singleton - a duplicate respawn
#    loop - FAILS the check instead of hanging the battery)
echo 1 > "$M/adb"
"$REAL_SLEEP" 10 & WPID=$!
mkdir -p "$M/adb.lock"; echo "$WPID" > "$M/adb.lock/pid"
: > "$MLOG/adbd.log"
"$SHELL_DASH" "$ADBS" >"$D/adbs2.out" 2>&1 &
S2=$!
i=0; while [ $i -lt 25 ] && kill -0 "$S2" 2>/dev/null; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
if kill -0 "$S2" 2>/dev/null; then
    kill "$S2" 2>/dev/null
    fail "adbs singleton: the second start never exited (a duplicate loop)"
else
    wait "$S2"; rc=$?
    check_eq "adbs singleton: exit 0" "$rc" 0
fi
if [ ! -s "$MLOG/adbd.log" ]; then ok "adbs singleton: the second start is a no-op (no duplicate loop)"; else fail "adbs singleton: the second start respawned adbd"; fi
kill "$WPID" 2>/dev/null; rm -rf "$M/adb.lock"

# c) a stale lock is cleaned and retaken; the OWNED watchdog re-adds the
#    adb function; the adboff (flag removed) ends both loops + the lock
mkdir -p "$M/adb.lock"; echo 999999 > "$M/adb.lock/pid"
echo mass_storage > "$BIN/sys/class/android_usb/android0/functions"
echo 1 > "$BIN/sys/class/android_usb/android0/enable"
: > "$MLOG/adbd.log"
"$SHELL_DASH" "$ADBS" >"$D/adbs.out" 2>&1 &
SVCPID=$!
i=0; while [ $i -lt 25 ] && [ "$(cat "$BIN/sys/class/android_usb/android0/functions" 2>/dev/null)" != "mass_storage,adb" ]; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
check_eq "adbs watchdog: the adb function re-added by the owned duty" "$(cat "$BIN/sys/class/android_usb/android0/functions")" "mass_storage,adb"
if [ "$(cat "$M/adb.lock/pid" 2>/dev/null)" != 999999 ]; then ok "adbs stale lock: cleaned and retaken"; else fail "adbs stale lock: the dead owner pid still stands"; fi
# bounded (not sampled): the respawn loop must launch adbd within 5 s of
# the service starting - sampling races the loop's first iteration
i=0; while [ $i -lt 25 ] && [ ! -s "$MLOG/adbd.log" ]; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
if [ -s "$MLOG/adbd.log" ]; then ok "adbs running: the respawn loop launched adbd"; else fail "adbs running: the respawn loop never launched adbd"; fi
# the adboff: remove the flag; both loops must exit on their own and the
# service must remove its lock
rm -f "$M/adb"
i=0; while [ $i -lt 25 ] && kill -0 "$SVCPID" 2>/dev/null; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
if ! kill -0 "$SVCPID" 2>/dev/null; then ok "adbs adboff: the service exited cleanly (flag-gated)"; else fail "adbs adboff: the service outlived the removed flag"; fi
if [ ! -e "$M/adb.lock" ]; then ok "adbs adboff: the lock removed on exit"; else fail "adbs adboff: the lock was left behind"; fi
i=0; while [ $i -lt 25 ] && ps -eo args | grep -F "$ADBS" | grep -v grep >/dev/null; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
if ! ps -eo args | grep -F "$ADBS" | grep -v grep >/dev/null; then ok "adbs adboff: no watchdog orphan left"; else fail "adbs adboff: an orphan watchdog survives"; fi

# ---------------- S95 ----------------
printf '== S95: the boot marker, log trim, SD mirror ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
{ for i in $(seq 1600); do printf 'old boot line %04d padded to a realistic length for size\n' "$i"; done
  echo "old tail line"; } > "$M/boot.log"
# 207 step 5 (log ownership): the daemon-owned scrobbler.log must NOT be
# mirrored by the boot script (the scrobbler mirrors its own log)
echo "a scrobble history line" > "$M/scrobbler.log"
# 207 §8.1: the mirror now rides the library's mount predicate, so the
# battery seeds a fake /proc/mounts with the card actually mounted at the
# rebased /mnt/sd_0
printf '/dev/mmcblk0p1 %s vfat rw 0 0\n' "$BIN/mnt/sd_0" > "$D/sd_mounts"
DPSMOD_MOUNTS="$D/sd_mounts" run "$S95" start
check_eq "S95: exit 0" "$(last_rc)" 0
sz=$(wc -c < "$M/boot.log")
if [ "$sz" -le 65536 ]; then ok "S95: the oversized boot log trimmed ($sz bytes)"; else fail "S95: the boot log not trimmed ($sz bytes)"; fi
if bootlog | grep -q "init reached S95"; then ok "S95: the marker line"; else fail "S95: the marker line"; fi
"$REAL_SLEEP" 1        # the mirror helper runs in the background
check_file "$SD/.dpsmod/boot.log" "S95: the log mirrored to SD"
check_nofile "$SD/.dpsmod/scrobbler.log" "S95: the daemon-owned scrobbler.log NOT mirrored (log ownership)"
# the no-card negative: the mountpoint DIRECTORY always exists - the old
# bare [ -d ] check mirrored into the unmounted directory.  With no mounts
# entry the mirror must not happen at all.
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
printf 'marker line\n' > "$M/boot.log"
DPSMOD_MOUNTS=/dev/null run "$S95" start
check_eq "S95 no-card: exit 0" "$(last_rc)" 0
"$REAL_SLEEP" 1        # the mirror helper runs in the background
if [ ! -e "$SD/.dpsmod" ]; then ok "S95 no-card: NO SD mirror (the §8 false positive fixed)"; else fail "S95 no-card: mirrored into an UNMOUNTED directory (the §8 false positive)"; fi
if [ -f "$M/boot.log" ] && grep -q "marker line" "$M/boot.log"; then ok "S95 no-card: the boot log untouched"; else fail "S95 no-card: the boot log lost"; fi

# ---------------- hiby_player.sh ----------------
# 207 step 5: tosd rides the library's mount predicate (the same fixture
# pattern as S95); the card must be a REAL mountpoint for the mirror
printf '/dev/mmcblk0p1 %s vfat rw 0 0\n' "$BIN/mnt/sd_0" > "$D/sd_mounts"
export DPSMOD_MOUNTS="$D/sd_mounts"
printf '== hiby_player.sh: the disable branch (stock) ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
echo done > "$M/stage"; touch "$M/disable"
: > "$MLOG/player.log"; : > "$M/boot.log"; : > "$MLOG/reboot.log"
run "$PLAYER" start
check_eq "player disable: exit 0" "$(last_rc)" 0
if grep -q "preload=none" "$MLOG/player.log"; then ok "disable: the stock player ran WITHOUT preload"; else fail "disable: the stock player ran without preload"; fi
if bootlog | grep -q "player start (stock)"; then ok "disable: the stock boot line"; else fail "disable: the stock boot line"; fi
check "disable: reboot reached (the end of the branch)" rebooted

printf '== hiby_player.sh: the normal preload branch + the crashcount net ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
echo done > "$M/stage"; rm -f "$M/disable"; echo 3 > "$M/mode"
echo "a scrobble history line" > "$M/scrobbler.log"   # daemon-owned: never mirrored by the boot scripts
: > "$MLOG/player.log"; : > "$M/boot.log"
run "$PLAYER" start
if grep -q "preload=$BIN/usr/lib/libdpsmod.so" "$MLOG/player.log"; then ok "normal: the player ran WITH the preload"; else fail "normal: the player ran with the preload"; fi
if bootlog | grep -q "player start (preload, mode 3)"; then ok "normal: the preload boot line"; else fail "normal: the preload boot line"; fi
check_eq "normal: crashcount 1 after a fast exit" "$(cat "$M/crashcount")" 1
check_file "$SD/.dpsmod/crashcount" "normal: tosd mirrored crashcount (the card is mounted)"
check_file "$SD/.dpsmod/mode" "normal: tosd mirrored mode"
check_nofile "$SD/.dpsmod/scrobbler.log" "normal: the daemon-owned scrobbler.log NOT mirrored (log ownership)"
run "$PLAYER" start
check_eq "normal: crashcount 2" "$(cat "$M/crashcount")" 2
check_file "$M/disable" "2 early exits: the mods disabled"
check_file "$M/noscrobble" "2 early exits: noscrobble set"
if bootlog | grep -q "early exits -> mods disabled"; then ok "the early-exit boot line"; else fail "the early-exit boot line"; fi
: > "$MLOG/player.log"
run "$PLAYER" start
if grep -q "preload=none" "$MLOG/player.log"; then ok "after disable: back to the stock player"; else fail "after disable: back to the stock player"; fi

printf '== hiby_player.sh: the self-test stages ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
echo 1 > "$M/stage"; : > "$MLOG/player.log"
run "$PLAYER" start
check_eq "stage 1: exit 0" "$(last_rc)" 0
check_eq "stage 1: advanced to 2" "$(cat "$M/stage")" 2
if grep -q "stage 1 stock FAIL" "$M/results"; then ok "stage 1: the FAIL line (instant player exit)"; else fail "stage 1: the FAIL line"; fi
if bootlog | grep -q "TEST stage 1 (stock) start"; then ok "stage 1: the start line"; else fail "stage 1: the start line"; fi
check_file "$M/player_s1.log" "stage 1: the player log captured"
if grep -q "player stdout line" "$M/player_s1.log"; then ok "stage 1: the stdout tail captured"; else fail "stage 1: the stdout tail captured"; fi

echo 5 > "$M/stage"
run "$PLAYER" start
if grep -q "stage 5 full FAIL" "$M/results"; then ok "stage 5: the FAIL line"; else fail "stage 5: the FAIL line"; fi
if grep -q "preload=$BIN/usr/lib/libdpsmod.so" "$MLOG/player.log"; then ok "stage 5: the preload set"; else fail "stage 5: the preload set"; fi
check_eq "stage 5: mode set to 3" "$(cat "$M/mode")" 3

printf '== hiby_player.sh: stage 6 picks the config ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
echo 6 > "$M/stage"
: > "$MLOG/player.log"
printf 'stage 1 stock PASS\nstage 5 full PASS\n' > "$M/results"
run "$PLAYER" start
check_eq "stage 6 (full PASS): mode 3" "$(cat "$M/mode")" 3
check_nofile "$M/disable" "stage 6: disable cleared"
# stage 6 falls through to the normal player start on the same boot (the
# device contract): the player runs WITH the freshly picked preload config.
# (The instant-exit stub then bumps crashcount to 1 - on the device a real
# player run survives 90 s and zeroes it - so crashcount is not asserted.)
if grep -q "preload=$BIN/usr/lib/libdpsmod.so" "$MLOG/player.log"; then ok "stage 6: falls through to the player with the picked config"; else fail "stage 6: falls through to the player with the picked config"; fi
check_eq "stage 6: stage done" "$(cat "$M/stage")" done

rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
echo 6 > "$M/stage"
printf 'stage 1 stock FAIL\n' > "$M/results"
run "$PLAYER" start
check_file "$M/disable" "stage 6 (no passes): disable set"

printf '== hiby_player.sh: tosd with NO card - no mirror at all ==\n'
# drain: the PREVIOUS test's helper subshell carries the OLD (mounted)
# fixture env - its lagging tosd would recreate the mirror after the wipe
i=0; while [ $i -lt 15 ] && ps -eo args | grep -F "$OVR/usr/bin/hiby_player.sh" | grep -v grep >/dev/null; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
echo done > "$M/stage"; rm -f "$M/disable"
DPSMOD_MOUNTS=/dev/null run "$PLAYER" start
check_eq "tosd no-card: exit 0" "$(last_rc)" 0
check_nofile "$SD/.dpsmod" "tosd no-card: NO mirror into the unmounted directory (the §8 false positive)"
unset DPSMOD_MOUNTS

# ---------------- the orphan sweep ----------------
# nothing this battery started may outlive it.  The old S89adb watchdog
# leaked an infinite spinner per run (stubbed instant sleep + no flag
# check + no owner); 15 were found alive on the host, the oldest 3 days.
# Stragglers get a bounded 3 s drain window first (a just-spawned helper
# that is mid-exit is not a leak); a process that survives the window is.
sweep_left() { ps -eo pid,args | grep -F "$D" | grep -vE 'grep|init_scripts' || true; }
i=0
while [ $i -lt 15 ] && [ -n "$(sweep_left)" ]; do
    "$REAL_SLEEP" 0.2; i=$((i + 1))
done
leaked=$(sweep_left)
if [ -z "$leaked" ]; then
    ok "the orphan sweep: no battery process outlived the run"
else
    printf '%s\n' "$leaked" | awk '{print $1}' | xargs -r kill 2>/dev/null
    fail "the orphan sweep: process(es) outlived the run (killed now):"
    printf '       %s\n' $leaked
fi

# ---------------- the verdict ----------------
if [ "$FAILS" -eq 0 ]; then
    echo "ALL INIT-SCRIPT CHECKS PASSED"
    exit 0
fi
echo "== $FAILS INIT-SCRIPT CHECK(S) FAILED =="
exit 1
