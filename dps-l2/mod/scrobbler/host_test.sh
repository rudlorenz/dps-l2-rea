#!/bin/bash
# host_test.sh - scrobbled 1.4 semantic tests (scrobbler_spec.md §3.7).
# Builds the daemon with fast constants (SCROBBLE_MS=3 s, SAMPLE_MS=1 s) and
# runs the scenario battery against a real SQLite DB + a fake interrupt file.
# Also compiles the REAL MIPS target once (build.sh does that; here we only
# check the host semantics).  Exit 0 = all scenarios pass.
set -e
cd "$(dirname "$0")"
W=$(mktemp -d /tmp/opencode/scrob-test.XXXXXX) || W=$(mktemp -d)
mkdir -p "$W/state" "$W/sd"
trap 'kill $BUMPER 2>/dev/null; kill $D 2>/dev/null; true' EXIT

echo "== build (host, fast constants)"
cc -O2 -Wall -Wextra -Wno-misleading-indentation -DSCROBBLE_MS=3000 -DSAMPLE_MS=1000 \
   scrobbled.c minisql.c tags.c -o "$W/scrobbled"

echo "== source greps (the removed 1.3 machinery must stay gone)"
! grep -q "settime\|clock_ok\|settimeofday\|/dev/rtc\|clock_trusted\|migrate_old_log" scrobbled.c
! grep -qE "length / 2|[^0-9]240|'S'" scrobbled.c
! grep -qE "^[[:space:]]*sync\(\);" scrobbled.c
! grep -q '"d:o:a:i:s:c:m:nfv"' scrobbled.c
echo "  greps clean"

python3 - "$W/db.sqlite" <<'EOF'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.execute("""CREATE TABLE HISTORY_TABLE (
  id INTEGER PRIMARY KEY AUTOINCREMENT, path TEXT, name TEXT, album TEXT,
  artist TEXT, genre TEXT, year INT, ck_id INT, has_child_file INT,
  begin_time INT, end_time INT, cue_id INT)""")
db.commit()
EOF
T=$W/db.sqlite; S=$W/state; IRQ=$W/irqs; SDLOG=$W/sd/.scrobbler.log
mkirq() { printf '  12: %8d   pdma_desc\n' "$1" > "$IRQ"; }
mkirq 0

# the interrupt bumper: +2 every 300 ms = "audio playing"
( n=0; while :; do mkirq $((n+=2)); sleep 0.3; done ) &
BUMPER=$!

insert() {  # insert "Artist Name - Title" (no length: unknown must still scrobble)
  python3 - "$T" "$1" "$2" <<'EOF'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.execute("INSERT INTO HISTORY_TABLE (path,name,album,artist,begin_time,end_time) VALUES (?,?,?,?,0,0)",
           ("a:\\t.flac", sys.argv[3], "Album", sys.argv[2]))
db.commit()
EOF
}

waitfor() { for i in $(seq 1 "$2"); do grep -q "$1" "$3" 2>/dev/null && return 0; sleep 0.5; done;
            echo "FAIL: '$1' not in $3"; exit 1; }

echo "== scenario A: inotify event -> track -> 30s-rule scrobble (timeless)"
"$W/scrobbled" -d "$T" -m "$S" -i "$IRQ" -a "$W/no-alsa" -o "$SDLOG" -f > "$W/a.out" 2>&1 &
D=$!
sleep 1
insert "Artist A" "Title A"
waitfor "now playing: Artist A - Title A" 10 "$S/scrobbled.log"
waitfor "SCROBBLED Artist A - Title A" 16 "$S/scrobbled.log"
waitfor "delivered" 10 "$S/scrobbled.log"
TAB=$(printf '\t')
grep -q "#TZ/UNKNOWN" "$SDLOG.timeless"
grep -q "Artist A" "$SDLOG.timeless"
grep -Eq "Artist A.*${TAB}L${TAB}0${TAB}" "$SDLOG.timeless" || { echo "FAIL: no timeless L line with ts=0"; exit 1; }
[ -f "$S/scrobbler-timeless.pending" ] && echo "FAIL: pending not consumed" && exit 1
grep -q "db watch: inotify" "$S/scrobbled.log"
echo "  A ok"

echo "== scenario B: track changed before 30 s -> no entry, no S line"
insert "Artist B" "Title B"
sleep 1.2                       # played ~1 s: below the 3 s threshold
insert "Artist C" "Title C"
waitfor "SCROBBLED Artist C - Title C" 16 "$S/scrobbled.log"
sleep 1
! grep -q "SCROBBLED Artist B" "$S/scrobbled.log" || { echo "FAIL: B scrobbled early?"; exit 1; }
if grep -q "$(printf '\tS\t')" "$SDLOG.timeless" "$S/scrobbler.log" 2>/dev/null; then
  echo "FAIL: an S line was written"; exit 1; fi
echo "  B ok"

echo "== scenario C: pause (no interrupt movement) -> not counted"
kill $BUMPER 2>/dev/null; wait $BUMPER 2>/dev/null || true
insert "Artist D" "Title D"
waitfor "now playing: Artist D - Title D" 10 "$S/scrobbled.log"
sleep 5
! grep -q "SCROBBLED Artist D" "$S/scrobbled.log" || { echo "FAIL: D scrobbled while paused"; exit 1; }
echo "  C ok"

kill $D 2>/dev/null; wait $D 2>/dev/null || true

echo "== scenario D: the polling fallback (SCROBBLED_POLL)"
( n=100; while :; do mkirq $((n+=2)); sleep 0.3; done ) &
BUMPER=$!
SCROBBLED_POLL=1 "$W/scrobbled" -d "$T" -m "$S" -i "$IRQ" -a "$W/no-alsa" -o "$SDLOG" -f > "$W/d.out" 2>&1 &
D=$!
sleep 1
insert "Artist E" "Title E"
waitfor "db watch: polling fallback" 10 "$S/scrobbled.log"
# idle fallback: the DB is polled every 30 s, so the scrobble lands ~30 s late
waitfor "SCROBBLED Artist E - Title E" 80 "$S/scrobbled.log"
echo "  D ok"
kill $D 2>/dev/null; kill $BUMPER 2>/dev/null

echo "== ALL SCROBBLER HOST CHECKS PASSED"
