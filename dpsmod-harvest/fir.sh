#!/bin/sh
# libdpsmod build 207: FIR personality apply (the /dev/mem fallback route)
set -e
T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test
echo "16 0xFF" > $T
echo "17 0xFF" > $T
echo "18 0xFF" > $T
echo "19 0xFF" > $T
echo "20 0xFF" > $T
echo "21 0xFF" > $T
echo "22 0xFF" > $T
echo "23 0xFF" > $T
usleep 200000 2>/dev/null || sleep 1
echo "37 0x00" > $T
usleep 200000 2>/dev/null || sleep 1
amixer -q cset name='ES9038_PRO Digital Filter' 1
amixer -q cset name='ES9038_PRO Digital Filter' 10
