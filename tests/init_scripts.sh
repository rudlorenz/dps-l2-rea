#!/bin/bash
# Init-script semantic tests (host, no device): S92_00_dpsmod, S93_scrobbled,
# S89adb, S95_dpsmark and usr/bin/hiby_player.sh run UNMODIFIED inside a
# sandbox root, with their absolute device paths rebased to that root and
# stub binaries placed at the rebased paths.  Everything the device rounds
# depend on is asserted: the scrobble gate variants, the self-test stage
# skip, the post-start liveness lines (a fake pidof), S92's version reset
# preserving user settings while cleaning old diagnostics, the /data/mod
# migration, the adbon/adboff SD flags, the SD keymap migration (the old
# SD dpsmod/ left in place), S89adb's arm recipe, S95's boot marker + log
# trim + SD mirror, and hiby_player.sh's stage/disable/crashcount branches
# - plus `dash -n` on every script.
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
: > "$BIN/usr/lib/libdpsmod.so"
: > "$BIN/usr/share/dpsmod/keymap-example.txt"
: > "$MLOG/killall.log"; : > "$MLOG/reboot.log"; : > "$MLOG/adbserver.log"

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
rebase etc/init.d/S92_00_dpsmod /data /mnt/sd_0 /sbin/adbserver.sh /proc/sys/vm/min_free_kbytes
rebase etc/init.d/S93_scrobbled /data /usr/bin/scrobbled
rebase etc/init.d/S89adb /data /sys/class/android_usb /sbin/adbserver.sh
rebase etc/init.d/S95_dpsmark /data /mnt/sd_0
rebase usr/bin/hiby_player.sh /data /mnt/sd_0 /usr/bin/hiby_player /usr/bin/batd /usr/lib/libdpsmod.so /usr/share/dpsmod

S38="$OVR/etc/init.d/S38_00_dpsmod_reset"
S92="$OVR/etc/init.d/S92_00_dpsmod"
# the S92 version gate's expectations follow the script's own VER (206r3
# made the battery version-agnostic instead of re-pinning it each round)
S92VER="$(sed -n 's/^VER=//p' "$S92" | head -1)"
S93="$OVR/etc/init.d/S93_scrobbled"
S89="$OVR/etc/init.d/S89adb"
S95="$OVR/etc/init.d/S95_dpsmark"
PLAYER="$OVR/usr/bin/hiby_player.sh"
M="$BIN/data/.dpsmod"
SD="$BIN/mnt/sd_0"

run() { # run <script> [arg] - always under dash; the exit code lands in $D/last_rc
    "$SHELL_DASH" "$1" "${2:-}"
    echo "$?" > "$D/last_rc"
}
rebooted() { grep -q reboot "$MLOG/reboot.log"; }

printf '== dash -n (every script parses) ==\n'
for s in "$S38" "$S92" "$S93" "$S89" "$S95" "$PLAYER"; do
    check "dash -n $(basename "$s")" dash -n "$s"
done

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

printf '== S93: the 206r2 liveness lines (the fake pidof) ==\n'
: > "$M/boot.log"
touch "$D/pidof_ok"
run "$S93" start
if bootlog | grep -q "scrobbled alive after start"; then ok "S93: the alive line when pidof succeeds"; else fail "S93: the alive line when pidof succeeds"; fi
rm -f "$D/pidof_ok"
: > "$M/boot.log"
run "$S93" start
if bootlog | grep -q "scrobbled NOT running 1s after start"; then ok "S93: the NOT-running line when pidof fails"; else fail "S93: the NOT-running line when pidof fails"; fi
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
rm -rf "$BIN/data"; mkdir -p "$M" "$SD"
for f in firchar iir dpll scrobble keymap.txt ver mode; do echo keep > "$M/$f"; done
echo recovery_all > "$BIN/data/recovery_all"
run "$S38" start
check_eq "S38 flag: exit 0" "$(last_rc)" 0
check_nofile "$M" "S38 flag: the whole state dir is wiped"
check_file "$BIN/data/recovery_all" "S38 flag: the vendor flag file kept (S39 consumes it)"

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
for f in scrobble iir dpll jit dith thd fps keymap.txt; do echo keep > "$M/$f"; done
echo keep > "$M/scrobbler.log"; echo pend > "$M/scrobbler.pending"; echo tpend > "$M/scrobbler-timeless.pending"
echo old > "$M/disable"; echo 3 > "$M/crashcount"; echo r > "$M/results"; echo diag > "$M/diag.txt"; echo 1 > "$M/stage"; echo junk > "$M/dpsmod.log"
run "$S92" start
check_eq "S92 ver mismatch: exit 0" "$(last_rc)" 0
check_eq "S92: ver bumped to $S92VER" "$(cat "$M/ver")" "$S92VER"
check_eq "S92: mode set to 7" "$(cat "$M/mode")" 7
check_eq "S92: stage set to done" "$(cat "$M/stage")" done
for f in disable crashcount results diag.txt dpsmod.log; do
    check_nofile "$M/$f" "S92 reset: $f removed"
done
check_file "$M/scrobbler.log" "S92 reset: scrobble history kept"
check_file "$M/scrobbler.pending" "S92 reset: legacy pending queue kept"
check_file "$M/scrobbler-timeless.pending" "S92 reset: timeless pending queue kept"
for f in scrobble iir dpll jit dith thd fps keymap.txt; do
    check_file "$M/$f" "S92 reset: user setting $f kept"
done
if bootlog | grep -q "mod version $S92VER installed"; then ok "S92 reset: the version-install boot line"; else fail "S92 reset: the version-install boot line"; fi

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
check_nofile '$BIN/data/mod' "the old /data/mod dir removed"
if bootlog | grep -q "migrated"; then ok "the migration boot line"; else fail "the migration boot line"; fi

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
touch "$SD/adboff"
run "$S92" start
check_nofile "$M/adb" "S92 adboff: the adb flag cleared"
check_nofile "$SD/adboff" "S92 adboff: the flag consumed"
if grep -q "killall adbd" "$MLOG/killall.log"; then ok "S92 adboff: adbd killed"; else fail "S92 adboff: adbd killed"; fi
if bootlog | grep -q "adb disabled"; then ok "S92 adboff: the boot line"; else fail "S92 adboff: the boot line"; fi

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

# ---------------- S95 ----------------
printf '== S95: the boot marker, log trim, SD mirror ==\n'
rm -rf "$BIN/data" "$SD"; mkdir -p "$M" "$SD"
{ for i in $(seq 1600); do printf 'old boot line %04d padded to a realistic length for size\n' "$i"; done
  echo "old tail line"; } > "$M/boot.log"
run "$S95" start
check_eq "S95: exit 0" "$(last_rc)" 0
sz=$(wc -c < "$M/boot.log")
if [ "$sz" -le 65536 ]; then ok "S95: the oversized boot log trimmed ($sz bytes)"; else fail "S95: the boot log not trimmed ($sz bytes)"; fi
if bootlog | grep -q "init reached S95"; then ok "S95: the marker line"; else fail "S95: the marker line"; fi
"$REAL_SLEEP" 1        # the mirror helper runs in the background
check_file "$SD/.dpsmod/boot.log" "S95: the log mirrored to SD"

# ---------------- hiby_player.sh ----------------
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
: > "$MLOG/player.log"; : > "$M/boot.log"
run "$PLAYER" start
if grep -q "preload=$BIN/usr/lib/libdpsmod.so" "$MLOG/player.log"; then ok "normal: the player ran WITH the preload"; else fail "normal: the player ran with the preload"; fi
if bootlog | grep -q "player start (preload, mode 3)"; then ok "normal: the preload boot line"; else fail "normal: the preload boot line"; fi
check_eq "normal: crashcount 1 after a fast exit" "$(cat "$M/crashcount")" 1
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

# ---------------- the verdict ----------------
if [ "$FAILS" -eq 0 ]; then
    echo "ALL INIT-SCRIPT CHECKS PASSED"
    exit 0
fi
echo "== $FAILS INIT-SCRIPT CHECK(S) FAILED =="
exit 1
