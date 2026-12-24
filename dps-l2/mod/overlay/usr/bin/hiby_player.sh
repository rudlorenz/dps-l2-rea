#!/bin/sh
# DPS-L2 mod: stock script + LD_PRELOAD libdpsmod (filters/NOS menu).
# shellcheck disable=SC2086   # the 207 §8.1 sweep: this is the CRASH SAFETY
#                             # NET - every $M/$LIB/... path is a fixed device
#                             # path with no spaces; the script keeps its
#                             # stock idiom (quoting churn in the net that
#                             # must run when everything else is broken is a
#                             # risk with no behavioral upside)
# shellcheck disable=SC2012   # busybox find has no -printf; the diag ls
#                             # output is human diagnostics, not parsed
#
# Self-test after a new flash (S91_dpsmod resets /data/.dpsmod/stage to 1):
#   stage 1: stock player, output logged, scrobbler running
#   stage 2: libdpsmod loaded, does nothing        (mode 0)
#   stage 3: libdpsmod code patches only           (mode 1)
#   stage 4: libdpsmod label hooks only            (mode 2)
#   stage 5: libdpsmod everything                  (mode 3)
# A stage passes if the player survives 90 s (then the board reboots into the next
# stage); it fails if the player exits earlier. Results: /data/.dpsmod/results, mirrored
# with all logs to /mnt/sd_0/.dpsmod/. Afterwards the best passing mode is used.
# Normal run keeps the safety net: 2 player exits < 90 s in a row -> mods disabled.
# Manual kill switch: touch /data/.dpsmod/disable
# 207 step 5: the disable recovery - an empty file "modon" in the SD card root
# + reboot clears the crash net (S92's post-mount prep consumes it), no adb
# needed; deleting /data/.dpsmod/disable over adb still works.  The net also
# touches /data/.dpsmod/noscrobble (suppress the scrobble daemon too - S93
# honors it; the next version reset clears both).

killall    hiby_player    >/dev/null 2>&1
killall -9 hiby_player    >/dev/null 2>&1

if [ -f "/usr/bin/batd" ]; then
killall    batd    >/dev/null 2>&1
killall -9 batd    >/dev/null 2>&1
/usr/bin/batd -v -s -t5 -o /mnt/sd_0/batlog.txt &
fi

M=/data/.dpsmod
LIB=/usr/lib/libdpsmod.so
mkdir -p $M
# 207 step 5: the shared mount predicate for the SD mirror; best-effort on
# purpose - this script is the crash safety net and must run even without
# the library (the fallback is the old writability-only check)
# shellcheck disable=SC1091   # the library is a separate unit (checked on its own)
. /usr/lib/dpsmod.sh 2>/dev/null || true
up() { cut -d. -f1 /proc/uptime; }
log() { echo "$(date) up=$(up)s $*" >> $M/boot.log; }
tosd() {
    # 207 step 5: a bare [ -d /mnt/sd_0 ] is TRUE with no card inserted (the
    # mountpoint directory always exists) - the mirror silently wrote into
    # the unmounted directory; the predicate requires a real mountpoint
    if type dpsmod_is_mounted >/dev/null 2>&1; then
        dpsmod_is_mounted /mnt/sd_0 || return 0
    else
        [ -w /mnt/sd_0 ] || return 0
    fi
    mkdir -p /mnt/sd_0/.dpsmod
    # 207 step 5 (log ownership): scrobbler.log is OWNED by the scrobbler
    # daemon - it mirrors its own log to the card (rate-limited); the boot
    # scripts never copy a file the daemon may be appending to
    for f in "$M"/*.log $M/results $M/mode $M/crashcount; do
        case "$f" in
          *scrobbler.log) continue ;;
        esac
        nice -n 19 cp "$f" /mnt/sd_0/.dpsmod/ 2>/dev/null
    done
    [ -f /mnt/sd_0/.dpsmod/keymap-example.txt ] || cp /usr/share/dpsmod/keymap-example.txt /mnt/sd_0/.dpsmod/ 2>/dev/null; sync
}
# diagnostics snapshot -> $M/diag.log (mirrored to SD .dpsmod/diag.log by tosd); raw /proc
# data, no processing on the device. Two snapshots (2 and 10 min after start) give CPU
# time deltas per process and per player thread. Off: touch /data/.dpsmod/nodiag
diag() {
    [ -f $M/nodiag ] && return
    {
        echo "===== $(date) up=$(cat /proc/uptime) load=$(cat /proc/loadavg) ($1)"
        grep -iE "^(system type|cpu model|bogomips|cpu mhz)" /proc/cpuinfo
        echo "cpufreq: $(ls /sys/devices/system/cpu/cpu0/cpufreq 2>&1 | tr '\n' ' ')"
        echo "min_free_kbytes=$(cat /proc/sys/vm/min_free_kbytes)"
        head -n 12 /proc/meminfo
        echo "--- /proc/stat"; head -n 1 /proc/stat; grep -E "^(ctxt|intr) " /proc/stat | cut -c1-40
        echo "--- processes: pid (comm) state ... utime stime ... prio nice threads ... rss"
        cat /proc/[0-9]*/stat 2>/dev/null
        P=$(pidof hiby_player)
        [ -n "$P" ] && { echo "--- hiby_player threads"; for t in "/proc/$P/task/"*; do echo "$(cat $t/comm 2>/dev/null) $(cat $t/stat 2>/dev/null)"; done; }
        echo "--- ALSA"
        for s in /proc/asound/card*/pcm*p/sub*; do echo "$s:"; cat $s/hw_params $s/status 2>/dev/null; done
        ls /proc/asound /dev/snd 2>&1 | tr '\n' ' '; echo
        echo "--- interrupts"; cat /proc/interrupts
        echo "--- dmesg tail"; dmesg | tail -n 60
    } >> $M/diag.log 2>&1
}

st=$(cat $M/stage 2>/dev/null)
case "$st" in
1|2|3|4|5)
    case $st in 1) name=stock;; 2) name=load-only;; 3) name=patches;; 4) name=hooks;; 5) name=full;; esac
    log "TEST stage $st ($name) start"
    ( sleep 90
      log "TEST stage $st ($name) PASS"; echo "stage $st $name PASS" >> $M/results
      echo $((st + 1)) > $M/stage; tosd; sleep 1; reboot ) &
    W=$!
    if [ $st = 1 ]; then
        /usr/bin/hiby_player 2>&1 | tail -n 300 > $M/player_s$st.log
    else
        echo $((st - 2)) > $M/mode
        LD_PRELOAD=$LIB /usr/bin/hiby_player 2>&1 | tail -n 300 > $M/player_s$st.log
        cp $M/dpsmod.log $M/dpsmod_s$st.log 2>/dev/null
    fi
    kill $W 2>/dev/null
    log "TEST stage $st ($name) FAIL (player exited)"; echo "stage $st $name FAIL" >> $M/results
    echo $((st + 1)) > $M/stage
    tosd; sleep 1; reboot; exit 0
    ;;
6)
    # test finished: pick configuration
    pass() { grep -q "stage $1 .* PASS" $M/results; }
    if   pass 5; then echo 3 > $M/mode; rm -f $M/disable
    elif pass 3; then echo 1 > $M/mode; rm -f $M/disable
    elif pass 4; then echo 2 > $M/mode; rm -f $M/disable
    else touch $M/disable; fi
    echo 0 > $M/crashcount
    echo "done" > $M/stage
    log "TEST finished: mode=$(cat $M/mode 2>/dev/null) disable=$([ -f $M/disable ] && echo yes || echo no) scrobble=$(cat $M/scrobble 2>/dev/null)"
    tosd
    ;;
esac

if [ ! -f $M/disable ] && [ -f $LIB ]; then
    t0=$(up)
    log "player start (preload, mode $(cat $M/mode 2>/dev/null))"
    rm -f $M/diag.log
    # dpsmod.log (filter re-apply, anim) -> SD card dpsmod/; diagnostics at 2 and 10 min.
    # The whole helper runs at nice 19 (renice its own subshell: ppid of `cut`).
    ( renice -n 19 -p "$(cut -d' ' -f4 /proc/self/stat)" >/dev/null 2>&1
      sleep 20; tosd; sleep 40; tosd
      sleep 60;  diag "2 min after player start";  tosd
      sleep 480; diag "10 min after player start"; tosd ) &
    # player stdout/stderr: discarded unless /data/.dpsmod/debug exists (a `tail` pipe
    # running beside the player costs CPU on this single-core box)
    if [ -f $M/debug ]; then
        LD_PRELOAD=$LIB /usr/bin/hiby_player 2>&1 | tail -n 300 > $M/player.log
    else
        LD_PRELOAD=$LIB /usr/bin/hiby_player > /dev/null 2>&1
    fi
    t1=$(up)
    log "player exit after $((t1 - t0))s"
    if [ $((t1 - t0)) -lt 90 ]; then
        n=$(cat $M/crashcount 2>/dev/null || echo 0); n=$((n + 1)); echo $n > $M/crashcount
        if [ $n -ge 2 ]; then
            touch $M/disable $M/noscrobble
            log "$n early exits -> mods disabled"
        fi
    else
        echo 0 > $M/crashcount
    fi
    tosd
else
    log "player start (stock)"
    /usr/bin/hiby_player > /dev/null 2>&1
fi
sleep 1
reboot
