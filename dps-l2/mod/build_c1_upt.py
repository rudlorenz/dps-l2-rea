#!/usr/bin/env python3
"""build_c1_upt.py — C1: transplant the V1.1 clock architecture into the
204 custom (V1.3 kernel + dpsmod reg-6/7 patches).

What C1 does (sota_report.md §V22 for the full evidence trail):

  1. FPGA image swap: the 44,032 B hbc3000 image @0x804eee90 <- V1.1's
     (divided-crystal clock chain; same length, exact fit). The 204 image
     (rPLL-synthesized chain that paces the whole I2S interface — the
     confirmed M-IF/harshness mechanism) is dropped.
  2. program_ram: expected image tag 0xa66c -> 0x1c8e. The check is two byte
     immediates per site (>>8==0xa6, &0xff==0x6c): pre-upload (skip-if-same)
     and post-upload verify — 4 words patched. Cold boot uploads the V1.1
     image and verifies 0x1c8e; warm reboot skips when the FPGA already
     reports 0x1c8e.
  3. Runtime driver transplant: V1.1's 9-bit spi_write (0x803530e8) and
     set_samplerate (0x803534b4) are relocated into two homes with
     independent, mechanism-level deadness proofs (§V22.8/§V22.9):
       spi_write      -> 0x80353a28 (268 B) — inside V1.3's own
                         hbc2500_set_samplerate body (0x80353a28..0x80353c28),
                         dead *because C1 redirects its only three callers*;
                         the switch jump-table @0x8041e1a0 and the dead
                         ops-array word @0x8042f7a4 are the only other refs
                         and are inert. Real compiled .text.
       set_samplerate -> 0x803d5d34 (332 B) — the tail of the dead zero gap
                         0x803d5b9c..0x803d6000 that the dpsmod itself
                         hosts executable code in (0x803d5ba0): device-proven,
                         all-zero in 204 and stock V1.3, no kallsyms symbol
                         inside. Ends 0x803d5e80, clear of the mod's delay
                         slot (0x803d5d30) and scratch byte (0x803d5f00).
     Neither home may intersect a MIPS uasm runtime-patch reserve — enforced
     by an explicit __x_start..__x_end bracket check against kallsyms. (The
     v3 failure: build_copy_page() fills __copy_page_start..__copy_page_end
     at boot — v3 hosted the cluster in that reserve and playback died,
     §V22.9. The v1/v2 failure: the Audio_Filter_stage1/2 span @0x8034bfa4
     is NOT dead — dpsmod's NOS entry resurrects the Audio_FIR_Init
     trampoline @0x8034c250, which calls stage1/2 (the ES9038
     programmable-FIR RAM uploads), so the trampoline hit V1.1 spi_write
     with garbage args and a mid-function set_samplerate entry — a kernel
     wedge inside the amixer ioctl, §V22.8. That span is now left stock.)
     Remaps inside the copies: rate tables (V1.1 0x8041e200/0x8041e194) ->
     hosted copies in the dead V1.3 codec-table rodata @0x8041e26c/0x8041e32c
     (all seven V1.3 tables die with set_samplerate; table A left intact
     anyway); saved-rate store -> 0x804f9aec (V1.3's global, read by V1.3's
     enable — V1.1 stored to 0x804f9ac8); printk jal -> V1.3's 0x803cb4c8;
     printk strings + function-name string hosted after the tables.
     GPIO/udelay helpers (0x801f9850, 0x801e6c10, 0x801e6be0) are
     byte-identical in both kernels -> jals copied unchanged.
  4. Call-site redirects: the three set_samplerate jal callers (V1.3 enable
     @0x80353de8, snd_hw_params @0x803550d4, spdif_hw_params @0x80356088)
     -> the relocated V1.1 set_samplerate.
  5. V1.3 enable edits: the two 12-bit init-word sends (0xC00 and
     signal|0x400 — V1.3-blob runtime words) are NOPed; the already-enabled
     short path (which re-sent 0xC00) is reworked to jump directly to the
     saved-rate re-apply — no program_ram and no power calls on the
     mid-session path (V1.3's short-path intent + V1.1's re-apply-the-rate
     semantics). The cold path (flag==0) is untouched: full power-up +
     program_ram + rate re-apply.
  6. ES9038 register cache: the validated A2l set (§V21) — reg 13
     0xC0 -> 0xE0 (jitter eliminator ON), reg 12 0xFA -> 0x1A (DPLL serial
     bandwidth 15 -> 1). Reg 7 keeps 204's 0x40 (V1.1's 47.44 kHz IIR) and
     reg 6 keeps 204's 0x4e (dpsmod volume-ramp) untouched.

Everything is verify-then-write: every patched word is asserted against
the 204 kernel first, the destination regions are asserted byte-identical
to stock V1.3 (proving no dpsmod hunk intersects), and the final audit
proves the output kernel differs from the 204 kernel only inside the
declared C1 regions. Repack recipe identical to build_exp_upt.py.
"""
import gzip
import hashlib
import os
import re
import struct
import sys
import zlib

# repo root: dps-l2/mod/<this file> -> up three levels (these builders are
# tracked build tools now; the paths were absolute while they lived in the
# untracked analysis tree)
R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from build_exp_upt import KLOAD, OUTDIR, SECTOR, hcrc_of, pvd_root_extent, walk_root

BASE_UPT = f"{R}/dps-l2/firmware/custom/update_204.upt"
V11_UPT = f"{R}/dps-l2/firmware/L2-V1.1/update.upt"
V13_UPT = f"{R}/dps-l2/firmware/L2-V1.3/update.upt"  # reference for asserts
OUT_NAME = "update_c1.upt"

K204_MD5 = "fe0507feace92327e8bf0b72b4038146"
KV11_MD5 = "26a2b11e8b81ff609971e67045734f2d"
KV13_MD5 = "377e88b2c5af4917b5b8011bca76588d"
BLOB11_MD5 = "3e1c9453dfc2a2e6dd402b4d3ef7130f"
BLOB13_MD5 = "9d73a4c04e792dbb9d07512110bbcc5e"


def foff(va):
    return va - KLOAD


def rd32(k, va):
    return struct.unpack_from("<I", k, foff(va))[0]


def kernel_of(path):
    with open(path, "rb") as f:
        img = f.read()
    root_lba, root_size = pvd_root_extent(img)
    for _, lba, size, name in walk_root(img, root_lba, root_size):
        if name == b"UIMAGE.BIN;1":
            d = struct.unpack(">I", img[lba * SECTOR + 12:lba * SECTOR + 16])[0]
            return gzip.decompress(img[lba * SECTOR + 64:lba * SECTOR + 64 + d]), img
    raise RuntimeError(f"{path}: no UIMAGE.BIN")


# ---------------------------------------------------------------- vaddr map
SPI11, SPI11_LEN = 0x803530E8, 268          # V1.1 spi_write  (67 words)
SSR11, SSR11_LEN = 0x803534B4, 332          # V1.1 set_samplerate (83 words)
# v4 homes (docstring item 3): spi_write inside V1.3's own dead
# hbc2500_set_samplerate body (C1 redirects all callers); set_samplerate
# in the dpsmod-proven gap tail (device-executed neighborhood, zero refs,
# no kallsyms symbol inside -> not a runtime-patch target).
SPI_C1 = 0x80353A28                          # 268 B -> ends 0x80353b34
SSR_C1 = 0x803D5D34                          # 332 B -> ends 0x803d5e80
CLUSTER_END = SSR_C1 + SSR11_LEN             # 0x803d5e80 (audit uses per-fn spans)
# v3 invariant: the Audio_Filter_stage1/2 bodies @0x8034bfa4..0x8034c1fc
# stay byte-identical to 204 — dpsmod's NOS path reaches them via the stock
# Audio_FIR_Init trampoline @0x8034c250 (§V22.8).
OLD_SPAN = (0x8034BFA4, 0x8034BFA4 + SPI11_LEN + SSR11_LEN)   # ..0x8034c1fc

KALLSYMS13 = f"{R}/dps-l2/mod/V1.3_kallsyms.txt"


def runtime_patch_reserves():
    """(start, end, name) of every MIPS uasm runtime-patch region, from the
    __x_start/__x_end bracket symbols in the V1.3 kallsyms. The v3 failure
    was hosting code inside __copy_page_start..__copy_page_end, which
    build_copy_page() overwrites at boot (sota_report.md §V22.9)."""
    syms = []
    for line in open(KALLSYMS13):
        p = line.split(None, 1)
        if len(p) == 2:
            syms.append((int(p[0], 16), p[1].strip()))
    names = {s for _, s in syms}
    res = []
    for a, s in syms:
        nm = s[1:]                      # strip the kallsyms type char
        if nm.endswith("_start") and nm[:-6] + "_end" in {x[1:] for x in names}:
            e = next(b for b, t in syms if t[1:] == nm[:-6] + "_end")
            res.append((a, e, nm))
    return res


RESERVES = runtime_patch_reserves()
HOST = 0x8041E26C                            # dead codec-table rodata
T16, T9 = HOST, HOST + 192                   # hosted tables
S_FOUND = HOST + 300                         # 0x8041e398
S_NOTFOUND = S_FOUND + 37
S_A1 = S_NOTFOUND + 38
HOST_END = S_A1 + 23                         # 0x8041e3fa (< live str 0x8041e4cc)
BLOB_DST, BLOB_LEN = 0x804EEE90, 44032
V11_BLOB = 0x804EEE70

T16_SRC, T9_SRC = 0x8041E200, 0x8041E194
S_FOUND_SRC, S_NOTFOUND_SRC, S_A1_SRC = 0x804A7198, 0x804A71C0, 0x8041E2C0


def jal_word(target):
    return 0x0C000000 | ((target & 0x0FFFFFFC) >> 2)


# cluster-internal remaps: {src vaddr: (expected old word, new word)}
CLUSTER_PATCHES = {
    0x803534EC: (0x2463E200, 0x2463E26C),   # 16-entry table ptr -> T16
    0x803534DC: (0x2463E194, 0x2463E32C),   # 9-entry (spdif) table ptr -> T9
    0x80353510: (0xAC669AC8, 0xAC669AEC),   # saved-rate sw -> 0x804f9aec
    0x803535A0: (0x0C0D4C3A, None),         # jal spi_write -> SPI_C1 (filled in)
    0x803535C8: (0x0C0F2BA2, 0x0C0F2D32),   # jal printk -> 0x803cb4c8
    0x803535DC: (0x0C0F2BA2, 0x0C0F2D32),
    0x803535B8: (0x3C04804A, 0x3C048042),   # found fmt: lui page 0x804a->0x8042
    0x803535C0: (0x24847198, 0x2484E398),   # found fmt -> S_FOUND
    0x80353520: (0x3C04804A, 0x3C048042),   # notfound fmt: lui page
    0x803535D8: (0x248471C0, 0x2484E3BD),   # notfound fmt -> S_NOTFOUND
    0x803535C4: (0x2625E2C0, 0x2625E3E3),   # fn-name string -> S_A1
    0x803535E0: (0x2625E2C0, 0x2625E3E3),
}
CLUSTER_PATCHES[0x803535A0] = (0x0C0D4C3A, jal_word(SPI_C1))

# direct 204-kernel word patches: {vaddr: (expected, new)}
DIRECT_PATCHES = {
    # program_ram expected image tag 0xa66c -> 0x1c8e (split byte immediates)
    0x80353270: (0x240300A6, 0x2403001C),   # pre-upload skip check, hi byte
    0x80353278: (0x2403006C, 0x2403008E),   # pre-upload skip check, lo byte
    0x803533D4: (0x240200A6, 0x2402001C),   # post-upload verify, hi byte
    0x803533E0: (0x2402006C, 0x2402008E),   # post-upload verify, lo byte
    # enable: already-enabled short path rework (C1 v2): keep the flag check
    # (flag==0 -> full cold path: power-up + program_ram + rate re-apply),
    # and for flag!=0 (mid-session re-enable) jump straight to the rate
    # re-apply, skipping program_ram entirely. This matches both stock
    # designs — neither ever runs program_ram mid-session (V1.3's short
    # path sent only the single 0xC00 word; V1.1's enable never calls
    # program_ram at all). NOTE: the rework was first built on a wrong
    # diagnosis of the v1 NOS hang (§V22.7) — the real cause was the v1
    # cluster clobbering Audio_Filter_stage1/2 (§V22.8) — but the change
    # itself is correct and stays. The old restore block
    # (0x80353c74..0x80353c8c, incl. the dead j spi_write(0xC00) tail)
    # is left as unreachable words - verified no branch targets it.
    0x80353C68: (0x8FBF002C, 0x00409821),   # lw ra -> move s3, v0 (=0x80590000)
    0x80353C6C: (0x8FB50028, 0x10000056),   # lw s5 -> b 0x80353dc8 (rate re-apply)
    0x80353C70: (0x8FB40024, 0x00000000),   # lw s4 -> nop (b delay slot)
    # enable: NOP the two V1.3-blob 12-bit init-word sends
    0x80353DC8: (0x0C0D4DD7, 0x00000000),   # jal spi_write(0xC00)
    0x80353DDC: (0x0C0D4DD7, 0x00000000),   # jal spi_write(signal|0x400)
    # set_samplerate callers -> relocated V1.1 set_samplerate
    0x80353DE8: (0x0C0D4E8A, jal_word(SSR_C1)),   # enable (saved-rate re-apply)
    0x803550D4: (0x0C0D4E8A, jal_word(SSR_C1)),   # snd_hw_params
    0x80356088: (0x0C0D4E8A, jal_word(SSR_C1)),   # spdif_hw_params
}

# ES9038 reg-cache byte patches (the A2l set; reg 7 = 0x40 and reg 6 = 0x4e
# keep their 204 values)
REG_CACHE = 0x804EE438 - KLOAD
BYTE_PATCHES = [
    (REG_CACHE + 12 * 8 + 4, 0xC0, 0xE0),   # reg 13: jitter eliminator ON
    (REG_CACHE + 11 * 8 + 4, 0xFA, 0x1A),   # reg 12: dpll_bw_serial 15 -> 1
]

EXPECTED_STRINGS = {
    S_FOUND_SRC: b"[HBC2500] %s samplerate:%d %02x End\n",
    S_NOTFOUND_SRC: b"[HBC2500] %s samplerate:%d not found\n",
    S_A1_SRC: b"hbc2500_set_samplerate",
}


def build_kernel():
    k204, _ = kernel_of(BASE_UPT)
    k11, _ = kernel_of(V11_UPT)
    k13, _ = kernel_of(V13_UPT)
    assert hashlib.md5(k204).hexdigest() == K204_MD5, "204 kernel md5 changed"
    assert hashlib.md5(k11).hexdigest() == KV11_MD5, "V1.1 kernel md5 changed"
    assert hashlib.md5(k13).hexdigest() == KV13_MD5, "V1.3 kernel md5 changed"
    assert len(k204) == len(k13) == 5430116 and len(k11) == 5431524
    print(f"  base kernels verified (204 md5 {K204_MD5} OK)")

    kernel = bytearray(k204)

    # ---- 1. FPGA image swap --------------------------------------------
    blob11 = k11[foff(V11_BLOB):foff(V11_BLOB) + BLOB_LEN]
    assert hashlib.md5(blob11).hexdigest() == BLOB11_MD5, "V1.1 blob md5"
    blob13 = k13[foff(BLOB_DST):foff(BLOB_DST) + BLOB_LEN]
    assert hashlib.md5(blob13).hexdigest() == BLOB13_MD5, "V1.3 blob md5"
    assert hashlib.md5(kernel[foff(BLOB_DST):foff(BLOB_DST) + BLOB_LEN]).hexdigest() \
        == BLOB13_MD5, "204 blob is not the stock V1.3 image"
    kernel[foff(BLOB_DST):foff(BLOB_DST) + BLOB_LEN] = blob11
    print(f"  1. FPGA image @0x{BLOB_DST:x} <- V1.1 image "
          f"({BLOB_LEN} B, md5 {BLOB11_MD5})")

    # ---- 2. program_ram tag constant ------------------------------------
    for va, (old, new) in DIRECT_PATCHES.items():
        if va >= 0x80353A28:      # (program_ram sites are below set_samplerate)
            break
    tag_sites = {va: DIRECT_PATCHES[va] for va in
                 (0x80353270, 0x80353278, 0x803533D4, 0x803533E0)}
    for va, (old, new) in tag_sites.items():
        assert rd32(kernel, va) == old, f"tag site 0x{va:x} unexpected"
        struct.pack_into("<I", kernel, foff(va), new)
    print(f"  2. program_ram tag 0xa66c -> 0x1c8e "
          f"(4 sites: {', '.join(hex(v) for v in tag_sites)})")

    # ---- 3. relocated cluster -------------------------------------------
    # set_samplerate's home must additionally be a zero gap (the dpsmod's
    # own code neighborhood — its tail is all padding in stock and 204)
    assert kernel[foff(SSR_C1):foff(SSR_C1) + SSR11_LEN] == b"\x00" * SSR11_LEN, \
        "set_samplerate home is not a zero gap"
    for start, ln, dst, nm in [(SPI11, SPI11_LEN, SPI_C1, "spi_write"),
                               (SSR11, SSR11_LEN, SSR_C1, "set_samplerate")]:
        chunk = bytearray(k11[foff(start):foff(start) + ln])
        if start == SPI11:
            assert struct.unpack_from("<I", chunk, 0)[0] == 0x27BDFFD8
        else:
            assert struct.unpack_from("<I", chunk, 0)[0] == 0x3C028059
            for va, (old, new) in CLUSTER_PATCHES.items():
                if not (start <= va < start + ln):
                    continue
                off = foff(va) - foff(start)
                assert struct.unpack_from("<I", chunk, off)[0] == old, \
                    f"cluster word @0x{va:x} unexpected"
                struct.pack_into("<I", chunk, off, new)
        assert struct.unpack_from("<I", chunk, ln - 4)[0] == 0x27BD0028, \
            f"{nm} tail word is not the epilogue delay slot"
        # destination must be untouched stock bytes (no dpsmod hunk) ...
        assert kernel[foff(dst):foff(dst) + ln] == k13[foff(dst):foff(dst) + ln], \
            f"{nm} destination is not stock-dead bytes"
        # ... and must not sit inside a runtime-patch reserve (v3 lesson:
        # build_copy_page() overwrites __copy_page_start.._end at boot)
        for ra, re_, rn in RESERVES:
            assert not (ra < dst + ln and dst < re_), \
                f"{nm} home 0x{dst:x} overlaps runtime-patch reserve {rn}" \
                f" [0x{ra:x},0x{re_:x})"
        kernel[foff(dst):foff(dst) + ln] = chunk
        print(f"  3. {nm}: 0x{start:08x} -> 0x{dst:08x} ({ln} B, "
              f"{len([1 for v in CLUSTER_PATCHES if start <= v < start+ln])} remaps)")

    # v3: the old (v1/v2) cluster span must remain stock — dpsmod's NOS
    # path calls Audio_FIR_Init @0x8034c250 -> Audio_Filter_stage1/2.
    assert kernel[foff(OLD_SPAN[0]):foff(OLD_SPAN[1])] \
        == k204[foff(OLD_SPAN[0]):foff(OLD_SPAN[1])] \
        == k13[foff(OLD_SPAN[0]):foff(OLD_SPAN[1])], \
        "Audio_Filter_stage1/2 span must stay stock"
    print(f"  3c. Audio_Filter_stage1/2 @0x{OLD_SPAN[0]:x}..0x{OLD_SPAN[1]:x} "
          f"left stock (Audio_FIR_Init path intact)")

    # ---- 3b. hosted rodata ----------------------------------------------
    hosted = bytearray()
    for src, ln, nm in [(T16_SRC, 192, "16-entry PCM/DSD table"),
                        (T9_SRC, 108, "9-entry SPDIF table")]:
        hosted += k11[foff(src):foff(src) + ln]
    for src, ln in [(S_FOUND_SRC, 37), (S_NOTFOUND_SRC, 38), (S_A1_SRC, 23)]:
        s = k11[foff(src):foff(src) + ln]
        assert s.startswith(EXPECTED_STRINGS[src]) and s.endswith(b"\x00"), \
            f"string @0x{src:x} unexpected: {s!r}"
        hosted += s
    assert len(hosted) == HOST_END - HOST, "hosted payload size"
    assert kernel[foff(HOST):foff(HOST_END)] == k13[foff(HOST):foff(HOST_END)], \
        "hosting region is not stock-dead bytes"
    kernel[foff(HOST):foff(HOST_END)] = hosted
    print(f"  3b. rodata @0x{HOST:x}..0x{HOST_END:x} <- V1.1 tables "
          f"(0x{T16:x}/0x{T9:x}) + strings (0x{S_FOUND:x}/0x{S_NOTFOUND:x}/"
          f"0x{S_A1:x})")

    # ---- 4/5. call redirects + enable edits ------------------------------
    for va, (old, new) in DIRECT_PATCHES.items():
        if va in tag_sites:
            continue
        assert rd32(kernel, va) == old, f"patch site 0x{va:x}: " \
            f"expected 0x{old:08x}, got 0x{rd32(kernel, va):08x}"
        struct.pack_into("<I", kernel, foff(va), new)
    print("  4. 3x set_samplerate jal -> 0x%08x" % SSR_C1)
    print("  5. enable: 2 init-word jals NOPed; flagged path -> rate re-apply only")

    # ---- 6. ES9038 reg-cache bytes ---------------------------------------
    for off, old, new in BYTE_PATCHES:
        assert kernel[off] == old, f"reg byte 0x{off:x}: {kernel[off]:02x}"
        kernel[off] = new
    print("  6. reg13 0xC0 -> 0xE0, reg12 0xFA -> 0x1A (A2l set); "
          "reg7=0x40, reg6=0x4e kept")

    kernel = bytes(kernel)
    assert len(kernel) == len(k204)

    # ---- kernel audit: only declared regions differ ----------------------
    allowed = [(foff(SPI_C1), foff(SPI_C1) + SPI11_LEN),
               (foff(SSR_C1), foff(CLUSTER_END)),
               (foff(HOST), foff(HOST_END)),
               (foff(BLOB_DST), foff(BLOB_DST) + BLOB_LEN)]
    for va in DIRECT_PATCHES:
        allowed.append((foff(va), foff(va) + 4))
    for off, _, _ in BYTE_PATCHES:
        allowed.append((off, off + 1))
    stray = [i for i in range(len(kernel))
             if kernel[i] != k204[i] and not any(a <= i < b for a, b in allowed)]
    assert not stray, f"kernel diffs outside C1 regions: {[hex(x) for x in stray[:8]]}"
    print(f"  kernel audit: 0 stray byte diffs outside {len(allowed)} declared spans")
    return kernel


def build():
    """The full flow: build_kernel() + in-place ISO repack -> update_c1.upt."""
    kernel = build_kernel()
    _, img = kernel_of(BASE_UPT)

    # ---- repack (recipe = build_exp_upt.py) ------------------------------
    struct.pack_into = struct.pack_into  # noqa (keep linters quiet)
    root_lba, root_size = pvd_root_extent(img)
    recs = {r[3]: r for r in walk_root(img, root_lba, root_size)}
    ui_rec, upd_rec = recs[b"UIMAGE.BIN;1"], recs[b"UPDATE.TXT;1"]
    rec_off, ui_lba, ui_size, _ = ui_rec
    upd_lba, upd_size, _ = upd_rec[1], upd_rec[2], upd_rec[3]
    mstart = ui_lba * SECTOR
    hdr = bytes(img[mstart:mstart + 64])
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956, "uImage magic"
    dsize = struct.unpack(">I", hdr[12:16])[0]
    assert dsize == ui_size - 64, "uImage dsize"
    assert hcrc_of(hdr) == struct.unpack(">I", hdr[4:8])[0], "204 hcrc"

    stream = gzip.compress(kernel, 9, mtime=0)
    avail = upd_lba * SECTOR - (mstart + 64)
    assert len(stream) <= avail, "gzip too big for slot"
    nh = bytearray(hdr)
    struct.pack_into(">I", nh, 12, len(stream))
    struct.pack_into(">I", nh, 24, zlib.crc32(stream) & 0xFFFFFFFF)
    struct.pack_into(">I", nh, 4, 0)
    struct.pack_into(">I", nh, 4, hcrc_of(bytes(nh)))
    member = bytes(nh) + stream
    assert len(member) <= ui_size + (avail - (ui_size - 64))

    out_img = bytearray(img)
    out_img[mstart:mstart + len(member)] = member
    struct.pack_into("<I", out_img, rec_off + 10, len(member))
    struct.pack_into(">I", out_img, rec_off + 14, len(member))

    ubase = upd_lba * SECTOR
    upd = bytes(out_img[ubase:ubase + upd_size])
    m5 = hashlib.md5(member).hexdigest()
    new_upd, n = re.subn(rb"(kernel=\{.*?md5=)[0-9a-f]{32}",
                         lambda m: m.group(1) + m5.encode(), upd,
                         count=1, flags=re.S)
    assert n == 1 and len(new_upd) == upd_size, "UPDATE.TXT md5 substitution"
    out_img[ubase:ubase + upd_size] = new_upd

    # ISO audit: only member span, dir size field, md5 line differ
    assert len(out_img) == len(img)
    md5_span = (ubase + new_upd.index(b"md5=" + m5.encode()) + 4,
                ubase + new_upd.index(b"md5=" + m5.encode()) + 36)
    iso_allowed = [(mstart, mstart + len(member)),
                   (rec_off + 10, rec_off + 18), md5_span]
    bad = [i for i in range(len(img))
           if out_img[i] != img[i] and not any(a <= i < b for a, b in iso_allowed)]
    assert not bad, f"ISO diffs outside allowed regions: {[hex(x) for x in bad[:8]]}"
    slack_a, slack_b = mstart + len(member), min(upd_lba * SECTOR, mstart + ui_size)
    assert bytes(out_img[slack_a:slack_b]) == img[slack_a:slack_b], "slack modified"

    out = f"{OUTDIR}/{OUT_NAME}"
    with open(out, "wb") as f:
        f.write(out_img)
    print(f"  wrote {out} ({len(out_img)} B)")
    print(f"  C1 kernel md5 = {hashlib.md5(kernel).hexdigest()}")
    print(f"  member md5    = {m5}")
    return out, kernel


def verify(out_path, kernel):
    """Independent re-check of the finished image via isoinfo + rizin-free
    structural assertions."""
    import subprocess
    lst = subprocess.run(["isoinfo", "-i", out_path, "-l"],
                         capture_output=True, text=True).stdout
    sizes = {}
    for line in lst.splitlines():
        m = re.match(r"-\S+\s+\d+\s+\d+\s+\d+\s+(\d+)\s+.*?\[\s*(\d+)\s+\d+\]\s+(\S+)",
                     line)
        if m:
            sizes[m.group(3)] = (int(m.group(2)), int(m.group(1)))
    ui_lba, ui_size = sizes["UIMAGE.BIN;1"]
    with open(out_path, "rb") as f:
        f.seek(ui_lba * SECTOR)
        mem = f.read(ui_size)
    hdr = mem[:64]
    assert struct.unpack(">I", hdr[0:4])[0] == 0x27051956
    assert hcrc_of(hdr) == struct.unpack(">I", hdr[4:8])[0], "hcrc"
    d = struct.unpack(">I", hdr[12:16])[0]
    assert d == ui_size - 64, "dsize"
    k = gzip.decompress(mem[64:64 + d])
    assert hashlib.md5(k).hexdigest() == hashlib.md5(kernel).hexdigest()

    # every declared patch in place
    for va, (_, new) in DIRECT_PATCHES.items():
        assert rd32(k, va) == new, f"0x{va:x} not patched"
    for va, (_, new) in CLUSTER_PATCHES.items():
        dst = SSR_C1 + (va - SSR11)
        assert rd32(k, dst) == new, f"cluster 0x{va:x} remap missing"
    assert hashlib.md5(k[foff(BLOB_DST):foff(BLOB_DST) + BLOB_LEN]).hexdigest() \
        == BLOB11_MD5, "blob not transplanted"
    for off, _, new in BYTE_PATCHES:
        assert k[off] == new, "reg byte not patched"
    # cluster is byte-identical to the (patched) V1.1 sources except remaps
    for start, ln, dst in [(SPI11, SPI11_LEN, SPI_C1), (SSR11, SSR11_LEN, SSR_C1)]:
        src = bytearray(kernel_of(V11_UPT)[0][foff(start):foff(start) + ln])
        if start == SSR11:
            for va, (_, new) in CLUSTER_PATCHES.items():
                if start <= va < start + ln:
                    struct.pack_into("<I", src, foff(va) - foff(start), new)
        assert k[foff(dst):foff(dst) + ln] == bytes(src), f"cluster {hex(dst)} corrupt"
    # hosted rodata matches V1.1 sources
    assert k[foff(T16):foff(T16) + 192] == kernel_of(V11_UPT)[0][foff(T16_SRC):foff(T16_SRC) + 192]
    assert k[foff(T9):foff(T9) + 108] == kernel_of(V11_UPT)[0][foff(T9_SRC):foff(T9_SRC) + 108]

    # v3: Audio_FIR_Init trampoline + stage1/2 bodies restored to stock —
    # the dpsmod NOS path depends on them (§V22.8)
    k204v = kernel_of(BASE_UPT)[0]
    assert k[foff(OLD_SPAN[0]):foff(OLD_SPAN[1])] \
        == k204v[foff(OLD_SPAN[0]):foff(OLD_SPAN[1])], "stage1/2 span not stock"
    assert rd32(k, 0x8034C258) == 0x0C0D2FE9, "Audio_FIR_Init jal stage1 changed"
    assert rd32(k, 0x8034C264) == 0x080D303E, "Audio_FIR_Init j stage2 changed"
    # v4: neither home may sit inside a runtime-patch reserve
    for ra, re_, rn in RESERVES:
        for home, ln in ((SPI_C1, SPI11_LEN), (SSR_C1, SSR11_LEN)):
            assert not (ra < home + ln and home < re_), \
                f"home 0x{home:x} overlaps runtime-patch reserve {rn}"

    upd_lba, upd_size = sizes["UPDATE.TXT;1"]
    with open(out_path, "rb") as f:
        f.seek(upd_lba * SECTOR)
        upd = f.read(upd_size)
    m5 = hashlib.md5(mem).hexdigest()
    assert (b"md5=" + m5.encode()) in upd and upd_size == 260
    print("  VERIFY OK: image self-consistent; all C1 patches in place; "
          "cluster + blob + hosting byte-verified against V1.1 sources; "
          "Audio_Filter_stage1/2 + Audio_FIR_Init restored to stock")

    # informational: the spdif-flag setter's caller count (SPDIF caveat §V22)
    n = len(k) // 4
    w = struct.unpack("<%dI" % n, k[:n * 4])
    callers = [KLOAD + 4 * i for i in range(n)
               if (w[i] >> 26) == 0x03 and
               (((w[i] & 0x3FFFFFF) << 2) | 0x80000000) == 0x80353EDC]
    ptrs = [KLOAD + 4 * i for i in range(n) if w[i] == 0x80353EDC]
    print(f"  spdif-flag setter 0x80353edc: {len(callers)} jal callers, "
          f"{len(ptrs)} data words -> "
          f"{'LIVE' if callers or ptrs > 1 else 'dead (SPDIF gets PCM words — see §V22)'}")


if __name__ == "__main__":
    print(f"== {OUT_NAME} (base: update_204.upt) ==")
    out, kernel = build()
    verify(out, kernel)
    print(f"\n{OUT_NAME} built and verified.")
