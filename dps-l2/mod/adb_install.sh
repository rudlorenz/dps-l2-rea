#!/bin/bash
# Install the userspace mods (filter menu + NOS entry, scrobbler) over ADB - no flashing.
#
# **DEPRECATED (build 207, Phase 2):** this pushes a STALE `.so` (a v9-era
# build) over the shipped one and is not part of the 206/207 flow. The
# supported update path is the image pair built by
# `dps-l2/mod/build_206r4.sh` (and, for live debugging, copying the freshly
# built `libdpsmod.so`/`scrobbled` from its output dir). Retire after the
# Phase-2 migration completes.
# The rootfs is remounted rw at boot by rcS, so files can be replaced live.
# NOS itself needs the patched kernel (flash mod/out/customupdate.upt); on the stock
# kernel the "NOS" entry is accepted but leaves the previous filter active.
#
# usage (Git Bash):  bash mod/adb_install.sh            install + reboot
#                    bash mod/adb_install.sh uninstall  restore stock + reboot
set -e
cd "$(dirname "$0")"
ADB=${ADB:-adb}
command -v $ADB >/dev/null || ADB="/c/Users/$USERNAME/AppData/Local/Android/Sdk/platform-tools/adb.exe"
export MSYS_NO_PATHCONV=1
sh() { $ADB shell "$@"; }

$ADB wait-for-device
sh 'mkdir -p /data/mod'

if [ "$1" = uninstall ]; then
    sh '[ -f /data/mod/hiby_player.sh.orig ] && cp /data/mod/hiby_player.sh.orig /usr/bin/hiby_player.sh;
        rm -f /usr/lib/libdpsmod.so /usr/bin/scrobbled /etc/init.d/S93_scrobbled /etc/init.d/S95_dpsmark /etc/init.d/S92_00_dpsmod; sync'
    echo "stock restored, rebooting"; $ADB reboot; exit 0
fi

for f in libdpsmod/libdpsmod.so scrobbler/out/scrobbled; do [ -f $f ] || { echo "missing $f - run build_all.sh"; exit 1; }; done
sh '[ -f /data/mod/hiby_player.sh.orig ] || cp /usr/bin/hiby_player.sh /data/mod/hiby_player.sh.orig'

tr -d '\r' < overlay/usr/bin/hiby_player.sh   > /tmp/hiby_player.sh
tr -d '\r' < overlay/etc/init.d/S93_scrobbled > /tmp/S93_scrobbled
tr -d '\r' < overlay/etc/init.d/S95_dpsmark   > /tmp/S95_dpsmark
$ADB push libdpsmod/libdpsmod.so  /usr/lib/libdpsmod.so
$ADB push scrobbler/out/scrobbled /usr/bin/scrobbled
$ADB push /tmp/hiby_player.sh     /usr/bin/hiby_player.sh
$ADB push /tmp/S93_scrobbled      /etc/init.d/S93_scrobbled
$ADB push /tmp/S95_dpsmark        /etc/init.d/S95_dpsmark
tr -d '\r' < overlay/etc/init.d/S92_00_dpsmod > /tmp/S92_00_dpsmod
$ADB push /tmp/S92_00_dpsmod      /etc/init.d/S92_00_dpsmod
sh 'chmod 755 /usr/bin/scrobbled /usr/bin/hiby_player.sh /etc/init.d/S93_scrobbled /etc/init.d/S95_dpsmark /etc/init.d/S92_00_dpsmod /usr/lib/libdpsmod.so; sync'
echo "installed, rebooting"
$ADB reboot
