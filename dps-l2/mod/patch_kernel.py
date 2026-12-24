#!/usr/bin/env python3
"""
Patch the ES9038PRO codec driver inside the DPS-L2 (HiBy X30 platform) kernel.

*** 207: this V1.1 patcher is EXPLICITLY UNSUPPORTED for the
*** settings_v1 stack and is RETIRED from the release flow - the ES9038
*** patcher of record is patch_kernel_v13.py (the shared engine +
*** descriptors).  Its only caller is the deprecated build_all.sh; the
*** V1.1-clock kernels ship through the C1 chain (build_c1_upt.py ->
*** build_c1s_upt.py, byte-pinned by firmware_audit E2), which does NOT
*** route through this file.  The settings_v1 hunks (the reg-7/13 merge,
*** the IIR bandwidth cave, the DPLL-Off range, the A2l image defaults)
*** exist ONLY as V1.3 descriptors and were never silently backported
*** here - porting them is dead work for a dead kernel line.  Kept for
*** history/probing a bare V1.1 image; do not build releases with it.

Input : UIMAGE.BIN extracted from customupdate.upt (Linux-3.10.14, MIPS, gzip)
Output: patched UIMAGE.BIN (same load/entry address, rebuilt CRCs)

Fixes (all addresses are kernel virtual addresses, image base 0x80010000):

 1. set_es9038_dsd_bandwidth(): PCM path did `reg12 |= 0x50` without clearing
    dpll_bw_serial[7:4] first (datasheet reg 12).  Any previous serial bandwidth
    (e.g. from the manual DPLL control, or a prior DSD->PCM switch) is OR-ed in,
    so the DPLL bandwidth only ever grows.  Now: reg12 = (reg12 & 0x0F) | 0x50.

 2. set_es9038_pcm_dsd_fmt(), DSD branch: compared an *uninitialised* stack
    byte with 0x80 before reading reg 54 – depending on stack garbage the DoP
    bypass write was skipped completely.  Compare removed.

 3. set_es9038_pcm_dsd_fmt(): reg 54 [7]=DoP Bypass, [6:0] reserved, default
    0xF0 (datasheet p.36).  The driver wrote 0x00 / 0x80, wiping the reserved
    bits.  Now read-modify-write on bit 7 only.

 4. set_es9038_pcm_dsd_fmt(): i2c_smbus_write_i2c_block_data() returns 0 on
    success, but the driver tested `> 0`, so every successful write was treated
    as an error (and the error code was returned as 0 on real failures).
    Now `== 0` is success.

 5. NOS (non-oversampling) mode as "ES9038_PRO Digital Filter" value 8
    (the mixer already allows 0..15; the stock put handler ignored >= 8).
    NOS = 8x zero-order hold built from the chip's programmable FIR:
      stage 1 (2x): two equal taps 1.0          -> each sample repeated 2x
      stage 2 (4x): HiBy's existing table c12=c13 with stage2_even (cosine
                    symmetric, 28 taps) is already a 4-tap boxcar -> 4x hold
    HiBy's unused custom stage-1 table (driver "FIR Filter" control, never used
    by hiby_player) is replaced with the NOS taps.  Value 8: mute, load tables
    (0x8034bebc), reg37 = prog_en|stage2_even (0x8034bb58(1)), unmute.
    Values 0..7 additionally write reg37 = 0 so leaving NOS restores the
    built-in filters.  Code lives in end-of-.text padding at 0x803d5560.
"""
import struct, sys, zlib, gzip, time

BASE = 0x80010000

R = dict(zero=0, at=1, v0=2, v1=3, a0=4, a1=5, a2=6, a3=7, t0=8,
         s0=16, s1=17, s2=18, s3=19, sp=29, ra=31)

def I(op, rs, rt, imm):  return (op << 26) | (R[rs] << 21) | (R[rt] << 16) | (imm & 0xFFFF)
def br(op, rs, rt, pc, tgt):
    off = (tgt - (pc + 4)) >> 2
    assert -0x8000 <= off < 0x8000, f'branch at {pc:#x} -> {tgt:#x} out of range'
    return I(op, rs, rt, off)
def regimm(rt_code, rs, pc, tgt):
    off = (tgt - (pc + 4)) >> 2
    assert -0x8000 <= off < 0x8000, f'branch at {pc:#x} -> {tgt:#x} out of range'
    return (1 << 26) | (R[rs] << 21) | (rt_code << 16) | (off & 0xFFFF)
def J(op, tgt):          return (op << 26) | ((tgt >> 2) & 0x3FFFFFF)
def move(rd, rs):        return (R[rs] << 21) | (R[rd] << 11) | 0x21   # addu rd, rs, zero
NOP = 0
I2C_WRITE = 0x802E508C   # i2c_smbus_write_i2c_block_data

def ins(pc, kind, *a):
    if kind == 'lb':    rt, imm, rs = a; return I(0x20, rs, rt, imm)
    if kind == 'sb':    rt, imm, rs = a; return I(0x28, rs, rt, imm)
    if kind == 'lw':    rt, imm, rs = a; return I(0x23, rs, rt, imm)
    if kind == 'lui':   rt, imm = a;     return I(0x0F, 'zero', rt, imm)
    if kind == 'addiu': rt, rs, imm = a; return I(0x09, rs, rt, imm)
    if kind == 'andi':  rt, rs, imm = a; return I(0x0C, rs, rt, imm)
    if kind == 'ori':   rt, rs, imm = a; return I(0x0D, rs, rt, imm)
    if kind == 'sw':    rt, imm, rs = a; return I(0x2B, rs, rt, imm)
    if kind == 'li':    rt, imm = a;     return I(0x09, 'zero', rt, imm)
    if kind == 'sltiu': rt, rs, imm = a; return I(0x0B, rs, rt, imm)
    if kind == 'bne':   rs, rt, t = a;   return br(5, rs, rt, pc, t)
    if kind == 'bnez':  rs, t = a;       return br(5, rs, 'zero', pc, t)
    if kind == 'beqz':  rs, t = a;       return br(4, rs, 'zero', pc, t)
    if kind == 'b':     (t,) = a;        return br(4, 'zero', 'zero', pc, t)
    if kind == 'bgez':  rs, t = a;       return regimm(1, rs, pc, t)
    if kind == 'bltz':  rs, t = a;       return regimm(0, rs, pc, t)
    if kind == 'jal':   (t,) = a;        return J(3, t)
    if kind == 'j':     (t,) = a;        return J(2, t)
    if kind == 'move':  rd, rs = a;      return move(rd, rs)
    if kind == 'nop':   return NOP
    raise ValueError(kind)

# (address, expected original word or None, new instruction)
PATCHES = []
def P(addr, orig, *new):
    PATCHES.append((addr, orig, ins(addr, *new)))

# ---- 1. DPLL serial bandwidth mask (code cave in alignment padding) ----------
P(0x8034c738, None, 'j', 0x8034cc54)
P(0x8034c73c, None, 'nop')
P(0x8034cc54, 0,    'andi', 'v1', 'v1', 0x0F)
P(0x8034cc58, 0,    'j', 0x8034c770)
P(0x8034cc5c, 0,    'ori', 'v1', 'v1', 0x50)

# ---- 2/3/4. set_es9038_pcm_dsd_fmt, PCM branch (enable DoP decoder) ---------
P(0x8034c608, None, 'lb',   'v0', 0x10, 'sp')
P(0x8034c60c, None, 'bgez', 'v0', 0x8034c6cc)       # bit7 already 0 -> done
P(0x8034c610, None, 'move', 's0', 'zero')
P(0x8034c614, None, 'andi', 'v0', 'v0', 0x7F)       # clear DoP bypass only
P(0x8034c618, None, 'sb',   'v0', 0x10, 'sp')
P(0x8034c61c, None, 'lw',   'a0', -0x4a9c, 's2')
P(0x8034c620, None, 'addiu','a1', 'zero', 0x36)
P(0x8034c624, None, 'addiu','a2', 'zero', 1)
P(0x8034c628, None, 'jal',  I2C_WRITE)
P(0x8034c62c, None, 'addiu','a3', 'sp', 0x10)
P(0x8034c630, None, 'beqz', 'v0', 0x8034c6cc)       # 0 == success
P(0x8034c634, None, 'move', 's0', 'v0')
P(0x8034c638, None, 'b',    0x8034c668)             # error -> debug print
P(0x8034c63c, None, 'nop')
# DSD branch
P(0x8034c644, None, 'nop')                          # drop uninitialised compare
P(0x8034c680, None, 'lb',   'v0', 0x10, 'sp')
P(0x8034c684, None, 'bltz', 'v0', 0x8034c6cc)       # bit7 already 1 -> done
P(0x8034c688, None, 'move', 's0', 'zero')
P(0x8034c68c, None, 'ori',  'v0', 'v0', 0x80)       # set DoP bypass only
P(0x8034c690, None, 'sb',   'v0', 0x10, 'sp')
P(0x8034c694, None, 'lw',   'a0', -0x4a9c, 's2')
P(0x8034c698, None, 'addiu','a1', 'zero', 0x36)
P(0x8034c69c, None, 'addiu','a2', 'zero', 1)
P(0x8034c6a0, None, 'jal',  I2C_WRITE)
P(0x8034c6a4, None, 'addiu','a3', 'sp', 0x10)
P(0x8034c6a8, None, 'beqz', 'v0', 0x8034c6cc)
P(0x8034c6ac, None, 'move', 's0', 'v0')
P(0x8034c6b0, None, 'lw',   'v0', -0x4aa0, 's1')
P(0x8034c6b4, None, 'beqz', 'v0', 0x8034c6cc)
P(0x8034c6b8, None, 'lui',  'a0', 0x804a)
P(0x8034c6bc, None, 'addiu','a0', 'a0', 0x4350)     # "(DEBUG)..._i2c_write2 %s err"

# ---- 5. NOS mode (Digital Filter = 8) -----------------------------------------
N_FIXES = len(PATCHES)          # patches before this point = fixes 1-4 only
UDELAY    = 0x801e6be0   # called as f(1000) x200 by the stock handler (~200 ms)
VOL_A     = 0x8034b860   # set volume regs 17/19/21/23 (255 = mute)
VOL_B     = 0x8034b8f4   # set volume regs 16/18/20/22
REG_WRITE = 0x8034b714   # write cached register a0 to the chip
FIR_LOAD  = 0x8034bebc   # load stage1 (128) + stage2 (16) coefficient tables
FIR_EN    = 0x8034bb58   # a0!=0: reg37=5 (prog_en|stage2_even); a0==0: reg37=0
PUT_EXIT  = 0x8034bac0
CAVE      = 0x803d5560   # end-of-.text padding (0x803d555c..0x803d6000, unreferenced)
STAGE1    = 0x8041d5a4   # HiBy custom stage-1 table (128 x int32)
CAVE_BUF  = 0x803d5f00   # scratch byte in the same padding (unreferenced, zero)
REGCACHE_END = 0x804ee4f0  # driver reg cache = 24 x {u32 reg, u32 val}; never touch beyond
assert CAVE_BUF & 0x8000 == 0

def asm(start, prog):
    """prog: list of (':label',) or (kind, *args); branch targets may be ':label' names."""
    labels, pc = {}, start
    for p in prog:
        if p[0].startswith(':'): labels[p[0]] = pc
        else: pc += 4
    pc = start
    for p in prog:
        if p[0].startswith(':'): continue
        kind, *a = p
        a = [labels.get(x, x) if isinstance(x, str) else x for x in a]
        P(pc, 0, kind, *a)
        pc += 4
    return labels

def delay200(tag):
    return [('li', 's0', 200), (tag,), ('jal', UDELAY), ('li', 'a0', 1000),
            ('addiu', 's0', 's0', -1), ('bnez', 's0', tag), ('nop',)]

L = asm(CAVE, [
    # --- every Digital Filter put jumps here (s0 = value, v0 = 5 from delay slot) ---
    (':entry',),
    ('sltiu', 'v0', 's0', 8),
    ('beqz', 'v0', ':nos'),
    ('li', 'v0', 5),                                        # restore stock v0 (delay slot)
    ('j', 0x8034ba34), ('nop',),                            # 0..7 -> stock path
    (':nos',),
    ('li', 'v0', 8),
    ('bne', 's0', 'v0', ':exit'), ('nop',),                 # 9..15 -> ignore
    ('lui', 'v0', 0x804f), ('addiu', 'v0', 'v0', -7120),
    ('lw', 's1', 132, 'v0'), ('lw', 's2', 140, 'v0'),       # save volumes
    ('jal', VOL_A), ('li', 'a0', 255),
    ('jal', VOL_B), ('li', 'a0', 255),
    *delay200(':d1'),
    ('jal', FIR_LOAD), ('nop',),
    ('jal', FIR_EN), ('li', 'a0', 1),
    *delay200(':d2'),
    ('jal', VOL_A), ('move', 'a0', 's2'),
    ('jal', VOL_B), ('move', 'a0', 's1'),
    (':exit',),
    ('j', PUT_EXIT), ('nop',),
    # --- values 0..7: write reg37 = 0 (built-in filter) then reg7 as stock ---
    (':off',),
    # 1-byte I2C buffer in unreferenced cave padding.  NOT the reg cache: it only
    # covers regs 0..23 (0x804ee430..0x804ee4ef); "slot 37" is inside the live
    # i2c_driver struct -> corrupted a kernel pointer -> crash/bootloop (v1 bug).
    ('lui', 'a3', CAVE_BUF >> 16), ('addiu', 'a3', 'a3', CAVE_BUF & 0xFFFF),
    ('sb', 'zero', 0, 'a3'),
    ('lui', 'v0', 0x8059), ('lw', 'a0', -19100, 'v0'),      # i2c client
    ('li', 'a1', 37),
    ('jal', I2C_WRITE), ('li', 'a2', 1),
    ('jal', REG_WRITE), ('li', 'a0', 7),
    ('j', 0x8034ba94), ('nop',),
])
P(0x8034ba2c, None, 'j', L[':entry'])                       # was: beqz v0,exit (delay slot li v0,5 kept)
P(0x8034ba8c, None, 'j', L[':off'])                         # was: jal REG_WRITE (delay slot li a0,7 kept)

# NOS stage-1 taps (two equal taps ~1.0 -> 2x hold); stage 2 table unchanged
NOS_STAGE1 = [0] * 128
NOS_STAGE1[26] = NOS_STAGE1[27] = 0x7FFFFFFF
DATA = [(STAGE1, struct.pack('<128i', *NOS_STAGE1))]

# Sanity anchors: bytes that must be present before patching (verifies image)
ANCHORS = {
    0x8034ba2c: 0x10400024,   # beqz v0, 0x8034bac0  (Digital Filter >= 8 -> ignore)
    0x8034ba8c: 0x0c0d2dc5,   # jal 0x8034b714
    0x8041d610: 1528253521,   # HiBy stage-1 peak tap [27]
    0x8041d7e8: 2009763072,   # stage-2 c12 (4x boxcar)
    0x8034c73c: 0x34630050,   # ori v1, v1, 0x50   (the buggy unmasked OR)
    0x8034c644: 0x10530021,   # beq v0, s3, ...    (uninitialised compare)
    0x8034c6c0: 0x3c058042,   # lui a1, 0x8042     (kept, used by both error paths)
}

def main(src, dst):
    raw = open(src, 'rb').read()
    hdr = bytearray(raw[:64])
    magic, hcrc, ts, size, load, ep, dcrc, os_, arch, typ, comp = struct.unpack('>7I4B', hdr[:32])
    assert magic == 0x27051956 and comp == 1, 'not a gzip uImage'
    name = hdr[32:64]
    k = bytearray(zlib.decompressobj(31).decompress(raw[64:64 + size]))

    for a, w in ANCHORS.items():
        got = struct.unpack_from('<I', k, a - BASE)[0]
        if got != w:
            sys.exit(f'anchor mismatch at {a:#x}: {got:#010x} != {w:#010x} – wrong kernel?')
    for a, orig, new in PATCHES:
        o = a - BASE
        if orig is not None:
            got = struct.unpack_from('<I', k, o)[0]
            if got != orig:
                sys.exit(f'unexpected original at {a:#x}: {got:#010x}')
        struct.pack_into('<I', k, o, new)
    for a, blob in DATA:
        k[a - BASE:a - BASE + len(blob)] = blob

    comp_data = gzip.compress(bytes(k), compresslevel=9, mtime=0)
    hdr2 = bytearray(64)
    struct.pack_into('>7I4B', hdr2, 0, 0x27051956, 0, int(time.time()), len(comp_data),
                     load, ep, zlib.crc32(comp_data) & 0xFFFFFFFF, os_, arch, typ, comp)
    hdr2[32:64] = name
    struct.pack_into('>I', hdr2, 4, zlib.crc32(bytes(hdr2)) & 0xFFFFFFFF)
    open(dst, 'wb').write(bytes(hdr2) + comp_data)
    open(dst + '.vmlinux', 'wb').write(k)
    print(f'patched {len(PATCHES)} words; uImage {len(raw)} -> {64 + len(comp_data)} bytes')

if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if '--no-nos' in sys.argv:          # fixes 1-4 only
        del PATCHES[N_FIXES:]
        DATA.clear()
        for a in (0x8034ba2c, 0x8034ba8c, 0x8041d610, 0x8041d7e8): ANCHORS.pop(a)
    main(args[0], args[1])
