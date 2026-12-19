#!/bin/sh
# Keep a track PLAYING for the whole run.
T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test
mark(){ echo "R7PROBE $1" > /dev/kmsg; }
snap(){ mark "SNAP $1"; for r in 6 7 13 15 16 17 18 19 20 21 22 23 37; do echo $r > $T; done; }

echo "round-7 probe. A track must be PLAYING throughout."
echo ""
echo "[1/5] baseline, current state as-is. Press Enter..."; read x
snap "1-baseline"

echo "[2/5] pick Filter Character -> NOS Pulse in the dpsmod menu,"
echo "      wait ~4 s for the apply, then press Enter..."; read x
snap "2-our-nos-pulse"

echo "[3/5] now pick the stock Settings -> Digital Filter -> NOS entry"
echo "      (the kernel-cave one), wait ~3 s, then press Enter..."; read x
snap "3-kernel-nos"

echo "[4/5] MID-TRACK SWITCH capture: press Enter, then IMMEDIATELY"
echo "      pick Filter Character -> Deep Soft in the menu."
echo "      (sampler runs ~12 s - reg 37 doubles as the timeline marker)"; read x
mark "4-switch-start"
i=0
while [ $i -lt 24 ]; do
  for r in 16 20 37; do echo $r > $T; done
  usleep 500000 2>/dev/null || sleep 1
  i=$((i+1))
done
mark "4-switch-end"
snap "5-after-deepsoft"

dmesg > /data/.dpsmod/round7_dmesg.log 2>/dev/null
echo ""
echo "done. log: /data/.dpsmod/round7_dmesg.log (adb pull it)"
echo "also grab: cat /data/.dpsmod/fir37"