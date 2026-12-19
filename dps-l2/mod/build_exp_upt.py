#!/usr/bin/env python3
"""build_exp_upt.py — build the DPS-L2 staged-experiment firmware images.

Stock kernel-image byte patches (same mechanism as the earlier dpsmod
custom builds), repacked in-place into the stock update.upt ISO 9660 image:

  EXP-A    (V1.3 base): ES9038PRO reg 13 cache value 0xC0 -> 0xE0
           (jitterelim_en=1; the cache-init loop writes reg 13 once and
           nothing ever rewrites it).
  EXP-B1   (V1.3 base): the ten PCM e7 (MCLK divisor-code) bytes of the
           ACTIVE V1.3 codec rate table -> the firmware's own 128fs codes
           (copied from its table E @0x8041e3a4). Active table is A
           @0x8041e204: codec_type global 0x804f9ae8 = 3 (static .data,
           set_codec_type has zero callers and the ops struct @0x8042f760
           is referenced by nothing), so the ct=3 case @0x80353ac4 runs,
           and the [32000,384000] rate-range override forces mode 5 with
           search count 13 for every PCM rate. DSD records (10..12) and
           the spdif table are untouched.
  EXP-AB   (V1.3 base): both of the above.
  EXP-A-V1.1 (V1.1 base): negative control — same reg-13 patch on the
           V1.1 kernel (crystal-divided MCLK, no rPLL in the gateware).

Repack recipe (proven by the on-device-flashed customs update_2*.upt):
  - gunzip the UIMAGE.BIN member, patch, re-gzip (python gzip, mtime=0)
  - uImage header: keep stock fields, update dsize/dcrc/hcrc
  - ISO directory record size field (LE+BE) -> new member size
  - UPDATE.TXT kernel md5= line -> md5 of the new member (260 B, same length)
  - everything else byte-identical to stock (audited at the end)

Every patch is verify-then-write: the stock byte value is asserted before
it is changed, and the final audit proves the output differs from stock
only inside the new UIMAGE member region, the 8-byte dir-record size
field, and the 32 md5 hex chars in UPDATE.TXT.
"""
import gzip
import hashlib
import os
import re
import struct
import subprocess
import sys
import zlib

# repo root: dps-l2/mod/<this file> -> up three levels (was a hardcoded
# absolute path while these builders lived in the untracked analysis tree;
# they are build tools, so they live in the tracked build tree now)
R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STOCK = {
    "v13": f"{R}/dps-l2/firmware/L2-V1.3/update.upt",
    "v11": f"{R}/dps-l2/firmware/L2-V1.1/update.upt",
}
OUTDIR = f"{R}/dps-l2/firmware/custom"
SECTOR = 2048
KLOAD = 0x80010000  # kernel load address == file-offset base of vmlinux.bin

# ---------------------------------------------------------------- patches
REG13 = (0x804EE438 - KLOAD) + (13 - 1) * 8 + 4  # reg-cache record 13 value byte
REG12 = (0x804EE438 - KLOAD) + (12 - 1) * 8 + 4  # reg 12: [7:4] dpll_bw_serial, [3:0] dpll_bw_dsd
REG10 = (0x804EE438 - KLOAD) + (10 - 1) * 8 + 4  # reg 10: [7] master, [6:5] data_clk, [4] 128fs_mode
REG7 = (0x804EE438 - KLOAD) + (7 - 1) * 8 + 4    # reg 7: [7:5] filter shape, [2:1] iir_bw, [0] mute
# table A @0x8041e204, records 0..9 = rates 32k,44.1k,48k,64k,88.2k,96k,176.4k,192k,352.8k,384k
TBL_A = 0x8041E204 - KLOAD
PCM_E7_OLD = [5, 3, 3, 2, 1, 1, 0, 0, 4, 4]      # stock: 256fs everywhere (e7=4 -> 2x bypass)
PCM_E7_NEW = [11, 7, 7, 5, 3, 3, 1, 1, 0, 0]     # 128fs everywhere (firmware's own table-E codes)

def patches_reg13():
    return [(REG13, 0xC0, 0xE0)]

def patches_b1():
    return [(TBL_A + 8 * i + 7, PCM_E7_OLD[i], PCM_E7_NEW[i]) for i in range(10)]

def patches_a2(bw):
    # jitter eliminator ON + serial DPLL bandwidth lowered from stock max (0xF)
    return [(REG13, 0xC0, 0xE0), (REG12, 0xFA, (bw << 4) | 0xA)]

BUILDS = {
    "update_expA.upt":    ("v13", patches_reg13()),
    "update_expB1.upt":   ("v13", patches_b1()),
    "update_expAB.upt":   ("v13", patches_reg13() + patches_b1()),
    "update_expA_v11.upt": ("v11", patches_reg13()),
    # round-2 (post device-test): see sota_report.md §V20
    "update_expA2d.upt":  ("v13", patches_a2(5)),   # DPLL bw = 5 (datasheet default)
    "update_expA2l.upt":  ("v13", patches_a2(1)),   # DPLL bw = 1 (lowest)
    "update_expB3.upt":   ("v13", patches_b1() + [(REG10, 0x00, 0x10)]),  # B1 + 128fs_mode
    # round-3 (post A2/B3 results): see sota_report.md §V21
    "update_expA3L.upt":  ("v13", [(REG13, 0xC0, 0x20), (REG12, 0xFA, 0x1A)]),
        # A2l + full datasheet reg-13 defaults: jitter elim ON, dither ON, THD comp ON
    "update_expA2l47.upt": ("v13", [(REG13, 0xC0, 0xE0), (REG12, 0xFA, 0x1A),
                                     (REG7, 0x42, 0x40)]),
        # A2l + iir_bw 47.44 kHz (V1.1's bit) — the "1.1 sound, 1.3 details" trade knob
}

# expected md5 of the gunzipped stock kernels (from the stock .upt members)
STOCK_KERNEL_MD5 = {
    "v13": "377e88b2c5af4917b5b8011bca76588d",
    "v11": "26a2b11e8b81ff609971e67045734f2d",
}

# ---------------------------------------------------------------- ISO parse
def pvd_root_extent(img):
    pvd = img[16 * SECTOR : 17 * SECTOR]
    assert pvd[0:1] == b"\x01" and pvd[1:6] == b"CD001", "not an ISO9660 PVD"
    rec = pvd[156:190]
    lba = struct.unpack("<I", rec[2:6])[0]
    size = struct.unpack("<I", rec[10:14])[0]
    return lba, size

def walk_root(img, root_lba, root_size):
    """Yield (record_abs_offset, lba, size, name) for each root-dir record."""
    base = root_lba * SECTOR
    end = base + root_size
    off = base
    out = []
    while off < end:
        ln = img[off]
        if ln == 0:  # ISO quirk: records do not cross sector boundaries
            off = (off - base) // SECTOR * SECTOR + SECTOR + base
            off = base + (((off - base) // SECTOR + 1) * SECTOR)
            continue
        lba = struct.unpack("<I", img[off + 2 : off + 6])[0]
        size = struct.unpack("<I", img[off + 10 : off + 14])[0]
        nlen = img[off + 32]
        name = bytes(img[off + 33 : off + 33 + nlen])
        if name not in (b"\x00", b"\x01"):  # skip . and ..
            out.append((off, lba, size, name))
        off += ln
    return out

def hcrc_of(hdr64):
    return zlib.crc32(hdr64[0:4] + b"\x00" * 4 + hdr64[8:64]) & 0xFFFFFFFF

# ---------------------------------------------------------------- builder
def build(name, base_tag, patches):
    src = STOCK[base_tag]
    with open(src, "rb") as f:
        img = bytearray(f.read())
    stock_len = len(img)

    root_lba, root_size = pvd_root_extent(img)
    recs = {r[3]: r for r in walk_root(img, root_lba, root_size)}
    ui_rec = recs[b"UIMAGE.BIN;1"]
    upd_rec = recs[b"UPDATE.TXT;1"]
    (rec_off, ui_lba, ui_size, _) = ui_rec
    (_, upd_lba, upd_size, _) = upd_rec
    assert ui_lba * SECTOR + ui_size <= upd_lba * SECTOR, "UIMAGE not before UPDATE.TXT?"

    # --- extract member, verify uImage header
    mstart = ui_lba * SECTOR
    hdr = bytes(img[mstart : mstart + 64])
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956, "bad uImage magic"
    dsize = struct.unpack(">I", hdr[12:16])[0]
    assert dsize == ui_size - 64, f"uImage dsize {dsize} != member-64 {ui_size-64}"
    assert hcrc_of(hdr) == struct.unpack(">I", hdr[4:8])[0], "stock hcrc self-test failed"
    kernel = gzip.decompress(bytes(img[mstart + 64 : mstart + 64 + dsize]))
    k_md5 = hashlib.md5(kernel).hexdigest()
    assert k_md5 == STOCK_KERNEL_MD5[base_tag], \
        f"stock kernel md5 mismatch: {k_md5} (expected {STOCK_KERNEL_MD5[base_tag]})"
    print(f"  stock kernel: {len(kernel)} bytes md5={k_md5} OK")

    # --- verify-then-patch
    for off, old, new in patches:
        cur = kernel[off]
        assert cur == old, f"patch @0x{off:x}: expected 0x{old:02x}, found 0x{cur:02x}"
    kernel = bytearray(kernel)
    for off, old, new in patches:
        kernel[off] = new
        assert kernel[off] == new
    kernel = bytes(kernel)
    for off, old, new in patches:
        assert kernel[off] == new and stock_at(src, off, base_tag) == old
    print(f"  applied {len(patches)} byte patch(es): " +
          ", ".join(f"0x{o:x}: {old:02x}->{new:02x}" for o, old, new in patches))

    # --- re-gzip (python gzip framing, matches the flashed customs)
    stream = gzip.compress(kernel, 9, mtime=0)
    assert stream[:2] == b"\x1f\x8b" and stream[3] == 0
    avail = upd_lba * SECTOR - (mstart + 64)
    assert len(stream) <= avail, f"gzip stream {len(stream)} > available {avail}"

    # --- new uImage header (keep stock fields; update dsize/dcrc/hcrc)
    nh = bytearray(hdr)
    struct.pack_into(">I", nh, 12, len(stream))                      # size
    struct.pack_into(">I", nh, 24, zlib.crc32(stream) & 0xFFFFFFFF)  # dcrc
    struct.pack_into(">I", nh, 4, 0)                                 # hcrc field
    struct.pack_into(">I", nh, 4, hcrc_of(bytes(nh)))                # hcrc
    member = bytes(nh) + stream
    new_size = len(member)
    assert new_size <= ui_size + (avail - (ui_size - 64))

    # --- write member, patch ISO dir-record size (LE @+10, BE @+14)
    img[mstart : mstart + new_size] = member
    struct.pack_into("<I", img, rec_off + 10, new_size)
    struct.pack_into(">I", img, rec_off + 14, new_size)

    # --- UPDATE.TXT kernel md5 (32 hex chars, same length)
    ubase = upd_lba * SECTOR
    upd = bytes(img[ubase : ubase + upd_size])
    m5 = hashlib.md5(member).hexdigest()
    new_upd, n = re.subn(rb"(kernel=\{.*?md5=)[0-9a-f]{32}",
                         lambda m: m.group(1) + m5.encode(), upd,
                         count=1, flags=re.S)
    assert n == 1 and len(new_upd) == upd_size, "UPDATE.TXT md5 substitution failed"
    img[ubase : ubase + upd_size] = new_upd
    print(f"  new member: {new_size} B (stock {ui_size} B), kernel md5 line -> {m5}")

    # --- audit: output may differ from stock ONLY in the expected regions
    with open(src, "rb") as f:
        stock = f.read()
    assert len(img) == stock_len
    md5_span = (ubase + new_upd.index(b"md5=" + m5.encode()) + 4,
                ubase + new_upd.index(b"md5=" + m5.encode()) + 36)
    allowed = [(mstart, mstart + new_size),
               (rec_off + 10, rec_off + 18),
               md5_span]
    bad = []
    for i in range(stock_len):
        if img[i] != stock[i] and not any(a <= i < b for a, b in allowed):
            bad.append(i)
            if len(bad) > 8:
                break
    assert not bad, f"bytes changed outside allowed regions: {[hex(x) for x in bad]}"
    # slack (old member tail) must be untouched
    slack_a, slack_b = mstart + new_size, min(upd_lba * SECTOR, mstart + ui_size)
    assert bytes(img[slack_a:slack_b]) == stock[slack_a:slack_b], "slack modified?!"

    out = f"{OUTDIR}/{name}"
    with open(out, "wb") as f:
        f.write(img)
    print(f"  wrote {out} ({len(img)} B)")
    return out

def stock_at(path, koff, base_tag):
    """The stock kernel byte at koff (from the .upt member, not the cache)."""
    with open(path, "rb") as f:
        img = f.read()
    root_lba, root_size = pvd_root_extent(img)
    for _, lba, size, name in walk_root(img, root_lba, root_size):
        if name == b"UIMAGE.BIN;1":
            d = struct.unpack(">I", img[lba * SECTOR + 12 : lba * SECTOR + 16])[0]
            k = gzip.decompress(img[lba * SECTOR + 64 : lba * SECTOR + 64 + d])
            return k[koff]
    raise RuntimeError("no UIMAGE")

def verify(out_path, base_tag, patches):
    """Independent re-check of a finished image via isoinfo."""
    lst = subprocess.run(["isoinfo", "-i", out_path, "-l"],
                         capture_output=True, text=True).stdout
    sizes = {}
    for line in lst.splitlines():
        m = re.match(r"-\S+\s+\d+\s+\d+\s+\d+\s+(\d+)\s+.*?\[\s*(\d+)\s+\d+\]\s+(\S+)", line)
        if m:
            sizes[m.group(3)] = (int(m.group(2)), int(m.group(1)))
    ui_lba, ui_size = sizes["UIMAGE.BIN;1"]
    with open(out_path, "rb") as f:
        f.seek(ui_lba * SECTOR)
        mem = f.read(ui_size)
    hdr = mem[:64]
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956
    assert hcrc_of(hdr) == struct.unpack(">I", hdr[4:8])[0], "output hcrc invalid"
    dsize = struct.unpack(">I", hdr[12:16])[0]
    assert dsize == ui_size - 64
    k = gzip.decompress(mem[64 : 64 + dsize])
    for off, old, new in patches:
        assert k[off] == new, f"0x{off:x}: expected 0x{new:02x}, got 0x{k[off]:02x}"
    # every non-patch kernel byte matches stock
    with open(STOCK[base_tag], "rb") as f:
        simg = f.read()
    sroot_lba, sroot_size = pvd_root_extent(simg)
    for _, lba, size, name in walk_root(simg, sroot_lba, sroot_size):
        if name == b"UIMAGE.BIN;1":
            sd = struct.unpack(">I", simg[lba * SECTOR + 12 : lba * SECTOR + 16])[0]
            sk = gzip.decompress(simg[lba * SECTOR + 64 : lba * SECTOR + 64 + sd])
    assert len(k) == len(sk)
    koffs = {p[0] for p in patches}
    stray = [i for i in range(len(k)) if k[i] != sk[i] and i not in koffs]
    assert not stray, f"stray kernel diffs: {[hex(x) for x in stray[:8]]}"
    # UPDATE.TXT md5 == md5(member)
    upd_lba, upd_size = sizes["UPDATE.TXT;1"]
    with open(out_path, "rb") as f:
        f.seek(upd_lba * SECTOR)
        upd = f.read(upd_size)
    m5 = hashlib.md5(mem).hexdigest()
    assert ("md5=" + m5).encode() in upd, "UPDATE.TXT md5 mismatch"
    assert upd.count(b"md5=") == 2 and upd_size == 260
    print(f"  VERIFY OK: patches in place, hcrc ok, md5 line ok, no stray diffs")

def main():
    only = sys.argv[1:] or list(BUILDS)
    for name in only:
        base_tag, patches = BUILDS[name]
        print(f"== {name} (base {base_tag}) ==")
        out = build(name, base_tag, patches)
        verify(out, base_tag, patches)
    print("\nAll requested images built and verified.")

if __name__ == "__main__":
    main()
