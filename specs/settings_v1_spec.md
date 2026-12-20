# DPS-L2 settings layer v1 — implementation spec

2026-12-15, dps-l2-rea session. Everything below is decoded to the
instruction level and machine-verified; the evidence index is in
Appendix B. Companion summary: `docs/sota_report.md` §V26.

## 0. Locked decisions (owner, 2026-12-14/15) — what ships

| Setting | Surface | Values | Image default |
|---|---|---|---|
| IIR bandwidth | **scale dialog** (DSD-Gain style, settings v1.1) | 47.44 / 50 / 60 / 70 kHz → Digital Filter values 9/10/11/12 | **50 (reg7 0x42)** — the stock V1.3 image value since 206r3 (was the forced 47.44, the mod author's "V1.1 sound"; the kernel patch-0 cache default stays 0x40 and the boot reg-7 merge moves it to 0x42 when no pick exists) |
| DPLL bandwidth | **scale dialog** (DSD-Gain style, settings v1.1) | 15 / 10 / 5 / 1 / Off → `Set Dpll` 15/10/5/1/0 | **15 (reg12 0xFA, the stock cache)** — displayed since 206r3 (the row previously displayed the A2l-era 1; since §29.13/VER 52 the boot reapply ASSERTS the displayed default on every boot instead of staying conditional) |
| Jitter Eliminator | cycle row, On/Off | reg13 bit5 (1 = on) | **Off (reg13 0xC0, stock)** — since 206r3 (previously displayed On) |
| Dither | cycle row, On/Off | reg13 bit7 (**0 = on**, active-low) | Off |
| THD Compensation | cycle row, On/Off | reg13 bit6 (**0 = on**, active-low) | Off |

⚠ **206r3 (§29.12)**: the absent-state defaults above were aligned
to the **stock image** by the owner's decision — a factory reset and
a fresh flash both land on stock now, and every Digital Filter pick
re-asserts the saved IIR through the reg-7 merge (the kernel's
NOS-exit path writes reg 7 with the patch-0 ori 0x40 regardless of
the row state).
| `Set Dpll` readback | kernel get patch (default on) | `amixer cget` returns the true last-set value | — |

⚠ **Polarity correction** (datasheet reg13, verified §V26): bits [7]
`ns_dither_enb` and [6] `thd_enb` are *disable* bits — `1` = off.
The earlier session shorthand "A2l 0xE0 = all three on" was wrong:
**0xE0 = jitter eliminator ON, dither OFF, THD OFF** (ESS default is
0x20 = all on; HiBy ships 0xC0 = all off). A2l was chosen by ear with
0xE0; the defaults above keep it, and the UI labels tell the truth.
If you ever want all-on as default, that's reg13 = 0x20 — one byte.

Kernel-side pieces (both bases): **H1** IIR 4-state ladder,
**H2** reg-13 merge cave (the reg-7 fold's clone, extended),
**H3** DPLL Off word, **H4** readback get, **H5** A2l image
defaults. No new ALSA kcontrols (deferred to v2 by owner decision —
space now exists for them, §V24.3, but the merge-cave is the
smallest device-proven pattern).

## 1. The patcher map (reconciled 2026-12-15)

- `mod/patch_kernel_v13.py` — patches the **stock V1.3** UIMAGE.
  **It is the patcher that built 204** (verified: importing it and
  assembling its cave reproduces the shipped 204 *and* C1 cave bytes
  word-for-word, 101 words, 0 mismatches).
- `mod/patch_kernel.py` — the **V1.1-kernel** patcher (its addresses
  `REG_WRITE 0x8034b714 / VOL_A 0x8034b860 / CAVE 0x803d5560` are
  the V1.1 column; `patch_kernel_v13.py` documents the +0x78..+0x3f8
  port deltas). The earlier "two different layouts" worry was these
  being two stacks, not two generations.
- `mod/patch_v13_iir.py` — the V1.3 IIR-restore patch, already
  folded in as fix "0" of the v13 patcher.
- `mod/libdpsmod.c` = .so **v9** (V1.3 player, 8 filters + NOS + reel
  — no rows/picker). `mod/libdpsmod/libdpsmod_v11.c` = .so **v5**
  (V1.1 player, 3-entry filter menu only). The **shipped 204 .so =
  DPSMOD_FINAL v12.9** (filter picker + IIR row, §V23.5) — its
  source **is now in the repo** (commit 131ccf6):
  `libdpsmod/libdpsmod_trace.c` (1,564 lines, `VER 42`,
  `DPSMOD_FINAL 1`; the committed `libdpsmod_trace.so` rebuild is
  byte-identical to the shipped 2.0.4 binary). Part 2 is written
  as line-level edits against it.
- `mod/build_v13.sh` = the **V1.3-stack build flow** (kernel +
  player + theme + ubifs + repack). Its line 22 still compiles
  `libdpsmod.c` (v9!) — retarget to `libdpsmod_trace.c` for v205
  (§3.1). (`mod/build_all.sh` builds the V1.1 stack:
  `patch_kernel.py` + `libdpsmod_v11.c` — the Appendix A target.)

## Part 1 — kernel

Contracts shared by every hunk below (all verified this session):

- `es9038_pro_digital_filter_put` @0x8034bc14 (V1.3): value from
  `ucontrol+0x48`; `PUT_CHECK 0x8034bc58` (beqz→exit, delay slot
  `li v0,5`), `PUT_STOCK 0x8034bc60`, `PUT_REG7 0x8034bcb8`,
  `PUT_AFTER 0x8034bcc0`, `PUT_EXIT 0x8034bcec`. The epilogue does
  `move v0,zero` before `jr ra` → **v0 is dead at both exits**;
  PUT_AFTER expects s1/s2 = saved volumes (the IIR block loads them).
- `set_es9038_put`… `es9038_pro_set_dpll_put` @0x8034cd58: value from
  `ucontrol+0x48`, stores it to the global **@0x8058b568**, then
  `addiu v0,s0,-1; sltiu v0,v0,0xf` (valid 1..15) and calls
  `set_es9038_pcm_bandwidth` @0x8034cc0c.
- `set_es9038_pcm_bandwidth(value)`: for rates < 2,825,984 Hz (all
  PCM) it writes **reg12 = (reg12 & 0x0F) | (value << 4)** verbatim
  and pushes cache regs 1 and 12 to the chip; ≥ 2.826 MHz (DSD64+)
  it forces 0xE/0xF regardless. So **value 0 = DPLL Off is a PCM
  state**; DSD keeps the vendor's forced bandwidths. Cache-coherent,
  resume-safe (resume re-writes the cache).
- `es9038_test` raw write path: `0x8034b704 lw a0,-0x4a9c(s1)`
  (client), delay `0x8034b708 lbu a1,0x10(sp)` (**a1 = reg index**),
  `0x8034b70c addiu a2,zero,1`, `0x8034b710 jal I2C_WRITE`, delay
  `0x8034b714 addiu a3,sp,0x11` (**the buffer byte = sp+0x11**).
  One-field mode = raw read → printk (dmesg readback, any register).
- Reg cache: `{u32 reg_no; u32 val}` × 24 @ **0x804ee430**;
  cache[7].val @0x804ee46c, cache[13].val @0x804ee49c.
- kcontrol array (stock V1.3): `snd_kcontrol_new` stride 0x30,
  `.get` field at **+0x14**. `Set Dpll` entry @0x8041d980 → get
  field @0x8041d994 = `es9038_pro_dummy_get` (0x8034b318:
  `jr ra; move v0,zero`).

### 1.1 (H1) IIR 4-state ladder

Semantics: Digital Filter values 9..12 → iir_bw = (value−9)<<1 →
cache[7] bits [2:1] = 0/1/2/3 → 47.44 / 50 / 60 / 70 kHz (nominal;
corners scale ×fs/44100 — at 48k: 51.6 / 54.4 / ~65.6 / ~76.2 kHz).
Value ≥ 13 → ignored (stock behavior, unchanged). Values 0..8 keep
the stock shapes + NOS dispatch — untouched by this hunk.

**v205** — edit `patch_kernel_v13.py`:

1. Add to `ins()` (one-liners):

```python
    if kind == 'beq':   rs, rt, t = a;   return br(4, rs, rt, pc, t)
    if kind == 'sll':   rt, rd, sa = a;  return (R[rt] << 16) | (R[rd] << 11) | (sa << 6)
    if kind == 'jr':    (rs,) = a;       return (R[rs] << 21) | 0x08
```

2. Replace the `:iir9`/`:iir10` compare head (10 words) of
   `IIRAPPLY` with this 7-word arithmetic form — **keep the label
   name `:iir9`** (the NOS block's `bne s0,v0,:iir9` needs no edit),
   and keep `:iir_do` + the rest of the block unchanged:

```python
IIRAPPLY = [
    # ---- 5b. settings_v1: values 9..12 = IIR bandwidth (4 states) ----
    # 9..12 -> iir_bw = (value-9)<<1;  >= 13 -> ignore.  v0 is dead at
    # both put exits (epilogue `move v0,zero` @0x8034bcfc), so the beqz
    # delay slot may clobber v1 freely.
    (':iir9',),
    ('sltiu', 'v0', 's0', 13),
    ('beqz',  'v0', ':exit'),
    ('addiu', 'v1', 's0', -9),      # delay slot: v1 = value-9
    ('sll',   'v1', 'v1', 1),       # v1 = {0,2,4,6} -> iir bits
    ('j',     ':iir_do'),
    ('nop',),
    (':iir_do',),
    ('lui',  'a0', 0x804f),
    ('addiu','a0', 'a0', -0x1bd0),          # a0 = REGCACHE
    ('lw',   's1', 0x84, 'a0'),             # save vol B (PUT_AFTER contract)
    ('lw',   's2', 0x8c, 'a0'),             # save vol A
    ('lw',   'v0', 0x3c, 'a0'),             # cached reg 7
    ('andi', 'v0', 'v0', 0xF9),
    ('or',   'v0', 'v0', 'v1'),
    ('sw',   'v0', 0x3c, 'a0'),
    ('jal',  VOL_A), ('li', 'a0', 255),
    ('jal',  VOL_B), ('li', 'a0', 255),
    *delay200(':d3'),
    ('jal',  REG_WRITE), ('li', 'a0', 7),
    ('j',    PUT_AFTER), ('nop',),
]
```

**C1-S** — in-place rewrite of the shipped ladder (the C1/204 cave
cannot be relaid; all external branch targets are preserved:
NOS still branches to 0x803d5cb4, `:exit` 0x803d5c3c and
`:iir_do` 0x803d5cdc are untouched). Words for the
`direct 204-kernel word patches` dict in `build_c1_upt.py`:

```python
    # H1: IIR ladder ==9/==10 -> arithmetic 9..12 (values <13 -> v1=(v-9)<<1)
    0x803d5cb4: (0x24020009, 0x2E02000D),   # li v0,9        -> sltiu v0,s0,13
    0x803d5cb8: (0x16020003, 0x1040FFE0),   # bne s0,v0,+3   -> beqz v0,:exit
    0x803d5cbc: (0x00000000, 0x2603FFF7),   # nop (delay)    -> addiu v1,s0,-9
    0x803d5cc0: (0x080F5737, 0x00031840),   # j :iir_do      -> sll v1,v1,1
    0x803d5cc4: (0x00001821, 0x080F5737),   # move v1,0      -> j :iir_do (0x803d5cdc)
    0x803d5cc8: (0x2402000A, 0x00000000),   # li v0,10       -> nop (delay)
    0x803d5ccc: (0x1602FFDB, 0x00000000),   # bne s0,v0,:exit-> nop (dead)
    0x803d5cd0: (0x00000000, 0x00000000),   # nop            -> nop (dead)
    0x803d5cd4: (0x080F5737, 0x00000000),   # j :iir_do      -> nop (dead)
    0x803d5cd8: (0x24030002, 0x00000000),   # li v1,2 (delay)-> nop (dead)
```

(`:iir_do` at 0x803d5cdc is unchanged; the four trailing rows only
zero the now-dead ladder tail so cave disassembly stays honest.)

### 1.2 (H2) reg-13 merge cave — MERGE13

Mechanism (owner-locked): the shipped 16-word reg-7 fold stub
extended in place to also serve reg 13. Entered from the
`es9038_test` raw-write hook with a1 = reg index (the delay-slot
`lbu a1,0x10(sp)` runs first); folds **only the register's own bit
field** into the cache, preserves everything else, rewrites the
i2c buffer byte at sp+0x11 so the raw write carries the merged
value, and returns to the stock `jal I2C_WRITE`. Resume-safe by
construction (the resume burst re-writes the cache).

- reg 7: fold the written byte's `[2:1]` (iir_bw), keep cache
  `[7:3]` + `[0]` — semantics identical to the shipped stub.
- reg 13: fold the written byte's `[7:5]` (dither/thd/jitter), keep
  cache `[4:0]` (reserved bits untouched).
- any other reg: passes through unmodified (stock raw write).

**v205** — in `patch_kernel_v13.py`, replace the whole `MERGE`
block with `MERGE13` (entry label stays `:merge` so `build()`'s
`P(0x8034B704, 0x8E24B564, 'j', L[':merge'])` is untouched):

```python
MERGE13 = [
    # ---- 0b (settings_v1): es9038_test raw writes to reg 7 AND reg 13
    # merge their own bit fields into the reg cache; all else passes
    # through.  Entered at the write path (0x8034b704 -> j :merge; the
    # delay slot at 0x8034b708, lbu a1,0x10(sp) = reg index, runs first).
    (':merge',),
    ('lw',    'a0', -0x4A9C, 's1'),      # replay the hooked client load (v10.1 lesson)
    ('lui',   'v1', 0x804f),
    ('addiu', 'v1', 'v1', -0x1bd0),      # v1 = REGCACHE 0x804ee430
    ('li',    'v0', 7),
    ('beq',   'a1', 'v0', ':m7'),        # delay slot:
    ('li',    'v0', 13),                 #  ...v0 = 13 (runs either way)
    ('bne',   'a1', 'v0', ':out'),       # neither 7 nor 13 -> untouched
    ('nop',),
    # reg 13: fold [7:5] (dither/thd/jitter), preserve cache [4:0]
    ('lw',    'a2', 0x6c, 'v1'),         # cache[13].val @0x804ee49c
    ('lbu',   'v0', 0x11, 'sp'),         # the written byte
    ('andi',  'v0', 'v0', 0xE0),
    ('andi',  'a2', 'a2', 0x1F),
    ('or',    'a2', 'a2', 'v0'),
    ('sw',    'a2', 0x6c, 'v1'),         # cache slot
    ('sb',    'a2', 0x11, 'sp'),         # raw write carries the merged byte
    ('j',     ':out'),
    ('nop',),
    # reg 7: fold [2:1] (iir_bw), preserve shape/mute/reserved
    (':m7',),
    ('lw',    'a2', 0x3c, 'v1'),          # cache[7].val @0x804ee46c
    ('lbu',   'v0', 0x11, 'sp'),
    ('andi',  'v0', 'v0', 0x06),
    ('andi',  'a2', 'a2', 0xF9),
    ('or',    'a2', 'a2', 'v0'),
    ('sw',    'a2', 0x3c, 'v1'),
    ('sb',    'a2', 0x11, 'sp'),
    (':out',),
    ('j',     0x8034B710),               # back to the stock jal I2C_WRITE,
    ('addiu', 'a2', 'zero', 1),          #  replaying 0x8034b70c in its delay slot
]
```

and `build()` becomes:

```python
def build(nos):
    prog = FIX1 + (NOS if nos else []) + MERGE13 + IIRAPPLY + DPLL_GET
    L = asm(CAVE, prog)
    ...
    W(0x8041D994, 0x8034B318, L[':dpll_get'])   # H4: Set Dpll readback get
    ...
```

(The settings blocks assume the full build — `--no-nos` already
cannot resolve `:exit`/`:iir9` with IIRAPPLY present; 204 never
used it.)

**C1-S** — the C1 image keeps its shipped cave; add a standalone
MERGE13 in the only free fragment (0x803d5e80..0x803d5f00, 128 B,
verified all-zero, clear of the C1 set_samplerate transplant ending
at 0x803d5e80 and the scratch byte at 0x803d5f00) and repoint the
existing hook (the old 0x803d5c74 stub becomes inert dead code):

```python
    # H2: MERGE13 @0x803d5e80 (26 words) — reg-7 fold + new reg-13 fold
    0x803d5e80: (0x00000000, 0x8E24B564),   # lw a0,-0x4a9c(s1)  (client, replay)
    0x803d5e84: (0x00000000, 0x3C03804F),   # lui v1,0x804f
    0x803d5e88: (0x00000000, 0x2463E430),   # addiu v1,v1,-0x1bd0  (REGCACHE)
    0x803d5e8c: (0x00000000, 0x24020007),   # li v0,7
    0x803d5e90: (0x00000000, 0x10A2000C),   # beq a1,v0,:m7 (delay: next li)
    0x803d5e94: (0x00000000, 0x2402000D),   # li v0,13
    0x803d5e98: (0x00000000, 0x14A20011),   # bne a1,v0,:out
    0x803d5e9c: (0x00000000, 0x00000000),   # nop (delay)
    0x803d5ea0: (0x00000000, 0x8C66006C),   # lw a2,0x6c(v1)   cache[13].val
    0x803d5ea4: (0x00000000, 0x93A20011),   # lbu v0,0x11(sp)  the written byte
    0x803d5ea8: (0x00000000, 0x304200E0),   # andi v0,v0,0xe0  its [7:5]
    0x803d5eac: (0x00000000, 0x30C6001F),   # andi a2,a2,0x1f  keep cache [4:0]
    0x803d5eb0: (0x00000000, 0x00C23025),   # or a2,a2,v0
    0x803d5eb4: (0x00000000, 0xAC66006C),   # sw a2,0x6c(v1)
    0x803d5eb8: (0x00000000, 0xA3A60011),   # sb a2,0x11(sp)   merged i2c byte
    0x803d5ebc: (0x00000000, 0x080F57B8),   # j :out (0x803d5ee0)
    0x803d5ec0: (0x00000000, 0x00000000),   # nop (delay)
    0x803d5ec4: (0x00000000, 0x8C66003C),   # :m7  lw a2,0x3c(v1)  cache[7].val
    0x803d5ec8: (0x00000000, 0x93A20011),   # lbu v0,0x11(sp)
    0x803d5ecc: (0x00000000, 0x30420006),   # andi v0,v0,0x06   its iir_bw
    0x803d5ed0: (0x00000000, 0x30C600F9),   # andi a2,a2,0xf9
    0x803d5ed4: (0x00000000, 0x00C23025),   # or a2,a2,v0
    0x803d5ed8: (0x00000000, 0xAC66003C),   # sw a2,0x3c(v1)
    0x803d5edc: (0x00000000, 0xA3A60011),   # sb a2,0x11(sp)
    0x803d5ee0: (0x00000000, 0x080D2DC4),   # :out j 0x8034b710 (jal I2C_WRITE)
    0x803d5ee4: (0x00000000, 0x24060001),   #      addiu a2,zero,1 (delay slot)
    # H2 hook repoint: es9038_test write path -> MERGE13 (old stub 0x803d5c74 inert)
    0x8034b704: (0x080F571D, 0x080F57A0),   # j 0x803d5c74 -> j 0x803d5e80
```

Note for reg-13 writers (matters in Part 2): the fold takes the
written byte's [7:5] **verbatim** — writing `13 0x20` clears bits
7/6. Always send the full desired [7:5] pattern (the .so composes
it from its row states).

### 1.3 (H3) DPLL "Off" word

One word widens the put's validity check to 0..15 so value 0
reaches `pcm_bandwidth` → reg12 dpll_bw_serial = 0 = Off (PCM
rates; DSD keeps its forced 0xE/0xF). The new form uses `s0`
directly, so it is independent of the debug-path `v0 = value−1`
computation (delay-slot safe on both kernels — on V1.1 the
computation at 0x8034c954 sits in a branch delay slot; the patched
word at 0x8034c96c is not one).

**v205** (module level of `patch_kernel_v13.py`):

```python
# ---- 8. settings_v1: DPLL Off — accept Set Dpll value 0 ----
W(0x8034CD94, 0x2C42000F, 0x2E020010)   # sltiu v0,v0,0xf -> sltiu v0,s0,0x10
```

**C1-S**: `0x8034cd94: (0x2C42000F, 0x2E020010),` (stock word
verified present in the C1 image — C1 never touched this region).

Suggested extra anchors (both bases): `0x8034B714: 0x27A70011`
(the write-path buffer byte) and the two words above.

### 1.4 (H4) readback get for `ES9038_PRO Set Dpll`

The put stores every accepted-or-not value to 0x8058b568; the get
field (array entry +0x14, `0x8041d994`) is `dummy_get`. Patch it to
a 6-word stub: `ucontrol->[+0x48] = [0x8058b568]`, return 0. After
this, `amixer cget name='ES9038_PRO Set Dpll'` reports the true
last-set value (0..15) — the picker resyncs from it, and shell
verification gets an oracle.

```python
DPLL_GET = [
    # ---- 9. settings_v1: Set Dpll readback get ----
    (':dpll_get',),
    ('lui',   'v0', 0x8059),
    ('lw',    'v0', -0x4A98, 'v0'),      # [0x8058b568]: the put's stored value
    ('sw',    'v0', 0x48, 'a1'),          # ucontrol->value[0] (+0x48, as the put reads)
    ('move',  'v0', 'zero'),              # success
    ('jr',    'ra'),
    ('nop',),
]
# in build(), after asm():   W(0x8041D994, 0x8034B318, L[':dpll_get'])
```

**C1-S** (the fragment's tail, ending exactly at the scratch byte):

```python
    # H4: Set Dpll readback get @0x803d5ee8 (6 words) + get-field repoint
    0x803d5ee8: (0x00000000, 0x3C028059),   # lui v0,0x8059
    0x803d5eec: (0x00000000, 0x8C42B568),   # lw v0,-0x4a98(v0)  [0x8058b568]
    0x803d5ef0: (0x00000000, 0xACA20048),   # sw v0,0x48(a1)      ucontrol value
    0x803d5ef4: (0x00000000, 0x00001021),   # move v0,zero
    0x803d5ef8: (0x00000000, 0x03E00008),   # jr ra
    0x803d5efc: (0x00000000, 0x00000000),   # nop (delay)
    0x8041d994: (0x8034B318, 0x803D5EE8),   # kcontrol .get: dummy_get -> stub
```

Optional (considered, **not** recommended): a Digital Filter get
reading cache[7] raw would make `cget` print a register byte, not a
control value — skip it; debug reads go through `es9038_test`
(one-field mode → dmesg).

### 1.5 (H5) A2l image defaults

The probe writes the cache defaults to the chip, and the resume
burst re-writes the cache — so the defaults are cold-boot truth.
Device-proven pattern (expA images, C1 v4). Stock V1.3 *and* V1.1
both ship reg12 = 0xFA (dpll 15) and reg13 = 0xC0; reg7 0x42 (V1.3)
is already restored to 0x40 by the patcher's fix 0.
**[Still the shipped kernels' CACHE state — but since report §29.13
(VER 52) these A2l words are exactly why the userspace boot reapply
asserts the displayed defaults on every fresh boot: without it, a
factory-reset boot ran the chip at DPLL 1 / jitter ON while the rows
claimed stock. The patch words stand; the rows no longer lie about
them.]**

**v205**:

```python
# ---- 10. settings_v1: A2l image defaults ----
W(REGCACHE + 12 * 8 + 4, 0x000000FA, 0x0000001A)  # reg12: dpll_bw_serial 15 -> 1
W(REGCACHE + 13 * 8 + 4, 0x000000C0, 0x000000E0)  # reg13: jitter elim ON (0xE0)
```

**C1-S**: none — verified today: C1 v4 carries reg6=0x4E (ramp 6),
reg7=0x40, reg12=0x1A, reg13=0xE0 (full A2l) already.

### 1.6 Space audit

| base | before | after H1–H5 | free left |
|---|---|---|---|
| v205 cave (0x803d5ba0…) | 101 words, ends 0x803d5d34 | 113 words, ends **0x803d5d64** (`:merge` 0x803d5c74, `:iir9` 0x803d5cdc, `:iir_do` 0x803d5cf4, `:dpll_get` 0x803d5d4c) | 412 B to CAVE_BUF 0x803d5f00 |
| C1-S fragment | 128 B free at 0x803d5e80 | MERGE13 104 B + get 24 B = **exact fit**, ends at 0x803d5f00 (scratch byte untouched) | 0 B (next stop: the 3.6 KB of newly proven-clean rodata gaps, §V24.3) |

All words were generated and checked by
`dps-l2/analysis/tools/gen_settings_v1_words.py` (imports the real
patcher, reproduces the shipped cave with **0 mismatches**, then
emits the C1-S table and the v205 layout; rerun it after any edit).

## Part 2 — .so / UI (v12 source: `libdpsmod/libdpsmod_trace.c`)

**Source status — resolved (2026-12-16):** the v12 source is in
the repo: `libdpsmod_trace.c` (1,564 lines; `VER 42`,
`DPSMOD_FINAL 1` compiles the whole v10–v12 debug instrument away;
the committed `libdpsmod_trace.so` rebuild is byte-identical to
the shipped 2.0.4 binary). Note: `build_v13.sh` line 22 still
compiles `libdpsmod.c` (v9 — no rows/picker); retarget it to
`libdpsmod_trace.c` for v205 (§3.1).

Row layout after this part (play-settings list, stock rows 0–8):

| # | row | type | applies via |
|---|---|---|---|
| 9 | IIR Bandwidth: `<n>` kHz | cycle (exists) | `amixer cset '…Digital Filter' 9+v` |
| 10 | DPLL Bandwidth: `<v>` | picker (new) | `amixer cset '…Set Dpll' {15,10,5,1,0}` |
| 11 | Jitter Eliminator: On/Off | cycle (new) | `echo "13 0x<b>" > es9038_test` |
| 12 | Dither: On/Off | cycle (new) | idem (all three rows write the full byte) |
| 13 | THD Compensation: On/Off | cycle (new) | idem |

### 2.1 IIR 4 states — four small edits

1. `iir_lbl[2][26]` → `[4][26]`, adding
   `u"IIR Bandwidth: 60 kHz"`, `u"IIR Bandwidth: 70 kHz"`.
2. `iir_state()`: `if (v != 1) v = 0;` → `if ((unsigned)v > 3) v = 0;`
   (old 0/1 state files stay valid).
3. `iir_case_worker()`: `v = iir_state() ^ 1` → `v = (iir_state() + 1) & 3`;
   `amixer cset " MIXER " %d, v ? 10 : 9` → `%d, 9 + v`; adjust the
   log strings. (The click path is amixer → the kernel cave — values
   11/12 ride the existing mute/200 ms/write discipline; the row
   title update via `TR_GET_CHILD`/`orig_tv` already takes `iir_lbl[v]`.)
4. `iir_apply(v)` (boot reapply): `fprintf(f, "7 %d", v ? 2 : 0)` →
   `fprintf(f, "7 %d", v << 1)` (0/2/4/6 — MERGE13 folds [2:1]).

### 2.2 Rows 10–13: generalize the v12 plumbing (6 places)

⚠ corrected 2026-12-16 (implementation round): the original numbers
below were off by one — rows 9..13 are FIVE our-rows over stock
0..8, so the settings list has **14 rows** and the interceptor's
click bound must be `sltiu v1,s0,14` = **`0x2e03000e`** (the
spec's "13"/`0x2e03000d` would have left row 13 und dispatchable).

1. `tr_wrap_cnt`: `if (… && n == 9) n = 10;` → `n = 14`.
2. `row_patches` click bound `0x4a667c`: `0x2e03000a` →
   `0x2e03000e` (`sltiu v1,s0,10` → 14); `my_click_table[10]`/
   `my_click_saved[10]` → `[14]` (and the loops in
   `picker_click_table_off/on`).
3. `tr_wrap_lbl`: add rows 10..13 (state-carrying titles, see 2.3/2.4).
4. `row_init()`: `my_click_table[10..13]` = new case stubs → workers
   (clone `tr_case9_stub`'s pattern).
5. `row9_enter_wrap` + `lv_passthru` + `tr_create`'s row-9 block:
   generalize `sel == 9` to `sel >= 9 && sel <= 13` dispatch (row 9
   → iir worker; 10 → DPLL picker open; 11–13 → the reg-13 workers).
   The `sel == 1` ENTER-press swallow in `lv_passthru` stays (it
   guards the filter picker's opening tap).

### 2.3 DPLL picker (row 10)

Parameterize the v12 filter picker into a struct-driven instance
list (the filter picker becomes instance #1, restore-selection row
1; DPLL = #2, restore row 10). Per instance: entry count, label
callback, `cur()` (initial highlight), `apply(i)`:

- entries `{u"DPLL 15", u"DPLL 10", u"DPLL 5", u"DPLL 1", u"DPLL Off"}`
  → `amixer -q cset name='ES9038_PRO Set Dpll' 15|10|5|1|0`.
  (Drop the filter instance's `TR_DATA_SET(33, i)` for this one —
  DPLL has no sysdata key; its persistence is the state file.)
- state: `/data/mod/dpll` (decimal 0..15; **absent = 15**, the stock
  V1.3 cache since 206r3 — write it only when the user picks), `cur()`
  reads it; optionally cross-check `amixer cget` (true value after H4).
- everything else (adapter swap, row-bound 0 poke, cache clear,
  router wrap, `picker_show` repaint, v12.3 opening-release
  swallow, close/restore sequence) is instance-agnostic — reuse as-is.

### 2.4 reg-13 rows (11–13): cycle workers via `es9038_test`

Clone `iir_case_worker`'s shape (300 ms debounce, title update via
`TR_GET_CHILD`/`orig_tv`), but apply through `es9038_test`
(reg 13 has no kcontrol — that's what H2 is for):

- state files `/data/mod/jit`, `/data/mod/dith`, `/data/mod/thd`
  (`0`/`1` = the **displayed** On/Off; absent = the stock image
  defaults since 206r3: jit Off, dith Off, thd Off — reg 13 = 0xC0).
  **VER 54 (§29.13 round 3): all the settings rows (IIR, DPLL,
  reg-13, the scale dialogs) apply FIRST and commit their state
  file only after a successful cset/write** — a failed/NACKing apply
  keeps the previous value displayed and saved (the row claims what
  plays); the reg-13 worker composes its NEW value into the pattern
  byte (with the other two rows' saved state) so the apply-first
  order still lands the new pattern.
- any of the three writes the **full** [7:5] pattern (the MERGE13
  fold takes the byte's [7:5] verbatim, preserves [4:0]):

```c
int b = (dith == 0 ? 0x80 : 0) | (thd == 0 ? 0x40 : 0) | (jit ? 0x20 : 0);
/* 206r3 absent defaults compose to 0xC0 = the stock image value */
FILE *f = fopen(TESTNODE, "w");
if (f) { fprintf(f, "13 0x%X", b); fclose(f); }
```

- ⚠ polarity (datasheet, §V26): Dither On = bit7 **0**;
  THD Comp On = bit6 **0**; Jitter Elim On = bit5 **1**.
  (`1'b1: disable dither` / `disable THD compensation` /
  `enable jitter eliminator`.)

### 2.5 Boot reapply order (in `reapply()`)

1. filter: existing amixer reapply;
2. `iir_apply(iir_state())` — existing;
3. DPLL: if `/data/mod/dpll` exists → `amixer cset … Set Dpll <v>`;
4. reg-13: if any of the three state files exists → compose the
   byte (2.4) and write `13 0x<b>` once.
(The 6 s delay already covers probe completion; `hiby_player.sh`'s
safety net and mode bits are untouched.)

**[Superseded in place, report §29.13 (VER 52): the boot reapply now
asserts the DISPLAYED defaults UNCONDITIONALLY — the shipped kernels'
cache defaults are the A2l set (§1.5's patch words: reg12 0x1A, reg13
0xE0), so the conditional form above left a fresh boot running the
chip at the A2l values while the rows displayed stock. DPLL and the
reg-13 pattern are asserted on every boot through the driver cache
(`dpll_state()` / `reg13_apply()`, absent = 15 / 0xC0); steps 3–4
are no longer conditional, and an out-of-range saved filter skips
only the filter cset. The state paths are `/data/.dpsmod/*`, not the
`/data/mod/*` shorthand used in this spec's older sections.]**

### 2.6 Version discipline for the release

⚠ corrected 2026-12-16: the S92 mismatch does **not** start the
staged self-test (manual-only in v8) — it resets `/data/mod`.
Bump `VER` in `libdpsmod_trace.c` (42 → 43) and `VER` in
`S92_00_dpsmod` — but note **205p1r already shipped S92 VER 43**
(and the device's `/data/mod/ver` is now 43), so **v205 must use
S92 VER 44** for the first-boot state reset to trigger. Keep
`DPSMOD_FINAL 1` for the shipped build; the debug instrument
stays available for the bring-up session (`DPSMOD_FINAL 0`).

State after the 2026-12-16/17 crash round (report §29.6): the
scale-dialog fix ships as **`.so` VER 45 / S92 VER 46** (the
crashed VER-44/S92-45 pair is superseded; every functional .so
change bumps both, .so VER + 1 = S92 VER).

State after the 2026-12-17 wrap round (report §29.7): the
rebuilt-adapter identity fix ships as **`.so` VER 46 / S92 VER 47**
(the source + the overlay's S92 already carry these; the v3
firmware pair will ship them).

State after the 2026-12-18 device-round-5 / 206r2 round (report
§29.9): one delta from the flashed 206 pair — **`.so` VER 48 /
S92 VER 49 / `scrobbled` 1.5**, fixing the first 206 flash's field
findings: the FIR script's mute moved to regs 20–23 (the register
set the kernel cave's setters actually write — the 16/17 raw mutes
were never restored: the stuck mute), the Standard pick rides the
same script, the FIR boot reapply waits for the codec rails and
verifies via the reg-37 readback, the Digital Filter row shows the
NOS route marker while a character is engaged, and the scrobbler
gained the 1.5 DB-watch watchdog + S93 liveness logging.
`update_13_206r2.upt` md5 `34d970f7…`, `update_11_206r2.upt` md5
`338cbd9e…`; kernels byte-identical to the device-proven pair as
always. (The prior state — VER 47/48, the 206 build with the
round-5 bugs — is recorded in report §29.8.)

### 2.7 Settings v1.1: the DSD-Gain-style scale dialogs (rows 9/10)

The IIR and DPLL rows move from cycle/sub-list to the stock
"adjust dialog" — the scale-with-values popup the DSD Gain row
opens (play-set key-router case 2 → `lg_adjust_dialog_create`
@0x4730e0; Channel Balance case 8 uses the same creator, type 0).
Full decode in sota_report §V26 addendum 9; the essentials:

- `lg_adjust_dialog_create(activity, type)`: creates an
  `lg_dialog_msg` (class 8), stores build/close callbacks at
  dlg+0x7c/+0x80 (vtable +0x70), a type/step-count struct at
  dlg+0x48, then the vtable +0x5c call (0x478e20) opens the
  window as a child of the activity's window (geometry
  `(dlg, act, 0, 0xd2, 0x140, 0xf0)`), builds the frame views and
  CALLS the build callback; +0x74/+0x78 install the key and ring
  listeners on the content VG (dlg+0x28); `lg_dialog_set_timeout
  (dlg, 3000)` arms the 3 s idle auto-close.
- The build (stock 0x472d20) lays: content bg = `adjust\bg.png`,
  ONE 320x30 bar imageview (the scale image — ticks AND value
  text drawn into the PNG; stock type 1 = `dsd_scale.png`) at
  (0,0); N 8x10 pointer imageviews (`adjust\pointer.png`) at
  x = tick_x−3, y=5; a value-label textview (bg image id 0x91) at
  (5,5,44,20) whose +0x74 slot takes UTF-16 text.
- The key handler (0x472a60): ENTER/RETURN close via
  `(*(dlg+0x40))(dlg)` (the default close 0x476fa0 — the dialog
  list manager tears it down and calls the close callback);
  PREV/NEXT (codes 4/8) move — **applying live** (stock writes
  sysdata + calls the apply, e.g. `system_if_set_dsd_gain`).
- The pointer discipline (0x472160): show ptr[cur−1] and
  ptr[cur+1], hide ptr[cur] — steady state = all pointers visible
  EXCEPT the current step (the current position shows the bar's
  own thin tick — the stock "notch").

**The .so clone** (`libdpsmod_trace.c`, "settings v1.1" block, VER 45 —
the VER-44 build crashed on device and was fixed, report §29.6):
same shape, own data — our step counts (4 / 5), our own bar PNGs
`theme1/adjust/iir_scale.png` (ticks at 59/139/219/299, values
"47.44 50 60 70" drawn in) and `dpll_scale.png` (ticks at
59/119/179/239/299, "15 10 5 1 Off"), both derived from
`dsd_scale.png` by `mod/gen_scale_pngs.py`; our state files and
apply paths (IIR: `cset Digital Filter 9+v` — the mute discipline
per move; DPLL: `cset Set Dpll v`); NO stock sysdata writes. All
calls are direct (zero binary patches); images load by PATH
(`lg_image_load` @0x45e5e0 path mode — the id→path table
@0x729344 is untouched). ENTER on rows 9/10 opens the dialog
(`row_enter_dispatch`), with fallback to the old cycle/picker if
the open fails. The close refreshes the row title through the
proven `TR_GET_CHILD`/`orig_tv` idiom instead of stock's activity
restart (a restart would recreate the play-set adapter and lose
the v12 poke). The opening ENTER's release is swallowed (the
v12.3 lesson, 400 ms guard), and `lv_passthru` returns handled
while the dialog owns the screen.

⚠ The VER-44 crash (the round's lesson, §29.6): every vtable-slot
call must dereference the slot — `(*(tr_vmethod_t *)((char *)obj
+ off))(obj, arg)`. The single-star form
`(*(tr_vmethod_t)((char *)obj + off))(obj, arg)` calls the slot's
*address* as code — it compiles silently, crashes instantly, and
no open-failure guard can catch it. Eight sites carried it; all
fixed in VER 45. Grep for `(\*(tr_vmethod_t)(` when writing slot
calls.

The harness (`tests/scale_harness.c`, wired as `nix flake check`)
is the regression gate for this block — run it after any edit
here; the report's §29.6 documents what it covers and what only
a flash can.

Assets: the two PNGs ship in the rootfs at
`usr/resource/litegui/theme1/adjust/` (mode 0644, root-owned — the
inode histogram gains exactly 2×0644).



## Part 3 — build & flash

### 3.1 v205 (your tree — or this machine; the toolchains are identical)

**Proven 2026-12-16:** this repo's `nix develop .#fwbuild` shell
(zig 0.17.1 + mkfs.ubifs + fontTools/Pillow) rebuilds
`libdpsmod_trace.c` **byte-identical** to the shipped 2.0.4 .so
(md5 `10b954da…`), and `patch_kernel_v13.py` here reproduces the
shipped 204 kernel **byte-for-byte**. Either environment works;
build wherever is convenient.

1. Apply §1.1–1.5 edits to `mod/patch_kernel_v13.py`.
2. Implement Part 2 (§2.1–2.6) in `mod/libdpsmod/libdpsmod_trace.c`
   (keep `DPSMOD_FINAL 1`; bump `VER`).
3. In `mod/build_v13.sh`, retarget the .so compile: line 22–23
   `"$M/libdpsmod/libdpsmod.c"` → `"$M/libdpsmod/libdpsmod_trace.c"`.
   (Note `libdpsmod.c` v9 no longer compiles standalone — the shared
   `keymap.inc` references v12 symbols — so the retarget is required,
   not optional.)
4. Bump the S92 `VER` (§2.6) — the staged self-test + `/data/mod`
   reset then guard the first boot automatically.
5. `repack_upt.py` + the SYSTEM.UBI ≤ 42,663,936 B guard are
   already wired — no size concerns (the kernel hunks add ~440 B
   of cave words inside the same compressed image).

The full themed flow additionally needs the `dps-l2/litegui`
theme tree (not yet in the repo); without it everything except the
theme/font steps runs — a stock-theme firmware is fully functional
for bring-up.

**Better (proven 2026-12-16): build v205 from 204's own rootfs —
no theme source needed at all.** `update_204.upt`'s SYSTEM.UBI
extracts to the complete themed rootfs (62 MB: fitted litegui
theme, SST-merged `msyh.ttf`, 60 HD turntable frames, V1.1 English
strings, DPSMOD_FINAL `.so` — md5-verified — `hiby_player.sh`,
S92/S93/S95, scrobbled). The local recipe:

```sh
# 1. extract the base rootfs (once):
python3 -c "…repack_upt.dir_records → /tmp/opencode/204_SYSTEM.UBI"
# ⚠ TRAP (cost a boot-looped flash, 2026-12-16): plain ubireader_extract_files
#    DROPS ALL FILE MODES/OWNERSHIP (every regular file becomes 0644, non-
#    executable) — rcS then can't run and the device loops into the updater.
#    Always extract with -k under fakeroot, and run mkfs under the SAME
#    fakeroot state so ownership/modes flow into the image:
fakeroot -s /tmp/opencode/fk.state -- \
    ubireader_extract_files -k /tmp/opencode/204_SYSTEM.UBI -o rootfs_204
# verify before flashing: raw-scan the built image's inode mode histogram —
# it must match the source image's (see sota_report §V26 addendum 5).
# 2. kernel: patch_kernel_v13.py (with §1 hunks) → UIMAGE.BIN
# 3. rootfs: cp -a rootfs_204 rootfs_v205;
#    install the new libdpsmod.so (zig cc, §2);
#    bump VER in etc/init.d/S92_00_dpsmod (42 → 43)
# 4. MAXLEB=1024 build_ubifs.sh rootfs_v205 out/SYSTEM.UBI
# 5. repack_upt.py L2-V1.3/update.upt out/update_v205.upt \
#       UIMAGE.BIN=… SYSTEM.UBI=…
```

(The `dps-l2/litegui` source tree is then only needed to *re-design*
the theme, not to build firmware. 204's S92 already carries the
staged self-test at VER 42 — the mismatch on bump is what triggers
the safe first-boot sequence.)

### 3.2 C1-S (this repo) — now `update_11_205.upt` (built 2026-12-16)

`build_c1_upt.py` builds the C1 kernel; **`build_c1s_upt.py`**
(dps-l2/analysis/tools) extends it: it re-runs the C1 build
(verify-then-write, full audits), applies the **45-word table**
from §1.1/1.2/1.3/1.4 (every `expected_old` re-asserted against
the freshly built C1 kernel; emitted by
`gen_settings_v1_words.py`), audits that the result differs from
the C1 kernel only inside the 5 declared settings spans, wraps
the uImage member (stock header, regenerated dsize/crc/hcrc) and
repacks the 204-base ISO with the current SYSTEM.UBI →
`update_11_205.upt` (46,360,576 B).

**Current shipped pair (v2, 2026-12-17 — the scale-dialog fix):**
`update_11_205.upt` md5 `edf036ad…`, `update_13_205.upt` md5
`ecc70421…`. The rootfs is **identical in both** (the `.so`
VER 45 with the fixed scale dialogs + the two bar PNGs, S92
VER 46, S89adb) — the settings UI is clock-independent (the
player binary is 204's in both images; the kernel interfaces —
amixer controls and `es9038_test` — are address-independent).
`update_13_205.upt` = the same rootfs + the part-1 kernel
(`uimage_205p1`, the 1.3-clock twin; UIMAGE md5 `80012db2…`).

Superseded v1 pair (2026-12-16, crashed scale dialogs, report
§29.6): `update_13_205` md5 `2cfb06e9…`, `update_11_205` md5
`18e3f9ec…`.

(Historical design notes: the 45-word table's `expected_old`
values were first verified against the shipped C1 v4 image
(md5 f9e7e7df…) during the 2026-12-15 session, including the
two-stage plan — **C1-S v0** kernel-words-only with the shipped
.so (shell-only settings), **C1-S v1** with the full UI .so.
`update_11_205.upt` is the v1 form, superseding both stages.)

### 3.3 Shell acceptance tests (both firmwares, after flash)

**Getting a shell:** `adb shell` over USB. ⚠ 2026-12-16
correction: the S92 VER bump does **not** arm the staged
self-test (S92 v8 writes `stage=done` on mismatch; the self-test
is manual-only: `echo 1 > /data/mod/stage; reboot`). adb itself
is dead on V1.2+ stock (HiBy renamed S90adb → K90adb, never
started) — re-enabled in mod images by the `S89adb` script
(V1.1's start recipe: gadget `mass_storage,adb` +
`/sbin/adbserver.sh`). Host:
`nix shell nixpkgs#android-tools -c adb devices`.

```sh
T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test
# H1: IIR 4 states (both routes):
amixer cset name='ES9038_PRO Digital Filter' 12   # 70 kHz
echo 7 > $T; dmesg | tail -n 3                    # reg7 bits [2:1] = 3
amixer cset name='ES9038_PRO Digital Filter' 11; amixer cset name='ES9038_PRO Digital Filter' 9
amixer cset name='ES9038_PRO Digital Filter' 13   # ignored (stock behavior)
# H3 + H4: DPLL Off + readback truth:
amixer cset name='ES9038_PRO Set Dpll' 0
amixer cget name='ES9038_PRO Set Dpll'            # -> : values=0
echo 12 > $T; dmesg | tail -n 3                   # reg12 = 0x0A (dpll nibble 0)
amixer cset name='ES9038_PRO Set Dpll' 1; amixer cget name='ES9038_PRO Set Dpll'
# H2: reg-13 folds (cache merge; raw readback shows the merged byte):
echo "13 0x20" > $T; echo 13 > $T; dmesg | tail -n 3   # 0x20 (others cleared!)
echo "13 0xE0" > $T; echo 13 > $T; dmesg | tail -n 3   # 0xE0
echo "7 0x06"  > $T; echo 7  > $T; dmesg | tail -n 3   # shape preserved, iir=3
# H5 defaults: after a cold boot, before touching anything:
echo 12 > $T; dmesg | tail -n 3                   # 0x1A
echo 13 > $T; dmesg | tail -n 3                   # 0xE0
# coherence: NOS + shapes regression (picker 8/8), suspend/resume with a
# DPLL + reg-13 setting (must survive), rate change 44.1 <-> 48 <-> DSD.
```

### 3.4 What is explicitly *not* in v1

New ALSA kcontrols (~850 B, now fits — v2), FIR personalities
(v2; es9038_test reaches regs 32/33/37 so a userspace push is
possible even without new space), About rebrand (parked), any
DPLL/DSD-rate interaction changes (DSD keeps vendor bandwidths).

## Appendix A — V1.1-kernel port (`patch_kernel.py`)

The V1.1 stack (build_all.sh's current target) can take the same
settings layer on the kernel side. All addresses verified today
against the stock V1.1 kernel; the driver is instruction-identical
(V1.3 = V1.1 +0x78..+0x3f8, filter put delta 0x22c):

| item | V1.3 | V1.1 |
|---|---|---|
| cave | 0x803d5ba0 (region to 0x803d5f00) | **0x803d5560** (region to 0x803d5f00; ~2.4 KB — no transplant) |
| `sltiu v0,v0,0xf` DPLL site | 0x8034cd94 | **0x8034c96c** |
| Set Dpll kcontrol entry / `.get` | 0x8041d980 / 0x8041d994 (dummy_get 0x8034b318) | 0x8041d980 / **0x8041d994** (dummy_get **0x8034b2a8**) |
| es9038_test write hook (orig `lw a0,-0x4a9c(s1)` = 0x8E24B564) | 0x8034b704 | **0x8034b68c** |
| merge return (`jal I2C_WRITE`) | 0x8034b710 | **0x8034b698** |
| `PUT_STOCK / PUT_AFTER / PUT_EXIT` | 0x8034bc60 / 0x8034bcc0 / 0x8034bcec | **0x8034ba34 / 0x8034ba94 / 0x8034bac0** |
| reg12/reg13 stock cache defaults | 0xFA / 0xC0 | 0xFA / 0xC0 (reg7 already 0x40) |

Add to `patch_kernel.py` (which currently has fixes+NOS only):
the `IIRAPPLY` block (§1.1 v205 form), `MERGE13` (§1.2, with the
V1.1 return address), `DPLL_GET`, `W(0x8034c96c, 0x2C42000F,
0x2E020010)`, `W(REGCACHE+12*8+4, 0xFA, 0x1A)`,
`W(REGCACHE+13*8+4, 0xC0, 0xE0)`, `W(0x8041d994, 0x8034b2a8,
L[':dpll_get'])`, plus the `beq/sll/jr` kinds. **Caveat**: the
V1.1 *player* .so (v5) has none of the v12 row/picker machinery —
the V1.1 stack gets the settings shell-only until its UI is ported
(new player-RE work; the v12 hooks were developed on the V1.3
player binary).

## Appendix B — evidence index

- Cave reconciliation + encoder proof: `patch_kernel_v13.py`
  import → `build(True)` → 101 cave words == shipped 204 and C1
  images, 0 mismatches (this session;
  `dps-l2/analysis/tools/gen_settings_v1_words.py`).
- Puts/gets: `es9038_pro_digital_filter_put` prologue
  (`lw s0,0x48(a1)` @0x8034bc34) and epilogue (`move v0,zero`
  @0x8034bcfc, both exits); `es9038_pro_set_dpll_put` head
  (`lw s0,0x48(a1)`, `sw s0,-0x4a98(v0)` → 0x8058b568) and check
  (0x8034cd94); `set_es9038_pcm_bandwidth` reg12 RMW + rate split
  (0x8034cc6c..0x8034cce8); `es9038_pro_dummy_get` @0x8034b318.
- kcontrol array entries (stride 0x30, `.get` +0x14, names +
  handlers resolved): Digital Filter @0x8041d890, Set Dpll
  @0x8041d980.
- es9038_test write path incl. buffer byte (0x8034b714 =
  `addiu a3,sp,0x11`) — all three kernels.
- C1 v4 image words at every C1-S patch site (ladder, hook,
  dpll check, get field, A2l cache bytes, all-zero fragment) —
  extracted from `update_c1.upt` (md5 f9e7e7df…) today.
- ES9038PRO reg13 polarity: datasheet v3.6 p.27 (Register 13
  bit descriptions: `1'b1: disable dither` / `disable THD
  compensation` / `enable jitter eliminator`).
- Prior device-proven patterns: reg-7 fold stub (204, on-device
  since the IIR row), cache-byte image defaults (expA images,
  C1 v4), DPLL put 1..15 (§V23), es9038_test readback (v12 .so).
- UI mechanisms: `docs/sota_report.md` §V23.5 (204 .so audit),
  `libdpsmod_trace.so` strings (v12.1/v12.9 messages, sysfs path,
  state files), `hiby_player.sh` staged self-test, S92 ver reset.

## Appendix C — Build 207 refactor impact (planned — `dpsmod_refactor.md` Phase 1)

This spec remains the record of the **shipped** v1/v1.1 surface. The
207 refactor preserves every observable row behavior documented above;
what changes is state ownership and mechanics:

- **State ownership moves to the audio reconciler** per
  `specs/audio_state_spec.md` (the settings-v2 state layer): one
  versioned `audio.conf`, atomic single writes, the transaction and
  failure-commit contract. Row semantics, defaults, scale dialogs, and
  the factory-reset contract (rows land stock: DF Fast Min-Phase, IIR
  50, DPLL 15 / JET Off with the chip matching, FIR Standard,
  Scrobbler Off) are unchanged.
- **`data33` stays player-owned**: `audio.conf`'s `df_shape` field is a
  write-through mirror; boot reads `data33` as the source of truth;
  legacy state files (`firchar`, `iir`, `dpll`, `jit`, `dith`, `thd`)
  are imported once and archived.
- The reg-13 toggle bit mapping documented in Part 1 is the normative
  mapping the reconciler's `jit`/`dither`/`thd` state fields carry.
- The **process budget** (`specs/audio_state_spec.md` §6) applies to
  the row apply paths: batched command emission, one script per
  scripted sequence, direct syscalls for the `.so`'s own file work.

