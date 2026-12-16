#!/bin/sh
# DPS-L2 mod: stock script + LD_PRELOAD libdpsmod (filters/NOS menu).
#
# Self-test after a new flash (S91_dpsmod resets /data/mod/stage to 1):
#   stage 1: stock player, output logged, scrobbler running
#   stage 2: libdpsmod loaded, does nothing        (mode 0)
#   stage 3: libdpsmod code patches only           (mode 1)
#   stage 4: libdpsmod label hooks only            (mode 2)
#   stage 5: libdpsmod everything                  (mode 3)
# A stage passes if the player survives 90 s (then the board reboots into the next
# stage); it fails if the player exits earlier. Results: /data/mod/results, mirrored
# with all logs to /mnt/sd_0/dpsmod/. Afterwards the best passing mode is used.
# Normal run keeps the safety net: 2 player exits < 90 s in a row -> mods disabled.
# Manual kill switch: touch /data/mod/disable

killall    hiby_player    &>/dev/null
killall -9 hiby_player    &>/dev/null

if [ -f "/usr/bin/batd" ]; then
killall    batd    &>/dev/null
killall -9 batd    &>/dev/null
/usr/bin/batd -v -s -t5 -o /mnt/sd_0/batlog.txt &
fi

M=/data/mod
LIB=/usr/lib/libdpsmod.so
mkdir -p $M
up() { cut -d. -f1 /proc/uptime; }
log() { echo "$(date) up=$(up)s $*" >> $M/boot.log; }
tosd() { [ -d /mnt/sd_0 ] && mkdir -p /mnt/sd_0/dpsmod && nice -n 19 cp $M/*.log $M/results $M/mode $M/crashcount /mnt/sd_0/dpsmod/ 2>/dev/null
        [ -f /mnt/sd_0/dpsmod/keymap-example.txt ] || cp /usr/share/dpsmod/keymap-example.txt /mnt/sd_0/dpsmod/ 2>/dev/null; sync; }
# diagnostics snapshot -> $M/diag.log (mirrored to SD dpsmod/diag.log by tosd); raw /proc
# data, no processing on the device. Two snapshots (2 and 10 min after start) give CPU
# time deltas per process and per player thread. Off: touch /data/mod/nodiag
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
        [ -n "$P" ] && { echo "--- hiby_player threads"; for t in /proc/$P/task/*; do echo "$(cat $t/comm 2>/dev/null) $(cat $t/stat 2>/dev/null)"; done; }
        echo "--- ALSA"
        for s in /proc/asound/card*/pcm*p/sub*; do echo "$s:"; cat $s/hw_params $s/status 2>/dev/null; done
        ls /proc/asound /dev/snd 2>&1 | tr "
" " "; echo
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
    pass 1 && rm -f $M/noscrobble || touch $M/noscrobble
    echo 0 > $M/crashcount
    echo done > $M/stage
    log "TEST finished: mode=$(cat $M/mode 2>/dev/null) disable=$([ -f $M/disable ] && echo yes || echo no) scrobble=$([ -f $M/noscrobble ] && echo no || echo yes)"
    tosd
    ;;
esac

if [ ! -f $M/disable ] && [ -f $LIB ]; then
    t0=$(up)
    log "player start (preload, mode $(cat $M/mode 2>/dev/null))"
    rm -f $M/diag.log
    # dpsmod.log (filter re-apply, anim) -> SD card dpsmod/; diagnostics at 2 and 10 min.
    # The whole helper runs at nice 19 (renice its own subshell: ppid of `cut`).
    ( renice -n 19 -p $(cut -d' ' -f4 /proc/self/stat) >/dev/null 2>&1
      sleep 20; tosd; sleep 40; tosd
      sleep 60;  diag "2 min after player start";  tosd
      sleep 480; diag "10 min after player start"; tosd ) &
    # player stdout/stderr: discarded unless /data/mod/debug exists (a `tail` pipe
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
