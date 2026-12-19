#!/usr/bin/env python3
"""build_c1s_upt.py — C1-S, the "11_205" firmware: the settings layer on the
C1 (V1.1-clock) kernel, with the settings-v1 UI rootfs.

update_11_205.upt =
    kernel:  C1 (build_c1_upt: the V1.1 FPGA image, the spi_write/
             set_samplerate transplants, the call redirects, the enable
             rework, A2l cache defaults) + the 45-word settings table
             (settings_v1_spec Part 1, C1-S column):
               H1  the shipped ==9/==10 IIR ladder rewritten in place
                   (values 9..12 -> iir_bw = (value-9)<<1),
               H2  a standalone MERGE13 in the only free cave fragment
                   (0x803d5e80..0x803d5f00: reg-7 AND reg-13 folds) +
                   the es9038_test hook repoint (the old 0x803d5c74 stub
                   becomes inert dead code),
               H3  the Set Dpll validity word widened to 0..15 (DPLL Off),
               H4  the Set Dpll readback get in the fragment tail + the
                   kcontrol .get field repoint.
             (H5 not needed: C1 already carries the A2l cold defaults.)
    rootfs:  the 205b image (the .so VER 44 - 14 settings rows incl. the
             DSD-Gain-style scale dialogs for IIR/DPLL, the two new scale
             PNGs, S92 VER 45, S89adb) - byte-identical to update_13_205's.

Every word is verify-then-write (the table's expected_old values were
generated against the real C1 image by gen_settings_v1_words.py and are
re-asserted here against a freshly built C1 kernel), and the final kernel
is audited to differ from the C1 kernel ONLY inside the declared settings
spans.  The uImage member is rebuilt with the stock header (dsize/crc/
hcrc regenerated), and the ISO is repacked in place (repack_upt.py),
whose UPDATE.TXT md5 regen + member size limits are reused.

usage: fwbuild shell, python3 build_c1s_upt.py
"""
import gzip
import hashlib
import os
import re
import struct
import subprocess
import sys
import zlib

R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from build_c1_upt import (BASE_UPT, OUTDIR, kernel_of, foff, rd32,
                          SPI_C1, SPI11_LEN, SSR_C1, SSR11_LEN, jal_word,
                          BLOB_DST, BLOB_LEN, BLOB11_MD5, HOST, HOST_END,
                          DIRECT_PATCHES, CLUSTER_PATCHES, BYTE_PATCHES)
from build_exp_upt import KLOAD, SECTOR, hcrc_of, pvd_root_extent, walk_root
from repack_upt import dir_records

OUT_NAME = "update_11_205.upt"
NEW_SYSTEM = "/tmp/opencode/205b_SYSTEM.UBI"      # the 205b rootfs image
NEW_UIMAGE = "/tmp/opencode/uimage_11_205"        # written here (uImage file)

# ---- the 45-word settings table (gen_settings_v1_words.py output,
# ---- expected_old verified against the C1 v4 image; see spec §1.1-§1.4)
C1S_WORDS = {
    # H1: IIR ladder ==9/==10 -> arithmetic 9..12 (in place, 0x803d5cb4)
    0x803d5cb4: (0x24020009, 0x2e02000d),
    0x803d5cb8: (0x16020003, 0x1040ffe0),
    0x803d5cbc: (0x00000000, 0x2603fff7),
    0x803d5cc0: (0x080f5737, 0x00031840),
    0x803d5cc4: (0x00001821, 0x080f5737),
    0x803d5cc8: (0x2402000a, 0x00000000),
    0x803d5ccc: (0x1602ffdb, 0x00000000),
    0x803d5cd0: (0x00000000, 0x00000000),
    0x803d5cd4: (0x080f5737, 0x00000000),
    0x803d5cd8: (0x24030002, 0x00000000),
    # H2: MERGE13 in the free fragment 0x803d5e80..0x803d5efc
    0x803d5e80: (0x00000000, 0x8e24b564),
    0x803d5e84: (0x00000000, 0x3c03804f),
    0x803d5e88: (0x00000000, 0x2463e430),
    0x803d5e8c: (0x00000000, 0x24020007),
    0x803d5e90: (0x00000000, 0x10a2000c),
    0x803d5e94: (0x00000000, 0x2402000d),
    0x803d5e98: (0x00000000, 0x14a20011),
    0x803d5e9c: (0x00000000, 0x00000000),
    0x803d5ea0: (0x00000000, 0x8c66006c),
    0x803d5ea4: (0x00000000, 0x93a20011),
    0x803d5ea8: (0x00000000, 0x304200e0),
    0x803d5eac: (0x00000000, 0x30c6001f),
    0x803d5eb0: (0x00000000, 0x00c23025),
    0x803d5eb4: (0x00000000, 0xac66006c),
    0x803d5eb8: (0x00000000, 0xa3a60011),
    0x803d5ebc: (0x00000000, 0x080f57b8),
    0x803d5ec0: (0x00000000, 0x00000000),
    0x803d5ec4: (0x00000000, 0x8c66003c),
    0x803d5ec8: (0x00000000, 0x93a20011),
    0x803d5ecc: (0x00000000, 0x30420006),
    0x803d5ed0: (0x00000000, 0x30c600f9),
    0x803d5ed4: (0x00000000, 0x00c23025),
    0x803d5ed8: (0x00000000, 0xac66003c),
    0x803d5edc: (0x00000000, 0xa3a60011),
    0x803d5ee0: (0x00000000, 0x080d2dc4),
    0x803d5ee4: (0x00000000, 0x24060001),
    # H4: Set Dpll readback get at the fragment tail
    0x803d5ee8: (0x00000000, 0x3c028059),
    0x803d5eec: (0x00000000, 0x8c42b568),
    0x803d5ef0: (0x00000000, 0xaca20048),
    0x803d5ef4: (0x00000000, 0x00001021),
    0x803d5ef8: (0x00000000, 0x03e00008),
    0x803d5efc: (0x00000000, 0x00000000),
    # H2 hook repoint: es9038_test write path -> MERGE13 (old stub inert)
    0x8034b704: (0x080f571d, 0x080f57a0),
    # H3: DPLL Off (accept Set Dpll value 0)
    0x8034cd94: (0x2c42000f, 0x2e020010),
    # H4: kcontrol .get: dummy_get -> the readback stub
    0x8041d994: (0x8034b318, 0x803d5ee8),
}

# declared settings spans (for the audit: final vs C1 kernel)
SETTINGS_SPANS = [
    (0x803d5cb4, 0x803d5cb4 + 10 * 4),     # the ladder rewrite
    (0x803d5e80, 0x803d5f00),              # the fragment (MERGE13 + get)
    (0x8034b704, 0x8034b708),
    (0x8034cd94, 0x8034cd98),
    (0x8041d994, 0x8041d998),
]


def build_kernel(out_uimage):
    """Steps 1-4 only: the C1S kernel member, no ISO repack - no
    update_c1.upt write, no NEW_SYSTEM (rootfs) dependency.  Used by the
    firmware audit (tests/firmware_audit.sh section E2): the whole-ISO
    repack compares only against whatever rootfs image is passed, which
    may drift; the KERNEL is the reproducible, byte-gated artifact.  The
    C1 base for the settings-span audit is the in-memory build_kernel()
    result (the full build() additionally re-reads update_c1.upt for an
    independent ISO round-trip check)."""
    import build_c1_upt as c1
    c1k = bytes(c1.build_kernel())
    kernel = bytearray(c1k)
    print(f"  1. C1 kernel rebuilt ({len(kernel)} B, "
          f"md5 {hashlib.md5(c1k).hexdigest()})")

    # ---- 2. the 45-word settings table, verify-then-write -----------------
    for va, (old, new) in C1S_WORDS.items():
        got = rd32(kernel, va)
        assert got == old, \
            f"0x{va:x}: expected 0x{old:08x}, got 0x{got:08x} (not a C1 kernel?)"
        struct.pack_into("<I", kernel, foff(va), new)
    print(f"  2. settings table: {len(C1S_WORDS)} words applied "
          f"(H1 ladder + H2 MERGE13/hook + H3 dpll-off + H4 readback get)")

    # ---- 3. audit: only the declared settings spans differ vs C1 -----------
    kernel = bytes(kernel)
    allowed = [(foff(a), foff(b)) for a, b in SETTINGS_SPANS]
    stray = [i for i in range(len(kernel))
             if kernel[i] != c1k[i] and not any(a <= i < b for a, b in allowed)]
    assert not stray, f"kernel diffs outside settings spans: {[hex(x) for x in stray[:8]]}"
    print(f"  3. kernel audit: 0 stray byte diffs vs the C1 kernel outside "
          f"{len(allowed)} declared spans")

    # ---- 4. wrap the uImage member (stock header, regen crcs) --------------
    img = open(BASE_UPT, "rb").read()
    root_lba, root_size = pvd_root_extent(img)
    recs = {r[3]: r for r in walk_root(img, root_lba, root_size)}
    ui_rec, upd_rec = recs[b"UIMAGE.BIN;1"], recs[b"UPDATE.TXT;1"]
    ui_lba = ui_rec[1]
    upd_lba = upd_rec[1]
    mstart = ui_lba * SECTOR
    hdr = bytearray(img[mstart:mstart + 64])
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956, "uImage magic"
    assert hcrc_of(bytes(hdr)) == struct.unpack(">I", hdr[4:8])[0], "base hcrc"
    stream = gzip.compress(kernel, 9, mtime=0)
    avail = upd_lba * SECTOR - (mstart + 64)
    assert len(stream) <= avail, "gzip too big for the ISO slot"
    struct.pack_into(">I", hdr, 12, len(stream))
    struct.pack_into(">I", hdr, 24, zlib.crc32(stream) & 0xFFFFFFFF)
    struct.pack_into(">I", hdr, 4, 0)
    struct.pack_into(">I", hdr, 4, hcrc_of(bytes(hdr)))
    with open(out_uimage, "wb") as f:
        f.write(bytes(hdr) + stream)
    print(f"  4. uImage member written: {out_uimage} "
          f"({64 + len(stream)} B, kernel {len(kernel)} B)")
    return out_uimage, kernel


def build():
    # ---- 1. the C1 kernel (full verify-then-write flow + audits) ----------
    import build_c1_upt as c1
    _, kernel = c1.build()          # also rewrites update_c1.upt (identical)
    kernel = bytearray(kernel)
    print(f"  1. C1 kernel rebuilt ({len(kernel)} B, "
          f"md5 {hashlib.md5(bytes(kernel)).hexdigest()})")

    # ---- 2. the 45-word settings table, verify-then-write -----------------
    for va, (old, new) in C1S_WORDS.items():
        got = rd32(kernel, va)
        assert got == old, \
            f"0x{va:x}: expected 0x{old:08x}, got 0x{got:08x} (not a C1 kernel?)"
        struct.pack_into("<I", kernel, foff(va), new)
    print(f"  2. settings table: {len(C1S_WORDS)} words applied "
          f"(H1 ladder + H2 MERGE13/hook + H3 dpll-off + H4 readback get)")

    # ---- 3. audit: only the declared settings spans differ vs C1 -----------
    kernel = bytes(kernel)
    allowed = [(foff(a), foff(b)) for a, b in SETTINGS_SPANS]
    c1k = c1.kernel_of(f"{OUTDIR}/update_c1.upt")[0]
    stray = [i for i in range(len(kernel))
             if kernel[i] != c1k[i] and not any(a <= i < b for a, b in allowed)]
    assert not stray, f"kernel diffs outside settings spans: {[hex(x) for x in stray[:8]]}"
    print(f"  3. kernel audit: 0 stray byte diffs vs the C1 kernel outside "
          f"{len(allowed)} declared spans")

    # ---- 4. wrap the uImage member (stock header, regen crcs) --------------
    img = open(BASE_UPT, "rb").read()
    root_lba, root_size = pvd_root_extent(img)
    recs = {r[3]: r for r in walk_root(img, root_lba, root_size)}
    ui_rec, upd_rec = recs[b"UIMAGE.BIN;1"], recs[b"UPDATE.TXT;1"]
    ui_lba = ui_rec[1]
    upd_lba = upd_rec[1]
    mstart = ui_lba * SECTOR
    hdr = bytearray(img[mstart:mstart + 64])
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956, "uImage magic"
    assert hcrc_of(bytes(hdr)) == struct.unpack(">I", hdr[4:8])[0], "base hcrc"
    stream = gzip.compress(kernel, 9, mtime=0)
    avail = upd_lba * SECTOR - (mstart + 64)
    assert len(stream) <= avail, "gzip too big for the ISO slot"
    struct.pack_into(">I", hdr, 12, len(stream))
    struct.pack_into(">I", hdr, 24, zlib.crc32(stream) & 0xFFFFFFFF)
    struct.pack_into(">I", hdr, 4, 0)
    struct.pack_into(">I", hdr, 4, hcrc_of(bytes(hdr)))
    with open(NEW_UIMAGE, "wb") as f:
        f.write(bytes(hdr) + stream)
    print(f"  4. uImage member written: {NEW_UIMAGE} "
          f"({64 + len(stream)} B, kernel {len(kernel)} B)")

    # ---- 5. repack the ISO in place ----------------------------------------
    out = f"{OUTDIR}/{OUT_NAME}"
    r = subprocess.run(
        [sys.executable, f"{R}/dps-l2/mod/repack_upt.py", BASE_UPT, out,
         f"UIMAGE.BIN={NEW_UIMAGE}", f"SYSTEM.UBI={NEW_SYSTEM}"],
        capture_output=True, text=True)
    assert r.returncode == 0, f"repack failed: {r.stdout}\n{r.stderr}"
    print(f"  5. {out} repacked (base {BASE_UPT}, SYSTEM {NEW_SYSTEM})")
    return out, kernel


def verify(out_path, kernel):
    iso = open(out_path, "rb").read()
    recs = {}
    for _, n, lba, size in dir_records(iso):
        recs.setdefault(n.upper(), (lba, size))
    # members byte-verified
    mem = iso[recs["UIMAGE.BIN"][0] * 2048:
              recs["UIMAGE.BIN"][0] * 2048 + recs["UIMAGE.BIN"][1]]
    hdr = mem[:64]
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956, "uImage magic"
    assert hcrc_of(hdr) == struct.unpack(">I", hdr[4:8])[0], "hcrc"
    d = struct.unpack(">I", hdr[12:16])[0]
    assert d == len(mem) - 64, "dsize"
    k = gzip.decompress(mem[64:64 + d])
    assert hashlib.md5(k).hexdigest() == hashlib.md5(kernel).hexdigest(), \
        "kernel member md5"
    sysm = iso[recs["SYSTEM.UBI"][0] * 2048:
               recs["SYSTEM.UBI"][0] * 2048 + recs["SYSTEM.UBI"][1]]
    assert hashlib.md5(sysm).hexdigest() == \
        hashlib.md5(open(NEW_SYSTEM, "rb").read()).hexdigest(), "SYSTEM md5"
    print(f"  members: UIMAGE.BIN {len(mem)} B, SYSTEM.UBI {len(sysm)} B - "
          f"both byte-verified")
    # every settings word in place
    for va, (_, new) in C1S_WORDS.items():
        assert rd32(k, va) == new, f"settings word 0x{va:x} missing"
    # C1 markers in place
    assert hashlib.md5(k[foff(BLOB_DST):foff(BLOB_DST) + BLOB_LEN]).hexdigest() \
        == BLOB11_MD5, "FPGA blob"
    assert rd32(k, 0x80353de8) == jal_word(SSR_C1), "set_samplerate redirect"
    assert rd32(k, 0x80353270) == 0x2403001C, "program_ram tag"
    assert k[0x804EE49C - KLOAD] == 0xE0, "reg13 cold default"
    assert k[0x804EE494 - KLOAD] == 0x1A, "reg12 cold default"
    print("  VERIFY OK: 45 settings words + C1 markers (blob, redirects, "
          "tag, A2l cache defaults) all in place")
    print(f"  {out_path.split('/')[-1]}: {len(iso)} B  "
          f"md5 {hashlib.md5(iso).hexdigest()}")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--kernel-only":
        # kernel-only build for the firmware audit (E2): the C1S kernel
        # member, no ISO writes, no rootfs input
        out = sys.argv[2]
        print(f"== C1-S kernel-only build -> {out} ==")
        build_kernel(out)
        print(f"\nkernel member written: {out} "
              f"(md5 {hashlib.md5(open(out, 'rb').read()).hexdigest()})")
    else:
        print(f"== {OUT_NAME} (C1-S: C1 1.1-clock kernel + settings + 205b rootfs) ==")
        out, kernel = build()
        verify(out, kernel)
        print(f"\n{OUT_NAME} built and verified.")
