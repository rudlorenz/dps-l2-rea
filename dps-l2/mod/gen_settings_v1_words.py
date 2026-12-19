#!/usr/bin/env python3
"""Assemble the settings_v1 blocks, sanity-check the encoder against the
shipped 204/C1 cave images, and emit the C1-S patch tables + v205 layout."""
import struct, importlib.util

spec = importlib.util.spec_from_file_location('pk13', 'dps-l2/mod/patch_kernel_v13.py')
pk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pk)
pk.build(True)                     # assembles FIX1+NOS+MERGE+IIRAPPLY into PATCHES

k204 = open('/tmp/opencode/k204.bin', 'rb').read()
kc1 = open('/tmp/opencode/kc1.bin', 'rb').read()

# ---- A. encoder sanity: the patcher's own cave must equal the shipped images
cave = {a: n for a, o, n in pk.PATCHES if pk.CAVE <= a < pk.CAVE_END}
bad = []
for a, n in sorted(cave.items()):
    g204 = struct.unpack_from('<I', k204, a - 0x80010000)[0]
    gc1 = struct.unpack_from('<I', kc1, a - 0x80010000)[0]
    if g204 != n or gc1 != n:
        bad.append((a, n, g204, gc1))
print(f'[A] patcher cave: {len(cave)} words, 0x{min(cave):x}..0x{max(cave)+4:x}; '
      f'mismatches vs 204/C1: {len(bad)}')
for a, n, g, c in bad[:6]:
    print(f'    0x{a:08x}: patcher {n:#010x}  204 {g:#010x}  C1 {c:#010x}')

# ---- B. label assembler with the two new kinds (sll, jr)
def asm_at(start, prog):
    labels, pc = {}, start
    for p in prog:
        if p[0].startswith(':'):
            labels[p[0]] = pc
        else:
            pc += 4
    words = []
    pc = start
    for p in prog:
        if p[0].startswith(':'):
            continue
        kind, *a = p
        a = [labels.get(x, x) if isinstance(x, str) else x for x in a]
        if kind == 'sll':
            rt, rd, sa = a
            w = (pk.R[rt] << 16) | (pk.R[rd] << 11) | (sa << 6)
        elif kind == 'jr':
            (rs,) = a
            w = (pk.R[rs] << 21) | 0x08
        elif kind == 'beq':
            rs, rt, t = a
            w = pk.br(4, rs, rt, pc, t)
        else:
            w = pk.ins(pc, kind, *a)
        words.append((pc, w))
        pc += 4
    return labels, words

# ---- C. the settings_v1 blocks
EXIT = 0x803d5c3c          # :exit in the shipped cave (j PUT_EXIT)
IIR_DO = 0x803d5cdc         # :iir_do in the shipped cave
RETURN_V13 = 0x8034B710     # es9038_test jal I2C_WRITE (merge returns here)

LADDER = [                  # replaces the 10-word ==9/==10 ladder in place
    ('sltiu', 'v0', 's0', 13),
    ('beqz',  'v0', EXIT),          # >= 13 -> ignore (stock behaviour)
    ('addiu', 'v1', 's0', -9),      # delay slot (v1 dead at :exit)
    ('sll',   'v1', 'v1', 1),       # v1 = (value-9)<<1 -> iir bits 0/2/4/6
    ('j',     IIR_DO),
    ('nop',),
    ('nop',), ('nop',), ('nop',), ('nop',),      # pad over the old ladder tail
]

MERGE13 = [                 # reg 7 + reg 13 fold on es9038_test raw writes
    (':m',),
    ('lw',    'a0', -0x4A9C, 's1'),  # replay the hooked client load (0x8034b704)
    ('lui',   'v1', 0x804f),
    ('addiu', 'v1', 'v1', -0x1bd0),  # v1 = REGCACHE 0x804ee430
    ('li',    'v0', 7),
    ('beq',   'a1', 'v0', ':m7'),    # a1 = reg index (delay slot kept at 0x8034b708)
    ('li',    'v0', 13),
    ('bne',   'a1', 'v0', ':out'),   # neither 7 nor 13: pass through untouched
    ('nop',),
    # reg 13: fold caller's [7:5] (jitter/thd/dither), preserve cache [4:0]
    ('lw',    'a2', 0x6c, 'v1'),     # cache[13].val @0x804ee49c
    ('lbu',   'v0', 0x11, 'sp'),     # the written byte
    ('andi',  'v0', 'v0', 0xE0),
    ('andi',  'a2', 'a2', 0x1F),
    ('or',    'a2', 'a2', 'v0'),
    ('sw',    'a2', 0x6c, 'v1'),
    ('sb',    'a2', 0x11, 'sp'),     # the raw chip write carries the merged byte
    ('j',     ':out'),
    ('nop',),
    # reg 7: fold caller's iir_bw [2:1], preserve the rest (unchanged semantics)
    (':m7',),
    ('lw',    'a2', 0x3c, 'v1'),     # cache[7].val @0x804ee46c
    ('lbu',   'v0', 0x11, 'sp'),
    ('andi',  'v0', 'v0', 0x06),
    ('andi',  'a2', 'a2', 0xF9),
    ('or',    'a2', 'a2', 'v0'),
    ('sw',    'a2', 0x3c, 'v1'),
    ('sb',    'a2', 0x11, 'sp'),
    (':out',),
    ('j',     RETURN_V13),
    ('addiu', 'a2', 'zero', 1),      # replay 0x8034b70c in the delay slot
]

DPLL_GET = [                # readback get: ucontrol->value[0] = [0x8058b568]
    ('lui',   'v0', 0x8059),
    ('lw',    'v0', -0x4A98, 'v0'),  # the put's stored value @0x8058b568
    ('sw',    'v0', 0x48, 'a1'),      # ucontrol value at +0x48 (as both puts read)
    ('move',  'v0', 'zero'),          # success
    ('jr',    'ra'),
    ('nop',),
]

# ---- D. C1-S word tables (fragment 0x803d5e80..0x803d5f00, 128 B)
_, m13 = asm_at(0x803d5E80, MERGE13)
_, get = asm_at(0x803d5E80 + 4 * len(m13), DPLL_GET)
_, lad = asm_at(0x803d5CB4, LADDER)
end = 0x803d5E80 + 4 * (len(m13) + len(get))
print(f'[D] C1-S fragment use: MERGE13 {len(m13)}w @0x803d5e80, '
      f'get {len(get)}w @0x{get[0][0]:x}, end 0x{end:x} '
      f'(scratch 0x803d5f00: {"OK" if end <= 0x803d5f00 else "OVERFLOW"})')

rows = []
for a, n in lad:
    rows.append((a, struct.unpack_from('<I', kc1, a - 0x80010000)[0], n))
for a, n in m13 + get:
    old = struct.unpack_from('<I', kc1, a - 0x80010000)[0]
    assert old == 0, f'cave fragment not zero at {a:#x}'
    rows.append((a, old, n))
# single-word patches (old values read from the C1 image, verified literals)
o = struct.unpack_from('<I', kc1, 0x8034b704 - 0x80010000)[0]
assert o == 0x080F571D, hex(o)
rows.append((0x8034b704, o, (2 << 26) | ((0x803D5E80 >> 2) & 0x3FFFFFF)))
o = struct.unpack_from('<I', kc1, 0x8034cd94 - 0x80010000)[0]
assert o == 0x2C42000F, hex(o)
rows.append((0x8034cd94, o, 0x2E020010))
o = struct.unpack_from('<I', kc1, 0x8041d994 - 0x80010000)[0]
assert o == 0x8034B318, hex(o)
rows.append((0x8041d994, o, get[0][0]))

print('\n# C1-S word patches: {vaddr: (expected_old, new)}')
for a, old, new in rows:
    print(f'    0x{a:08x}: (0x{old:08x}, 0x{new:08x}),')
print(f'# {len(rows)} words total')

# ---- E. v205 layout: assemble the full new program at CAVE
IIRAPPLY_V205_HEAD = [
    (':iir9',),                       # keep the name: the NOS bne targets it
    ('sltiu', 'v0', 's0', 13),
    ('beqz',  'v0', ':exit'),
    ('addiu', 'v1', 's0', -9),
    ('sll',   'v1', 'v1', 1),
    ('j',     ':iir_do'),
    ('nop',),
]
prog = (pk.FIX1 + pk.NOS + MERGE13 + IIRAPPLY_V205_HEAD + [
    (':iir_do',),
    ('lui',  'a0', 0x804f),
    ('addiu','a0', 'a0', -0x1bd0),
    ('lw',   's1', 0x84, 'a0'),
    ('lw',   's2', 0x8c, 'a0'),
    ('lw',   'v0', 0x3c, 'a0'),
    ('andi', 'v0', 'v0', 0xF9),
    ('or',   'v0', 'v0', 'v1'),
    ('sw',   'v0', 0x3c, 'a0'),
    ('jal',  pk.VOL_A), ('li', 'a0', 255),
    ('jal',  pk.VOL_B), ('li', 'a0', 255),
] + pk.delay200(':d3') + [
    ('jal',  pk.REG_WRITE), ('li', 'a0', 7),
    ('j',    pk.PUT_AFTER), ('nop',),
] + [(':dpll_get',)] + DPLL_GET)
labels, words = asm_at(pk.CAVE, prog)
print(f'\n[E] v205 cave: {len(words)} words, ends 0x{pk.CAVE + 4*len(words):x} '
      f'(CAVE_BUF 0x{pk.CAVE_BUF:x}: {"OK" if pk.CAVE + 4*len(words) <= pk.CAVE_BUF else "OVERFLOW"})')
for k in (':m', ':m7', ':out', ':iir9', ':iir_do', ':dpll_get'):
    if k in labels:
        print(f'    {k:9s} -> 0x{labels[k]:x}')
