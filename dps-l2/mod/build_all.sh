#!/bin/bash
# Full build (run as root in WSL):  bash mod/build_all.sh
#   kernel  : ES9038 fixes + NOS            -> mod/out/UIMAGE.BIN
#   binaries: scrobbled, libdpsmod.so       -> overlay
#   rootfs  : stock rootfs + mod/overlay    -> mod/out/SYSTEM.UBI
#   update  : customupdate.upt with both    -> mod/out/customupdate.upt
set -e
P="$(cd "$(dirname "$0")/.." && pwd)"
M="$P/mod"; W=/root/dpsl2
[ -d $W/rootfs ] || { echo "run mod/extract_rootfs.sh steps first (as root)"; exit 1; }

python3 "$M/patch_kernel.py" $W/iso/UIMAGE.BIN "$M/out/UIMAGE.BIN"

bash "$M/scrobbler/build.sh" >/dev/null
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -shared -fPIC -s \
    "$M/libdpsmod/libdpsmod_v11.c" -o "$M/libdpsmod/libdpsmod.so"

rm -rf $W/rootfs_mod && cp -a $W/rootfs $W/rootfs_mod
R=$W/rootfs_mod
install -m 0755 -o root -g root "$M/scrobbler/out/scrobbled"    $R/usr/bin/scrobbled
install -m 0755 -o root -g root "$M/libdpsmod/libdpsmod.so"     $R/usr/lib/libdpsmod.so
# keep the stock script's owner, replace contents
cat "$M/overlay/usr/bin/hiby_player.sh" | tr -d '\r' > $R/usr/bin/hiby_player.sh
tr -d '\r' < "$M/overlay/etc/init.d/S93_scrobbled" > $R/etc/init.d/S93_scrobbled
tr -d '\r' < "$M/overlay/etc/init.d/S95_dpsmark"   > $R/etc/init.d/S95_dpsmark
tr -d '\r' < "$M/overlay/etc/init.d/S92_00_dpsmod"    > $R/etc/init.d/S92_00_dpsmod
chmod 0755 $R/etc/init.d/S92_00_dpsmod $R/etc/init.d/S93_scrobbled $R/etc/init.d/S95_dpsmark $R/usr/bin/hiby_player.sh
# shell syntax check of everything we ship (busybox ash ~ dash)
for s in $R/usr/bin/hiby_player.sh $R/etc/init.d/S92_00_dpsmod $R/etc/init.d/S93_scrobbled $R/etc/init.d/S95_dpsmark; do dash -n "$s"; done

bash "$M/build_ubifs.sh" $R "$M/out/SYSTEM.UBI"
SZ=$(stat -c %s "$M/out/SYSTEM.UBI"); MAX=42663936
[ $SZ -le $MAX ] || { echo "SYSTEM.UBI $SZ > $MAX (ISO slot) - too big"; exit 1; }

python3 "$M/repack_upt.py" "$P/customupdate.upt" "$M/out/customupdate.upt" \
    UIMAGE.BIN="$M/out/UIMAGE.BIN" SYSTEM.UBI="$M/out/SYSTEM.UBI"
echo "done: $M/out/customupdate.upt"
