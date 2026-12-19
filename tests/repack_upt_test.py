#!/usr/bin/env python3
"""repack_upt.py unit battery (nix check `checks.repack-upt`).

repack_upt.py is the image-surgery tool: it replaces ISO 9660 members
in place (new content must fit the original sector allocation), updates
the directory-record size fields (both-endian) and regenerates the
md5= lines in UPDATE.TXT for the members UPDATE.TXT references.  A
silent regression here bricks images, so the tool gets the same
host-side coverage as everything else.

The fixture is a hand-built minimal ISO 9660 (PVD + terminator + one
root directory + three members), so the check needs no LFS firmware
content and runs in the plain flake:

    layout:  LBA 16 PVD, 17 terminator, 20 root dir, 21 UPDATE.TXT,
             22..25 UIMAGE.BIN (8192 B allocation), 26..33 SYSTEM.UBI
             (16384 B allocation)

usage: REPACK=/path/to/repack_upt.py python3 repack_upt_test.py
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

REPACK = os.environ.get("REPACK",
    os.path.join(os.path.dirname(os.path.abspath(__file__)),
                 "..", "dps-l2", "mod", "repack_upt.py"))

SECTOR = 2048

# load repack_upt.py by path (the nix check passes a store file whose name
# is prefixed by a hash - not importable; exec is the fir_gen_check idiom
# and repack_upt.py is __main__-guarded, so this is side-effect free)
_ns = {}
with open(REPACK) as _f:
    exec(compile(_f.read(), REPACK, "exec"), _ns)
dir_records = _ns["dir_records"]
SECTOR = _ns["SECTOR"]


# ------------------------------------------------------------- the fixture
def _dir_record(name, lba, size, flags=0):
    """ISO 9660 directory record: both-endian LBA/size, 723 volseq."""
    nm = name if isinstance(name, bytes) else name.encode()
    r = bytearray()
    r += b"\x00"                                     # +0 length (patched)
    r += b"\x00"                                     # +1 ext attr len
    r += struct.pack("<I", lba) + struct.pack(">I", lba)     # +2 extent (733)
    r += struct.pack("<I", size) + struct.pack(">I", size)   # +10 size (733)
    r += b"\x00" * 7                                 # +18 recording date
    r += bytes([flags])                              # +25 flags
    r += b"\x00\x00"                                 # +26 unit + gap
    r += struct.pack("<H", 1) + struct.pack(">H", 1)        # +28 volseq (723)
    r += bytes([len(nm)])                            # +32 name length
    r += nm                                          # +33 name
    if len(r) % 2:
        r += b"\x00"
    r[0] = len(r)
    return bytes(r)


def build_fixture():
    """A minimal .upt-shaped ISO; returns (bytes, {member: (lba, size)})."""
    upd = (b"PRODUCT=DPS-L2\n"
           b"kernel={file_path=customupdate/UIMAGE.BIN md5=%s flag=1}\n"
           b"rootfs={file_path=customupdate/SYSTEM.UBI md5=%s flag=1}\n")
    uimg = bytes(range(256)) * 27 + b"\xAA" * 88            # 7000 B -> 4-sector cap
    sysu = b"\x5A" * 12000
    upd = upd % (hashlib.md5(uimg).hexdigest().encode(),
                 hashlib.md5(sysu).hexdigest().encode())
    assert len(upd) < SECTOR

    root = bytearray()
    root += _dir_record(b"\x00", 20, SECTOR, flags=2)       # "."
    root += _dir_record(b"\x01", 20, SECTOR, flags=2)       # ".."
    root += _dir_record("UPDATE.TXT", 21, len(upd))
    root += _dir_record("UIMAGE.BIN", 22, len(uimg))
    root += _dir_record("SYSTEM.UBI", 26, len(sysu))
    root += b"\x00" * (SECTOR - len(root))                  # zero-fill sector

    pvd = bytearray(SECTOR)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[156:156 + 34] = _dir_record(b"\x00", 20, SECTOR, flags=2)

    term = bytearray(SECTOR)
    term[0] = 255
    term[1:6] = b"CD001"
    term[6] = 1

    iso = bytearray(34 * SECTOR)
    iso[16 * SECTOR:17 * SECTOR] = pvd
    iso[17 * SECTOR:18 * SECTOR] = term
    iso[20 * SECTOR:21 * SECTOR] = root
    iso[21 * SECTOR:21 * SECTOR + len(upd)] = upd
    iso[22 * SECTOR:22 * SECTOR + len(uimg)] = uimg
    iso[26 * SECTOR:26 * SECTOR + len(sysu)] = sysu
    return bytes(iso), {"UPDATE.TXT": (21, len(upd)),
                        "UIMAGE.BIN": (22, len(uimg)),
                        "SYSTEM.UBI": (26, len(sysu))}


# ------------------------------------------------------------------ helpers
def run_repack(src, dst, *reps):
    return subprocess.run([sys.executable, REPACK, src, dst, *reps],
                          capture_output=True, text=True)


def members(iso):
    return {name: (lba, size) for _, name, lba, size in dir_records(iso)}


def member_bytes(iso, lba, size):
    return bytes(iso[lba * SECTOR:lba * SECTOR + size])


FAILS = 0
def ok(msg):
    print(f"  ok   {msg}")
def fail(msg):
    global FAILS
    FAILS += 1
    print(f"FAIL   {msg}")
def check(cond, msg):
    ok(msg) if cond else fail(msg)


# -------------------------------------------------------------------- cases
def case_replace_smaller(tmp, fixture):
    iso, _ = fixture
    src = os.path.join(tmp, "base.upt")
    dst = os.path.join(tmp, "small.upt")
    open(src, "wb").write(iso)
    new = b"\x42" * 100
    open(os.path.join(tmp, "new.img"), "wb").write(new)
    r = run_repack(src, dst, f"UIMAGE.BIN={tmp}/new.img")
    check(r.returncode == 0, f"smaller replacement accepted ({r.stderr.strip()})")
    if r.returncode:
        return
    out = open(dst, "rb").read()
    lba, size = members(out)["UIMAGE.BIN"]
    check(lba == 22, "replacement stays at the original extent")
    check(size == len(new), f"dir-record size updated (LE): {size} == {len(new)}")
    check(member_bytes(out, lba, size) == new, "new content lands at the extent start")
    check(out[lba * SECTOR + len(new):lba * SECTOR + 8192] == b"\x00" * (8192 - len(new)),
          "the rest of the allocation is zeroed (old tail gone)")
    check(len(out) == len(iso), "output ISO length unchanged")
    # both-endian size field: BE at record +14
    for off, name, _, _ in dir_records(out):
        if name == "UIMAGE.BIN":
            be = struct.unpack_from(">I", out, off + 14)[0]
            check(be == len(new), f"dir-record size updated (BE): {be} == {len(new)}")
    # UPDATE.TXT md5 line regenerated for the replaced member only
    upd = member_bytes(out, 21, members(out)["UPDATE.TXT"][1])
    want = b"md5=" + hashlib.md5(new).hexdigest().encode()
    check(want in upd, "UPDATE.TXT kernel md5= regenerated for the new content")
    old = b"md5=" + hashlib.md5(bytes(range(256)) * 27 + b"\xAA" * 88).hexdigest().encode()
    check(old not in upd, "the stale kernel md5= line is gone")
    root_md5 = b"md5=" + hashlib.md5(b"\x5A" * 12000).hexdigest().encode()
    check(root_md5 in upd, "the untouched rootfs md5= line is preserved")
    check(len(upd) == members(out)["UPDATE.TXT"][1] and b"PRODUCT=DPS-L2" in upd,
          "UPDATE.TXT content shape preserved (same length)")


def case_replace_exact_and_refusal(tmp, fixture):
    iso, _ = fixture
    src = os.path.join(tmp, "base.upt")
    open(src, "wb").write(iso)
    # exactly the allocation: accepted
    dst = os.path.join(tmp, "exact.upt")
    new = b"\x11" * 8192
    open(os.path.join(tmp, "exact.img"), "wb").write(new)
    r = run_repack(src, dst, f"UIMAGE.BIN={tmp}/exact.img")
    check(r.returncode == 0 and members(open(dst, "rb").read())["UIMAGE.BIN"][1] == 8192,
          "replacement exactly filling the allocation is accepted")
    # one byte over: refused, and the OUTPUT IS NOT WRITTEN
    dst2 = os.path.join(tmp, "over.upt")
    open(os.path.join(tmp, "over.img"), "wb").write(b"\x22" * 8193)
    r = run_repack(src, dst2, f"UIMAGE.BIN={tmp}/over.img")
    check(r.returncode != 0 and "exceeds original allocation" in r.stdout + r.stderr,
          "oversized replacement refused with the allocation message")
    check(not os.path.exists(dst2), "refused run writes no output file")
    # unknown member name: refused
    r = run_repack(src, os.path.join(tmp, "nope.upt"), "NOPE.BIN=/dev/null")
    check(r.returncode != 0 and "not found in ISO" in r.stdout + r.stderr,
          "unknown member name refused")
    # a non-ISO input: no members parsed -> refused
    bad = os.path.join(tmp, "bad.upt")
    open(bad, "wb").write(b"not an iso image at all" * 100)
    r = run_repack(bad, os.path.join(tmp, "bad_out.upt"), "UIMAGE.BIN=/dev/null")
    check(r.returncode != 0, "non-ISO input refused")


def case_lowercase_and_determinism(tmp, fixture):
    iso, _ = fixture
    src = os.path.join(tmp, "base.upt")
    open(src, "wb").write(iso)
    new = b"\x77" * 700
    open(os.path.join(tmp, "lc.img"), "wb").write(new)
    d1, d2 = os.path.join(tmp, "d1.upt"), os.path.join(tmp, "d2.upt")
    r1 = run_repack(src, d1, f"uimage.bin={tmp}/lc.img")       # lowercase arg
    r2 = run_repack(src, d2, "UIMAGE.BIN=" + os.path.join(tmp, "lc.img"))
    check(r1.returncode == 0 and r2.returncode == 0, "member names are case-folded")
    if r1.returncode == r2.returncode == 0:
        a, b = open(d1, "rb").read(), open(d2, "rb").read()
        check(a == b, "same inputs produce byte-identical output (determinism)")


def case_replace_both_and_unreferenced(tmp, fixture):
    iso, _ = fixture
    src = os.path.join(tmp, "base.upt")
    open(src, "wb").write(iso)
    nu, ns = b"\x01\x02\x03" * 300, b"\x00" * 9000
    open(os.path.join(tmp, "nu.img"), "wb").write(nu)
    open(os.path.join(tmp, "ns.img"), "wb").write(ns)
    dst = os.path.join(tmp, "both.upt")
    r = run_repack(src, dst, f"UIMAGE.BIN={tmp}/nu.img", f"SYSTEM.UBI={tmp}/ns.img")
    check(r.returncode == 0, "multi-member replacement accepted")
    if r.returncode:
        return
    out = open(dst, "rb").read()
    m = members(out)
    upd = member_bytes(out, 21, m["UPDATE.TXT"][1])
    check(b"md5=" + hashlib.md5(nu).hexdigest().encode() in upd and
          b"md5=" + hashlib.md5(ns).hexdigest().encode() in upd,
          "both replaced members get regenerated md5= lines")
    check(member_bytes(out, *m["UIMAGE.BIN"]) == nu and
          member_bytes(out, *m["SYSTEM.UBI"]) == ns,
          "both contents land intact")
    # UPDATE.TXT itself is a member without its own md5 line: replaceable
    dst2 = os.path.join(tmp, "upd.upt")
    open(os.path.join(tmp, "nupd.img"), "wb").write(b"PRODUCT=X\n")
    r = run_repack(src, dst2, f"UPDATE.TXT={tmp}/nupd.img")
    check(r.returncode == 0 and
          members(open(dst2, "rb").read())["UPDATE.TXT"][1] == len(b"PRODUCT=X\n"),
          "UPDATE.TXT itself can be replaced (no md5 line for it)")


def main():
    tmp = tempfile.mkdtemp(prefix="repack_test_")
    fixture = build_fixture()
    print("== repack_upt.py unit battery ==")
    case_replace_smaller(tmp, fixture)
    case_replace_exact_and_refusal(tmp, fixture)
    case_lowercase_and_determinism(tmp, fixture)
    case_replace_both_and_unreferenced(tmp, fixture)
    if FAILS:
        print(f"== {FAILS} REPACK CHECK(S) FAILED ==")
        sys.exit(1)
    print("== ALL REPACK CHECKS PASSED ==")


if __name__ == "__main__":
    main()
