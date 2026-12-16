#!/bin/bash
# Build raw UBIFS image (SYSTEM.UBI) from a rootfs dir, matching the stock superblock.
# usage (as root in WSL): [MAXLEB=1024] build_ubifs.sh <rootfs_dir> <out.ubi>
# MAXLEB = superblock max_leb_cnt: stock V1.1 image 512, stock V1.3 image 1024.
#
# NO -F (free-space fixup)!  The stock image has sb flags = 0.  With -F the kernel
# rewrites almost every LEB on the first rw mount (rcS remounts / rw at boot); that
# takes long enough on SPI NAND for the reset watchdog (cleared only by S99__99__end)
# to fire, and an interrupted fixup restarts on every boot -> boot loop.
set -e
ROOT=${1:?rootfs dir}; OUT=${2:?output}
mkfs.ubifs -r "$ROOT" -o "$OUT" \
  -m 2048 -e 126976 -c ${MAXLEB:-512} -l 5 -x lzo
python3 - "$OUT" <<'EOF'
import struct, sys
d = open(sys.argv[1], 'rb').read(64)
assert struct.unpack_from('<I', d, 0)[0] == 0x06101831, 'no UBIFS superblock'
flags = struct.unpack_from('<I', d, 28)[0]
assert flags == 0, f'superblock flags {flags:#x} != 0 (stock) - refusing'
print('superblock flags 0 (matches stock)')
EOF
ls -l "$OUT"
