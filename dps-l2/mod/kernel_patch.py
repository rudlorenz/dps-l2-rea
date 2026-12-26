#!/usr/bin/env python3
"""kernel_patch.py - the shared kernel-patch engine.

Declarative patch descriptors + ONE resolver/label assembler, shared by the
ES9038PRO driver patchers (today: patch_kernel_v13.py, the LIVE tool whose
byte-reproducibility is gated by tests/firmware_audit.sh section E; the
Phase-3 FIR_KTXN group extends it).  The engine provides:

  - the MIPS32 mini-assembler (I/br/regimm/J/move + ins) - ONE copy;
  - the label assembler (asm/asm_cat): ':label' targets, two-pass, and the
    concatenated multi-group cave layout (a disabled group shortens the
    program; labels of LATER groups stay resolvable);
  - group-tagged descriptors: words/anchors/data/zero-ranges recorded per
    feature group, so a group toggle drops its hooks, its cave program AND
    its anchors TOGETHER - a dangling branch cannot survive a toggle
    (the structural check below proves it);
  - validate-ALL-anchors-and-originals-BEFORE-any-write;
  - the uImage read/repack (gzip, CRC) with per-call timestamp policy;
  - the JSON patch manifest (kernel hashes, groups, table hashes).

The structural no-dangling-branch check: every patched word whose new value
is a J/JAL into the cave span of a DISABLED group fails the build.  (Label
references into disabled groups already fail at assembly time; this closes
the raw-address path.)

This module is a LIBRARY: importing it patches nothing.  A patcher declares
its kernel id, groups (in dependency order), the active group for each hunk
(ps.in_group), and calls ps.apply().

usage (see patch_kernel_v13.py):
    ps = PatchSet(kernel="...", base=0x80010000)
    ps.declare("NOS", requires=("IIRAPPLY",))
    ps.in_group("NOS"); ps.P(addr, orig, 'j', tgt)
"""
import gzip
import hashlib
import json
import struct
import sys
import time
import zlib

BASE = 0x80010000

R = dict(zero=0, at=1, v0=2, v1=3, a0=4, a1=5, a2=6, a3=7,
         t0=8, t1=9, t2=10, t3=11, t4=12, t5=13, t6=14, t7=15,
         s0=16, s1=17, s2=18, s3=19, s4=20, s5=21, s6=22, s7=23,
         t8=24, t9=25, k0=26, k1=27, gp=28, sp=29, fp=30, ra=31)

NOP = 0


def I(op, rs, rt, imm):
    return (op << 26) | (R[rs] << 21) | (R[rt] << 16) | (imm & 0xFFFF)


def br(op, rs, rt, pc, tgt):
    off = (tgt - (pc + 4)) >> 2
    assert -0x8000 <= off < 0x8000, f'branch at {pc:#x} -> {tgt:#x} out of range'
    return I(op, rs, rt, off)


def regimm(rt_code, rs, pc, tgt):
    off = (tgt - (pc + 4)) >> 2
    assert -0x8000 <= off < 0x8000, f'branch at {pc:#x} -> {tgt:#x} out of range'
    return (1 << 26) | (R[rs] << 21) | (rt_code << 16) | (off & 0xFFFF)


def J(op, tgt):
    return (op << 26) | ((tgt >> 2) & 0x3FFFFFF)


def move(rd, rs):
    return (R[rs] << 21) | (R[rd] << 11) | 0x21   # addu rd, rs, zero


def ins(pc, kind, *a):
    """the mini-assembler: one mnemonic family per kind, pc for branches."""
    if kind == 'lb':    rt, imm, rs = a; return I(0x20, rs, rt, imm)
    if kind == 'lbu':   rt, imm, rs = a; return I(0x24, rs, rt, imm)
    if kind == 'sb':    rt, imm, rs = a; return I(0x28, rs, rt, imm)
    if kind == 'lw':    rt, imm, rs = a; return I(0x23, rs, rt, imm)
    if kind == 'sw':    rt, imm, rs = a; return I(0x2B, rs, rt, imm)
    if kind == 'lui':   rt, imm = a;     return I(0x0F, 'zero', rt, imm)
    if kind == 'addiu': rt, rs, imm = a; return I(0x09, rs, rt, imm)
    if kind == 'andi':  rt, rs, imm = a; return I(0x0C, rs, rt, imm)
    if kind == 'ori':   rt, rs, imm = a; return I(0x0D, rs, rt, imm)
    if kind == 'li':    rt, imm = a;     return I(0x09, 'zero', rt, imm)
    if kind == 'sltiu': rt, rs, imm = a; return I(0x0B, rs, rt, imm)
    if kind == 'or':    rd, rs, rt = a;  return (R[rs] << 21) | (R[rt] << 16) | (R[rd] << 11) | 0x25
    if kind == 'xor':   rd, rs, rt = a;  return (R[rs] << 21) | (R[rt] << 16) | (R[rd] << 11) | 0x26
    if kind == 'xori':  rt, rs, imm = a; return I(0x0E, rs, rt, imm)
    if kind == 'addu':  rd, rs, rt = a;  return (R[rs] << 21) | (R[rt] << 16) | (R[rd] << 11) | 0x21
    if kind == 'subu':  rd, rs, rt = a;  return (R[rs] << 21) | (R[rt] << 16) | (R[rd] << 11) | 0x23
    if kind == 'sll':   rt, rd, sa = a;  return (R[rt] << 16) | (R[rd] << 11) | (sa << 6)
    if kind == 'srl':   rt, rd, sa = a;  return (R[rt] << 16) | (R[rd] << 11) | (sa << 6) | 0x02
    if kind == 'bne':   rs, rt, t = a;   return br(5, rs, rt, pc, t)
    if kind == 'bnez':  rs, t = a;       return br(5, rs, 'zero', pc, t)
    if kind == 'beqz':  rs, t = a;       return br(4, rs, 'zero', pc, t)
    if kind == 'beq':   rs, rt, t = a;   return br(4, rs, rt, pc, t)
    if kind == 'b':     (t,) = a;        return br(4, 'zero', 'zero', pc, t)
    if kind == 'bgez':  rs, t = a;       return regimm(1, rs, pc, t)
    if kind == 'bltz':  rs, t = a;       return regimm(0, rs, pc, t)
    if kind == 'blez':  rs, t = a;       return br(6, rs, 'zero', pc, t)
    if kind == 'jal':   (t,) = a;        return J(3, t)
    if kind == 'j':     (t,) = a;        return J(2, t)
    if kind == 'jr':    (rs,) = a;       return (R[rs] << 21) | 0x08
    if kind == 'move':  rd, rs = a;      return move(rd, rs)
    if kind == 'nop':   return NOP
    raise ValueError(kind)


def compose_pairs(k, regions, base):
    """decode a vmlinux image and return every composed address PAIR in
    the given regions - the lui+addiu/ori/xori/lw/sw/lb/lbu/sb forms -
    as (vaddr, composed_addr) tuples.

    The 208 round-2/3 boot killer class (dps_l2_report.md §36.5): every
    instruction decoded exactly as written, but a hand-split pair
    composed the wrong address (the probe hook's attr pointers missed
    the state-block base and landed on zeroed memory; the register-cache
    high half sat one 0x10000 low).  Byte-level decodes cannot see that
    - composing the pairs can.  The CALLER asserts the returned
    addresses against its known-good set."""
    out = []
    for lo, ln in regions:
        hi = {}                       # reg -> the pending lui high half
        for off in range(0, ln, 4):
            va = lo + off
            w = struct.unpack_from('<I', k, va - base)[0]
            op = w >> 26
            rt, rs = (w >> 16) & 31, (w >> 21) & 31
            if op == 0x0F:            # lui rt, imm
                hi[rt] = (w & 0xFFFF) << 16
                continue
            if rs in hi:
                imm = w & 0xFFFF
                if op in (0x09, 0x23, 0x2B, 0x20, 0x24, 0x28):
                    # addiu / base+offset: sign-extended
                    out.append((va, hi[rs] +
                                (imm - 0x10000 if imm & 0x8000 else imm)))
                elif op in (0x0D, 0x0E):      # ori / xori: zero-extended
                    out.append((va, (hi[rs] | imm) if op == 0x0D
                                else (hi[rs] ^ imm)))
            # only register-WRITING ops drop a pending high half (sw/sb
            # READ rt as the store source)
            if op == 0:                # R-type: rd is written
                rt = (w >> 11) & 31
            if (op in (0x09, 0x0C, 0x0D, 0x0E, 0x0B, 0x23, 0x20, 0x24)
                    or op == 0) and rt:
                hi.pop(rt, None)
    return out


class PatchSet:
    """Group-tagged declarative kernel patch set.

    Words/anchors/data are recorded against the ACTIVE group (in_group);
    group=None means unconditional (always verified/applied).  apply()
    selects the enabled subset, validates EVERYTHING (anchors, originals,
    zero ranges, cross-group jump targets), and only then writes.
    """

    def __init__(self, kernel="", base=BASE):
        self.kernel = kernel
        self.base = base
        self.order = []          # declared group names, dependency order
        self.requires = {}       # group -> required groups (must be enabled)
        self.default_off = set() # groups OFF unless explicitly enabled
        self.words = {}          # addr -> (group, orig, new)
        self.anchors = {}        # addr -> (group, expected word)
        self.zero_ranges = []    # (group, start, end_exclusive)
        self.blobs = []           # (group, addr, blob)
        self.spans = {}          # group -> (start, end) cave code span
        self._group = None       # the active group

    # ---------------- declaration ----------------

    def declare(self, name, requires=(), default_off=False):
        if name in self.order:
            raise ValueError(f"group {name} declared twice")
        self.order.append(name)
        self.requires[name] = tuple(requires)
        if default_off:
            self.default_off.add(name)

    def in_group(self, name=None):
        """set the active group for the following P/W/anchor/data calls."""
        if name is not None and name not in self.order:
            raise ValueError(f"group {name} was not declared")
        self._group = name

    # ---------------- accumulation (module-level hunk style) ----------------

    def P(self, addr, orig, *new):
        """patch one word; *new is a mini-assembler instruction at addr."""
        self._word(addr, orig, ins(addr, *new))

    def W(self, addr, orig, word):
        """patch one word; word is the raw replacement."""
        self._word(addr, orig, word)

    def _word(self, addr, orig, new):
        if addr in self.words:
            raise ValueError(f'{addr:#x} patched twice')
        self.words[addr] = (self._group, orig, new)

    def anchor(self, addr, word):
        """require word at addr BEFORE anything is written (stock sanity)."""
        self.anchors[addr] = (self._group, word)

    def require_zero(self, start, end):
        """require [start, end) to be all-zero before writing (cave padding)."""
        self.zero_ranges.append((self._group, start, end))

    def data(self, addr, blob):
        self.blobs.append((self._group, addr, blob))

    # ---------------- the label assembler ----------------

    @staticmethod
    def asm_cat(start, parts):
        """assemble a concatenation of (group, prog) parts starting at start.

        Two-pass: labels across ALL parts resolve (a group's program may
        branch into a LATER group's labels); disabled groups are simply
        absent from parts, so their code shortens the cave and their labels
        do not exist - a reference to one fails here, at assembly time.
        Returns (labels, spans) - spans: group -> (start, end_exclusive).
        """
        labels, spans, pc = {}, {}, start
        for group, prog in parts:
            s = pc
            for p in prog:
                if p[0].startswith(':'):
                    labels[p[0]] = pc
                else:
                    pc += 4
            spans[group] = (s, pc)
        return labels, spans

    def emit(self, labels, spans, start, parts):
        """record the assembled cave words (orig 0: the cave must be zero)."""
        pc = start
        for _group, prog in parts:
            for p in prog:
                if p[0].startswith(':'):
                    continue
                kind, *a = p
                a = [labels.get(x, x) if isinstance(x, str) else x for x in a]
                self.in_group(_group)
                self.P(pc, 0, kind, *a)
                pc += 4
        self.spans.update(spans)

    def asm(self, start, prog):
        """single-program convenience (one group, the active one)."""
        labels, spans = self.asm_cat(start, [(self._group, prog)])
        self.emit(labels, spans, start, [(self._group, prog)])
        return labels

    # ---------------- selection + validation + apply ----------------

    def select(self, disable=(), enable=None):
        """resolve the enabled group set (enable wins; requires enforced)."""
        if enable is not None:
            on = set(enable)
        else:
            on = set(self.order) - self.default_off - set(disable)
        for g in on:
            for req in self.requires.get(g, ()):
                if req not in on:
                    raise ValueError(f"group {g} requires {req} (not enabled)")
        return on

    def _sel(self, items, on):
        return [it for it in items if it[0] is None or it[0] in on]

    def validate(self, k, on):
        """ALL checks (anchors, originals, zero ranges, jump targets) before
        ANY write.  k: the decompressed kernel bytearray."""
        rd = lambda a: struct.unpack_from('<I', k, a - self.base)[0]

        def die(msg):
            sys.exit(f'kernel_patch: {msg} - not the expected {self.kernel} image?')

        for a, (g, w) in self.anchors.items():
            if g is not None and g not in on:
                continue
            if rd(a) != w:
                die(f'anchor mismatch at {a:#x}: {rd(a):#010x} != {w:#010x}')
        for g, start, end in self.zero_ranges:
            if g is not None and g not in on:
                continue
            for a in range(start, end, 4):
                if rd(a):
                    die(f'range not zero at {a:#x} (expected cave padding)')
        for a, (g, orig, _new) in self.words.items():
            if g is not None and g not in on:
                continue
            if orig is None:
                continue
            if rd(a) != orig:
                die(f'unexpected original at {a:#x}: {rd(a):#010x} != {orig:#010x}')
        # the structural no-dangling-branch check: a J/JAL word may not
        # target the cave span of a disabled group
        for a, (g, _orig, new) in self.words.items():
            if g is not None and g not in on:
                continue
            op = new >> 26
            if op not in (2, 3):
                continue
            tgt = ((new & 0x3FFFFFF) << 2) & ~0x3
            for span_g, (s, e) in self.spans.items():
                if span_g not in on and s <= tgt < e:
                    die(f'word at {a:#x} jumps into the DISABLED {span_g} '
                        f'cave span ({tgt:#x}) - a dangling branch')

    def apply(self, src, dst, disable=(), enable=None, ts=None,
              write_vmlinux=True, manifest_path=None, pre=None,
              extra_manifest=None):
        """read + validate + write.  ts=None stamps the current time (the
        uImage header is not reproducible; the .vmlinux payload is).
        pre=(raw, vmlinux_bytes): the caller already read and decompressed
        the source (e.g. a patcher extracting tables from the image it is
        about to patch) - the header/CRC checks still run on raw, the
        decompression is skipped.  extra_manifest: a dict merged into the
        JSON manifest (patcher-specific records, e.g. the FIR ABI)."""
        raw = open(src, 'rb').read() if pre is None else pre[0]
        hdr = raw[:64]
        (magic, _hcrc, _ts, size, load, ep, dcrc,
         os_, arch, typ, comp) = struct.unpack('>7I4B', hdr[:32])
        if magic != 0x27051956 or comp != 1:
            sys.exit(f'kernel_patch: {src} is not a gzip uImage')
        if zlib.crc32(raw[64:64 + size]) & 0xFFFFFFFF != dcrc:
            sys.exit(f'kernel_patch: {src} data CRC bad')
        if pre is not None:
            k = bytearray(pre[1])
        else:
            k = bytearray(zlib.decompressobj(31).decompress(raw[64:64 + size]))
        on = self.select(disable, enable)
        self.validate(k, on)

        n_words = 0
        for a, (g, _orig, new) in sorted(self.words.items()):
            if g is not None and g not in on:
                continue
            struct.pack_into('<I', k, a - self.base, new)
            n_words += 1
        blobs = []
        for g, a, blob in self.blobs:
            if g is not None and g not in on:
                continue
            k[a - self.base:a - self.base + len(blob)] = blob
            blobs.append((g, a, blob))

        comp_data = gzip.compress(bytes(k), compresslevel=9, mtime=0)
        hdr2 = bytearray(64)
        struct.pack_into('>7I4B', hdr2, 0, 0x27051956, 0,
                         int(time.time()) if ts is None else int(ts),
                         len(comp_data), load, ep,
                         zlib.crc32(comp_data) & 0xFFFFFFFF,
                         os_, arch, typ, comp)
        hdr2[32:64] = hdr[32:64]
        struct.pack_into('>I', hdr2, 4, zlib.crc32(bytes(hdr2)) & 0xFFFFFFFF)
        open(dst, 'wb').write(bytes(hdr2) + comp_data)
        if write_vmlinux:
            open(dst + '.vmlinux', 'wb').write(k)

        man = self.manifest(raw, k, comp_data, on, n_words, blobs)
        if extra_manifest:
            man.update(extra_manifest)
        if manifest_path:
            with open(manifest_path, 'w') as f:
                json.dump(man, f, indent=1, sort_keys=True)
                f.write('\n')
        return man

    def manifest(self, raw, k, comp_data, on, n_words, blobs):
        def sha(b):
            return hashlib.sha256(b).hexdigest()
        return {
            "schema": 1,
            "tool": "kernel_patch.py",
            "kernel": self.kernel,
            "groups": {
                "declared": list(self.order),
                "enabled": [g for g in self.order if g in on],
                "disabled": [g for g in self.order if g not in on],
                "requires": {g: list(r) for g, r in self.requires.items()},
            },
            "source_uimage_sha256": sha(raw),
            "patched_vmlinux_sha256": sha(bytes(k)),
            "patched_uimage_payload_sha256": sha(comp_data),
            "words_patched": n_words,
            "anchors_verified": len([1 for g, _ in self.anchors.values()
                                     if g is None or g in on]),
            "data": [{"group": g, "vaddr": f"{a:#x}", "len": len(b), "sha256": sha(b)}
                     for g, a, b in blobs],
            "cave_spans": {g: [f"{s:#x}", f"{e:#x}"] for g, (s, e) in self.spans.items()},
        }
