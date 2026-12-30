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
import struct, sys

# ---------------------------------------------------------------------------
# The FIR ABI contract, parsed from the ONE header the userspace backend
# also compiles against (libdpsmod/dpsmod_fir_abi.h) - the emitted kernel
# constants are DERIVED from it, never hand-typed.  Round 4 (report
# §36.7): the store hand-coded the CRC span as 592 = 600-8 against an
# 8-byte header that never existed (the real prologue is 24 bytes), so
# every apply died -EBADMSG; the battery now decodes the emitted store
# and asserts every constant against this same parse (the contract gate).
import os as _os, re as _re

def _fir_abi_parse():
    hdr = _os.path.join(_os.path.dirname(_os.path.abspath(__file__)),
                        'libdpsmod', 'dpsmod_fir_abi.h')
    txt = open(hdr, encoding='utf-8').read()
    def u(name):
        m = _re.search(r'#define\s+%s\s+(0x[0-9A-Fa-f]+|[0-9]+)' % name, txt)
        if not m:
            sys.exit('patch_kernel_v13: %s is missing from '
                     'dpsmod_fir_abi.h - the ABI contract is unreadable' % name)
        return int(m.group(1), 0)
    a = dict(magic=u('DPSMOD_FIR_MAGIC'), abi=u('DPSMOD_FIR_ABI'),
             s1w=u('DPSMOD_FIR_STAGE1_WORDS'),
             s2w=u('DPSMOD_FIR_STAGE2_WORDS'),
             f_apply=u('DPSMOD_FIR_F_APPLY'),
             f_revert=u('DPSMOD_FIR_F_REVERT'),
             req_size=u('DPSMOD_FIR_REQ_SIZE'))
    a['payload'] = (a['s1w'] + a['s2w']) * 4      # the crc/copy span (576)
    a['header'] = a['req_size'] - a['payload']    # the 7-field prologue (24)
    if a['header'] != 24:
        sys.exit('patch_kernel_v13: dpsmod_fir_abi.h is not the 7-field '
                 'prologue + two arrays (header=%d) - refusing to emit '
                 'against an unknown layout' % a['header'])
    # the magic and the abi|flags<<16 words are emitted as lui+addiu pairs;
    # addiu sign-extends, so the low half must stay clear of 0x8000
    for k, v in (('magic', a['magic']),
                 ('apply', a['abi'] | (a['f_apply'] << 16)),
                 ('revert', a['abi'] | (a['f_revert'] << 16))):
        hi, lo = divmod(v, 0x10000)
        if lo >= 0x8000:
            sys.exit('patch_kernel_v13: the %s value 0x%08X cannot be '
                     'composed as lui+addiu (low half sign-extends)' % (k, v))
        a[k + '_hi'], a[k + '_lo'] = hi, lo
    return a

FIR_ABIC = _fir_abi_parse()

# 207: the MIPS32 mini-assembler, the label assembler, the
# group model and the verify-then-write kernel I/O live in the SHARED
# engine (kernel_patch.py) - one copy for every ES9038PRO driver patcher;
# the Phase-3 FIR_KTXN group extends this descriptor set.  The hunks and
# the cave programs below are UNCHANGED - only the scaffolding moved.
from kernel_patch import PatchSet

BASE = 0x80010000

# the declarative patch set: every hunk/program below is tagged with its
# feature group; a group toggle drops its words, anchors and cave span
# TOGETHER (no dangling branch can survive - the engine checks it).
ps = PatchSet(kernel='Ingenic X1000 ES9038PRO driver, DPS-L2 V1.3 kernel '
                     '(L2-V1.3/update.upt 2021-06-04, Linux-3.10.14 MIPS gzip)',
              base=BASE)
ps.declare('IIR_47K')                                   # fix 0 (+0b word)
ps.declare('SETTINGS_V1')                               # fixes 8/9 (DPLL Off, A2l defaults)
ps.declare('VOL_RAMP')                                  # fix 6
ps.declare('DSD_FMT')                                   # fixes 2/3/4
ps.declare('FIX1')                                      # fix 1 (DPLL serial bandwidth)
ps.declare('MERGE13')                                   # 0b (the reg-7/13 merge cave)
ps.declare('IIRAPPLY')                                  # 5b (Digital Filter 9..12 = IIR bw)
ps.declare('DPLL_GET')                                  # 10 (Set Dpll readback)
ps.declare('NOS', requires=('IIRAPPLY',))               # 5 (the NOS entry branches :iir9)
ps.declare('FIR_KTXN', default_off=True)                # 7b (Phase 3 §5 step 2, the
                                                        # staging-buffer prototype;
                                                        # --fir-ktxn enables)
ps.declare('HBC2500_PROOF', default_off=True)           # 7 (probe-only, never a release group)
P = ps.P
W = ps.W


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

# the hunks: each section sets its group first (ps.in_group); P/W record
# against it.  group=None (the default) = unconditional - used for the
# always-verified stock anchors below.

# ---- 0. IIR 47.44k -----------------------------------------------------------------
ps.in_group('IIR_47K')   # fix 0 (+ the 0b stream-start preserve word)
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
ps.in_group('SETTINGS_V1')   # fix 8: DPLL "Off"
W(0x8034CD94, 0x2C42000F, 0x2E020010)   # sltiu v0,v0,0xf -> sltiu v0,s0,0x10

# ---- 9. dps-l2-rea settings_v1: A2l image defaults --------------------------------
# Cold-boot cache defaults (the probe writes them; the resume burst re-writes
# them).  reg 7 is already 0x40 (fix 0).  A2l = DPLL bandwidth 1, jitter
# eliminator ON, dither/THD as HiBy shipped (off) - the expA/C1-lineage values,
# chosen by ear (204 ships the stock 0xFA/0xC0).
ps.in_group('SETTINGS_V1')   # fix 9: the A2l image defaults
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
ps.in_group('VOL_RAMP')   # fix 6: the faster soft-mute/volume ramp
W(REGCACHE + 6 * 8 + 4, 0x0000004A, 0x48 | VOL_RATE)

# ---- 2/3/4. set_es9038_pcm_dsd_fmt (V1.1 code + 0x3d4) -----------------------------
FMT_DONE = 0x8034CAA0    # lw ra,44(sp) ... return s0
FMT_ERR  = 0x8034CA3C    # lw v0,-19104(s1): debug-print path
# PCM branch: clear DoP bypass (bit 7) only
ps.in_group('DSD_FMT')   # fixes 2/3/4: set_es9038_pcm_dsd_fmt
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
# the label assembler + the cave emitter live in the engine (kernel_patch.py):
# asm_cat() resolves labels across ALL enabled parts (NOS branches into
# IIRAPPLY's :iir9), emit() records the words against each part's group.
# The CAVE_BUF overlap assert moved to build() (it knows the total span).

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
    ps.in_group('HBC2500_PROOF')   # default_off; --hbc2500-proof enables it
    W(0x8035324C, 0x12020005, 0)            # beq s0,v0,+5 -> nop: the ID check never passes
    W(0x80353DB8, 0x8C990008, 0x00004421)   # lw t9,8(a0) -> move v0,zero (return 0)
    W(0x80353DBC, 0x00002821, 0x00000000)   # move a1,zero -> nop
    W(0x80353DC0, 0x03200008, 0x03E00008)   # jr t9 -> jr ra (sp-restore delay slot kept)
    ps.in_group(None)

# ---- 7b. FIR_KTXN (step 2, the staging-buffer prototype) ----------------
# default_off: the full/shipped build is byte-identical; --fir-ktxn emits
# the prototype group.  §33.2 (report): repointing both FIR loaders' in-
# body lui+addiu at a kernel staging buffer is FOUR patch words - no cave;
# §27.3 (report): the 0x80410274 gap (664 B, verified all-zero in BOTH
# shipped kernels) hosts the block.  The staging copy carries the STOCK
# table values, so the loaders read the same coefficients from the staging
# home - BEHAVIOR-NEUTRAL.  The step-2 device milestone (a) stays
# OPEN: confirm the region is writable under the kernel's own mapping
# before the step-3 sysfs apply builds on it.
FIR_KTXN_ABI      = FIR_ABIC['abi']
FIR_KTXN_STAGING  = 0x80410274     # §27.3 gap; 576 B tables + 88 B reserved
FIR_KTXN_GAP_LEN  = 664            #   for the step-3 mutex/status state
FIR_S1_STOCK      = 0x8041d5a4     # stock stage-1 rodata table (128 words)
FIR_S2_STOCK      = 0x8041d7b8     # stock stage-2 rodata table (16 words)
FIR_S1_LOAD_LUI   = 0x8034bfe8     # lui   s4, 0x8042   (stage-1 loader)
FIR_S1_LOAD_ADDIU = 0x8034bff4     # addiu s4, s4, -0x2a5c
FIR_S2_LOAD_LUI   = 0x8034c13c     # lui   s4, 0x8042   (stage-2 loader)
FIR_S2_LOAD_ADDIU = 0x8034c148     # addiu s4, s4, -0x2848

def fir_ktxn_declare(target, k):
    """declare the staging-buffer prototype against `target` (a PatchSet),
    reading the STOCK tables from the decompressed kernel `k`.  Standalone
    on purpose: the wall's synthetic battery drives it with a fake image
    (tests/kernel_patch_check.py), the real patcher with the live kernel.
    Returns the extra-manifest record (the FIR ABI + the staging hashes)."""
    s1 = bytes(k[FIR_S1_STOCK - BASE:FIR_S1_STOCK - BASE + 128 * 4])
    s2 = bytes(k[FIR_S2_STOCK - BASE:FIR_S2_STOCK - BASE + 16 * 4])
    assert len(s1) == 512 and len(s2) == 64, 'the FIR tables did not read whole'
    # the complete-footprint assert (the step-2 milestone (b)): the
    # tables must fit the gap with the mutex/status slack still reserved
    assert 512 + 64 <= FIR_KTXN_GAP_LEN - 88, 'the staging block overruns the gap'
    # the lui+addiu composition must land EXACTLY on the staging home,
    # with a positive addiu half (no sign-extension surprises)
    s1_lo, s2_lo = FIR_KTXN_STAGING & 0xFFFF, (FIR_KTXN_STAGING + 512) & 0xFFFF
    assert FIR_KTXN_STAGING >> 16 == 0x8041 and s1_lo < 0x8000 and s2_lo < 0x8000
    assert ((FIR_KTXN_STAGING >> 16) << 16) | s1_lo == FIR_KTXN_STAGING
    assert ((FIR_KTXN_STAGING >> 16) << 16) | s2_lo == FIR_KTXN_STAGING + 512
    target.in_group('FIR_KTXN')
    target.require_zero(FIR_KTXN_STAGING, FIR_KTXN_STAGING + FIR_KTXN_GAP_LEN)
    target.data(FIR_KTXN_STAGING, s1)
    target.data(FIR_KTXN_STAGING + 512, s2)
    # the four repoint words - the §33.2 decode, anchored on the stock words
    target.P(FIR_S1_LOAD_LUI,   0x3c148042, 'lui',   's4', 0x8041)
    target.P(FIR_S1_LOAD_ADDIU, 0x2694d5a4, 'addiu', 's4', 's4', s1_lo)
    target.P(FIR_S2_LOAD_LUI,   0x3c148042, 'lui',   's4', 0x8041)
    target.P(FIR_S2_LOAD_ADDIU, 0x2694d7b8, 'addiu', 's4', 's4', s2_lo)
    target.in_group(None)
    import hashlib
    return {
        'fir_ktxn': {
            'abi': FIR_KTXN_ABI,
            'staging_vaddr': f'{FIR_KTXN_STAGING:#x}',
            'stage1_staging_vaddr': f'{FIR_KTXN_STAGING:#x}',
            'stage2_staging_vaddr': f'{FIR_KTXN_STAGING + 512:#x}',
            'stage1_sha256': hashlib.sha256(s1).hexdigest(),
            'stage2_sha256': hashlib.sha256(s2).hexdigest(),
            'loader_repoints': [f'{a:#x}' for a in (FIR_S1_LOAD_LUI,
                                                    FIR_S1_LOAD_ADDIU,
                                                    FIR_S2_LOAD_LUI,
                                                    FIR_S2_LOAD_ADDIU)],
        },
    }

# ---- 7b step 3 (Phase 3 §5 step 3): the kernel FIR ABI, assembled ---------
# The sysfs apply/status pair + the §33.3 driver mutex, all in descriptor
# form.  Every address below is verified stock V1.3 evidence (kallsyms map
# dps-l2/mod/V1.3_kallsyms.txt + the 2026-12-22 disassembly pass recorded in
# the report §33.5):
#   - the probe calls sysfs_create_file TWICE (0x8034b4d4 / 0x8034b4f0), the
#     stock attrs (device_attribute, 16-B stride: name/mode/show/store) at
#     0x804ee670; our probe hook retargets the FIRST call (kobj passes
#     through in a0);
#   - es9038_pro_i2c_write (0x8034b78c) and set_es9038_test (0x8034b51c)
#     are SINGLE-EXIT functions - bounded entry/exit fences; every external
#     control into i2c_write is a call to its entry (verified: no shared
#     tails), so the fence funnels every .put's chip write;
#   - the cache-gate flag (0x804ee4f0, 1 = writes flow) is written ONLY by
#     set_es9038_pro_operateable (0x8034c26c) whose ONLY callers are FOUR
#     jal sites (snd_probe's error path, es9038pro_initial, snd_output_put
#     x2).  The lock/unlock pairing is NOT lexical (the output-0 switch
#     path and the error path return with the gate CLEAR), so the gate can
#     NEVER be a lock - fir_store CHECKS it under the driver mutex (an
#     output-switch choreography in flight = -EBUSY, userspace retries per
#     the §5 budget) and the four setter calls take the mutex briefly so a
#     clear can never land mid-transaction;
#   - Audio_FIR_Init (0x8034c250) = stage1+stage2 tail chain; the loaders
#     (0x8034bfa4/0x8034c0f8) call the RAW i2c helper (0x802e50cc) directly,
#     NOT the fenced i2c_write - our store can call them under the mutex
#     with zero recursion;
#   - Audio_FIR_Filter_Switch (0x8034bee8): arg!=0 = ENGAGE (cache[7]&0x1f,
#     reg37<-5), arg==0 = DISENGAGE ((cache[7]&0x1d)|0x42, reg37<-0); its
#     reg-7 write goes through the GATED i2c_write, so the fir_filter_put
#     fence (0x8034bf8c) INLINES the body with the raw helper - one lock,
#     zero recursion;
#   - es9038_pro_i2c_read (0x8034bd84): (reg, byte*) -> the live chip
#     read-back for the status (the kernel-side replacement of the mod's
#     dmesg verify); it takes no lock and is not fenced (read-only paths).
# LOCK ORDERING (§33.3): card control mutex -> driver mutex, never the
# reverse.  Every fenced site runs under the card mutex (ALSAC .puts,
# snd_output_put) or lock-free (sysfs) - nothing acquires the card mutex
# while holding the driver mutex.
# V1.3 ONLY: the 11-kernel/C1 variant needs its own address table (its
# driver cluster sits at different addresses, e.g. i2c_write 0x8034b714).
FIR_K_MUTEX_INIT   = 0x8005A120   # __mutex_init(lock, name, key)
FIR_K_MUTEX_LOCK   = 0x803CF4EC   # mutex_lock(lock)
FIR_K_MUTEX_UNLOCK = 0x803CF300   # mutex_unlock(lock)
FIR_K_SYSFS_CREATE = 0x801231D0   # sysfs_create_file(kobj, attr)
FIR_K_SNPRINTF     = 0x801E64B4   # snprintf(buf, size, fmt, ...)
FIR_K_MSLEEP       = 0x80045174   # msleep(ms)
FIR_K_I2C_WRAW     = 0x802E50CC   # i2c_smbus_write_i2c_block_data(c, reg, len, buf)
FIR_K_I2C_READ     = 0x8034BD84   # es9038_pro_i2c_read(reg, byte*)
FIR_K_STAGE1       = 0x8034BFA4   # Audio_Filter_stage1 (reads the staging home)
FIR_K_STAGE2       = 0x8034C0F8   # Audio_Filter_stage2
FIR_K_CACHE        = 0x804EE430   # the register cache: entry = 8 B, val at +4
FIR_K_GATE         = 0x804EE4F0   # the cache-gate flag (1 = writes flow)
FIR_K_CODEC        = 0x8058B564   # the i2c client pointer word
FIR_K_STATE        = 0x803E0430   # §27.3 gap: 1020 B (state block)
FIR_K_STATE_LEN    = 1020
FIR_K_CODE_B       = 0x803E0DC8   # §27.3 gap: 872 B (show/hook/wrappers)
FIR_K_CODE_B_LEN   = 872
FIR_K_CODE_A       = 0x803FF934   # §27.3 gap: 1020 B (the store handler)
FIR_K_CODE_A_LEN   = 1020
FIR_K_TEST_ENTRY   = 0x8034B51C   # set_es9038_test: addiu sp,sp,-0x28
FIR_K_TEST_EXIT    = 0x8034B784   # ... the single jr ra (delay: addiu sp,0x28)
FIR_K_W_ENTRY      = 0x8034B78C   # es9038_pro_i2c_write: lui v0,0x804f
FIR_K_W_EXIT       = 0x8034B828   # ... the single jr ra (delay: addiu sp,0x20)
FIR_K_PROBE_JAL    = 0x8034B4D4   # the probe's 1st jal sysfs_create_file
FIR_K_SWITCH_JAL   = 0x8034BF8C   # fir_filter_put's jal Audio_FIR_Filter_Switch
FIR_K_GATE_CALLS   = (0x8035531C, 0x80355B4C, 0x80355C48, 0x80355EBC)
FIR_K_ST_TEST      = 0x8034B524   # set_es9038_test +8  (the wrapper resume)
FIR_K_ST_IW        = 0x8034B794   # i2c_write +8          (the wrapper resume)
# the state block layout (relative to FIR_K_STATE):
FIR_K_OFF_MUTEX    = 0x00   # 16 B: count / wait_lock / wait_list
FIR_K_OFF_ABI      = 0x20
FIR_K_OFF_ACTIVE   = 0x24
FIR_K_OFF_PERSON    = 0x28
FIR_K_OFF_REG37     = 0x2C
FIR_K_OFF_TCRC      = 0x30
FIR_K_OFF_ERR       = 0x34
FIR_K_OFF_VOLR      = 0x38
FIR_K_OFF_GEN       = 0x3C
FIR_K_OFF_SAVED     = 0x40   # u32[8]: the volume save area
FIR_K_OFF_ATTR_A    = 0x60   # struct device_attribute (16 B): fir_apply
FIR_K_OFF_ATTR_S    = 0x70   # ... fir_status
FIR_K_OFF_NAMES     = 0x80   # "fir_apply\0" / "fir_status\0"
FIR_K_OFF_FMT       = 0x98   # the 8 show format strings
FIR_K_OFF_STOCK1    = 0x110  # the kernel's stock stage-1 copy (REVERT source)
FIR_K_OFF_STOCK2    = 0x310  # ... stage-2
FIR_K_OFF_TAILCODE  = 0x350  # the two small stubs ride the blob's tail:
                             # 0x803e0780.., 172 B free before the gap end
FIR_K_FMTS = ('abi=%d\n', 'active=%d\n', 'personality_id=%d\n', 'reg37=%d\n',
              'table_crc=%u\n', 'last_error=%d\n', 'volumes_restored=%d\n',
              'generation=%d\n')
# (field offset, format-string offset) pairs, in show order
FIR_K_SHOW_FIELDS = ((FIR_K_OFF_ABI,    0x98), (FIR_K_OFF_ACTIVE, 0xA0),
                     (FIR_K_OFF_PERSON, 0xAB), (FIR_K_OFF_REG37,  0xBE),
                     (FIR_K_OFF_TCRC,   0xC8), (FIR_K_OFF_ERR,    0xD6),
                     (FIR_K_OFF_VOLR,   0xE5), (FIR_K_OFF_GEN,     0xFA))


def _fir_addr(rt, addr):
    """a lui+addiu pair composing the absolute `addr` (register rt).

    Round-3 rule (dps_l2_report.md §36.5): every absolute address the
    cave code loads goes through here - hand-split immediates are the
    class that killed the first two 208 flashes (the probe hook's attr
    pointers missed the +0x430 state base and landed on zeroed memory,
    and the register-cache high half split one 0x10000 low), and the
    emitted words are then audited by _fir_compose_audit, so a wrong
    composition can no longer ship."""
    hi, lo = addr >> 16, addr & 0xFFFF
    if lo & 0x8000:                # addiu sign-extends its immediate
        hi += 1
    assert 0 <= hi < 0x10000, f'{addr:#x} does not split into lui+addiu'
    return [('lui', rt, hi), ('addiu', rt, rt, lo)]


# the addresses the emitted cave code is ALLOWED to compose - everything
# else (an address outside the state block, a typo'd high half, a state
# offset used 0x803E0000-relative) is a boot-path or feature defect
_FIR_COMPOSE_KNOWN = frozenset({
    FIR_KTXN_STAGING,             # the staged FIR tables (the step-2 home)
    FIR_K_CACHE,                  # the register cache base
    FIR_K_GATE,                   # the cache-gate flag
    FIR_K_CODEC,                  # the i2c client pointer word
    0x44464952,                   # the store's record magic
    0x00010001, 0x00020001,       # the store's flag encodings
    0xEDB88320,                   # the crc32 reflected polynomial
})

# ONE canonical count of the composed lui+addiu/ori/offset pairs in the
# emitted step-3 cave code (208 round 4, the 208_review §1.3 finding:
# the count was hand-copied as a bare '== 36' in three gates, so adding
# one composed pair meant updating three literals in lockstep).  The
# emit-time audit asserts it, and the battery/audit decode the emitted
# bytes against THIS constant - never a hand copy.
FIR_K_COMPOSE_N = 36


def _fir_compose_audit(target):
    """walk the emitted step-3 CAVE CODE and assert every composed
    lui+addiu / lui+ori / lui+offset address lands in the known set
    (the state block or _FIR_COMPOSE_KNOWN).

    The round-2 boot killer was invisible to every byte-level decode:
    each instruction was exactly as written, but the PAIR composed the
    wrong address (attr pointers at 0x803e0060 instead of 0x803e0490 -
    sysfs_create_file then dereferenced zeroed memory at codec-probe
    time and the device boot-looped, dps_l2_report.md §36.5).  Only
    composing the pairs catches the class - so the patcher asserts it
    here at emit time, and tests/kernel_patch_check.py re-derives it
    from the OUTPUT bytes (the gate pair: source assert + decoded
    audit)."""
    npairs = 0
    for lo, ln in ((FIR_K_CODE_A, FIR_K_CODE_A_LEN),
                   (FIR_K_CODE_B, FIR_K_CODE_B_LEN),
                   (FIR_K_STATE + FIR_K_OFF_TAILCODE,
                    FIR_K_STATE_LEN - FIR_K_OFF_TAILCODE)):
        emitted = sorted(a for a in target.words if lo <= a < lo + ln)
        assert emitted, f'no cave words emitted in {lo:#x}..{lo+ln:#x}'
        hi = {}                       # reg -> the pending lui high half
        for va in emitted:
            w = target.words[va][2]
            op = w >> 26
            rt, rs = (w >> 16) & 31, (w >> 21) & 31
            if op == 0x0F:            # lui rt, imm
                hi[rt] = (w & 0xFFFF) << 16
                continue
            if rs in hi:
                imm = w & 0xFFFF
                if op == 0x09:        # addiu: sign-extended add
                    addr = hi[rs] + (imm - 0x10000 if imm & 0x8000 else imm)
                elif op == 0x0D:      # ori: zero-extended or
                    addr = hi[rs] | imm
                elif op == 0x0E:      # xori: zero-extended xor
                    addr = hi[rs] ^ imm
                elif op in (0x23, 0x2B, 0x20, 0x24, 0x28):
                    # lw/sw/lb/lbu/sb base+offset: sign-extended
                    addr = hi[rs] + (imm - 0x10000 if imm & 0x8000 else imm)
                else:
                    addr = None
                if addr is not None:
                    npairs += 1
                    good = (FIR_K_STATE <= addr <
                            FIR_K_STATE + FIR_K_OFF_TAILCODE) or \
                        addr in _FIR_COMPOSE_KNOWN
                    assert good, (f'cave code at {va:#x} composes '
                                  f'{addr:#x} - not a known-good address '
                                  f'(the state block is {FIR_K_STATE:#x}..'
                                  f'{FIR_K_STATE + FIR_K_OFF_TAILCODE:#x})')
            # the register no longer holds the bare high half - but only
            # if this instruction WRITES it (sw/sb read rt as the source
            # and must keep the tracking alive)
            if op == 0:               # R-type: rd is written
                rt = (w >> 11) & 31
            if op in (0x09, 0x0C, 0x0D, 0x0E, 0x0B, 0x23, 0x20, 0x24) or op == 0:
                if rt:
                    hi.pop(rt, None)
    assert npairs == FIR_K_COMPOSE_N, (
        f'the emitted cave code composes {npairs} pairs - FIR_K_COMPOSE_N '
        f'says {FIR_K_COMPOSE_N}; update the constant and re-run the '
        f'battery + audit composition gates - the count is ONE source '
        f'since round 4 (208_review section 1.3)')
    return npairs


def _fir_store_prog():
    return [
        # ssize_t fir_store(dev a0, attr a1, buf a2, count a3): the whole
        # record in ONE write (the stock set_es9038_test proves buf=a2 /
        # count=a3).  Validation failure = the WRITE fails (nothing ran);
        # a landed write's verdict is in fir_status.  s4 carries the decoded
        # flags (1 APPLY / 2 REVERT), s5 the i2c client, s6 the state base -
        # the delay slots fold the compare constants where they can.
        (':fir_store',),
        ('addiu', 'sp', 'sp', -0x40),
        ('sw', 'ra', 0x3c, 'sp'), ('sw', 's0', 0x38, 'sp'),
        ('sw', 's2', 0x30, 'sp'), ('sw', 's3', 0x2c, 'sp'),
        ('sw', 's4', 0x28, 'sp'), ('sw', 's5', 0x24, 'sp'),
        ('sw', 's6', 0x20, 'sp'),
        ('move', 's0', 'a2'),                  # the record (count is the
        ('lui', 's6', 0x803E),                 # ABI req_size, validated)
        ('addiu', 's6', 's6', 0x430),          # the state/mutex base
        ('li', 'v0', FIR_ABIC['req_size']),    # sizeof(struct dpsmod_fir_req)
        ('bne', 'a3', 'v0', ':einval'), ('nop',),
        ('lw', 'v1', 0, 's0'),                 # magic
        ('lui', 'v0', FIR_ABIC['magic_hi']),
        ('addiu', 'v0', 'v0', FIR_ABIC['magic_lo']),
        ('bne', 'v1', 'v0', ':einval'), ('nop',),
        ('lw', 'v1', 4, 's0'),                  # abi | flags<<16: both valid
        ('lui', 'v0', FIR_ABIC['apply_hi']),
        ('addiu', 'v0', 'v0', FIR_ABIC['apply_lo']),
        ('beq', 'v1', 'v0', ':is_apply'), ('li', 's4', 1),   # exactly the two
        ('lui', 'v0', FIR_ABIC['revert_hi']),
        ('addiu', 'v0', 'v0', FIR_ABIC['revert_lo']),
        ('beq', 'v1', 'v0', ':is_revert'), ('li', 's4', 2), # legal flag values
        ('b', ':einval'), ('nop',),
        (':is_revert',),
        ('lw', 't0', 20, 's0'),                 # personality_id must be 0
        ('bnez', 't0', ':einval'), ('nop',),
        ('b', ':have_flag'), ('nop',),
        (':is_apply',),
        ('lw', 'v0', 8, 's0'), ('li', 'v1', FIR_ABIC['s1w']),
        ('bne', 'v0', 'v1', ':einval'), ('nop',),
        ('lw', 'v0', 12, 's0'), ('li', 'v1', FIR_ABIC['s2w']),
        ('bne', 'v0', 'v1', ':einval'), ('nop',),
        ('lw', 't0', 20, 's0'),                 # personality_id: 1..6
        ('bltz', 't0', ':einval'), ('nop',),
        ('sltiu', 't0', 't0', 7), ('beqz', 't0', ':einval'), ('nop',),
        # crc32 over stage1||stage2 - the ABI payload bytes at
        # record+header (report §36.7: this was the 592 = 600-8 slip -
        # the span is (stage1+stage2)*4, derived from the header), the
        # same running form the userspace backend and the fake model use
        ('move', 't2', 's0'), ('addiu', 't2', 't2', FIR_ABIC['header']),
        ('li', 't3', FIR_ABIC['payload']), ('li', 'v0', 0xFFFFFFFF),
        (':crc_loop',),
        ('beqz', 't3', ':crc_done'), ('nop',),
        ('lbu', 't4', 0, 't2'), ('xor', 'v0', 'v0', 't4'),
        ('li', 't5', 8),
        (':crc_bit',),
        ('andi', 't6', 'v0', 1), ('srl', 'v0', 'v0', 1),
        ('beqz', 't6', ':crc_nobit'), ('nop',),
        ('lui', 't6', 0xEDB8), ('ori', 't6', 't6', 0x8320),
        ('xor', 'v0', 'v0', 't6'),
        (':crc_nobit',),
        ('addiu', 't5', 't5', -1), ('bnez', 't5', ':crc_bit'), ('nop',),
        ('addiu', 't2', 't2', 1),
        ('b', ':crc_loop'), ('addiu', 't3', 't3', -1),
        (':crc_done',),
        ('li', 't6', -1), ('xor', 'v0', 'v0', 't6'),   # v0 = ~crc
        ('lw', 't0', 16, 's0'), ('bne', 'v0', 't0', ':ebadmsg'), ('nop',),
        (':have_flag',),
        # ---- the transaction: the driver mutex is held from here to the
        # status commit; everything below is serialized against every
        # .put chip write, the gate writes, and the debug node ----
        ('move', 'a0', 's6'), ('jal', FIR_K_MUTEX_LOCK), ('nop',),
        ('lui', 't0', 0x804F), ('lw', 't0', -0x1B10, 't0'),   # the gate
        ('bnez', 't0', ':gate_ok'), ('nop',),
        ('li', 't1', -16), ('sw', 't1', FIR_K_OFF_ERR, 's6'),   # -EBUSY: an
        ('move', 'a0', 's6'), ('jal', FIR_K_MUTEX_UNLOCK), ('nop',),  # output
        ('li', 'v0', -16), ('b', ':out'), ('nop',),      # switch owns it
        (':gate_ok',),
        ('lui', 't0', 0x8059), ('lw', 's5', -0x4A9C, 't0'),   # the client
        *_fir_addr('s3', FIR_K_CACHE),          # the register cache
        ('li', 't6', 0),                        # the volume phase: 0 = mute
        ('li', 's2', 16),
        (':vol_loop',),                         # one loop, two phases: the
        # mute pass saves every cache value then writes 0xFF raw; the
        # restore pass writes the saved values back (the mod's cave
        # discipline - the driver cache is never muted)
        # the volume save area lives in the STATE BLOCK - composed via
        # _fir_addr (the round-3 fix: the round-2 pair read 0x803e0040,
        # zeroed memory, and the restore pass replayed garbage)
        *_fir_addr('t4', FIR_K_STATE + FIR_K_OFF_SAVED),
        ('addiu', 't5', 's2', -16), ('sll', 't5', 't5', 2),
        ('addu', 't4', 't4', 't5'),              # t4 = &saved[reg-16]
        ('bnez', 't6', ':vol_restore'), ('nop',),
        ('sll', 's2', 't1', 3), ('addu', 't2', 's3', 't1'),
        ('lw', 't3', 4, 't2'), ('sw', 't3', 0, 't4'),
        ('li', 't1', 0xFF), ('b', ':vol_write'), ('nop',),
        (':vol_restore',),
        ('lw', 't1', 0, 't4'),
        (':vol_write',),
        ('move', 'a0', 's5'), ('move', 'a1', 's2'),
        ('addiu', 'a2', 'zero', 1), ('addiu', 'a3', 'sp', 0x10),
        ('sb', 't1', 0x10, 'sp'),
        ('jal', FIR_K_I2C_WRAW), ('nop',),
        ('addiu', 's2', 's2', 1), ('li', 't0', 24),
        ('bne', 's2', 't0', ':vol_loop'), ('nop',),
        ('bnez', 't6', ':vol_after'), ('nop',),   # the restore pass is done
        # copy 144 words into the staging home: APPLY from the record,
        # REVERT from the kernel's own stock copy
        ('li', 't1', 2), ('bne', 's4', 't1', ':src_apply'), ('nop',),
        # the REVERT source: the kernel's stock copy in the STATE BLOCK
        # (composed via _fir_addr - the round-2 pair read 0x803e0110)
        *_fir_addr('t3', FIR_K_STATE + FIR_K_OFF_STOCK1),
        ('b', ':do_copy'), ('nop',),
        (':src_apply',),
        ('addiu', 't3', 's0', 24),
        (':do_copy',),
        ('lui', 't2', 0x8041), ('addiu', 't2', 't2', 0x274),
        ('li', 't4', FIR_ABIC['s1w'] + FIR_ABIC['s2w']),
        (':copy_loop',),
        ('lw', 't5', 0, 't3'), ('sw', 't5', 0, 't2'),
        ('addiu', 't3', 't3', 4), ('addiu', 't2', 't2', 4),
        ('addiu', 't4', 't4', -1), ('bnez', 't4', ':copy_loop'), ('nop',),
        ('jal', FIR_K_STAGE1), ('nop',),       # the loaders read the staging
        ('jal', FIR_K_STAGE2), ('nop',),       # home (the step-2 repoints)
        # engage / disengage: Audio_FIR_Filter_Switch's exact semantics,
        # inlined with the raw helper (zero recursion through the fence)
        ('lw', 't1', 0x3C, 's3'),              # cache[7].val
        ('li', 't2', 2), ('bne', 's4', 't2', ':reg7_engage'), ('nop',),
        ('andi', 't1', 't1', 0x1D), ('ori', 't1', 't1', 0x42),
        ('b', ':reg7_go'), ('nop',),
        (':reg7_engage',),
        ('andi', 't1', 't1', 0x1F),
        (':reg7_go',),
        ('sw', 't1', 0x3C, 's3'),               # the cache stays coherent
        ('move', 'a0', 's5'), ('addiu', 'a1', 'zero', 7),
        ('addiu', 'a2', 'zero', 1), ('addiu', 'a3', 'sp', 0x10),
        ('sb', 't1', 0x10, 'sp'),
        ('jal', FIR_K_I2C_WRAW), ('nop',),
        ('li', 't2', 2), ('beq', 's4', 't2', ':reg37_zero'), ('li', 't2', 5),
        ('b', ':reg37_go'), ('nop',),
        (':reg37_zero',),
        ('li', 't2', 0),
        (':reg37_go',),
        ('move', 'a0', 's5'), ('addiu', 'a1', 'zero', 37),
        ('addiu', 'a2', 'zero', 1), ('addiu', 'a3', 'sp', 0x10),
        ('sb', 't2', 0x10, 'sp'),
        ('jal', FIR_K_I2C_WRAW), ('nop',),
        ('li', 'a0', 10), ('jal', FIR_K_MSLEEP), ('nop',),  # the engage settle
        # (the stock digital_filter_put busy-waits ~200 ms after its reg-7
        # write; 10 ms of real sleep is the same discipline, schedulable)
        # the live reg-37 read-back: fir_status reports the CHIP, not the
        # intent (the kernel-side replacement of the mod's dmesg verify)
        ('addiu', 'a0', 'zero', 37), ('addiu', 'a1', 'sp', 0x14),
        ('jal', FIR_K_I2C_READ), ('nop',),
        ('blez', 'v0', ':rb_none'), ('nop',),
        ('lbu', 't2', 0x14, 'sp'), ('b', ':rb_done'), ('nop',),
        (':rb_none',),
        ('li', 't2', 0xFF),                    # 0xFF = the read failed
        (':rb_done',),
        ('li', 't6', 1), ('li', 's2', 16),    # the volume phase: 1 = restore
        ('b', ':vol_loop'), ('nop',),
        (':vol_after',),
        # ---- the status commit ----
        ('lw', 't1', FIR_K_OFF_GEN, 's6'), ('addiu', 't1', 't1', 1),
        ('sw', 't1', FIR_K_OFF_GEN, 's6'),
        ('li', 't1', 1), ('sw', 't1', FIR_K_OFF_VOLR, 's6'),
        ('sw', 'zero', FIR_K_OFF_ERR, 's6'),
        ('li', 't3', 2), ('bne', 's4', 't3', ':st_apply'), ('nop',),
        ('sw', 'zero', FIR_K_OFF_ACTIVE, 's6'),      # REVERT
        ('sw', 'zero', FIR_K_OFF_PERSON, 's6'),
        ('sw', 'zero', FIR_K_OFF_TCRC, 's6'),
        ('b', ':st_reg37'), ('li', 't1', 0),
        (':st_apply',),
        ('lw', 't1', 20, 's0'), ('li', 't3', 1),
        ('sw', 't3', FIR_K_OFF_ACTIVE, 's6'),
        ('sw', 't1', FIR_K_OFF_PERSON, 's6'),
        ('lw', 't1', 16, 's0'), ('sw', 't1', FIR_K_OFF_TCRC, 's6'),
        ('li', 't1', 5),
        (':st_reg37',),                       # t1 = commanded, t2 = live/0xFF
        ('li', 't3', 0xFF), ('bne', 't2', 't3', ':st_k'), ('nop',),
        ('move', 't2', 't1'),                 # unreadable: report commanded,
        ('li', 't3', -5), ('sw', 't3', FIR_K_OFF_ERR, 's6'),  # degraded trust
        (':st_k',),
        ('sw', 't2', FIR_K_OFF_REG37, 's6'),
        ('beq', 't2', 't1', ':st_done'), ('nop',),
        ('li', 't3', -5), ('sw', 't3', FIR_K_OFF_ERR, 's6'),  # contradicted
        ('li', 't3', 2), ('bne', 's4', 't3', ':st_bad'), ('nop',),
        ('b', ':st_done'), ('nop',),                       # REVERT mismatch
        (':st_bad',),
        ('sw', 'zero', FIR_K_OFF_ACTIVE, 's6'),  # the chip never engaged
        ('sw', 'zero', FIR_K_OFF_PERSON, 's6'),
        ('sw', 'zero', FIR_K_OFF_TCRC, 's6'),
        (':st_done',),
        ('move', 'a0', 's6'), ('jal', FIR_K_MUTEX_UNLOCK), ('nop',),
        ('li', 'v0', FIR_ABIC['req_size']), ('b', ':out'), ('nop',),   # the whole record
        (':einval',),
        ('li', 'v0', -22), ('b', ':out'), ('nop',),
        (':ebadmsg',),
        ('li', 'v0', -74), ('b', ':out'), ('nop',),
        (':out',),
        ('lw', 'ra', 0x3c, 'sp'), ('lw', 's6', 0x20, 'sp'),
        ('lw', 's5', 0x24, 'sp'), ('lw', 's4', 0x28, 'sp'),
        ('lw', 's3', 0x2c, 'sp'), ('lw', 's2', 0x30, 'sp'),
        ('lw', 's0', 0x38, 'sp'),
        ('jr', 'ra'), ('addiu', 'sp', 'sp', 0x40),
    ]


def _fir_show_prog():
    prog = [
        # ssize_t fir_show(dev a0, attr a1, buf a2): the status snapshot,
        # one key=value per line, read under the mutex (a consistent view)
        (':fir_show',),
        ('addiu', 'sp', 'sp', -0x20),
        ('sw', 'ra', 0x1c, 'sp'), ('sw', 's0', 0x18, 'sp'),
        ('sw', 's1', 0x14, 'sp'), ('sw', 's2', 0x10, 'sp'),
        ('move', 's0', 'a2'), ('move', 's1', 'zero'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_LOCK), ('nop',),
        ('lui', 's2', 0x803E), ('addiu', 's2', 's2', 0x430),
    ]
    for foff, fmt_off in FIR_K_SHOW_FIELDS:
        prog += [
            ('lw', 'a3', foff, 's2'),
            # the format strings live in the STATE BLOCK - composed via
            # _fir_addr (the round-3 fix: 0x803E0000-relative was wrong)
            *_fir_addr('a2', FIR_K_STATE + fmt_off),
            ('move', 'a0', 's0'), ('addu', 'a0', 'a0', 's1'),
            ('li', 'a1', 0x1000), ('subu', 'a1', 'a1', 's1'),
            ('jal', FIR_K_SNPRINTF), ('nop',),
            ('addu', 's1', 's1', 'v0'),
        ]
    prog += [
        ('move', 'a0', 's2'), ('jal', FIR_K_MUTEX_UNLOCK), ('nop',),
        ('move', 'v0', 's1'),
        ('lw', 'ra', 0x1c, 'sp'), ('lw', 's2', 0x10, 'sp'),
        ('lw', 's1', 0x14, 'sp'), ('lw', 's0', 0x18, 'sp'),
        ('jr', 'ra'), ('addiu', 'sp', 'sp', 0x20),
    ]
    return prog


def _fir_probe_hook_prog():
    return [
        # the probe hook (the 0x8034b4d4 jal retargets here; the delay slot
        # already composed a1 = the stock attr): init the mutex, create our
        # two attrs, run the stock call unchanged, return ITS result
        (':probe_hook',),
        ('addiu', 'sp', 'sp', -0x18),
        ('sw', 'ra', 0x14, 'sp'), ('sw', 's0', 0x10, 'sp'),
        ('sw', 's1', 0xc, 'sp'),
        ('move', 's0', 'a0'), ('move', 's1', 'a1'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('move', 'a1', 'zero'), ('move', 'a2', 'zero'),
        ('jal', FIR_K_MUTEX_INIT), ('nop',),
        ('move', 'a0', 's0'),
        # the two attrs: absolute state-block addresses via _fir_addr
        # (the round-2 pair composed 0x803E0000+0x60 - zeroed kernel
        # memory - and sysfs_create_file dereferenced it at codec-probe
        # time; the round-3 boot fix, dps_l2_report.md §36.5)
        *_fir_addr('a1', FIR_K_STATE + FIR_K_OFF_ATTR_A),
        ('jal', FIR_K_SYSFS_CREATE), ('nop',),
        ('move', 'a0', 's0'),
        *_fir_addr('a1', FIR_K_STATE + FIR_K_OFF_ATTR_S),
        ('jal', FIR_K_SYSFS_CREATE), ('nop',),
        ('move', 'a0', 's0'), ('move', 'a1', 's1'),
        ('jal', FIR_K_SYSFS_CREATE), ('nop',),   # the stock call
        ('lw', 'ra', 0x14, 'sp'), ('lw', 's1', 0xc, 'sp'),
        ('lw', 's0', 0x10, 'sp'),
        ('jr', 'ra'), ('addiu', 'sp', 'sp', 0x18),
    ]


def _fir_wrap_i2cw_prog():
    return [
        # es9038_pro_i2c_write's entry fence: the stock instr0 (lui v0,0x804f)
        # is replaced by j :wrap_i2cw; the DELAY SLOT (addiu sp,sp,-0x20)
        # already ran (the frame is allocated) - lock, replay instr0, resume.
        # a0 is SPILLED around the mutex_lock call: the fastpath happens to
        # preserve it (ll/sc on v0/v1 only), but the CONTENDED slowpath is a
        # full function that clobbers everything caller-saved - and the body
        # consumes a0 at its second instruction (sll v1,a0,3).  a1/a2/a3
        # need no spill: the body is a SINGLE-ARGUMENT function (verified
        # against the full stock body 0x8034b78c..0x8034b828 - a1/a2/a3 are
        # each written before any read: move a1,a0 / addiu a2,zero,1 /
        # addiu a3,sp,0x10).  v0 is replayed below; v1 is rewritten by the
        # body's instr2 and needs no replay (dps_l2_report.md §36.5).
        (':wrap_i2cw',),
        ('addiu', 'sp', 'sp', -8),
        ('sw', 'ra', 4, 'sp'), ('sw', 'a0', 0, 'sp'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_LOCK), ('nop',),
        ('lw', 'a0', 0, 'sp'), ('lw', 'ra', 4, 'sp'),
        ('addiu', 'sp', 'sp', 8),
        ('lui', 'v0', 0x804F),          # the replaced stock instr0
        ('j', FIR_K_ST_IW), ('nop',),
    ]


def _fir_wrap_test_prog():
    return [
        # set_es9038_test's entry fence: the stock instr0 (addiu sp,sp,-0x28)
        # is replaced by j :wrap_test; the DELAY SLOT (move v1,zero) already
        # ran but mutex_lock clobbers v1 - replay BOTH, resume at +8.
        # ALL FOUR args are spilled: the body is a sysfs store handler
        # (dev, attr, buf, count) that keeps a0 (the reloaded buf cursor),
        # a2 (the buf base - addu a0,a2,v1) and a3 (move s0,a3) live, and
        # a1 is not proven dead on every path - the slowpath clobbers all
        # caller-saved regs, so nothing live may ride across the lock call
        # (dps_l2_report.md §36.5).
        (':wrap_test',),
        ('addiu', 'sp', 'sp', -0x18),
        ('sw', 'ra', 0x14, 'sp'), ('sw', 'a0', 0x10, 'sp'),
        ('sw', 'a1', 0xc, 'sp'), ('sw', 'a2', 0x8, 'sp'),
        ('sw', 'a3', 0x4, 'sp'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_LOCK), ('nop',),
        ('lw', 'a3', 0x4, 'sp'), ('lw', 'a2', 0x8, 'sp'),
        ('lw', 'a1', 0xc, 'sp'), ('lw', 'a0', 0x10, 'sp'),
        ('lw', 'ra', 0x14, 'sp'), ('addiu', 'sp', 'sp', 0x18),
        ('addiu', 'sp', 'sp', -0x28),   # the replaced stock instr0
        ('move', 'v1', 'zero'),         # the stock instr1, replayed
        ('j', FIR_K_ST_TEST), ('nop',),
    ]


def _fir_wrap_switch_prog():
    return [
        # fir_filter_put's jal Audio_FIR_Filter_Switch retargets here: the
        # switch's exact body under the driver mutex, its reg-7 write via
        # the RAW helper (the stock body's i2c_write is now fenced - one
        # lock, zero recursion).  The stock debug print is dropped.
        (':wrap_switch',),
        ('addiu', 'sp', 'sp', -0x10), ('sw', 'ra', 0xc, 'sp'),
        ('sw', 'a0', 8, 'sp'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_LOCK), ('nop',),
        ('lui', 't0', 0x804F), ('lw', 't0', -0x1B10, 't0'),   # the gate
        ('beqz', 't0', ':sw_skip'), ('nop',),   # clear: i2c_write no-ops
        *_fir_addr('v1', FIR_K_CACHE),          # the register cache
        ('lw', 'v0', 0x3C, 'v1'),               # cache[7].val
        ('lw', 't1', 8, 'sp'),                  # the switch argument
        ('beqz', 't1', ':sw_dis'), ('nop',),
        ('andi', 'v0', 'v0', 0x1F), ('li', 't2', 5),
        ('b', ':sw_go'), ('nop',),
        (':sw_dis',),
        ('andi', 'v0', 'v0', 0x1D), ('ori', 'v0', 'v0', 0x42),
        ('li', 't2', 0),
        (':sw_go',),
        ('sw', 'v0', 0x3C, 'v1'),
        ('lui', 't0', 0x8059), ('lw', 'a0', -0x4A9C, 't0'),
        ('addiu', 'a1', 'zero', 7), ('addiu', 'a2', 'zero', 1),
        ('addiu', 'a3', 'sp', 4), ('sb', 'v0', 4, 'sp'),
        ('jal', FIR_K_I2C_WRAW), ('nop',),
        ('lui', 't0', 0x8059), ('lw', 'a0', -0x4A9C, 't0'),
        ('addiu', 'a1', 'zero', 37), ('addiu', 'a2', 'zero', 1),
        ('addiu', 'a3', 'sp', 4), ('sb', 't2', 4, 'sp'),
        ('jal', FIR_K_I2C_WRAW), ('nop',),
        (':sw_skip',),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_UNLOCK), ('nop',),
        ('move', 'v0', 'zero'),
        ('lw', 'ra', 0xc, 'sp'), ('addiu', 'sp', 'sp', 0x10),
        ('jr', 'ra'), ('nop',),
    ]


def fir_ktxn_declare_step3(target, k):
    """declare the §5 step-3 hunks (sysfs apply/status + the §33.3 driver
    mutex + the fence words) against `target`, reading the STOCK tables and
    verifying the §27.3 gap emptiness from the decompressed kernel `k`.
    Returns the step-3 manifest record.  V1.3-only."""
    import struct as _s
    target.in_group('FIR_KTXN')
    # the three homes must be pristine (§27.3: verified-dead zero regions)
    target.require_zero(FIR_K_STATE, FIR_K_STATE + FIR_K_STATE_LEN)
    target.require_zero(FIR_K_CODE_B, FIR_K_CODE_B + FIR_K_CODE_B_LEN)
    target.require_zero(FIR_K_CODE_A, FIR_K_CODE_A + FIR_K_CODE_A_LEN)
    # ---- the code blocks (labels first: the fence words + the attr
    # structs reference them).  Layout: the store handler fills code A;
    # the show/probe/wrappers fill code B; the two small stubs ride the
    # state block's tail (the blob ends at +0x350, 172 B free) ----
    La = target.asm(FIR_K_CODE_A, _fir_store_prog())
    Ls_prog = [
        # the shared exit stub: reached via j from both fenced epilogues
        # (their delay slots already restored sp); ra = the caller's.
        # Round 4 (report §36.7): v0 - the store's RETURN VALUE - must
        # be spilled across the mutex_unlock call.  The 3.10.14 unlock
        # fastpath returns with v0 = old_count+1 = 1, so the un-spilled
        # stub made set_es9038_test report ONE byte consumed: every
        # userspace writer then retried the remainder one byte at a
        # time, re-parsing "13 0xC0" as "3 0xC0" -> the composed byte
        # landed in RESERVED reg 3 (the one-channel toggle artifact).
        # The entry fences spill their args around the lock; the exit
        # must spill the return value around the unlock - the same
        # caller-saved-clobber rule, on the way out.
        (':stub_unlock',),
        ('addiu', 'sp', 'sp', -8), ('sw', 'ra', 4, 'sp'),
        ('sw', 'v0', 0, 'sp'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_UNLOCK), ('nop',),
        ('lw', 'v0', 0, 'sp'),
        ('lw', 'ra', 4, 'sp'), ('addiu', 'sp', 'sp', 8),
        ('jr', 'ra'), ('nop',),
        # the gate setter: the four stock jal sites retarget here; the
        # flag write is serialized against fir_store's gate check (a gate
        # clear can never land mid-transaction)
        (':gatestub',),
        ('addiu', 'sp', 'sp', -8), ('sw', 'ra', 4, 'sp'),
        ('sw', 'a0', 0, 'sp'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_LOCK), ('nop',),
        ('lw', 't0', 0, 'sp'), ('lui', 't1', 0x804F),
        ('sw', 't0', -0x1B10, 't1'),
        ('lui', 'a0', 0x803E), ('addiu', 'a0', 'a0', 0x430),
        ('jal', FIR_K_MUTEX_UNLOCK), ('nop',),
        ('lw', 'ra', 4, 'sp'), ('addiu', 'sp', 'sp', 8),
        ('jr', 'ra'), ('nop',),
    ]
    Ls = target.asm(FIR_K_STATE + FIR_K_OFF_TAILCODE, Ls_prog)
    Lb = target.asm(FIR_K_CODE_B,
                       _fir_show_prog() + _fir_probe_hook_prog() +
                       _fir_wrap_i2cw_prog() + _fir_wrap_test_prog() +
                       _fir_wrap_switch_prog())
    # the layout fits (the engine emits blindly - assert the budgets).
    # The word counts are EXACT (label tuples emit nothing - len(prog)
    # would overcount by the labels and false-fail an honest fit).
    _nw = lambda prog: sum(1 for p in prog if not p[0].startswith(':'))
    assert Ls[':gatestub'] + _nw(Ls_prog) * 4 <= FIR_K_STATE + FIR_K_STATE_LEN, \
        'the state-tail stubs overran the state gap'
    assert (Lb[':wrap_switch'] + _nw(_fir_wrap_switch_prog()) * 4
            <= FIR_K_CODE_B + FIR_K_CODE_B_LEN), 'code B overran its gap'
    assert (La[':fir_store'] + len([p for p in _fir_store_prog()
                                    if not p[0].startswith(':')]) * 4
            <= FIR_K_CODE_A + FIR_K_CODE_A_LEN), 'the store handler overran code A'
    # ---- the state block (data) ----
    st = bytearray(FIR_K_STATE_LEN)
    # struct mutex (the shipped kernel is 3.10.14, 32-bit):
    # count / wait_lock / wait_list{self}.  count MUST be 1: on 3.10 the
    # lock fastpath is an atomic DECREMENT that acquires only when the
    # old value is >= 1 (mutex_lock @ 0x803cf4ec: ll / addiu -1 / sc /
    # bgez) and __mutex_init @ 0x8005a120 writes 1.  The 4.x-era
    # "0 = unlocked" reading is WRONG on this kernel: a zero count is
    # LOCKED, and the first boot-time codec write (the probe's cache
    # sync, which runs BEFORE the probe hook's __mutex_init) would
    # sleep forever on a pre-locked mutex - the 208 round-1 boot loop
    # (dps_l2_report.md §36.5).
    _s.pack_into('<I', st, FIR_K_OFF_MUTEX + 0, 1)
    _s.pack_into('<I', st, FIR_K_OFF_MUTEX + 4, 0)
    _s.pack_into('<II', st, FIR_K_OFF_MUTEX + 8,
                 FIR_K_STATE + FIR_K_OFF_MUTEX + 8,
                 FIR_K_STATE + FIR_K_OFF_MUTEX + 8)
    _s.pack_into('<I', st, FIR_K_OFF_ABI, 1)
    # the two device_attribute structs (the stock 0x804ee670 layout:
    # name ptr / u16 mode / pad / show / store - 16 B, the handler at +0xc,
    # verified against the stock 'debug'/'es9038_test' entries)
    names = b'fir_apply\x00fir_status\x00'
    st[FIR_K_OFF_NAMES:FIR_K_OFF_NAMES + len(names)] = names
    _s.pack_into('<IIII', st, FIR_K_OFF_ATTR_A,
                 FIR_K_STATE + FIR_K_OFF_NAMES, 0x80, 0, La[':fir_store'])
    _s.pack_into('<IIII', st, FIR_K_OFF_ATTR_S,
                 FIR_K_STATE + FIR_K_OFF_NAMES + 10, 0x124,
                 Lb[':fir_show'], 0)
    off = FIR_K_OFF_FMT
    for f in FIR_K_FMTS:
        b = f.encode()
        st[off:off + len(b) + 1] = b + b'\0'
        off += len(b) + 1
    assert off <= FIR_K_OFF_STOCK1, 'the fmt strings overran the state block'
    # the kernel's own stock-table copies (the REVERT source)
    s1 = k[FIR_S1_STOCK - BASE:FIR_S1_STOCK - BASE + 512]
    s2 = k[FIR_S2_STOCK - BASE:FIR_S2_STOCK - BASE + 64]
    assert len(s1) == 512 and len(s2) == 64
    st[FIR_K_OFF_STOCK1:FIR_K_OFF_STOCK1 + 512] = s1
    st[FIR_K_OFF_STOCK2:FIR_K_OFF_STOCK2 + 64] = s2
    # the blob ends where the tail-code stubs begin (data blobs write
    # wholesale and would clobber the asm'd words at +0x350)
    target.data(FIR_K_STATE, bytes(st[:FIR_K_OFF_TAILCODE]))
    # ---- the fence words (all anchored on the verified stock words) ----
    # entries: set_es9038_test / es9038_pro_i2c_write (single-exit each)
    target.P(FIR_K_TEST_ENTRY, 0x27BDFFD8, 'j', Lb[':wrap_test'])
    target.P(FIR_K_TEST_EXIT, 0x03E00008, 'j', Ls[':stub_unlock'])
    target.P(FIR_K_W_ENTRY, 0x3C02804F, 'j', Lb[':wrap_i2cw'])
    target.P(FIR_K_W_EXIT, 0x03E00008, 'j', Ls[':stub_unlock'])
    # the probe hook (the FIRST stock sysfs_create_file call)
    target.P(FIR_K_PROBE_JAL, 0x0C048C74, 'jal', Lb[':probe_hook'])
    # the vendor FIR put: the switch runs under the mutex
    target.P(FIR_K_SWITCH_JAL, 0x0C0D2FBA, 'jal', Lb[':wrap_switch'])
    # the four set_operateable call sites -> the gated setter
    for a in FIR_K_GATE_CALLS:
        target.P(a, 0x0C0D309B, 'jal', Ls[':gatestub'])
    target.in_group(None)
    # the composed-address audit: every lui+addiu/ori/offset PAIR in the
    # emitted cave code must land in the state block or the known set -
    # the round-2 boot killer was a perfectly-decoded instruction pair
    # composing a wrong address (dps_l2_report.md §36.5)
    _fir_compose_audit(target)
    import hashlib
    return {
        'step3': {
            'state_vaddr': f'{FIR_K_STATE:#x}',
            'code_store_vaddr': f'{FIR_K_CODE_A:#x}',
            'code_aux_vaddr': f'{FIR_K_CODE_B:#x}',
            'fir_store_vaddr': f'{La[":fir_store"]:#x}',
            'fir_show_vaddr': f'{Lb[":fir_show"]:#x}',
            'mutex_vaddr': f'{FIR_K_STATE + FIR_K_OFF_MUTEX:#x}',
            'fences': {
                'i2c_write': [f'{FIR_K_W_ENTRY:#x}', f'{FIR_K_W_EXIT:#x}'],
                'es9038_test': [f'{FIR_K_TEST_ENTRY:#x}',
                                f'{FIR_K_TEST_EXIT:#x}'],
                'probe_hook': f'{FIR_K_PROBE_JAL:#x}',
                'fir_put_switch': f'{FIR_K_SWITCH_JAL:#x}',
                'gate_calls': [f'{a:#x}' for a in FIR_K_GATE_CALLS],
            },
            'lock_symbols': {
                'mutex_lock': f'{FIR_K_MUTEX_LOCK:#x}',
                'mutex_unlock': f'{FIR_K_MUTEX_UNLOCK:#x}',
                '__mutex_init': f'{FIR_K_MUTEX_INIT:#x}',
            },
            'stock1_sha256': hashlib.sha256(s1).hexdigest(),
            'stock2_sha256': hashlib.sha256(s2).hexdigest(),
        },
    }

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

def build(on):
    """assemble the enabled cave programs (the shipped concatenation order)
    and record their hook words.  on: the enabled group set."""
    # §10.1 (the dangling-branch fix): IIRAPPLY's ignore path branches to
    # NOS's :exit - the pre-engine --no-nos build CRASHED at assembly
    # (an unresolved label; the mode was never exercised).  Without NOS,
    # IIRAPPLY carries its own exit tail: IDENTICAL words in the full
    # build are untouched (NOS keeps owning :exit there - byte-identity
    # with the shipped kernel), and fixes-only builds assemble.
    iir = list(IIRAPPLY)
    if 'NOS' not in on:
        iir += [(':exit',), ('j', PUT_EXIT), ('nop',)]
    parts = [('FIX1', FIX1), ('MERGE13', MERGE13),
             ('IIRAPPLY', iir), ('DPLL_GET', DPLL_GET)]
    if 'NOS' in on:
        parts.insert(1, ('NOS', NOS))       # the shipped order: FIX1 + NOS + ...
    L, spans = ps.asm_cat(CAVE, parts)
    assert spans[parts[-1][0]][1] <= CAVE_BUF, 'cave code overlaps the I2C buffer'
    ps.emit(L, spans, CAVE, parts)
    ps.in_group('FIX1')
    P(0x8034CB30, 0x1000000D, 'j', L[':fix1'])
    P(0x8034CB34, 0x34630050, 'nop')
    ps.in_group('MERGE13')
    P(0x8034B704, 0x8E24B564, 'j', L[':merge'])     # reg-7/reg-13 merge (delay slot
    ps.in_group('DPLL_GET')                          # keeps the lbu a1 = the reg index)
    W(0x8041D994, 0x8034B318, L[':dpll_get'])        # Set Dpll get: dummy -> readback
    if 'NOS' in on:
        ps.in_group('NOS')
        P(PUT_CHECK, 0x10400024, 'j', L[':entry'])      # delay slot li v0,5 kept
        P(PUT_REG7,  0x0C0D2DE3, 'j', L[':off'])        # delay slot li a0,7 kept
        ps.data(STAGE1, struct.pack('<128i', *NOS_STAGE1))
    ps.in_group(None)

def main(src, dst, disable=(), enable=None, manifest=None):
    # the stock sanity anchors + the cave-empty requirement: UNCONDITIONAL
    # (every anchor below is a stock word; the group toggles only drop words)
    ps.in_group(None)
    for a, w in ANCHORS.items():
        ps.anchor(a, w)
    ps.require_zero(CAVE - 4, CAVE_END)
    on = ps.select(disable=disable, enable=enable)
    build(on)
    extra, pre = None, None
    if 'FIR_KTXN' in on:
        # the staging tables come from the image we are about to patch:
        # read it once here, hand the bytes to apply (the engine still
        # runs its own header/CRC checks on the same raw)
        import zlib
        raw = open(src, 'rb').read()
        size = struct.unpack_from('>I', raw, 12)[0]
        kk = zlib.decompressobj(31).decompress(raw[64:64 + size])
        extra = fir_ktxn_declare(ps, kk)
        extra.update(fir_ktxn_declare_step3(ps, kk))
        pre = (raw, kk)
    man = ps.apply(src, dst, disable=disable, enable=enable,
                   manifest_path=manifest, pre=pre, extra_manifest=extra)
    data_lbl = ''
    if man["data"]:
        data_lbl = ' + ' + ','.join(sorted({d["group"] for d in man["data"]})) + ' data'
    print(f'patched {man["words_patched"]} words{data_lbl}; groups on: '
          f'{",".join(man["groups"]["enabled"])}; '
          f'uImage -> {man["patched_uimage_payload_sha256"][:12]} payload sha')

# ---- 7c. the C1 (11-clock) FIR_KTXN application --------------------------
# The 11-clock kernel is a DIFFERENT lineage: the C1S build (the 204-custom
# base + the V1.1 clock transplant + the C1S settings table), not the
# stock-V1.3-plus-groups image the main flow patches - and the main flow's
# unconditional sanity anchors pin stock words the 204 custom deliberately
# patched (e.g. 0x8034bc58), so the full patcher refuses the C1 kernel BY
# DESIGN.  Every FIR_KTXN site is IDENTICAL in both lineages (verified
# 2026-12-26 against the pinned builds: the four loader repoint words, the
# test/write wrapper entries/exits, the probe jal, the fir_filter_switch
# jal, the four cache-gate jal sites all hold the same stock words, and
# the four §27.3 gaps are all-zero) - the port is tooling only: apply the
# group onto the md5-pinned C1S kernel with a fresh patch set (no stock
# sanity anchors).  The INPUT md5 pin IS the base anchor: the C1S kernel is
# byte-gated (the audit's E2 reproduces it), so any other input dies here;
# the group's own anchored words + zero-gap requirements ride on top.
C1S_UIMAGE_MD5 = '032fdad108d622ffe736e6cd4323324d'   # the audit's EXPECT_UIMAGE_11 co-gate

def main_fir_ktxn_c1(src, dst, manifest=None):
    """apply ONLY the FIR_KTXN group (the step-2 staging + the step-3 sysfs
    ABI) onto the pinned C1S 11-clock kernel."""
    import hashlib as _h
    import zlib as _z
    raw = open(src, 'rb').read()
    if _h.md5(raw).hexdigest() != C1S_UIMAGE_MD5:
        sys.exit('patch_kernel_v13: --fir-ktxn-c1 refuses the input - '
                 'not the pinned C1S 11-kernel (md5 mismatch)')
    size = struct.unpack_from('>I', raw, 12)[0]
    kk = _z.decompressobj(31).decompress(raw[64:64 + size])
    ps_c1 = PatchSet(kernel='Ingenic X1000 ES9038PRO driver, DPS-L2 C1S '
                          '1.1-clock kernel (md5-pinned base)',
                    base=BASE)
    ps_c1.declare('FIR_KTXN')
    extra = fir_ktxn_declare(ps_c1, kk)
    extra.update(fir_ktxn_declare_step3(ps_c1, kk))
    man = ps_c1.apply(src, dst, enable={'FIR_KTXN'}, manifest_path=manifest,
                      pre=(raw, kk), extra_manifest=extra)
    print(f'patched {man["words_patched"]} words + FIR_KTXN data on the C1S '
          f'11-kernel; groups on: {",".join(man["groups"]["enabled"])}; '
          f'uImage -> {man["patched_uimage_payload_sha256"][:12]} payload sha')
    return man

if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = [a for a in sys.argv[1:] if a.startswith('--')]
    manifest = None
    if '--manifest' in sys.argv:
        manifest = sys.argv[sys.argv.index('--manifest') + 1]
    disable = ('NOS',) if '--no-nos' in sys.argv else ()
    if '--fir-ktxn-c1' in sys.argv:
        main_fir_ktxn_c1(args[0], args[1], manifest)
    elif '--hbc2500-proof' in sys.argv:
        hbc2500_proof()
        enable = set(ps.order)          # the proof group is default_off
    elif '--fir-ktxn' in sys.argv:
        # the staging prototype (default_off): everything the full build
        # carries, plus FIR_KTXN, minus the explicit disables (--no-nos
        # composes) - and HBC2500_PROOF stays off (its hunks only exist
        # behind --hbc2500-proof; claiming it enabled would be a lie)
        enable = (set(ps.order) - ps.default_off - set(disable)) | {'FIR_KTXN'}
    else:
        enable = None
    if '--fir-ktxn-c1' not in sys.argv:
        main(args[0], args[1], disable=disable, enable=enable, manifest=manifest)
