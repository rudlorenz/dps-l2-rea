#!/bin/sh
# DPS-L2 mod (build 206): adb default-off gate.  Stock this script is a respawn
# loop (/sbin/adbd + sleep 1) and EVERY adb armer funnels into it: K90adb,
# hiby_player, early_mount and our S89adb all spawn /sbin/adbserver.sh - so
# this one gate covers the whole chain.  Exit 0 when the flag file is absent:
# no adbd, no respawn loop, no per-second wakeups.  USB mass storage keeps
# working (the gadget config still carries mass_storage; only the daemon is
# gated).  Enable: empty file "adbon" in the SD card root + reboot (S92
# consumes it), or `echo 1 > /data/.dpsmod/adb` with adb already available.
# Disable: "adboff" on the SD card + reboot.

[ -f /data/.dpsmod/adb ] || exit 0

killall    adbd    &>/dev/null
killall -9 adbd    &>/dev/null

while [ 1 ]
do
    /sbin/adbd
    sleep 1
done
