#!/bin/bash
# Build scrobbled for the DPS-L2 (MIPS32r2 LE, glibc 2.16) and for the host (tests).
set -e
cd "$(dirname "$0")"
mkdir -p out
SRC="scrobbled.c minisql.c tags.c"
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s $SRC -o out/scrobbled
cc -O2 -Wall -Wextra -Wno-misleading-indentation $SRC -o out/scrobbled-host
file out/scrobbled
mipsel-linux-gnu-readelf -V out/scrobbled | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1
