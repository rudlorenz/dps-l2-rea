#!/usr/bin/env python3
"""
Stock V1.3 kernel: restore the ES9038PRO IIR bandwidth to 47.44k (as in V1.1).

Register 7 = filter_shape[7:5] | reserved[4:3] | iir_bw[2:1] | mute[0].
V1.1 runs iir_bw=00 (47.44k @44.1k, datasheet default, recommended for PCM).
V1.3 changed two places to iir_bw=01 (50k):
  a) reg cache default  0x804ee430 + 7*8 + 4 : 0x42 -> 0x40
  b) PCM branch of the PCM/DSD format switch at 0x8034bf44:
       andi v0,v0,0x1d ; ori v0,v0,0x42   ->  ori v0,v0,0x40
     (runs on every PCM stream start; V1.1 had andi 0x1f ; ori 0x40)
The digital-filter setter keeps bits [4:0] from the cache, so after (a)+(b)
bit 1 stays 0 for PCM.  DSD path keeps cache bits -> 47k as in V1.1.

usage: patch_v13_iir.py <UIMAGE.BIN from V1.3> <out UIMAGE.BIN>
"""
import struct, sys, zlib, gzip, time

BASE = 0x80010000
PATCHES = [  # (addr, original word, new word)
    (0x804ee430 + 7 * 8 + 4, 0x00000042, 0x00000040),
    (0x8034bf44, 0x34420042, 0x34420040),
]
ANCHORS = {  # surrounding code must match V1.3 exactly
    0x8034bf40: 0x3042001d,   # andi v0,v0,0x1d
    0x8034bf50: 0x24040007,   # li   a0,7
    0x804ee430 + 7 * 8: 7,    # reg index 7
}

def main(src, dst):
    raw = open(src, 'rb').read()
    hdr = raw[:64]
    magic, hcrc, ts, size, load, ep, dcrc, os_, arch, typ, comp = struct.unpack('>7I4B', hdr[:32])
    assert magic == 0x27051956 and comp == 1, 'not a gzip uImage'
    assert zlib.crc32(raw[64:64 + size]) & 0xFFFFFFFF == dcrc, 'input data CRC bad'
    k = bytearray(zlib.decompressobj(31).decompress(raw[64:64 + size]))
    for a, w in ANCHORS.items():
        got = struct.unpack_from('<I', k, a - BASE)[0]
        if got != w:
            sys.exit(f'anchor mismatch at {a:#x}: {got:#010x} != {w:#010x} - not the V1.3 kernel?')
    for a, orig, new in PATCHES:
        got = struct.unpack_from('<I', k, a - BASE)[0]
        if got != orig:
            sys.exit(f'unexpected original at {a:#x}: {got:#010x}')
        struct.pack_into('<I', k, a - BASE, new)
    comp_data = gzip.compress(bytes(k), compresslevel=9, mtime=0)
    hdr2 = bytearray(64)
    struct.pack_into('>7I4B', hdr2, 0, 0x27051956, 0, int(time.time()), len(comp_data),
                     load, ep, zlib.crc32(comp_data) & 0xFFFFFFFF, os_, arch, typ, comp)
    hdr2[32:64] = hdr[32:64]
    struct.pack_into('>I', hdr2, 4, zlib.crc32(bytes(hdr2)) & 0xFFFFFFFF)
    open(dst, 'wb').write(bytes(hdr2) + comp_data)
    open(dst + '.vmlinux', 'wb').write(k)
    print(f'patched {len(PATCHES)} words; uImage {len(raw)} -> {64 + len(comp_data)} bytes')

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
