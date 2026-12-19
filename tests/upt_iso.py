#!/usr/bin/env python3
"""HiBy .upt (ISO 9660) member helper for the firmware audit.

usage:
  upt_iso.py <image.upt>                    list every member: md5, size, name
  upt_iso.py <image.upt> <out-file> <NAME>  extract member NAME (e.g. UIMAGE.BIN)
"""
import hashlib
import struct
import sys

SECTOR = 2048


def members(iso):
    lba = 16
    while True:
        vd = iso[lba * SECTOR:(lba + 1) * SECTOR]
        if vd[1:6] != b"CD001" or vd[0] == 255:
            break
        if vd[0] in (1, 2):
            root = vd[156:156 + 34]
            stack = [(struct.unpack_from("<I", root, 2)[0],
                      struct.unpack_from("<I", root, 10)[0])]
            seen = set()
            while stack:
                dl, ds = stack.pop()
                if dl in seen:
                    continue
                seen.add(dl)
                p, end = dl * SECTOR, dl * SECTOR + ds
                while p < end:
                    ln = iso[p]
                    if ln == 0:
                        p = (p // SECTOR + 1) * SECTOR
                        continue
                    flen = iso[p + 32]
                    name = iso[p + 33:p + 33 + flen].decode("latin1")
                    off = struct.unpack_from("<I", iso, p + 2)[0]
                    size = struct.unpack_from("<I", iso, p + 10)[0]
                    if iso[p + 25] & 2:
                        stack.append((off, size))
                    else:
                        yield name, iso[off * SECTOR:off * SECTOR + size]
                    p += ln
        lba += 1


def main():
    iso = open(sys.argv[1], "rb").read()
    if len(sys.argv) == 2:
        for name, data in members(iso):
            print(f"{hashlib.md5(data).hexdigest()}  {len(data):9d}  {name.split(';')[0]}")
        return
    want = sys.argv[3]
    for name, data in members(iso):
        if name.split(";")[0] == want:
            with open(sys.argv[2], "wb") as f:
                f.write(data)
            return
    sys.exit(f"member {want} not found in {sys.argv[1]}")


main()
