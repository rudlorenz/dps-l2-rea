#!/bin/bash
# scrobbler_qemu.sh - run the real MIPS scrobbled binary under qemu-mipsel.
#
# Builds nothing itself: the caller supplies the static MIPS binary in
# SCROBBLED_BIN (modules/tests.nix's scrobbler-mips derivation builds it
# with zig and the fast -DSCROBBLED_TEST host constants; see also the
# manual command in that comment).  QEMU_MIPSEL selects qemu-mipsel.
#
# Covers the target-libc/struct/endianness lane that the host battery
# cannot: inotify on a real SQLite DB -> track detection -> 3 s (compiled
# 30 s) scrobble -> timeless SD log, the v1.5 watchdog-only path with
# single-scrobble counting, the removed clock strings, CLOCK/struct
# alignment across MIPS, -c rejection, and SIGTERM clean exit.
set -e
BIN="${SCROBBLED_BIN:-}"
QEMU="${QEMU_MIPSEL:-qemu-mipsel}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
    echo "scrobbler_qemu.sh: SCROBBLED_BIN must name a built MIPS scrobbled binary" >&2
    exit 2
fi
command -v "$QEMU" >/dev/null 2>&1 || { echo "scrobbler_qemu.sh: $QEMU not found" >&2; exit 2; }

BASE=$(mktemp -d "${TMPDIR:-/tmp}/scrob-qemu.XXXXXX")
D=""; BUMPER=""
stop_daemon() { if [ -n "${D:-}" ]; then kill -TERM "$D" 2>/dev/null || true; wait "$D" 2>/dev/null || true; D=""; fi; }
stop_bumper() { if [ -n "${BUMPER:-}" ]; then kill "$BUMPER" 2>/dev/null || true; wait "$BUMPER" 2>/dev/null || true; BUMPER=""; fi; }
trap 'stop_daemon 2>/dev/null; stop_bumper 2>/dev/null; rm -rf "$BASE"' EXIT

die() { echo "FAIL: $*" >&2; [ -f "${S:-}/scrobbled.log" ] && tail -n 20 "$S/scrobbled.log" >&2 || true; exit 1; }
makedb() {
    python3 - "$1" <<'EOF'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.execute("""CREATE TABLE HISTORY_TABLE (
  id INTEGER PRIMARY KEY AUTOINCREMENT, path TEXT, name TEXT, album TEXT,
  artist TEXT, genre TEXT, year INT, ck_id INT, has_child_file INT,
  begin_time INT, end_time INT, cue_id INT)""")
db.commit()
EOF
}
mkirq() {
    printf '  12: %8d   pdma_desc\n' "$1" > "$IRQ.tmp"
    mv "$IRQ.tmp" "$IRQ"
}
start_bumper() {
    ( n=${1:-0}; while :; do mkirq $((n+=2)); sleep 0.12; done ) &
    BUMPER=$!
}
new_env() {
    E="$BASE/$1"; mkdir -p "$E/state" "$E/sd"
    T="$E/db.sqlite"; S="$E/state"; IRQ="$E/irqs"; SD="$E/sd"
    SDLOG="$SD/.scrobbler.log"
    makedb "$T"
    mkirq 0
}
insert() {
    python3 - "$T" "$1" "$2" <<'EOF'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.execute("INSERT INTO HISTORY_TABLE (path,name,album,artist,begin_time,end_time) VALUES (?,?,?,?,0,0)",
           ("a:\\t.flac", sys.argv[3], "Album", sys.argv[2]))
db.commit()
EOF
}
waitfor() {
    local n="$1" i=$(( $2 * 5 )) f="$3"
    while [ "$i" -gt 0 ]; do
        if [ -f "$f" ] && grep -q -- "$n" "$f"; then return 0; fi
        sleep 0.2
        i=$((i - 1))
    done
    echo "FAIL: '$n' not in $f" >&2
    exit 1
}
countlines() { grep -a -c -- "$1" "$2" 2>/dev/null || true; }

echo "== mips binary: the removed clock/1.3 strings are absent"
if grep -aq "settime\.txt" "$BIN"; then die "settime.txt string present in the MIPS binary"; fi
if grep -aq "clock_ok" "$BIN"; then die "clock_ok string present in the MIPS binary"; fi
if grep -aq "/dev/rtc" "$BIN"; then die "/dev/rtc string present in the MIPS binary"; fi
echo "  strings ok"

echo "== mips core: inotify -> track -> threshold -> timeless SD log"
new_env core
start_bumper 0
"$QEMU" "$BIN" -d "$T" -m "$S" -i "$IRQ" -a "$E/no-alsa" -o "$SDLOG" -f > "$E/out" 2>&1 &
D=$!
waitfor "scrobbled 1.5 start" 10 "$S/scrobbled.log"
waitfor "db watch: inotify" 10 "$S/scrobbled.log"
insert "Mips Artist" "Mips Title"
waitfor "now playing: Mips Artist - Mips Title" 10 "$S/scrobbled.log"
waitfor "SCROBBLED Mips Artist - Mips Title" 15 "$S/scrobbled.log"
waitfor "delivered" 5 "$S/scrobbled.log"
TAB=$(printf '\t')
grep -q "#TZ/UNKNOWN" "$SDLOG.timeless" || die "timeless header missing"
grep -Eq "Mips Artist.*${TAB}L${TAB}0${TAB}" "$SDLOG.timeless" || die "timeless L line ts=0 missing"
if grep -q "$(printf '\tS\t')" "$SDLOG.timeless" "$S/scrobbler.log" 2>/dev/null; then
    die "an S line was written"
fi
[ -f "$S/scrobbler-timeless.pending" ] && die "pending not consumed"
kill -TERM "$D"
rc=0; wait "$D" || rc=$?
D=""
[ "$rc" -eq 0 ] || die "SIGTERM exit code $rc (want 0)"
tail -n 3 "$S/scrobbled.log" | grep -q "stop$" || die "clean stop line missing"
echo "  core ok"
stop_bumper

echo "== mips watchdog-only: starved inotify caught by the poll, one entry"
new_env wd
start_bumper 100
SCROBBLED_WDOG_MS=500 SCROBBLED_WATCHDOG_ONLY=1 \
  "$QEMU" "$BIN" -d "$T" -m "$S" -i "$IRQ" -a "$E/no-alsa" -o "$SDLOG" -f > "$E/out" 2>&1 &
D=$!
waitfor "inotify + watchdog poll" 10 "$S/scrobbled.log"
insert "Mips Watchdog" "WD Title"
waitfor "watchdog caught a DB change the watch missed" 10 "$S/scrobbled.log"
waitfor "now playing: Mips Watchdog - WD Title" 10 "$S/scrobbled.log"
waitfor "SCROBBLED Mips Watchdog - WD Title" 15 "$S/scrobbled.log"
sleep 1.2                                  # more watchdog ticks: no double scrobble
[ "$(countlines "SCROBBLED Mips Watchdog - WD Title" "$S/scrobbled.log")" = "1" ] \
    || die "watchdog double-scrobbled under MIPS"
[ "$(countlines "Mips Watchdog" "$SDLOG.timeless")" = "1" ] \
    || die "SD log line count wrong under MIPS"
kill -TERM "$D"
wait "$D" || true
D=""
echo "  watchdog ok"
stop_bumper

echo "== mips CLI: -c / -n rejected"
set +e
"$QEMU" "$BIN" -c > "$E/c.out" 2>&1; rc_c=$?
"$QEMU" "$BIN" -n > "$E/n.out" 2>&1; rc_n=$?
set -e
[ "$rc_c" -eq 2 ] || die "-c exited $rc_c (want 2)"
[ "$rc_n" -eq 2 ] || die "-n exited $rc_n (want 2)"
grep -q "usage:" "$E/c.out" || die "-c usage missing"
echo "  cli ok"

echo "== ALL SCROBBLER MIPS CHECKS PASSED"
