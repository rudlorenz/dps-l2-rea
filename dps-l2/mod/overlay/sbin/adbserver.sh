#!/bin/sh
# DPS-L2 mod: THE adb service (build 206: the adb default-off gate; 207 §8.3
# step 3: the singleton).  Stock this script was a bare respawn loop
# (/sbin/adbd + sleep 1) and EVERY adb armer funnels into it (K90adb,
# hiby_player, early_mount, S89adb, S92's adbon path) - so this one gate
# covers the whole chain.  USB mass storage keeps working (the gadget config
# still carries mass_storage; only the daemon is gated).
#
# 207 Phase 5 step 3:
#  - SINGLETON: a mkdir-atomic lock (/data/.dpsmod/adb.lock, the pid inside
#    - the shipped busybox has no flock); a second start while a live pid
#    holds the lock exits 0 at once - no duplicate 1 Hz respawn loops, no
#    matter how many armers call in; a stale lock (a dead owner - a crash, a
#    kill -9) is cleaned and retaken.
#  - FLAG-AWARE: every loop iteration re-checks the exact-1 adb flag; an
#    adboff (the flag removed) exits BOTH loops cleanly (the lock removed) -
#    the old loop ran forever and relied on killall catching it by name.
#  - THE WATCHDOG MOVED IN (from S89adb's unowned subshell): the player's
#    USB manager can rewrite functions to plain mass_storage (storage mode
#    picked in the USB dialog); every 5 s the service re-adds the adb
#    function.  The duty is OWNED by the service now: it is flag-gated (the
#    old S89 subshell kept re-adding adb forever, even after an adboff) and
#    it dies with the service - no orphan loop.  DAC mode is left alone
#    (its functions lack mass_storage).
# Enable: empty file "adbon" in the SD card root + reboot (S92 consumes it),
# or `echo 1 > /data/.dpsmod/adb`.  Disable: "adboff" on the SD card +
# reboot, or remove the flag (both loops exit on their own within 5 s).
#
# shellcheck disable=SC1091   # the library is a separate unit (checked on its own)
. /usr/lib/dpsmod.sh
M=/data/.dpsmod
export DPSMOD_M=$M
LOCK=$M/adb.lock
USB=/sys/class/android_usb/android0

dpsmod_service_enabled adb || exit 0

# the singleton: a live owner means the service is already up
if [ -d "$LOCK" ]; then
    if dpsmod_pid_alive "$(dpsmod_lock_pid "$LOCK")"; then
	exit 0
    fi
    rm -rf "$LOCK"			# a stale lock (dead owner) - clean and retake
fi
dpsmod_lock_new "$LOCK" || exit 0
printf '%s\n' "$$" > "$LOCK/pid"

killall    adbd >/dev/null 2>&1
killall -9 adbd >/dev/null 2>&1

# the watchdog duty (the old S89adb subshell's job, now owned + flag-gated)
( while dpsmod_service_enabled adb; do
	f=$(cat "$USB/functions" 2>/dev/null) || { sleep 5; continue; }
	case "$f" in
	  *adb*) ;;
	  *mass_storage*)
	    echo 0 > "$USB/enable" 2>/dev/null
	    echo mass_storage,adb > "$USB/functions" 2>/dev/null
	    echo 1 > "$USB/enable" 2>/dev/null
	    ;;
	esac
	sleep 5
  done ) &

# the respawn loop: adbd is killed on arming so a stale pre-arm adbd never
# survives; the flag check at the TOP of each iteration makes an adboff
# exit the loop the moment the blocking adbd wait ends (S92's adboff kills
# adbd) - and rm's the lock on the way out
while dpsmod_service_enabled adb; do
    /sbin/adbd
    sleep 1
done
rm -rf "$LOCK"
exit 0
