#!/usr/bin/env python3
"""
Patch the ES9038PRO codec driver inside the stock DPS-L2 V1.3 kernel
(UIMAGE.BIN from L2-V1.3/update.upt, build 2021-06-04, Linux-3.10.14 MIPS gzip).

Port of patch_kernel.py (V1.1 kernel) + patch_v13_iir.py.  The V1.3 driver code
is instruction-identical to V1.1 for everything touched here; only addresses
moved (driver +0x78..+0x3f8, i2c core +0x40, printk, end-of-text).  Every
patched word is checked against the expected V1.3 original first.

  0. IIR bandwidth back to 47.44k (V1.1 behaviour), see patch_v13_iir.py:
       reg-cache default reg7 0x42 -> 0x40, FIR-disable path ori 0x42 -> 0x40
  1. set_es9038_dsd_bandwidth(): reg12 = (reg12 & 0x0F) | 0x50 (was |= 0x50,
     DPLL serial bandwidth bits only ever grew)
  2. set_es9038_pcm_dsd_fmt(): DSD branch compared an uninitialised stack byte
     with 0x80 and could skip the DoP bypass write -> compare removed
  3. same function: reg 54 bits [6:0] are reserved (default 0x70); the driver
     wrote 0x00/0x80 -> read-modify-write of bit 7 only
  4. same function: i2c_smbus_write_i2c_block_data() returns 0 on success, the
     driver tested > 0 -> success test fixed
  6. volume/soft-mute ramp rate 2 -> 6 (resume after pause was faded in ~0.4 s)
  5. NOS as "ES9038_PRO Digital Filter" value 8 (8x zero-order hold from the
     programmable FIR: stage 1 = two equal taps, stage 2 = HiBy's 4-tap boxcar).
     Values 0..7 additionally write reg37 = 0 (built-in filter) so leaving NOS
     restores the selected built-in filter.

  settings_v1 (dps-l2-rea, see settings_v1_spec.md):
  5b. Digital Filter values 9..12 = the IIR bandwidth ({47.44, 50, 60, 70} kHz,
      iir_bw = (value-9)<<1); >= 13 ignored.
  0b. es9038_test raw writes to reg 7 AND reg 13 merge their own bit fields
      into the reg cache (reg 13: fold [7:5] jitter/thd/dither, keep [4:0]).
  8.  DPLL "Off": set_dpll_put accepts value 0 (sltiu v0,v0,0xf -> sltiu v0,s0,0x10).
  9.  A2l image defaults: reg12 cache 0xFA -> 0x1A (dpll_bw_serial 1),
      reg13 0xC0 -> 0xE0 (jitter eliminator on; dither/THD as HiBy shipped).
  10. 'ES9038_PRO Set Dpll' readback get: ucontrol->value[0] = the put's
      stored global @0x8058b568 (stock get was es9038_pro_dummy_get).

usage: patch_kernel_v13.py <V1.3 UIMAGE.BIN> <out UIMAGE.BIN> [--no-nos]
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
def J(op, pc, tgt):
    assert (pc + 4) >> 28 == tgt >> 28, 'j/jal outside the 256 MB segment'
    return (op << 26) | ((tgt >> 2) & 0x3FFFFFF)
def move(rd, rs):        return (R[rs] << 21) | (R[rd] << 11) | 0x21   # addu rd, rs, zero

def ins(pc, kind, *a):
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
    if kind == 'bne':   rs, rt, t = a;   return br(5, rs, rt, pc, t)
    if kind == 'bnez':  rs, t = a;       return br(5, rs, 'zero', pc, t)
    if kind == 'beqz':  rs, t = a;       return br(4, rs, 'zero', pc, t)
    if kind == 'b':     (t,) = a;        return br(4, 'zero', 'zero', pc, t)
    if kind == 'bgez':  rs, t = a;       return regimm(1, rs, pc, t)
    if kind == 'bltz':  rs, t = a;       return regimm(0, rs, pc, t)
    if kind == 'jal':   (t,) = a;        return J(3, pc, t)
    if kind == 'j':     (t,) = a;        return J(2, pc, t)
    if kind == 'move':  rd, rs = a;      return move(rd, rs)
    if kind == 'nop':   return 0
    if kind == 'beq':   rs, rt, t = a;   return br(4, rs, rt, pc, t)
    if kind == 'sll':   rt, rd, sa = a;  return (R[rt] << 16) | (R[rd] << 11) | (sa << 6)
    if kind == 'jr':    (rs,) = a;       return (R[rs] << 21) | 0x08
    raise ValueError(kind)

# ---- V1.3 addresses ------------------------------------------------------------
I2C_WRITE = 0x802E50CC   # i2c_smbus_write_i2c_block_data   (V1.1: 0x802e508c)
UDELAY    = 0x801E6BE0   # stock filter put calls it as f(1000) x200
VOL_A     = 0x8034B8D8   # set volume regs (255 = mute)       (V1.1: 0x8034b860)
VOL_B     = 0x8034B96C   #                                    (V1.1: 0x8034b8f4)
REG_WRITE = 0x8034B78C   # write cached register a0 to chip   (V1.1: 0x8034b714)
FIR_LOAD  = 0x8034C250   # load stage1 (128) + stage2 tables   (V1.1: 0x8034bebc)
FIR_EN    = 0x8034BEE8   # a0!=0: reg37=5 (prog_en|stage2_even) (V1.1: 0x8034bb58)
PUT_CHECK = 0x8034BC58   # filter put: beqz v0,exit  (value >= 8 -> ignore)
PUT_STOCK = 0x8034BC60   # filter put: beq s0,5 ...  (stock path for 0..7)
PUT_REG7  = 0x8034BCB8   # filter put: jal REG_WRITE (li a0,7 in delay slot)
PUT_AFTER = 0x8034BCC0   # filter put: after the reg7 write
PUT_EXIT  = 0x8034BCEC   # filter put: epilogue
STAGE1    = 0x8041D5A4   # HiBy custom stage-1 table (128 x int32), same as V1.1
CAVE      = 0x803D5BA0   # end-of-text padding 0x803d5b9c..0x803d6000 (after .notes
                         # build-id, before .rodata; no references into it)
CAVE_END  = 0x803D6000
CAVE_BUF  = 0x803D5F00   # 1-byte I2C buffer in the same padding (never the reg cache!)
REGCACHE  = 0x804EE430   # 24 x {u32 reg, u32 val}: regs 0..23 only

# (address, expected original word, new word)
PATCHES = []
def P(addr, orig, *new):
    PATCHES.append((addr, orig, ins(addr, *new)))
def W(addr, orig, word):
    PATCHES.append((addr, orig, word))

# ---- 0. IIR 47.44k -----------------------------------------------------------------
W(REGCACHE + 7 * 8 + 4, 0x00000042, 0x00000040)
W(0x8034BF44, 0x34420042, 0x34420040)          # FIR_EN(0): ori v0,v0,0x42 -> 0x40
# ---- 0b. runtime IIR (dps-l2-rea): keep the cache iir bits at stream starts ---------
W(0x8034BF40, 0x3042001D, 0x3042001F)          # andi v0,v0,0x1d -> 0x1f (V1.1's mask:
                                               # the per-stream reg7 rebuild now
                                               # PRESERVES iir_bw from the cache)

# ---- 8. dps-l2-rea settings_v1: DPLL "Off" (Set Dpll value 0) accepted --------------
# set_dpll_put range check: valid 1..15 -> 0..15.  The new form reads s0 directly,
# independent of the debug path's `v0 = value-1` (that word is a branch delay
# slot in the V1.1 driver - the patched word is not).  set_es9038_pcm_bandwidth
# writes reg12 = (reg12 & 0x0F) | (value << 4) for rates < 2.826 MHz (all PCM);
# DSD64+ keeps the driver's forced 0xE/0xF.
W(0x8034CD94, 0x2C42000F, 0x2E020010)   # sltiu v0,v0,0xf -> sltiu v0,s0,0x10

# ---- 9. dps-l2-rea settings_v1: A2l image defaults --------------------------------
# Cold-boot cache defaults (the probe writes them; the resume burst re-writes
# them).  reg 7 is already 0x40 (fix 0).  A2l = DPLL bandwidth 1, jitter
# eliminator ON, dither/THD as HiBy shipped (off) - the expA/C1-lineage values,
# chosen by ear (204 ships the stock 0xFA/0xC0).
W(REGCACHE + 12 * 8 + 4, 0x000000FA, 0x0000001A)   # reg12: dpll_bw_serial 15 -> 1
W(REGCACHE + 13 * 8 + 4, 0x000000C0, 0x000000E0)   # reg13: jitterelim_en=1 -> 0xE0

# ---- 6. faster soft-mute/volume ramp ---------------------------------------------
# reg6 = auto_deemph | deemph_bypass | deemph_sel | 1 | volume_rate[2:0];
# ramp = 2^volume_rate * FSR / 512 dB/s.  Stock 0x4a (rate 2): 344 dB/s @44.1k, i.e.
# ~0.37 s from mute (-127.5 dB) to 0 dB.  digital_mute(0) runs on every stream
# prepare (resume after pause, track start), so the start of the music was audibly
# faded in / cut off.  Rate 6: 5.5 kdB/s @44.1k -> ~23 ms (still a ramp, no click).
# Only written by the init loop from the cache (regs 1..23).
VOL_RATE = 6
W(REGCACHE + 6 * 8 + 4, 0x0000004A, 0x48 | VOL_RATE)

# ---- 2/3/4. set_es9038_pcm_dsd_fmt (V1.1 code + 0x3d4) -----------------------------
FMT_DONE = 0x8034CAA0    # lw ra,44(sp) ... return s0
FMT_ERR  = 0x8034CA3C    # lw v0,-19104(s1): debug-print path
# PCM branch: clear DoP bypass (bit 7) only
P(0x8034C9DC, 0x93A20010, 'lb',   'v0', 0x10, 'sp')
P(0x8034C9E0, 0x14400003, 'bgez', 'v0', FMT_DONE)       # bit7 already 0 -> done
P(0x8034C9E4, 0x8E44B564, 'move', 's0', 'zero')
P(0x8034C9E8, 0x1000002D, 'andi', 'v0', 'v0', 0x7F)
P(0x8034C9EC, 0x00008021, 'sb',   'v0', 0x10, 'sp')
P(0x8034C9F0, 0x24050036, 'lw',   'a0', -0x4A9C, 's2')  # i2c client
P(0x8034C9F4, 0x24060001, 'addiu','a1', 'zero', 0x36)
P(0x8034C9F8, 0x27A70010, 'addiu','a2', 'zero', 1)
P(0x8034C9FC, 0x0C0B9433, 'jal',  I2C_WRITE)
P(0x8034CA00, 0xA3A00010, 'addiu','a3', 'sp', 0x10)
P(0x8034CA04, 0x1C400026, 'beqz', 'v0', FMT_DONE)       # 0 == success
P(0x8034CA08, 0x00408021, 'move', 's0', 'v0')
P(0x8034CA0C, 0x1000000C, 'b',    FMT_ERR)
P(0x8034CA10, 0x8E22B560, 'nop')
# DSD branch
P(0x8034CA18, 0x10530021, 'nop')                        # drop uninitialised compare
P(0x8034CA54, 0x93A20010, 'lb',   'v0', 0x10, 'sp')
P(0x8034CA58, 0x1053FFE3, 'bltz', 'v0', FMT_DONE)       # bit7 already 1 -> done
P(0x8034CA5C, 0x8E44B564, 'move', 's0', 'zero')
P(0x8034CA60, 0x2402FF80, 'ori',  'v0', 'v0', 0x80)
P(0x8034CA64, 0x24050036, 'sb',   'v0', 0x10, 'sp')
P(0x8034CA68, 0x24060001, 'lw',   'a0', -0x4A9C, 's2')
P(0x8034CA6C, 0x27A70010, 'addiu','a1', 'zero', 0x36)
P(0x8034CA70, 0x0C0B9433, 'addiu','a2', 'zero', 1)
P(0x8034CA74, 0xA3A20010, 'jal',  I2C_WRITE)
P(0x8034CA78, 0x1C400009, 'addiu','a3', 'sp', 0x10)
P(0x8034CA7C, 0x00408021, 'beqz', 'v0', FMT_DONE)
P(0x8034CA80, 0x8E22B560, 'move', 's0', 'v0')
P(0x8034CA84, 0x10400007, 'lw',   'v0', -0x4AA0, 's1')  # debug flag
P(0x8034CA88, 0x8FBF002C, 'beqz', 'v0', FMT_DONE)
P(0x8034CA8C, 0x3C04804A, 'lui',  'a0', 0x804A)
P(0x8034CA90, 0x2484449C, 'addiu','a0', 'a0', 0x449C)   # "..._i2c_write2 %s err" (unchanged)

# ---- code cave ---------------------------------------------------------------------
def asm(start, prog):
    """prog: list of (':label',) or (kind, *args); branch targets may be ':label' names."""
    labels, pc = {}, start
    for p in prog:
        if p[0].startswith(':'): labels[p[0]] = pc
        else: pc += 4
    assert pc <= CAVE_BUF, 'cave code overlaps the I2C buffer'
    pc = start
    for p in prog:
        if p[0].startswith(':'): continue
        kind, *a = p
        a = [labels.get(x, x) if isinstance(x, str) else x for x in a]
        P(pc, 0, kind, *a)                              # cave must be zero
        pc += 4
    return labels

def delay200(tag):
    return [('li', 's0', 200), (tag,), ('jal', UDELAY), ('li', 'a0', 1000),
            ('addiu', 's0', 's0', -1), ('bnez', 's0', tag), ('nop',)]

FIX1 = [
    # ---- 1. DPLL serial bandwidth: v1 = reg12 cache value ----
    (':fix1',),
    ('andi', 'v1', 'v1', 0x0F),
    ('j', 0x8034CB68),                                  # sw v1,100(v0); write regs 1, 12
    ('ori', 'v1', 'v1', 0x50),
]
# ---- 5b. dps-l2-rea: Digital Filter values 9/10 = the IIR bandwidth -------
# value 9  -> reg7 cache = (cache & ~0x06) | 0x00  (47.44 kHz, V1.1 sound)
# value 10 -> reg7 cache = (cache & ~0x06) | 0x02  (50 kHz, stock V1.2+)
# The filter bits (and NOS/reg37 state) are left untouched.  v10.1 lesson:
# PUT_AFTER first runs its own ~201 ms delay and THEN restores both channel
# volumes from s1/s2, so this block must save both volumes from the driver
# cache and mute around the reg-7 write exactly like the stock put for 0..7.
# v10.1 jumped to PUT_AFTER with unloaded s1/s2 and wrote garbage as channel
# A's volume (chip + cache, persistent until reboot).  /data/mod/iir is
# written userspace-side by the row click, so label and boot re-apply agree.
IIRAPPLY = [
    # ---- 5b. dps-l2-rea settings_v1: Digital Filter values 9..12 = IIR bw ----
    # 9..12 -> iir_bw = (value-9)<<1 -> {0,2,4,6} -> {47.44, 50, 60, 70} kHz
    # (@44.1k family; corners scale xfs/44100).  >= 13 -> ignore (stock
    # behaviour).  v0 is dead at both put exits (the epilogue does
    # `move v0,zero` @0x8034bcfc), so the beqz delay slot may clobber v1.
    # Label name :iir9 kept - the NOS block branches here.
    (':iir9',),
    ('sltiu', 'v0', 's0', 13),
    ('beqz',  'v0', ':exit'),
    ('addiu', 'v1', 's0', -9),                  # delay slot: v1 = value-9
    ('sll',   'v1', 'v1', 1),                   # v1 = (value-9)<<1
    ('j',     ':iir_do'),
    ('nop',),
    (':iir_do',),
    ('lui',  'a0', 0x804f),
    ('addiu','a0', 'a0', -0x1bd0),              # a0 = REGCACHE (0x804ee430)
    ('lw',   's1', 0x84, 'a0'),                 # save vol B (stock: s1 = cache[0x84])
    ('lw',   's2', 0x8c, 'a0'),                 # save vol A (stock: s2 = cache[0x8c])
    ('lw',   'v0', 0x3c, 'a0'),                 # v0 = cached reg 7
    ('andi', 'v0', 'v0', 0xF9),                 # keep shape + mute + reserved
    ('or',   'v0', 'v0', 'v1'),                 # fold in the iir bits
    ('sw',   'v0', 0x3c, 'a0'),                 # store back into the cache
    ('jal',  VOL_A), ('li', 'a0', 255),         # mute A (as the stock put)
    ('jal',  VOL_B), ('li', 'a0', 255),         # mute B
    *delay200(':d3'),                           # ~200 ms settle (as the stock put)
    ('jal',  REG_WRITE), ('li', 'a0', 7),       # write cache slot 7 to chip
    ('j',    PUT_AFTER), ('nop',),              # stock: 201 ms + VOL_A(s2)/VOL_B(s1) + exit
]
NOS = [
    # ---- every Digital Filter put jumps here (s0 = value, v0 = 5 from delay slot) ----
    (':entry',),
    ('sltiu', 'v0', 's0', 8),
    ('beqz', 'v0', ':nos'),
    ('li', 'v0', 5),                                    # restore stock v0 (delay slot)
    ('j', PUT_STOCK), ('nop',),                         # 0..7 -> stock path
    (':nos',),
    ('li', 'v0', 8),
    ('bne', 's0', 'v0', ':iir9'), ('nop',),             # 9/10 -> IIR apply, rest -> ignore
    ('lui', 'v0', 0x804F), ('addiu', 'v0', 'v0', -7120),
    ('lw', 's1', 132, 'v0'), ('lw', 's2', 140, 'v0'),   # save volumes (as stock)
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
    # ---- values 0..7: write reg37 = 0 (built-in filter), then reg7 as stock ----
    (':off',),
    ('lui', 'a3', CAVE_BUF >> 16), ('addiu', 'a3', 'a3', CAVE_BUF & 0xFFFF),
    ('sb', 'zero', 0, 'a3'),
    ('lui', 'v0', 0x8059), ('lw', 'a0', -19100, 'v0'),  # i2c client
    ('li', 'a1', 37),
    ('jal', I2C_WRITE), ('li', 'a2', 1),
    ('jal', REG_WRITE), ('li', 'a0', 7),
    ('j', PUT_AFTER), ('nop',),
]
NOS_STAGE1 = [0] * 128
NOS_STAGE1[26] = NOS_STAGE1[27] = 0x7FFFFFFF            # two equal taps -> 2x hold

# ---- 0b (cont.): es9038_test raw writes to reg 7 AND reg 13 merge their own bits ----
# (dps-l2-rea settings_v1: the reg-7 fold extended to reg 13.)
# entered at the handler's write path (0x8034b704 -> j :merge; the delay slot at
# 0x8034b708, lbu a1,0x10(sp) = the reg index, executes before the cave body).
# reg 7:  merged = (cache[7]  & ~0x06) | (byte & 0x06)   - iir_bw only (unchanged)
# reg 13: merged = (cache[13] & ~0xE0) | (byte & 0xE0)    - jitter/thd/dither bits,
#         cache [4:0] (reserved) preserved.  The fold takes the byte's [7:5]
#         verbatim, so writers must send the full desired pattern.
# anything else: passes through untouched (stock raw write).
# The cache slot and the i2c buffer byte are rewritten, then we fall back into
# the stock jal I2C_WRITE flow.  Resume-safe: the resume burst re-writes the cache.
MERGE13 = [
    (':merge',),
    ('lw',    'a0', -0x4A9C, 's1'),     # replay the stock 0x8034b704 client load, which the
                                        # j :merge entry patch destroyed - v10.1 called
                                        # I2C_WRITE with a garbage client here and the boot
                                        # reapply thread died (i2c TXABRT_ADDR_NOACK spam)
    ('lui',   'v1', 0x804f),
    ('addiu', 'v1', 'v1', -0x1bd0),     # v1 = REGCACHE (0x804ee430)
    ('li',    'v0', 7),
    ('beq',   'a1', 'v0', ':m7'),       # a1 = reg index (delay slot runs either way)
    ('li',    'v0', 13),
    ('bne',   'a1', 'v0', ':merge_out'),   # neither 7 nor 13: untouched pass-through
    ('nop',),
    ('lw',    'a2', 0x6c, 'v1'),        # a2 = cached reg 13 (slot 13 val @0x804ee49c)
    ('lbu',   'v0', 0x11, 'sp'),        # the written byte
    ('andi',  'v0', 'v0', 0xE0),        # its jitter/thd/dither bits
    ('andi',  'a2', 'a2', 0x1F),        # keep the cache's reserved [4:0]
    ('or',    'a2', 'a2', 'v0'),        # merged value
    ('sw',    'a2', 0x6c, 'v1'),        # store into the cache slot
    ('sb',    'a2', 0x11, 'sp'),        # and into the i2c buffer byte
    ('j',     ':merge_out'),
    ('nop',),
    (':m7',),
    ('lw',    'a2', 0x3c, 'v1'),        # a2 = cached reg 7 (slot 7 val @0x804ee46c)
    ('lbu',   'v0', 0x11, 'sp'),
    ('andi',  'v0', 'v0', 0x06),        # its iir_bw bits
    ('andi',  'a2', 'a2', 0xF9),        # keep shape + mute + reserved
    ('or',    'a2', 'a2', 'v0'),
    ('sw',    'a2', 0x3c, 'v1'),
    ('sb',    'a2', 0x11, 'sp'),
    (':merge_out',),
    ('addiu', 'a2', 'zero', 1),         # replay 0x8034b70c (write length)
    ('j',     0x8034B710),              # back to jal I2C_WRITE + delay
    ('nop',),
]

# ---- 10. dps-l2-rea settings_v1: 'ES9038_PRO Set Dpll' readback get ----------------
# The put stores every value to the global @0x8058b568; the stock get is
# es9038_pro_dummy_get.  This stub copies the stored value into
# ucontrol->value[0] (+0x48, exactly what both puts read), so
# `amixer cget name='ES9038_PRO Set Dpll'` reports the true last-set value.
DPLL_GET = [
    (':dpll_get',),
    ('lui',   'v0', 0x8059),
    ('lw',    'v0', -0x4A98, 'v0'),      # [0x8058b568]: the put's stored value
    ('sw',    'v0', 0x48, 'a1'),         # ucontrol value at +0x48
    ('move',  'v0', 'zero'),             # success
    ('jr',    'ra'),
    ('nop',),
]

# ---- 7. dps-l2-rea v13: HBC2500 clock-lane proof (--hbc2500-proof) ---------------
# The V1.3 kernel carries BOTH companion-clock drivers and picks at the
# first stream: hbc2500_enable (0x80353c2c) runs a 3-attempt
# hbc3000_program_ram (0x803531f0) loop - program_ram JTAG-reads the chip
# ID and compares against 0x900281b at 0x8035324c, then uploads + verifies
# the chip firmware ('user code ok:a66c').  Forcing the HBC2500 lane =
# make the ID check always fail (exactly the HBC2500-only-unit path), and
# patch the all-3-failed exit of hbc2500_enable (0x80353db8..0x80353dc0)
# to skip the final pdata->callback(0) power-down so the companion rail
# stays up and the 2500 keeps clocking.  The hbc3k_enabled state byte
# (0x8058b844) stays 0, so suspend/resume no-op as on 2500-only hardware.
def hbc2500_proof():
    W(0x8035324C, 0x12020005, 0)            # beq s0,v0,+5 -> nop: the ID check never passes
    W(0x80353DB8, 0x8C990008, 0x00004421)   # lw t9,8(a0) -> move v0,zero (return 0)
    W(0x80353DBC, 0x00002821, 0x00000000)   # move a1,zero -> nop
    W(0x80353DC0, 0x03200008, 0x03E00008)   # jr t9 -> jr ra (sp-restore delay slot kept)

ANCHORS = {
    PUT_CHECK:  0x10400024,   # beqz v0, 0x8034bcec
    PUT_REG7:   0x0C0D2DE3,   # jal  0x8034b78c
    0x8034BC54: 0x2E020008,   # sltiu v0,s0,8
    0x8034CB30: 0x1000000D,   # b 0x8034cb68
    0x8034CB34: 0x34630050,   # ori v1,v1,0x50   (the unmasked OR)
    0x8034CB68: 0xAC430064,   # sw v1,100(v0)
    0x8034BF40: 0x3042001D,   # andi v0,v0,0x1d  (FIR_EN(0) path)
    0x8034C2F0: 0x080D2E5B,   # j VOL_B inside FIR helpers (layout check)
    REGCACHE + 7 * 8: 7,      # reg index 7
    REGCACHE + 6 * 8: 6,      # reg index 6
    STAGE1 + 27 * 4: 1528253521,   # HiBy stage-1 peak tap [27]
    0x8041D7E8: 2009763072,   # stage-2 c12 (4x boxcar)
    CAVE - 4: 0,              # padding starts at 0x803d5b9c
    CAVE_BUF: 0,
    0x8034B708: 0x93A50010,   # es9038_test write path: lbu a1,0x10(sp) (kept delay)
    0x8034B70C: 0x24060001,   # es9038_test write path: addiu a2,zero,1 (replayed in cave)
    0x8034B710: 0x0C0B9433,   # es9038_test write path: jal I2C_WRITE (merge returns here)
    0x8034B714: 0x27A70011,   # es9038_test write path: a3 = sp+0x11 (the buffer byte)
    0x8034CD94: 0x2C42000F,   # set_dpll_put: sltiu v0,v0,0xf (the DPLL range check)
    0x8041D994: 0x8034B318,   # Set Dpll kcontrol .get = es9038_pro_dummy_get
    0x80353D94: 0x1622000C,   # hbc2500_enable: bne s1,v0,+12 (layout check)
    0x80353DC4: 0x27BD0030,   # hbc2500_enable: addiu sp,sp,0x30 (the kept jr delay slot)
}

def build(nos):
    prog = FIX1 + (NOS if nos else []) + MERGE13 + IIRAPPLY + DPLL_GET
    L = asm(CAVE, prog)
    P(0x8034CB30, 0x1000000D, 'j', L[':fix1'])
    P(0x8034CB34, 0x34630050, 'nop')
    P(0x8034B704, 0x8E24B564, 'j', L[':merge'])     # reg-7/reg-13 merge (delay slot
    data = []                                        # keeps the lbu a1 = the reg index)
    W(0x8041D994, 0x8034B318, L[':dpll_get'])        # Set Dpll get: dummy -> readback
    if nos:
        P(PUT_CHECK, 0x10400024, 'j', L[':entry'])      # delay slot li v0,5 kept
        P(PUT_REG7,  0x0C0D2DE3, 'j', L[':off'])        # delay slot li a0,7 kept
        data.append((STAGE1, struct.pack('<128i', *NOS_STAGE1)))
    return data

def main(src, dst, nos=True):
    raw = open(src, 'rb').read()
    hdr = raw[:64]
    magic, hcrc, ts, size, load, ep, dcrc, os_, arch, typ, comp = struct.unpack('>7I4B', hdr[:32])
    assert magic == 0x27051956 and comp == 1, 'not a gzip uImage'
    assert zlib.crc32(raw[64:64 + size]) & 0xFFFFFFFF == dcrc, 'input data CRC bad'
    k = bytearray(zlib.decompressobj(31).decompress(raw[64:64 + size]))
    rd = lambda a: struct.unpack_from('<I', k, a - BASE)[0]

    for a, w in ANCHORS.items():
        if rd(a) != w:
            sys.exit(f'anchor mismatch at {a:#x}: {rd(a):#010x} != {w:#010x} - not the stock V1.3 kernel?')
    for a in range(CAVE - 4, CAVE_END, 4):
        if rd(a): sys.exit(f'cave not empty at {a:#x}')
    data = build(nos)
    seen = set()
    for a, orig, new in PATCHES:
        assert a not in seen, f'{a:#x} patched twice'
        seen.add(a)
        if rd(a) != orig:
            sys.exit(f'unexpected original at {a:#x}: {rd(a):#010x} != {orig:#010x}')
    for a, orig, new in PATCHES:
        struct.pack_into('<I', k, a - BASE, new)
    for a, blob in data:
        k[a - BASE:a - BASE + len(blob)] = blob

    comp_data = gzip.compress(bytes(k), compresslevel=9, mtime=0)
    hdr2 = bytearray(64)
    struct.pack_into('>7I4B', hdr2, 0, 0x27051956, 0, int(time.time()), len(comp_data),
                     load, ep, zlib.crc32(comp_data) & 0xFFFFFFFF, os_, arch, typ, comp)
    hdr2[32:64] = hdr[32:64]
    struct.pack_into('>I', hdr2, 4, zlib.crc32(bytes(hdr2)) & 0xFFFFFFFF)
    open(dst, 'wb').write(bytes(hdr2) + comp_data)
    open(dst + '.vmlinux', 'wb').write(k)
    print(f'patched {len(PATCHES)} words{" + NOS stage-1 table" if data else ""}; '
          f'uImage {len(raw)} -> {64 + len(comp_data)} bytes')

if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if '--hbc2500-proof' in sys.argv:
        hbc2500_proof()
    main(args[0], args[1], nos='--no-nos' not in sys.argv)
