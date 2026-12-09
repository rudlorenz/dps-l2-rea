#!/usr/bin/env python3
"""Synthesize a .MIPS.abiflags analysis copy of a little-endian ELF32 MIPS executable.

Ingenic/GCC-4.7-era MIPS binaries predate .MIPS.abiflags (their binutils
emitted only .gnu.attributes). REA's Ghidra MIPS lane requires an inspected
abiflags record before admitting a target. This tool produces a
byte-compatible analysis COPY (the original is never modified) that carries
a SHT_MIPS_ABIFLAGS section, laid out exactly as REA parses it:

    offset  size  field
    0       2     version    (= 0)
    2       1     isa_level
    3       1     isa_rev
    4       1     gpr_size
    5       1     cpr1_size
    6       1     cpr2_size
    7       1     fp_abi
    8       1     isa_ext
    9       3     padding
    12      4     ases
    16      4     flags1
    20      4     flags2            (total 24 bytes)

Layout surgery (ELF32, little-endian; nothing is moved in place):

    [ original bytes, zero-padded to 4 ]
    [ .MIPS.abiflags record ]
    [ extended .shstrtab: original table + ".MIPS.abiflags\\0" ]
    [ new section header table: original entries + 2 new entries ]

    header updates: e_shoff -> new table, e_shnum += 2,
    e_shstrndx -> index of the extended .shstrtab copy

The fp_abi/cpr1_size values are caller-supplied so they can be taken from
the binary's own .gnu.attributes declaration (readelf -A), which REA
cross-checks for consistency.

Usage:
    add-mips-abiflags.py INPUT OUTPUT --fp-abi 1 [--cpr1-size 1]
                         [--isa-level 3] [--isa-rev 2]

Typical values (MIPS32r2, o32):
    hard float (double precision):  --fp-abi 1 --cpr1-size 1
    soft float:                     --fp-abi 3 --cpr1-size 0
"""

import argparse
import struct
import sys

SHT_MIPS_ABIFLAGS = 0x7000002A
SHT_STRTAB = 3
SHDR = "<IIIIIIIIII"  # one 40-byte Elf32 section header
ABIFLAGS_NAME = b".MIPS.abiflags\x00"


def fail(msg: str) -> None:
    sys.exit(f"add-mips-abiflags: {msg}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("input")
    ap.add_argument("output")
    ap.add_argument("--fp-abi", type=lambda s: int(s, 0), required=True,
                    help="fp_abi: 1 = hard double, 2 = hard single, 3 = soft, 5 = FPXX")
    ap.add_argument("--cpr1-size", type=lambda s: int(s, 0), default=None,
                    help="cpr1_size: 1 = 32-bit FPU, 0 = no FPU "
                         "(default: 1 for fp-abi 1/2/5, else 0)")
    ap.add_argument("--isa-level", type=lambda s: int(s, 0), default=32,
                    help="isa_level: 32 = MIPS32 (with --isa-rev 2: MIPS32r2; default 32)")
    ap.add_argument("--isa-rev", type=lambda s: int(s, 0), default=2,
                    help="isa_rev: 2 = r2 (default)")
    args = ap.parse_args()

    data = bytearray(open(args.input, "rb").read())
    if data[:4] != b"\x7fELF" or data[4] != 1:
        fail("not an ELF32 file")
    if data[5] != 1:
        fail("only little-endian ELF32 is supported")
    if data[18:20] != b"\x08\x00":
        fail("not a MIPS executable (e_machine != EM_MIPS)")
    if struct.unpack_from("<H", data, 16)[0] != 2:
        fail("not ET_EXEC; only statically-placed executables are supported")

    e_shoff = struct.unpack_from("<I", data, 0x20)[0]
    e_shnum = struct.unpack_from("<H", data, 0x30)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x32)[0]
    if e_shoff == 0 or e_shnum == 0:
        fail("no section headers; nothing to extend")
    if e_shstrndx >= e_shnum:
        fail("bad e_shstrndx")

    shdrs = [
        list(struct.unpack_from(SHDR, data, e_shoff + 40 * i))
        for i in range(e_shnum)
    ]
    strtab_hdr = shdrs[e_shstrndx]
    strtab_off, strtab_size = strtab_hdr[4], strtab_hdr[5]
    shstrtab = bytes(data[strtab_off:strtab_off + strtab_size])
    if not shstrtab or shstrtab[-1:] != b"\x00":
        fail("section name string table is not NUL-terminated")

    def section_name(sh) -> bytes:
        start = sh[0]
        return shstrtab[start:shstrtab.index(b"\x00", start)]

    for sh in shdrs:
        if section_name(sh) == b".MIPS.abiflags":
            fail("input already carries a .MIPS.abiflags section")

    cpr1 = args.cpr1_size
    if cpr1 is None:
        cpr1 = 1 if args.fp_abi in (1, 2, 5) else 0
    if args.fp_abi in (1, 2, 5) and cpr1 == 0:
        fail(f"fp-abi {args.fp_abi} (hard float) with cpr1-size 0 is contradictory")
    if args.fp_abi == 3 and cpr1 != 0:
        fail("fp-abi 3 (soft float) requires cpr1-size 0")

    # version, isa_level, isa_rev, gpr_size, cpr1, cpr2, fp_abi, isa_ext,
    # 3 pad bytes, ases, flags1, flags2  -> 24 bytes
    record = struct.pack(
        "<H7B3xIII",
        0, args.isa_level, args.isa_rev, 1, cpr1, 0, args.fp_abi, 0,
        0, 0, 0,
    )
    assert len(record) == 24

    out = bytearray(data)

    def pad_to(n: int) -> None:
        rem = (-len(out)) % n
        if rem:
            out.extend(b"\x00" * rem)

    pad_to(4)
    abiflags_off = len(out)
    out += record

    shstrtab_off = len(out)
    name_off = len(shstrtab)
    out += shstrtab + ABIFLAGS_NAME

    pad_to(4)
    shoff_new = len(out)

    abiflags_sh = [
        name_off, SHT_MIPS_ABIFLAGS, 0, 0,
        abiflags_off, len(record), 0, 0, 4, 0,
    ]
    shstrtab_sh = [
        strtab_hdr[0], SHT_STRTAB, 0, 0,
        shstrtab_off, len(shstrtab) + len(ABIFLAGS_NAME), 0, 0, 1, 0,
    ]

    for sh in shdrs:
        out += struct.pack(SHDR, *sh)
    out += struct.pack(SHDR, *abiflags_sh)
    out += struct.pack(SHDR, *shstrtab_sh)

    struct.pack_into("<I", out, 0x20, shoff_new)
    struct.pack_into("<H", out, 0x30, e_shnum + 2)
    struct.pack_into("<H", out, 0x32, e_shnum + 1)

    with open(args.output, "wb") as f:
        f.write(out)
    print(f"wrote {args.output} ({len(out)} bytes)")
    print(f"  .MIPS.abiflags record (24 B) at file offset {abiflags_off:#x}: "
          f"isa_level={args.isa_level} isa_rev={args.isa_rev} gpr_size=1 "
          f"cpr1_size={cpr1} cpr2_size=0 fp_abi={args.fp_abi}")
    print(f"  e_shnum {e_shnum} -> {e_shnum + 2}, "
          f"e_shstrndx {e_shstrndx} -> {e_shnum + 1}, "
          f"e_shoff {e_shoff:#x} -> {shoff_new:#x}")


if __name__ == "__main__":
    main()
