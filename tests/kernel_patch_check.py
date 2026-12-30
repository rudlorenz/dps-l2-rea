#!/usr/bin/env python3
"""kernel_patch_check.py - the shared patch engine's unit battery.

A synthetic gzip uImage + a synthetic PatchSet prove the engine's
structural guarantees, so the wall catches an engine regression without
any firmware image (the byte-reproducibility of the REAL patcher stays
gated by tests/firmware_audit.sh section E):

  - group `requires` enforcement (NOS-without-IIRAPPLY style);
  - anchors + originals + zero ranges: validate ALL before ANY write
    (a failing validation never creates/truncates the output);
  - the no-dangling-branch check: a J/JAL into a DISABLED group's cave
    span fails the build;
  - label resolution across concatenated parts (a later group's label is
    a valid target for an earlier group's branch);
  - the manifest: groups/hashes/word counts/data blobs;
  - the patched-twice guard.

green = "ALL KERNEL PATCH CHECKS PASSED".
"""
import gzip
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
# nix copies each script as a bare store file, so the module paths come from
# the environment there (KMOD = dps-l2/mod, KP_HELPERS = this tests dir);
# locally they default to the checkout layout.
MODDIR = os.environ.get("KMOD", os.path.join(HERE, "..", "dps-l2", "mod"))
HELP = os.environ.get("KP_HELPERS", HERE)
sys.path.insert(0, MODDIR)
from kernel_patch import PatchSet  # noqa: E402

fails = 0


def ok(m):
    print(f"  ok   {m}")


def fail(m):
    global fails
    fails += 1
    print(f"FAIL   {m}")


def check(desc, cond):
    ok(desc) if cond else fail(desc)


BASE = 0x80010000
KERNEL_LEN = 0x1000


def wrap_uimage(k):
    """wrap raw vmlinux bytes as a gzip uImage (the synthetic fixtures)."""
    comp = gzip.compress(bytes(k), compresslevel=9, mtime=0)
    hdr = bytearray(64)
    struct.pack_into('>7I4B', hdr, 0, 0x27051956, 0, 12345, len(comp),
                     BASE, BASE + 0x10, zlib.crc32(comp) & 0xFFFFFFFF,
                     5, 5, 1, 1)
    struct.pack_into('>I', hdr, 4, zlib.crc32(bytes(hdr)) & 0xFFFFFFFF)
    return bytes(hdr) + comp


def make_image(words=None):
    """a synthetic gzip uImage; words: {vaddr: word} seeded into the image."""
    k = bytearray(KERNEL_LEN)
    for a, w in (words or {}).items():
        struct.pack_into('<I', k, a - BASE, w)
    return wrap_uimage(k)


def build_ps():
    """a two-group set: CAVEG holds a cave program, HOOKG jumps into it;
    AUXG is an independent word patch."""
    ps = PatchSet(kernel="synthetic-test", base=BASE)
    ps.declare('CAVEG')
    ps.declare('HOOKG', requires=('CAVEG',))
    ps.declare('AUXG')
    return ps


def emit_all(ps):
    parts = [('CAVEG', [(':cave',), ('li', 'v0', 1), ('j', 0x80010100), ('nop',)]),
             ('AUXG',   [(':aux',), ('li', 'v0', 2), ('jr', 'ra'), ('nop',)])]
    L, spans = ps.asm_cat(BASE + 0x800, parts)
    ps.emit(L, spans, BASE + 0x800, parts)
    return L, spans


def run(argv):
    r = subprocess.run([sys.executable] + argv, capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def main():
    with tempfile.TemporaryDirectory() as d:
        img = os.path.join(d, "k.bin")

        # ---- the happy path: labels across parts, the manifest ----
        words = {BASE + 0x100: 0xAABBCCDD, BASE + 0x104: 0x11223344}
        open(img, 'wb').write(make_image(words))
        ps = build_ps()
        L, spans = emit_all(ps)
        ps.in_group('HOOKG')
        ps.P(BASE + 0x100, 0xAABBCCDD, 'j', L[':cave'])
        ps.in_group('AUXG')
        ps.W(BASE + 0x104, 0x11223344, 0x55667788)
        ps.in_group(None)
        ps.anchor(BASE + 0x104, 0x11223344)
        man = ps.apply(img, os.path.join(d, "out.bin"),
                       manifest_path=os.path.join(d, "man.json"))
        check("the two-part cave assembled (labels resolved across parts)",
              man["cave_spans"]["CAVEG"][1] == man["cave_spans"]["AUXG"][0])
        check("the manifest carries the enabled groups + hashes",
              man["groups"]["enabled"] == ['CAVEG', 'HOOKG', 'AUXG'] and
              len(man["patched_vmlinux_sha256"]) == 64)
        check("the manifest counts the patched words (6 cave + 2 hunks)",
              man["words_patched"] == 8)
        m2 = json.load(open(os.path.join(d, "man.json")))
        check("the manifest file == the returned manifest", m2 == man)
        out_vml = open(os.path.join(d, "out.bin.vmlinux"), 'rb').read()
        check("the patched vmlinux hash matches the file",
              hashlib.sha256(out_vml).hexdigest() == man["patched_vmlinux_sha256"])
        check("the cave label landed at the right address",
              struct.unpack_from('<I', out_vml, spans['CAVEG'][0] - BASE)[0] != 0)

        # ---- requires enforcement ----
        ps = build_ps()
        emit_all(ps)
        try:
            ps.select(enable={'HOOKG'})
            fail("HOOKG without CAVEG was accepted (requires broken)")
        except ValueError:
            ok("requires enforced: HOOKG without CAVEG is refused")

        # ---- validate-all-before-write: a bad anchor never creates output ----
        open(img, 'wb').write(make_image(words))
        out2 = os.path.join(d, "out2.bin")
        open(out2, 'wb').write(b"PRE-EXISTING")
        ps = build_ps()
        emit_all(ps)
        ps.in_group('HOOKG')
        ps.P(BASE + 0x100, 0xAABBCCDD, 'j', 0x80010100)
        ps.in_group(None)
        ps.anchor(BASE + 0x104, 0xDEADBEEF)     # WRONG expectation
        rc, outp = run([os.path.join(HELP, "kernel_patch_badanchor.py"), d])
        check("a failing validation exits non-zero and never touches the output",
              rc != 0 and "anchor mismatch" in outp)

        # ---- the no-dangling-branch check ----
        rc, outp = run([os.path.join(HELP, "kernel_patch_dangling.py"), d])
        check("a J into a DISABLED group's cave span fails (no dangling branch)",
              rc != 0 and "dangling" in outp)

        # ---- the patched-twice guard ----
        ps = build_ps()
        emit_all(ps)
        ps.in_group('AUXG')
        ps.W(BASE + 0x104, 0x11223344, 1)
        try:
            ps.W(BASE + 0x104, 0x11223344, 2)
            fail("a double patch was accepted")
        except ValueError:
            ok("the same address cannot be patched twice")

        # ---- the zero-range requirement ----
        rc, outp = run([os.path.join(HELP, "kernel_patch_nonzero.py"), d])
        check("a non-zero cave range fails validation",
              rc != 0 and "range not zero" in outp)

        # ---- FIR_KTXN (Phase 3 §5 step 2): the staging-buffer prototype ----
        # the REAL descriptor (patch_kernel_v13.fir_ktxn_declare) driven
        # against a SYNTHETIC kernel image - seeded loader words (the real
        # §33.2 values), seeded all-non-zero tables at the real stock-table
        # addresses, a zero staging gap - so the wall catches a regressed
        # descriptor (wrong repoint arithmetic, a staging-content mismatch,
        # a footprint overrun, a dirty gap) without any firmware image.
        import patch_kernel_v13 as v13

        def fir_seed():
            seeds = {0x8034bfe8: 0x3c148042, 0x8034bff4: 0x2694d5a4,   # lui s4,0x8042
                     0x8034c13c: 0x3c148042, 0x8034c148: 0x2694d7b8}   # + addiu s4
            for i in range(128):                     # the stock stage-1 table
                seeds[0x8041d5a4 + 4 * i] = 0x11110000 + i
            for i in range(16):                       # the stock stage-2 table
                seeds[0x8041d7b8 + 4 * i] = 0x22220000 + i
            return seeds

        k_syn = bytearray(0x8041d800 - BASE)   # past the stock stage-2 table end
        for a, w in fir_seed().items():
            struct.pack_into('<I', k_syn, a - BASE, w)
        open(img, 'wb').write(wrap_uimage(k_syn))

        fps = PatchSet(kernel="synthetic-fir-ktxn", base=BASE)
        fps.declare('FIR_KTXN', default_off=True)
        extra = v13.fir_ktxn_declare(fps, bytes(k_syn))
        man = fps.apply(img, os.path.join(d, "fir_out.bin"),
                        enable={'FIR_KTXN'}, extra_manifest=extra)
        out = open(os.path.join(d, "fir_out.bin.vmlinux"), 'rb').read()

        # default_off: without the explicit enable the image is untouched
        fps2 = PatchSet(kernel="synthetic-fir-ktxn-2", base=BASE)
        fps2.declare('FIR_KTXN', default_off=True)
        v13.fir_ktxn_declare(fps2, bytes(k_syn))
        fps2.apply(img, os.path.join(d, "fir_off.bin"), enable=None)
        check("FIR_KTXN: default_off - no explicit enable, no change",
              open(os.path.join(d, "fir_off.bin.vmlinux"), 'rb').read()
              == bytes(k_syn))

        check("FIR_KTXN: the manifest reports the FIR ABI + the staging record",
              man["fir_ktxn"]["abi"] == 1 and
              man["fir_ktxn"]["staging_vaddr"] == "0x80410274" and
              len(man["fir_ktxn"]["loader_repoints"]) == 4)

        def rdk(va):
            return struct.unpack_from('<I', out, va - BASE)[0]

        def composed(lui_a, addiu_a):
            lo = rdk(addiu_a) & 0xFFFF
            return ((rdk(lui_a) & 0xFFFF) << 16) + (lo - 0x10000 if lo >= 0x8000 else lo)

        check("FIR_KTXN: the stage-1 loader composes the staging home",
              composed(0x8034bfe8, 0x8034bff4) == 0x80410274)
        check("FIR_KTXN: the stage-2 loader composes the stage-2 staging home",
              composed(0x8034c13c, 0x8034c148) == 0x80410474)
        s1 = out[0x80410274 - BASE:0x80410274 - BASE + 512]
        s2 = out[0x80410474 - BASE:0x80410474 - BASE + 64]
        check("FIR_KTXN: the staged stage-1 == the source table",
              s1 == bytes(k_syn[0x8041d5a4 - BASE:0x8041d5a4 - BASE + 512]))
        check("FIR_KTXN: the staged stage-2 == the source table",
              s2 == bytes(k_syn[0x8041d7b8 - BASE:0x8041d7b8 - BASE + 64]))
        check("FIR_KTXN: the manifest hashes match the staged bytes",
              man["fir_ktxn"]["stage1_sha256"] == hashlib.sha256(s1).hexdigest()
              and man["fir_ktxn"]["stage2_sha256"] == hashlib.sha256(s2).hexdigest())
        # the exact diff set: the 4 repoint words + every staged word (the
        # synthetic tables are all-non-zero, so content must land 1:1)
        got = {BASE + i for i in range(0, len(out), 4)
               if out[i:i + 4] != k_syn[i:i + 4]}
        want = ({0x8034bfe8, 0x8034bff4, 0x8034c13c, 0x8034c148} |
                set(range(0x80410274, 0x80410274 + 576, 4)))
        check("FIR_KTXN: the diff set is exactly the repoints + the staging block",
              got == want)

        # a dirty staging gap must fail validation (require_zero)
        k_bad = bytearray(k_syn)
        struct.pack_into('<I', k_bad, v13.FIR_KTXN_STAGING + 600 - BASE, 0x12345678)
        open(img, 'wb').write(wrap_uimage(k_bad))
        fps3 = PatchSet(kernel="synthetic-fir-ktxn-3", base=BASE)
        fps3.declare('FIR_KTXN', default_off=True)
        v13.fir_ktxn_declare(fps3, bytes(k_bad))
        try:
            fps3.apply(img, os.path.join(d, "fir_bad_out.bin"),
                       enable={'FIR_KTXN'})
            fail("a dirty staging gap was accepted")
        except SystemExit as e:
            check("FIR_KTXN: a dirty staging gap fails validation",
                  "range not zero" in str(e))

        # ---- FIR_KTXN step 3 (Phase 3 §5 step 3): the kernel cave ----
        # assembly - the sysfs store/show + the §33.3 driver mutex + the
        # six fence sites, driven against the SAME synthetic image (the
        # step-3 anchor words seeded at the verified stock values).  The
        # emitted ABI is verified DECODED, not by re-running the
        # descriptor: the fence words jump where the manifest says, the
        # attr structs carry the right handler pointers, the validation
        # constants survived the 16-bit li trap, and the stubs land in
        # their gaps.
        def step3_seed():
            s = fir_seed()
            s.update({0x8034b51c: 0x27BDFFD8,   # set_es9038_test entry
                      0x8034b784: 0x03E00008,   # its single jr ra
                      0x8034b78c: 0x3C02804F,   # es9038_pro_i2c_write entry
                      0x8034b828: 0x03E00008,   # its single jr ra
                      0x8034b4d4: 0x0C048C74,   # the probe's sysfs_create_file
                      0x8034bf8c: 0x0C0D2FBA})  # the fir put's Switch call
            for a in v13.FIR_K_GATE_CALLS:
                s[a] = 0x0C0D309B            # jal set_es9038_pro_operateable
            return s

        k3 = bytearray(0x8041d800 - BASE)
        for a, w in step3_seed().items():
            struct.pack_into('<I', k3, a - BASE, w)
        open(img, 'wb').write(wrap_uimage(k3))

        fps3 = PatchSet(kernel="synthetic-fir-ktxn-step3", base=BASE)
        fps3.declare('FIR_KTXN', default_off=True)
        extra3 = v13.fir_ktxn_declare(fps3, bytes(k3))
        extra3.update(v13.fir_ktxn_declare_step3(fps3, bytes(k3)))
        man3 = fps3.apply(img, os.path.join(d, "fir3_out.bin"),
                          enable={'FIR_KTXN'}, extra_manifest=extra3)
        o3 = open(os.path.join(d, "fir3_out.bin.vmlinux"), 'rb').read()

        def r3(va):
            return struct.unpack_from('<I', o3, va - BASE)[0]

        def jump_tgt(a):
            w = r3(a)
            if (w >> 26) not in (2, 3):
                return None
            return ((a + 4) & 0xF0000000) | ((w & 0x3FFFFFF) << 2)

        s3m = man3["step3"]
        st = int(s3m["state_vaddr"], 16)
        check("FIR_KTXN step3: the manifest carries the fence + symbol record",
              s3m["fir_store_vaddr"] == "0x803ff934" and
              s3m["state_vaddr"] == "0x803e0430" and
              len(s3m["fences"]["gate_calls"]) == 4)

        # the fences: every patched word jumps exactly where declared
        fence_ok = all([
            jump_tgt(0x8034b51c) is not None and
            int(s3m["code_aux_vaddr"], 16) <= jump_tgt(0x8034b51c) <
            int(s3m["code_aux_vaddr"], 16) + 872,               # wrap_test
            jump_tgt(0x8034b78c) is not None and
            int(s3m["code_aux_vaddr"], 16) <= jump_tgt(0x8034b78c) <
            int(s3m["code_aux_vaddr"], 16) + 872,               # wrap_i2cw
            jump_tgt(0x8034b784) == jump_tgt(0x8034b828) and    # one shared
            int(s3m["state_vaddr"], 16) + 0x350 <= jump_tgt(0x8034b784) <
            int(s3m["state_vaddr"], 16) + 1020,                 # exit stub
            jump_tgt(0x8034b4d4) is not None and
            int(s3m["code_aux_vaddr"], 16) <= jump_tgt(0x8034b4d4) <
            int(s3m["code_aux_vaddr"], 16) + 872,               # probe hook
            jump_tgt(0x8034bf8c) is not None and
            int(s3m["code_aux_vaddr"], 16) <= jump_tgt(0x8034bf8c) <
            int(s3m["code_aux_vaddr"], 16) + 872,               # wrap_switch
            all(jump_tgt(a) is not None and st + 0x350 < jump_tgt(a) < st + 1020
                for a in (0x8035531c, 0x80355b4c, 0x80355c48,
                          0x80355ebc)) and
            len({jump_tgt(a) for a in (0x8035531c, 0x80355b4c,
                                       0x80355c48, 0x80355ebc)}) == 1 and
            jump_tgt(0x8035531c) != jump_tgt(0x8034b784),       # gatestub
        ])
        check("FIR_KTXN step3: all six fence sites retarget into our gaps",
              fence_ok)
        # and the fence words are the ONLY stock-site modifications
        stock_sites = {0x8034b51c, 0x8034b784, 0x8034b78c, 0x8034b828,
                       0x8034b4d4, 0x8034bf8c, *v13.FIR_K_GATE_CALLS}
        check("FIR_KTXN step3: nothing outside the fence sites + our gaps "
              "differs from the step-2 build",
              all(o3[i:i + 4] == out[i:i + 4] for i in range(0, len(o3), 4)
                  if (BASE + i) not in stock_sites and
                  not (0x803e0430 <= BASE + i < 0x803e082c) and
                  not (0x803e0dc8 <= BASE + i < 0x803e1130) and
                  not (0x803ff934 <= BASE + i < 0x803ffd30)))

        # the attr structs: the stock 16-B device_attribute layout, the
        # handler pointers into the code gaps
        aa, sa = st + 0x60, st + 0x70
        check("FIR_KTXN step3: fir_apply attr = name/mode 0200/store->fir_store",
              r3(aa + 4) & 0xFFFF == 0x80 and r3(aa + 8) == 0 and
              r3(aa + 12) == 0x803ff934)
        check("FIR_KTXN step3: fir_status attr = name/mode 0444/show->fir_show",
              (r3(sa + 4) & 0xFFFF) == 0x124 and r3(sa + 8) == 0x803e0dc8 and
              r3(sa + 12) == 0)
        check("FIR_KTXN step3: the attr names are in the state block",
              o3[r3(aa) - BASE:r3(aa) - BASE + 10] == b'fir_apply\x00' and
              o3[r3(sa) - BASE:r3(sa) - BASE + 11] == b'fir_status\x00')

        # the store handler's validation constants survived assembly: the
        # magic as a lui+addiu pair (the 16-bit li TRUNCATION class), the
        # 600-byte count, and the crc polynomial - the encodings are
        # derived from the ENGINE's own ins() so the check cannot drift
        from kernel_patch import ins as _ins
        code_a = o3[0x803ff934 - BASE:0x803ff934 - BASE + 255 * 4]
        check("FIR_KTXN step3: the store checks the 32-bit magic un-truncated "
              "(lui 0x4446 + addiu 0x4952)",
              struct.pack('<I', _ins(0, 'lui', 'v0', 0x4446)) in code_a and
              struct.pack('<I', _ins(0, 'addiu', 'v0', 'v0', 0x4952)) in code_a)
        check("FIR_KTXN step3: the store checks the 600-byte record size",
              struct.pack('<I', _ins(0, 'li', 'v0', 600)) in code_a)
        check("FIR_KTXN step3: the store's crc uses the reflected 0xEDB88320 "
              "poly (lui+ori)",
              struct.pack('<I', _ins(0, 'lui', 't6', 0xEDB8)) in code_a and
              struct.pack('<I', _ins(0, 'ori', 't6', 't6', 0x8320)) in code_a)
        check("FIR_KTXN step3: the store rejects the record through -EINVAL "
              "and -EBADMSG returns",
              struct.pack('<I', _ins(0, 'li', 'v0', -22)) in code_a and
              struct.pack('<I', _ins(0, 'li', 'v0', -74)) in code_a)

        # the CONTRACT gate (round 4, report §36.7): every ABI constant the
        # store decodes must equal the header's compile-time value - the
        # test parses dpsmod_fir_abi.h ITSELF (independent of the patcher's
        # own parse; the 592 CRC-span slip was a hand-constant drifting
        # from this exact header, and nothing tied the emitted bytes back
        # to it).
        def _hdr_val(name):
            h = os.path.join(os.path.dirname(os.path.abspath(v13.__file__)),
                             'libdpsmod', 'dpsmod_fir_abi.h')
            m = re.search(r'#define\s+%s\s+(0x[0-9A-Fa-f]+|[0-9]+)' % name,
                          open(h, encoding='utf-8').read())
            return int(m.group(1), 0)
        h_req, h_s1, h_s2 = (_hdr_val('DPSMOD_FIR_REQ_SIZE'),
                             _hdr_val('DPSMOD_FIR_STAGE1_WORDS'),
                             _hdr_val('DPSMOD_FIR_STAGE2_WORDS'))
        h_payload = (h_s1 + h_s2) * 4
        h_header = h_req - h_payload
        h_magic = _hdr_val('DPSMOD_FIR_MAGIC')
        check("FIR_KTXN step3: CONTRACT - the store checks the header's "
              "req_size (%d), stage1 (%d) and stage2 (%d) word counts" %
              (h_req, h_s1, h_s2),
              struct.pack('<I', _ins(0, 'li', 'v0', h_req)) in code_a and
              struct.pack('<I', _ins(0, 'li', 'v1', h_s1)) in code_a and
              struct.pack('<I', _ins(0, 'li', 'v1', h_s2)) in code_a)
        check("FIR_KTXN step3: CONTRACT - the crc covers exactly the header's "
              "payload span (%d = (stage1+stage2)*4) from record+%d, and the "
              "592-byte slip is gone" % (h_payload, h_header),
              struct.pack('<I', _ins(0, 'li', 't3', h_payload)) in code_a and
              struct.pack('<I', _ins(0, 'addiu', 't2', 't2', h_header)) in code_a and
              struct.pack('<I', _ins(0, 'li', 't3', 592)) not in code_a and
              struct.pack('<I', _ins(0, 'li', 't3', h_payload - 1)) not in code_a and
              struct.pack('<I', _ins(0, 'li', 't3', h_payload + 1)) not in code_a)
        check("FIR_KTXN step3: CONTRACT - the copy moves exactly the "
              "header's word count (%d) and the success return is the "
              "whole record (%d)" % (h_s1 + h_s2, h_req),
              struct.pack('<I', _ins(0, 'li', 't4', h_s1 + h_s2)) in code_a and
              code_a.count(struct.pack('<I', _ins(0, 'li', 'v0', h_req))) == 2)


        # the state-tail stubs: unlock/gatestub decode as mutex traffic
        stubs = o3[st + 0x350 - BASE:st + 0x350 - BASE + 29 * 4]
        check("FIR_KTXN step3: the shared exit stub calls mutex_unlock on the "
              "state base",
              struct.pack('<I', _ins(0, 'jal', v13.FIR_K_MUTEX_UNLOCK)) in stubs and
              struct.pack('<I', _ins(0, 'lui', 'a0', 0x803E)) in stubs and
              struct.pack('<I', _ins(0, 'addiu', 'a0', 'a0', 0x430)) in stubs)
        # the RETURN-VALUE PRESERVATION gate (round 4, report §36.7): the
        # stub must spill v0 - the fenced function's return value -
        # across the mutex_unlock call.  The 3.10.14 unlock fastpath
        # returns with v0 = old_count+1 = 1; the un-spilled stub made
        # set_es9038_test report ONE byte consumed, every userspace
        # writer retried the remainder one byte at a time, and the
        # re-parsed "13 0xC0" landed the composed byte in reserved reg 3
        # (the 208 one-channel toggle artifact).  The entry fences spill
        # their args around the LOCK; this is the same caller-saved rule
        # on the way out - asserted word-exact:
        stub_w = [struct.unpack_from('<I', stubs, 4 * i)[0] for i in range(12)]
        exp_w = [_ins(0, 'addiu', 'sp', 'sp', -8),
                 _ins(0, 'sw', 'ra', 4, 'sp'),
                 _ins(0, 'sw', 'v0', 0, 'sp'),
                 _ins(0, 'lui', 'a0', 0x803E),
                 _ins(0, 'addiu', 'a0', 'a0', 0x430),
                 _ins(0, 'jal', v13.FIR_K_MUTEX_UNLOCK),
                 _ins(0, 'nop'),
                 _ins(0, 'lw', 'v0', 0, 'sp'),
                 _ins(0, 'lw', 'ra', 4, 'sp'),
                 _ins(0, 'addiu', 'sp', 'sp', 8),
                 _ins(0, 'jr', 'ra'),
                 _ins(0, 'nop')]
        check("FIR_KTXN step3: the exit stub spills + restores v0 (the "
              "return value) across mutex_unlock, word-exact",
              stub_w == exp_w)
        check("FIR_KTXN step3: gatestub writes the gate flag under the lock",
              struct.pack('<I', _ins(0, 'sw', 't0', -0x1B10, 't1')) in stubs and
              struct.pack('<I', _ins(0, 'jal', v13.FIR_K_MUTEX_LOCK)) in stubs)

        # the kernel's own stock-table copies (the REVERT source) == the
        # seeded tables
        check("FIR_KTXN step3: the state block carries the stock table copies",
              o3[st + 0x110 - BASE:st + 0x110 - BASE + 512] ==
              bytes(k3[0x8041d5a4 - BASE:0x8041d5a4 - BASE + 512]) and
              o3[st + 0x310 - BASE:st + 0x310 - BASE + 64] ==
              bytes(k3[0x8041d7b8 - BASE:0x8041d7b8 - BASE + 64]))

        # the mutex image: count 1 (the shipped kernel is 3.10.14 - the lock
        # fastpath is an atomic DECREMENT acquiring only when the old value
        # is >= 1, and __mutex_init writes 1; a zero count is LOCKED there),
        # wait_lock zero, the wait list self-linked
        check("FIR_KTXN step3: the mutex image is a valid unlocked mutex "
              "(count=1, the 3.10.14 decrement fastpath)",
              r3(st) == 1 and r3(st + 4) == 0 and
              r3(st + 8) == st + 8 and r3(st + 12) == st + 8)
        # the entry wraps spill their LIVE args around the mutex_lock call:
        # the fastpath happens to preserve them (ll/sc on v0/v1 only) but
        # the CONTENDED slowpath clobbers everything caller-saved.  Right-
        # sized per the stock bodies: es9038_pro_i2c_write consumes a0 only
        # (its a1/a2/a3 are each written before any read), while the test
        # store handler (dev, attr, buf, count) keeps all four args live.
        iw_save = b''.join(struct.pack('<I', _ins(0, 'sw', r, off, 'sp'))
                           for r, off in (('ra', 4), ('a0', 0)))
        iw_rest = b''.join(struct.pack('<I', _ins(0, 'lw', r, off, 'sp'))
                           for r, off in (('a0', 0), ('ra', 4)))
        te_save = b''.join(struct.pack('<I', _ins(0, 'sw', r, off, 'sp'))
                           for r, off in (('ra', 0x14), ('a0', 0x10),
                                          ('a1', 0xc), ('a2', 0x8),
                                          ('a3', 0x4)))
        te_rest = b''.join(struct.pack('<I', _ins(0, 'lw', r, off, 'sp'))
                           for r, off in (('a3', 0x4), ('a2', 0x8),
                                          ('a1', 0xc), ('a0', 0x10),
                                          ('ra', 0x14)))
        jal_lock = struct.pack('<I', _ins(0, 'jal', v13.FIR_K_MUTEX_LOCK))
        codeB = o3[0x803e0dc8 - BASE:0x803e0dc8 - BASE + 872]
        def spans_lock(save, rest):
            i, j = codeB.find(save), codeB.find(rest)
            return (i >= 0 and j >= 0 and i < j and
                    codeB.find(jal_lock, i, j) >= 0 and
                    codeB.count(save) == 1 and codeB.count(rest) == 1)
        check("FIR_KTXN step3: wrap_i2cw spills + reloads a0 (its only live "
              "arg) across the lock call",
              spans_lock(iw_save, iw_rest))
        check("FIR_KTXN step3: wrap_test spills + reloads all four args "
              "across the lock call",
              spans_lock(te_save, te_rest))

        # the composed-address audit (the round-3 boot-killer class,
        # dps_l2_report.md §36.5): the round-2 hook loaded its attr
        # pointers as lui 0x803E + a STATE-RELATIVE offset, composing
        # 0x803E0060 - zeroed kernel memory - and sysfs_create_file
        # dereferenced that at codec-probe time: the device boot-looped
        # while every instruction decoded exactly as written.  Only
        # COMPOSING the pairs exposes the class.  The patcher asserts it
        # at emit time (patch_kernel_v13._fir_compose_audit); this gate
        # re-derives it from the OUTPUT bytes, independently.
        KNOWN_C = set(v13._FIR_COMPOSE_KNOWN)   # ONE source (208_review
        # section 1.3): the known-set + the pair count used to be hand-
        # copied here and in the audit's E3/E4 gates - three copies that
        # had to move in lockstep with the emitted code
        from kernel_patch import compose_pairs as _cp
        comps = _cp(o3, ((v13.FIR_K_CODE_A, v13.FIR_K_CODE_A_LEN),
                         (v13.FIR_K_CODE_B, v13.FIR_K_CODE_B_LEN),
                         (v13.FIR_K_STATE + v13.FIR_K_OFF_TAILCODE,
                          v13.FIR_K_STATE_LEN - v13.FIR_K_OFF_TAILCODE)),
                   BASE)
        check("FIR_KTXN step3: every composed lui+addiu/ori/offset pair in "
              "the cave code lands in the state block or the known set "
              "(the round-3 composition gate)",
              len(comps) == v13.FIR_K_COMPOSE_N and
              all((st <= a < st + v13.FIR_K_OFF_TAILCODE) or a in KNOWN_C
                  for _va, a in comps))
        caddrs = [a for _va, a in comps]
        check("FIR_KTXN step3: the probe hook composes the REAL attr "
              "addresses in the state block (the round-2 boot killer)",
              (st + 0x60) in caddrs and (st + 0x70) in caddrs)
        check("FIR_KTXN step3: both register-cache compositions point at "
              "0x804ee430 (not one 0x10000 low, in code A and B)",
              caddrs.count(v13.FIR_K_CACHE) == 2)

        # a dirty state gap must fail validation (require_zero)
        k4 = bytearray(k3)
        struct.pack_into('<I', k4, v13.FIR_K_STATE + 1000 - BASE, 5)
        open(img, 'wb').write(wrap_uimage(k4))
        fps4 = PatchSet(kernel="synthetic-fir-ktxn-step3-bad", base=BASE)
        fps4.declare('FIR_KTXN', default_off=True)
        v13.fir_ktxn_declare(fps4, bytes(k4))
        v13.fir_ktxn_declare_step3(fps4, bytes(k4))
        try:
            fps4.apply(img, os.path.join(d, "fir4_out.bin"),
                       enable={'FIR_KTXN'})
            fail("a dirty state gap was accepted")
        except SystemExit as e:
            check("FIR_KTXN step3: a dirty state gap fails validation",
                  "range not zero" in str(e))

        # ---- FIR_KTXN C1 (--fir-ktxn-c1): the 11-clock lineage port ----
        # the C1 application (dps_l2_report.md §36.2) is a FRESH patch set
        # (the C1 lineage patched words the stock sanity anchors pin, so
        # the main flow refuses that kernel BY DESIGN) + an md5 pin on the
        # INPUT image.  Driven synthetically: the step-3-seeded image (the
        # full anchor set) with its own md5 monkey-patched into the pin,
        # run through v13.main_fir_ktxn_c1 itself (the real entry point,
        # not a re-driven descriptor) - the payload must equal the direct
        # group application byte-for-byte (the fresh-set path may not
        # drift from the proven one), and a wrong-md5 input must die.
        import hashlib as _hl
        c1_img = os.path.join(d, "c1_synth_uimage.bin")
        open(c1_img, 'wb').write(wrap_uimage(k3))
        real_pin = v13.C1S_UIMAGE_MD5
        v13.C1S_UIMAGE_MD5 = _hl.md5(open(c1_img, 'rb').read()).hexdigest()
        try:
            manc = v13.main_fir_ktxn_c1(c1_img, os.path.join(d, "c1_out.bin"))
        finally:
            v13.C1S_UIMAGE_MD5 = real_pin
        oc = open(os.path.join(d, "c1_out.bin.vmlinux"), 'rb').read()
        check("FIR_KTXN C1: the pinned-base application == the direct "
              "group application on the same image (the fresh patch set "
              "does not drift)",
              oc == o3)
        check("FIR_KTXN C1: the manifest reports ONLY the group",
              manc["groups"]["enabled"] == ["FIR_KTXN"] and
              manc["groups"]["disabled"] == [])
        # the md5 pin: any other base is refused before a word moves
        k_badpin = bytearray(k3)
        struct.pack_into('<I', k_badpin, v13.FIR_KTXN_STAGING + 4 - BASE, 7)
        open(c1_img, 'wb').write(wrap_uimage(k_badpin))
        try:
            v13.main_fir_ktxn_c1(c1_img, os.path.join(d, "c1_bad_out.bin"))
            fail("FIR_KTXN C1: a non-pinned base was accepted")
        except SystemExit as e:
            check("FIR_KTXN C1: a non-pinned base is refused (the md5 gate)",
                  "refuses the input" in str(e))
        check("FIR_KTXN C1: the refusal never touched the output",
              not os.path.exists(os.path.join(d, "c1_bad_out.bin")))

    print(f"== {fails} KERNEL PATCH CHECK(S) FAILED ==" if fails
          else "ALL KERNEL PATCH CHECKS PASSED")
    sys.exit(1 if fails else 0)

if __name__ == "__main__":
    main()
