# FPGA research notebook — HBC3000 / Gowin GW1N-1 gateware

Working notebook for the V1.1 ↔ V1.3 companion-FPGA investigation.
This file is deliberately a **lab log**: confirmed findings, rejected
hypotheses, exact tools/paths, and open items. New durable report
claims should still be folded into `dps_l2_report.md`; this file keeps
the intermediate evidence from being lost to context compaction.

Last updated: 2026-12-19.

## Scope / constraints

- Compare the V1.1 and V1.3 GW1N-1 gateware images in detail, and
  determine how V1.3 actually generates/divides MCLK and clocks the
  command/rate machinery.
- Recover the gate-level behavior from the apicula netlists and
  bitstreams already in the repo; do not assume the old `sota_report`
  clock-wall explanation is correct.
- Work in `dps-l2/analysis/tools/` and `/tmp/opencode/`; **do not
  commit** without explicit approval. Do not touch the unrelated
  parallel mod/test/firmware edits.

## Sources / artifacts

- V1.1 netlist: `dps-l2/analysis/V1.1/kernel/hbc3000.v`
  (361 KB, 17,885 lines).
- V1.3 netlist: `dps-l2/analysis/V1.3/kernel/hbc3000.v`
  (995 KB, 50,487 lines).
- V1.1/V1.3 bitstreams: `.../kernel/hbc3000.fs` (351,726 / 351,870 B).
- Local apicula clone: `../apicula`.
- Recovered Gowin device files:
  - 1.9.8: `/tmp/opencode/gowin_198_gw1n1/` (`GW1N-1.{dat,fse,tm,ini}`)
  - 1.9.10.03: `/tmp/opencode/gowin_gw1n1/`
  - historical `UfbIns` output: `/tmp/opencode/gowinhome198.out`,
    `/tmp/opencode/gowinhome1103.out`
  - old parser: `/tmp/opencode/dat19_h4x_old.py`
- Gowin IDE 1.9.10.03 extra extracts:
  `/tmp/opencode/gowin1103_extract/usr/src/gowin/IDE/...`
  includes `SUG283` primitives guide, `UG289` GPIO guide, `UG286`
  clock guide, `prim_sim.v`, `primitive.xml`. The compressed Docker
  layer is cached at `/tmp/opencode/gowin1103_layer.tar.gz` (644 MB).
- Longwire architecture reference:
  `../apicula/doc/longwires.md`, and old `make_lw_aliases` in apicula
  commit `ec90ea2:apycula/clock_fuzzer.py`.

## Netlist parser fixes (already applied locally)

`dps-l2/analysis/tools/hbc_netlist.py` previously merged every
`R*C*_SPINE<n>` via a bogus global clock-name unification, and treated
simple `assign lhs = rhs` lines as aliases. That was wrong.

Current parser behavior:

- Only Verilog `` `define `` lines are true aliases (`self.renames`).
- Simple `assign dest = src;` lines become directional `WIRE`
  pseudo-instances with pins `I -> O`.
- Constant assignments (`VCC -> net`, `1'b0 -> net`) are also `WIRE`s.
- Row-7 `R7C<col>_GT00` / `GT10` assignments are **not** injected from
  apicula's guessed source labels; they are collected in
  `nl.tap_assigns` and replaced by bitstream-decoded physical edges.
- Added `Netlist.rebuild()` and `Netlist.add_wire(src, dst)` so the
  harness can inject decoded tap/DCS/longwire edges after parsing.
- `OUTPUT_PINS["WIRE"] = {"O"}`.

`hbc_sim.py` now handles `WIRE` pseudo-instances as combinational wire
gates (`I -> O`). Before this patch `Circuit(nl)` raised
`ValueError: unhandled primitive WIRE`. Both V1.1 and V1.3 now build:
V1.1 7,206 gates / 174 DFFs, V1.3 18,986 gates / 600 DFFs.

Note: the simulator still does **not** model Gowin IOLOGIC/DDR
primitives, and the decoded longwire/clock edges still need to be
injected into the simulation harness.

## Primitive census

| primitive | V1.1 | V1.3 |
|---|---:|---:|
| WIRE assigns | 6,893 | 17,668 |
| MUX2 | 232 | 800 |
| LUT4 | 42 | 319 |
| LUT2 | 1 | 47 |
| ALU | 7 | 15 |
| DFF total | 174 | 600 |
| IBUF | 6 | 6 |
| OBUF | 8 | 8 |
| IOBUF | 4 | 7 |
| rPLL | 0 | 1 |

Active-DFF definition: a DFF whose Q reaches a non-`WIRE` consumer
through the routed `WIRE` graph. This eliminates unconfigured/default
DFFs. Result: **31 active DFFs in V1.1**, **189 in V1.3**, plus the
special `R5C18_DFFE_0` path whose Q only reaches a `CLK2` entry and
therefore has no non-WIRE consumer in the recovered fabric netlist.

## Bitstream clock decode

### Row-7 taps (`decode_clocks.py`)

Apicula's `clock_pips` source labels for `GT00`/`GT10` cannot be
trusted: all candidate spine sources share the same enable fuse bits,
so `gowin_unpack` prints whichever dict key came last. Decode the
physical enable fuse and map by column:

- 1-based column `c`; `pair = [1,0,3,2][(c-1) % 4]`.
- Left half primary/secondary bases 16/20, right half 24/28.
- `GT00` uses the primary base; `GT10` uses base+4.

Decoded taps:

- **V1.1**
  - `R7C9 GT00 -> SPINE17`
  - `R7C13 GT00 -> SPINE25`
  - `R7C14 GT00 -> SPINE24`
  - `R7C17 GT00 -> SPINE25`
  - `R7C18 GT00 -> SPINE24`
- **V1.3**
  - `R7C2 GT00 -> SPINE16`
  - `R7C3 GT10 -> SPINE23`
  - `R7C6 GT00 -> SPINE16`
  - `R7C11 GT10 -> SPINE31`
  - `R7C14 GT00 -> SPINE24`
  - `R7C15 GT00 -> SPINE27`
  - `R7C15 GT10 -> SPINE31`
  - `R7C16 GT00 -> SPINE26`
  - `R7C16 GT10 -> SPINE30`
  - `R7C17 GT00 -> SPINE25`
  - `R7C19 GT00 -> SPINE27`
  - `R7C19 GT10 -> SPINE31`

### Central clock muxes / DCS (`decode_central.py`)

Decoded from bitstream central-row mux fuses and DCS one-hot CLKSEL
constants:

- **V1.1**
  - `R6C10 SPINE17 <- PCLKB1`
  - `R6C11 SPINE24 <- TRBDCLK2`
  - `R6C11 SPINE25 <- PCLKB1`
- **V1.3**
  - `R6C9 P37C <- TRBDCLK2`
  - `R6C10 SPINE16 <- TRBDCLK0`
  - `R6C11 SPINE24 <- TRBDCLK0`
  - `R6C11 SPINE25 <- PCLKB1`
  - `R6C11 SPINE26 <- BRBDCLK0`
  - `R6C11 SPINE27 <- TRBDCLK3`
  - `R6C13 P46A <- TRPLL0CLK0`
  - `R6C12 P47C <- TRBDCLK2`

V1.3 DCS static selections (all DCS longfuse tables are zero; the
selection is a one-hot routed constant on `CLKSEL`):

- `SPINE23` selects `P37C -> TRBDCLK2` (`R2C20_IB` input pad).
- `SPINE31` selects `P47C -> TRBDCLK2` (`R2C20_IB` input pad).
- `SPINE30` selects `P46A -> rPLL PLL_0.CLKOUT`.

### Clock sources / canonical roots

- V1.1 `PCLKB1` = `R11C11_DLLDLY_OUT` (input pad `R11C11_IA` via
  DLLDLY).
- V1.1 `SPINE24/TRBDCLK2` = input pad `R5C20_IB`.
- V1.3 `SPINE16` and `SPINE24` both root at LUT4
  `R3C13_LUT4_2.F` via `R3C13_N22 -> R1C13_W22 -> R1C11_X01 ->
  R1C11_CLK0` (`TRBDCLK0`).
- V1.3 `SPINE25` = `R11C11_DLLDLY_OUT` (PCLKB1 path).
- V1.3 `SPINE26` roots at LUT4 `R4C17_LUT4_6.F` via route to
  `R7C20_CLK2` (`BRBDCLK0`).
- V1.3 `SPINE27` = input pad `R5C20_IB` (through `R5C20` I/O route:
  `R5C20_Q6 -> R5C20_S26 -> R6C20_X03 -> R6C20_CLK1 ->
  R6C11_SPINE27`).
- V1.3 `SPINE23/SPINE31` = input pad `R2C20_IB`.
- V1.3 `SPINE30` = rPLL `PLL_0.CLKOUT`.
- V1.3 `P46A` chain: `R6C13_P46A <- R1C18_F4 <- rPLL PLL_0.CLKOUT`.
- `R6C12_P47C` and `R6C9_P37C` chains both root at `R2C20_IB`.
- rPLL parameters (`PLL_0`, `R1C18`): `IDIV_SEL=0`, `FBDIV_SEL=1`,
  `ODIV_SEL=8`, `DYN_SDIV_SEL=2`, `DUTYDA_SEL="1000"` →
  `CLKOUT = 2*FCLKIN`, `VCO = 16*FCLKIN`.

### Active-DFF clock domains (after decoded taps/DCS)

Script: `/tmp/opencode/analyze_clocks2.py`.

- **V1.1 (31 active DFFs)**
  - 9 on `R11C11_DLLDLY_OUT`
  - 8 on `R5C20_IB`
  - 6 on LUT `R4C10_LUT4_2.F`
  - 6 on LUT `R7C11_LUT4_4.F`
  - 1 on LUT `R7C11_LUT4_5.F`
  - 1 on DFF `R4C10_DFFE_0.Q`
- **V1.3 (189 active DFFs)**
  - 142 on LUT `R3C13_LUT4_2.F`
  - 16 on `R2C20_IB`
  - 12 on `R5C20_IB`
  - 10 on LUT `R4C17_LUT4_6.F`
  - 1 on `R11C11_DLLDLY_OUT` (`R3C16_DFFE_0`)
  - 8 on local `LB01` clocks before longwire resolution:
    `R4C15_LB01` (3), `R4C16_LB01` (3), `R8C15_LB01` (1),
    `R8C16_LB01` (1).

## V1.3 clock-generation logic

- `R3C13_LUT4_2` (`INIT 0x4444`) = `I1 & ~I0`.
  - `I0 = R3C13_DFFE_0.Q`
  - `I1 = R4C15_LUT4_6.F`
  - `I2 = 1'b1`
  - `I3 = R3C13_LUT4_0.F`
- `R4C17_LUT4_6` (`INIT 0x0505`) = `~I0 & ~I2`.
  - `I0 = R4C17_DFFE_1.Q`
  - `I1 = R4C17_LUT4_1.F`
  - `I2 = R4C15_LUT4_6.F`
  - `I3 = R4C17_LUT4_0.F`
- `R4C15_LUT4_6` (`INIT 0xfb73`) is combinational from
  `R3C17_Q1`, `R4C15_Q4`, `R4C15_Q0`, `R4C14_LB01`.
- `R3C16_DFFE_0` (DFFRE, CLK = PCLKB1, RESET = `R3C16_LB11`) has
  `D = R3C16_LUT4_0.F`, `INIT 0x00ff` = `~Q0`, so it is a **PCLKB1/2
  toggle divider**. Its `Q0 -> R1C13_CLK2` and feeds back to
  `R3C16_LUT4_0.I3`.
- `R5C18_DFFE_0` (DFFE, CLK = PCLKB1) has
  `D = R5C18_LUT4_0.F` (`INIT 0xff00` = `I3`), with
  `I3 = R5C18_D0` routed from `R5C20_W20 <- R5C20_F0`. Its
  `Q0 -> R4C20_CLK2`.

## Longwire model and UNK source mapping

### Longwire facts from netlist / apicula

- Enabled in V1.3 netlist: `LBO0 = LT01` at columns 5,9,13,14,17
  (1-based) on rows 3,4,5,7,8; `LBO1 = LT04` at columns 5,9.
- Top row: `R1C5/R1C9/R1C13/R1C14/R1C17_LT02 = R*_SS00`;
  `R1C10_LWSPINETL0 = LWT0` (plus other LWT2..7 spine assignments;
  no `LWSPINETL1/R1` assignment in netlist).
- `R6C10_LWT0 = R6C10_UNK162`,
  `R6C10_LWT1 = R6C10_UNK163`.
- Longwire alias semantics (apicula commit `ec90ea2`,
  `make_lw_aliases`):
  - Top longwire activation tile `R1C10` (type 91).
  - LWT0..6 originate at center tile `R6C10` (type 82, col82);
    LWT7 originates at `R6C9` (type 81, col81).
  - Branch aliases `LB<lw>1` at served columns -> `LBO0` at the tap
    column in the same row; `LB<lw+4>1` -> `LBO1`.
  - `LT01`/`LT04` -> top/bottom segment end `LT02`/`LT13`.
  - Top `SS00`/`SS40` -> `LWSPINETL/R<lw>` -> `LWT<lw>`.
  - For V1.3, columns 15/16 resolve via tap columns 13/17 to longwire
    0 (`LWT0 = UNK162`); all `R4C15/16` and `R8C15/16` `LB01` clocks
    resolve to the same longwire, not independent local clocks.
- **Do not** map `UNK154..UNK169` through `wirenames_pre5a` or
  `S251/R5C10_Q5`; those are wrong. `UNK*` are `clknames` source IDs,
  and the original Gowin `UfbIns` table is authoritative.

### Exact UNK162/163 recovery

Recovered from Gowin IDE **1.9.8** device data using the old
`dat19_h4x.py` parser (the current `dat_parser.Datfile` compat table
does not reproduce this table). Old `UfbIns` entry index `i` maps to
clock code `i+104`; entries are 1-based `(row, col, wire)`.

- `UfbIns[58] = (1, 13, 126)` → `(row=1,col=13,wire=CLK2)` →
  `R1C13_CLK2`.
- `UfbIns[59] = (4, 20, 126)` → `R4C20_CLK2`.
- Therefore in V1.3:
  - **`UNK162 = R1C13_CLK2`**, driven by `R3C16_DFFE_0.Q`
    (PCLKB1/2 toggle divider).
  - **`UNK163 = R4C20_CLK2`**, driven by `R5C18_DFFE_0.Q`
    (synchronized `R5C20_F0` path).
  - `LWT0 = UNK162 = R1C13_CLK2`; `LWT1 = UNK163 = R4C20_CLK2`.
- For comparison, V1.1:
  - `LWT1 = UNK155 = UfbIns[51] = (6,12,126) = R6C12_CLK2`.
  - `LWT2 = UNK163 = UfbIns[59] = (4,20,126) = R4C20_CLK2`.

Historical nonzero `UfbIns` entries include:
`25:(1,11,124)`, `26:(1,11,125)`, `27:(6,20,124)`,
`28:(6,20,125)`, `29:(1,10,125)`, `30:(6,1,124)`,
`31:(6,1,125)`, `32:(1,10,124)`, `33:(11,11,124)`,
`34:(11,11,125)`, `35:(7,20,126)`, `36:(8,20,126)`,
`37:(11,10,125)`, `38:(7,1,126)`, `39:(8,1,126)`,
`40:(11,10,124)`, `47:(6,10,126)`, `48:(6,11,126)`,
`51:(6,12,126)`, `53:(6,9,126)`, `58:(1,13,126)`,
`59:(4,20,126)`, `60:(4,1,126)`, `61:(1,8,126)`,
`62:(11,13,126)`, `63:(11,20,126)`, `64:(11,8,126)`,
`65:(11,1,126)`, `70:(11,9,126)`, `71:(11,10,126)`,
`72:(11,11,126)`, `73:(11,12,126)`.

## R5C20 I/O / IOLOGIC path (open, active issue)

- `R5C20_IBUF_A`: `R5C20_IA -> R5C20_F6` (wire to `R5C20_C5`
  IOLOGIC-internal wire).
- `R5C20_IBUF_B`: `R5C20_IB -> R5C20_Q6`.
- `R5C20_Q6` feeds `SPINE27` clock route via `R5C20_S26 ->
  R6C20_X03 -> R6C20_CLK1 -> R6C11_SPINE27`.
- `R5C20_F6` has only tile-internal IOLOGIC wires (`C4/C5`) in the
  apicula netlist; there are no non-WIRE consumers because apicula
  does not emit IOLOGIC primitives.
- `R5C20_F0` is undriven by apicula (IOLOGIC output `Q4`). In V1.3
  its only fabric endpoint is `R5C18_LUT4_0.I3 -> R5C18_DFFE_0.D`.
  In V1.1 it feeds `R4C12_LUT4_4.I0` and `R5C10_LUT4_0.I0`.
- `R5C20_CLK0` is sourced from `R5C17_GBO0` / `R10C17_GT00`, i.e.
  PCLKB1 (`SPINE25`) through the row-7 c17 tap; so the R5C20
  IOLOGIC A input path is clocked by PCLKB1.
- Decoded IOLOGIC A attributes:
  - V1.1: `SRMODE=LSR_OVER_CE`, `CLKIMUX=ENABLE`,
    `LSROMUX_0=0`, `LSRIMUX_0=0`.
  - V1.3: `CEIMUX_1=1`, `CLKIMUX=ENABLE`,
    `LSROMUX_0=0`, `LSRIMUX_0=0`.
  - Neither netlist emits an IOLOGIC primitive.
- Working hypothesis to verify from Gowin docs: `R5C20_F0` is an
  IOLOGIC A input-register/path output derived from pad
  `R5C20_IA` sampled by PCLKB1; V1.3 then synchronizes/uses it via
  `R5C18_DFFE_0 -> R4C20_CLK2/UNK163/LWT1`, which distributes on the
  `LB11`-family longwire as an async reset/control net. Need exact
  primitive semantics and polarity (not yet pinned).

## Current tools and state

- `/tmp/opencode/decode_clocks.py` — decoded row-7 taps.
- `/tmp/opencode/decode_central.py` — decoded central clock muxes.
- `/tmp/opencode/analyze_clocks2.py` — active DFF clock grouping with
  injected tap/DCS edges.
- `dps-l2/analysis/tools/hbc_netlist.py` — fixed parser (uncommitted).
- `dps-l2/analysis/tools/hbc_sim.py` — added `WIRE` gate handling
  (uncommitted); still needs decoded edge injection + IOLOGIC source
  modeling.
- Old `hbc_run.py` / `hbc_run13.py` still encode stale assumptions
  (old spine classes, old aliases, no decoded taps/DCS/longwires) and
  must not be treated as authoritative after the parser fix.
- Downloaded Gowin 1.9.10.03 extras under
  `/tmp/opencode/gowin1103_extract/`:
  - `IDE/doc/EN/SUG283-3.3E_Gowin Primitives User Guide.pdf`
  - `IDE/doc/EN/UG289-2.1.5E_Gowin Programmable IO (GPIO) User Guide.pdf`
  - `IDE/doc/EN/UG286-1.9.9E_Gowin Clock User Guide.pdf`
  - `IDE/data/examples/can/src/can/tb/prim_sim.v`
  - `IDE/bin/prim_syn.v`, `IDE/bin/primitive.xml`
- `pdftotext` available at `/nix/store/014w41in0vvp4ndd693729lh2bz5lk1b-poppler-utils-26.11.0/bin/pdftotext`.

## Next steps

1. Read Gowin GPIO/primitives docs (`SUG283`, `UG289`, `UG286`) for
   the IOLOGIC input paths (`INMODE`, `CLKIMUX`, `CEIMUX`, `IREG`,
   `IDDR`) and determine exactly which primitive/output corresponds to
   `R5C20_F0` and the `F6/Q6` paths; check `prim_sim.v` for `IDDR` /
   `IOBUF` behavior.
2. Build a corrected simulator setup that:
   - injects decoded row-7 taps, DCS selections, and longwire aliases
     `LB01 -> LBO0/LT01/SS00/LWSPINETR0/LWT0 -> UNK162`
     (and `LB11 -> ... LWT1 -> UNK163`);
   - models the missing `R5C20_F0` IOLOGIC source (and `R5C20_IA`
     path if needed);
   - handles directional `WIRE` gates and avoids stale parser side
     effects.
3. Reproduce V1.1's 16 rate words as a control; then run V1.3's 13
   codec words and observe pad periods/behavior against the
   table-pinned divide law.
4. Map active V1.3 clock groups to functional blocks (protocol
   capture, rate decode, divider banks, output routing, rPLL) and
   reconcile pad roles (`R10C1_IOA/IOB`, `R7C14_Q4`, `R6C20_IOG/H`,
   `R6C1_IOC`, `R2C20/R5C20` clocks).
5. Fold confirmed corrections into `dps_l2_report.md`:
   - actual V1.1/V1.3 clock trees and gateware difference;
   - exact `UNK162/UNK163` = `R1C13_CLK2`/`R4C20_CLK2` mapping;
   - explicitly reject the earlier `UNK -> wirenames/S251` mapping;
   - separate gateware facts from board-level unknowns (physical rPLL
     jitter, board MCLK endpoint, scope evidence).

---

# 2026-12-19 continuation log (latest verified state)

This section supersedes the stale "Next steps" above; earlier sections
are kept as history. It also supersedes the pre-CE/LSR-fix numbers in
earlier snapshots of this log. Everything below was re-derived with the
corrected parser/simulator and is still **uncommitted**.

## Harness / model state

- Parser (`dps-l2/analysis/tools/hbc_netlist.py`): only `` `define ``
  lines are renames; `assign` lines are directional `WIRE` gates
  (`I -> O`); row-7 tap assigns collected in `nl.tap_assigns` and
  overridden by bitstream-decoded physical edges.
- Simulator (`dps-l2/analysis/tools/hbc_sim.py`): handles `WIRE`,
  `CONSTS`, per-tick settle, `prev_clk` initialization, clean event
  parity measurement. `prim_sim.v` DFF INIT defaults are seeded in the
  canonical harness via `run_sim(..., dff_init=True)`; for V1.3 they
  change only static levels of otherwise-unused DFFSEs after startup,
  no post-startup transition/period results.
- `/tmp/opencode/model2.py`: corrected loader for both versions:
  - injects decoded taps/DCS/longwire edges (`/tmp/opencode/inject_lw.py`);
  - adds DLLDLY bypass `R11C11_F6 -> R11C11_DLLDLY_OUT` (frequency
    unchanged; only phase/delay could differ if DLLDLY configured);
  - adds synthetic IOLOGIC A input register
    `R5C20_F6 -> R5C20_F0` on PCLKB1 (`__IOL_A_REG`, DFFE CE=1);
  - applies slice `CEMUX.CE=INV` to all `CEMUX_CE=4` banks;
  - applies slice `LSRMUX.LSR=INV` to all `LSR_MUX_LSR=4` banks using
    the **all-slice-tile scan** `/tmp/opencode/banks_all_{V1.1,V1.3}.json`;
  - repairs all 15 named V1.3 mode-0 ALUs as bitstream-decoded Gowin
    hadders (`I0=0, I1=D`); leaves V1.1's one mode-0 ALU untouched
    (see ALU section).
  Current sizes: V1.3 19,252 gates / 601 DFFs (incl. synthetic);
  V1.1 7,280 gates / 175 DFFs (incl. synthetic).
- `hbc_run.py` / `hbc_run13.py` remain stale and non-authoritative.
- Canonical artifacts:
  - `/tmp/opencode/canon13.py` -> `canon13.json`, `canon13.txt`
    (13 stock words, full startup/unlock window T=32,000 ticks);
  - `/tmp/opencode/canon13_cf.py` -> `canon13_cf.json`,
    `canon13_cf.txt` (table E and expB1 words, short clock window);
  - `/tmp/opencode/canon11.py` -> `canon11.json`, `canon11.txt`
    (16 V1.1 codec words, T=32,000 ticks).
  Old `/tmp/opencode/clean13.txt`, `measure11.txt`, and `sub1/*.out`
  are pre-CE/LSR-fix or miss row-7 banks and must not be used as final
  truth.

## Slice polarity resolution (the old "frozen f7" blocker)

Apicula `parse_attrvals()` keys rows by shared FSE fuses, so these rows
alias:
- `CEMUX_1='0'` and `CEMUX_CE='INV'` share fuse family
  `(21,4)/(21,27)/(21,50)`;
- `LSR_MUX_1='0'` and `LSR_MUX_LSR='INV'` share `(20,5)/(20,26)/(20,37)`.

Vendor `libgowin.so` (`fusegenMem::setClsCemux` @0x30b57ca,
`setClsLsrmux` @0x30b635e) establishes the intended polarity; apicula
emits raw CE/SR nets without the inversion.

- **CE=INV banks**:
  - V1.3: 3 banks (`R4C15 CLS1`, `R4C16 CLS0/1`) -> 6 DFF CE pins
    (`R4C15_DFFE_2/3`, `R4C16_DFFE_0..3`); effective CE = `~R3C17_Q1`
    (f7==4 bypass detector).
  - V1.1: 5 banks (`R4C11 CLS1/2`, `R4C12 CLS1`, `R4C19 CLS0`,
    `R5C13 CLS1`) -> 10 shift/control DFF CE pins; effective shift CE
    = `~CS` (`R2C20_IB` low during frame).
- **LSR=INV banks** (all SR nets from `LB11`):
  - The earlier 70-bank V1.3 / 1-bank V1.1 counts only scanned chipdb
    tile type 12. Row-7 tiles are type 13/14 and carry the counter/DSD
    banks. Rescanning all slice tile types:
    - V1.3: **90 banks** on 41 tiles (70 ttyp12 + 9 ttyp13 + 11 ttyp14),
      95 inserted SR-inverter LUTs (dedup by bank/pin/net).
    - V1.1: **5 banks** on 4 tiles (1 ttyp12 + 3 ttyp13 + 1 ttyp14),
      8 inserted SR-inverter LUTs.
  - Critical row-7 V1.3 banks: `R7C12 CLS1/2`, `R7C13 CLS0/2`,
    `R7C14 CLS0/1/2`, plus `R7C5..R7C10` type-14 banks. Missing these
    held the main counter in preset after the physical active-low reset
    fix and made `R7C14_Q4` look like a `T_F6` narrow strobe.
  - Critical row-7 V1.1 banks: `R7C10 CLS0` (ttyp14), `R7C11 CLS0/1`,
    `R7C12 CLS0` (ttyp13), plus `R4C10 CLS0`. Missing these made the
    old V1.1 DSD-bank "dormant" retraction an artifact.
- **Reset polarity/startup (V1.3)**:
  `R5C20_IA=0` asserts reset -> `1` at t=100 releases. With the
  corrected LSR inversion: `R5C20_F0` rises at 105,
  `R5C18_Q0`/raw `LB11` rises at 113, inverted slice SR releases at
  113, `R4C15_Q4` rises after first LB01 edge (130). Firmware
  `stop()` writes RESET GPIO(+0x34)=0 before the SPI frame and
  `start()` writes 1 after; this matches active-low release. Reset only
  controls LB11 async preset/clear state; captured f7/word logic is not
  affected by timing beyond startup phase.
- V1.1 uses the same reset-pin path into its slice LSR/control state;
  canonical V1.1 stimulus uses `R5C20_IA=0 -> 1` at t=100 and CS low
  during shifting.

## ALU repair scope (all 15 V1.3 hadders, not just 6)

- All **15** named V1.3 `ALU` primitives have bitstream LUT4 init
  `0xf000`, LUT2 G init `0x0`, physical C=1 => Gowin `hadder`
  semantics `P=D, G=0, SUM=D^CIN, COUT=D&CIN`. Apicula emits mode 0 with
  a bogus `I0=B` local-alias; repairing all to `I0=0, I1=D` is required.
  The earlier 6-ALU list left the counter ALUs `R7C12_ALU_3..5`,
  `R7C13_ALU_0/1`, and `R5C3_ALU_3` un-repaired; that produced the
  false `R7C14_Q4` narrow-strobe behaviour. With all 15 repaired:
  `R7C14_Q4 = 64*T_F6` and the 6-bit high counter/low counter periods
  follow the expected binary chain.
- V1.1 has one named mode-0 ALU (`R5C12_ALU_0`) but its bitstream LUT4
  init is `0x606a`, not `0xf000`; it is a genuine mode-0 ALU, not a
  hadder. Do not apply the V1.3 hadder repair to V1.1.

## Clock routing decode (bitstream-verified)

- Apicula `clock_pips` GT00/GT10 source labels are unreliable; physical
  taps decoded from enable fuses (`V13_TAPS`, `V11_TAPS` in inject_lw):
  - V1.3 taps: R7C2 GT00->SPINE16, R7C3 GT10->SPINE23, R7C6 GT00->16,
    R7C11 GT10->31, R7C14 GT00->24, R7C15 GT00->27, R7C15 GT10->31,
    R7C16 GT00->26, R7C16 GT10->30, R7C17 GT00->25, R7C19 GT00->27,
    R7C19 GT10->31.
  - V1.1 taps: R7C9 GT00->17, R7C13 GT00->25, R7C14 GT00->24,
    R7C17 GT00->25, R7C18 GT00->24 (see inject_lw.py).
- V1.3 central mux/DCS:
  - SPINE16/SPINE24 <- TRBDCLK0 (`R3C13_LUT4_2.F`, main clock);
  - SPINE25 <- PCLKB1 (`R11C11_IA -> IBUF -> DLLDLY -> SPINE25`);
  - SPINE26 <- BRBDCLK0 (`R4C17_LUT4_6.F`, DSD branch);
  - SPINE27 <- `R5C20_IB` (SPI SCLK); SPINE23/31 <- `R2C20_IB`;
  - SPINE30 <- rPLL CLKOUT (`R1C18_F4`).
- V1.1: `R11C11_IA -> IBUF -> DLLDLY -> PCLKB1/SPINE17/SPINE25`;
  `R5C11` bank is negedge-clocked by that PCLKB1/SPINE25 tap (not a
  separate GT00 input). `R5C20_IB` is SPINE24 input.
- Longwire activation V1.3: only LWT0/LWT1 active; top activation
  fuses are active-low and corrected in harness; V1.3 `LWT0=UNK162=
  R1C13_CLK2` (LB01 from `R3C16_DFFE_0.Q`), `LWT1=UNK163=R4C20_CLK2`
  (synchronized `R5C20_F0` -> LB11 async reset/control). Do not map
  UNK* through `wirenames_pre5a`; source from Gowin 1.9.8 UfbIns.
- rPLL `PLL_0`: `IDIV_SEL=0, FBDIV_SEL=1, ODIV_SEL=8,
  DYN_SDIV_SEL=2, DUTYDA_SEL="1000"` => `CLKOUT=2*FCLKIN`,
  `VCO=16*FCLKIN`. Its reference is PCLKB1 (not `R5C20_A`).
  `CLKOUTD/P/D3` have no fabric consumers; `CLKOUT` reaches fabric
  via DCS SPINE30 -> ... -> `R8C15_LUT4_7.I3`, feeding the `R8C15_F7`
  input of the `R8C15_OF6` mux. Netlist connects `CLKFB` to VCC,
  `RESET` to VSS, and `RESET_P` to `R7C15_F2`; do not claim a simple
  "never reset" without analyzing RESET_P polarity. rPLL output is
  selected to `R2C20_OA` only for the `e6=3` mux case; it is not in the
  F6 main-divider path.

## V1.3 protocol / capture / word fields

- Firmware `hbc3000_spi_write` @0x8035375c: 12 bits MSB-first, 1 ms
  half-bit delays, CS low for 12 clocks then high, CLK exits high.
  `set_samplerate`: stop(RESET=0) -> spi_write(word) -> start(RESET=1).
  `enable` full path: `0xC00`, `0x0400`, then stock word; fast path:
  `0xC00` only. `codec_type=3`, `signal_type=0` selects table A
  @0x8041e204 (not ct4 D / table E / ct5).
- Stock A words: 32k 0x2AD, 44.1k 0x09D, 48k 0x29D, 64k 0x215,
  88.2k 0x00D, 96k 0x20D, 176.4k 0x185, 192k 0x385,
  352.8k 0x1A5, 384k 0x3A5, DSD64 0x08F, DSD128 0x007,
  DSD256 0x1A7. Fields: `[2:0]` lane (PCM 5, DSD 7 for stock),
  `[6:3]` f7, `[8:7]` e6 (`b7=e6[0]`, `b8=e6[1]`), `[9]` e5 family
  flag; bits 11:10 block capture updates.
- 12-stage shift chain on `R5C20_IB`; `R2C20_IB` rising edge latches:
  b0->R7C17_Q1, b1->R3C13_Q0 (DSD flag), b2->R5C15_Q3,
  b3->R3C16_Q4, b4->R3C17_Q2, b5->R4C17_Q0, b6->R4C16_Q4,
  b7->R7C16_Q2, b8->R8C15_Q3, b9->R8C15_Q2.
- FSM equations:
  - `R3C17_Q1 = (f7==4)`.
  - `R4C16_F3 = F7 | F6 | (Q2 xor Q4)` (general; earlier `b3|b4|b6`
    only after startup with Q2=Q4=0).
  - `R4C15_F5 = ~R3C17_Q1 & ~R4C16_F3`; effective CE of the six
    CE-inverted prescaler DFFs = `~R3C17_Q1`.
  - `R4C15_Q0` DFFNPE on negedge LB01, `D=~Q0`, `CE=F5`,
    async PRESET=LB11 (inverted); `R4C15_Q4` DFFNCE D=1, CE=1,
    CLEAR=LB11 (inverted), becomes 1 after reset.
  - `R4C15_LUT4_6` exact: `~Q4 ? 1 : (LB01 ? (Q1|Q0) : (~Q1 & Q0))`;
    after Q4=1: `F6=Q0` for f7!=4, `F6=LB01` for f7=4.
  - `R3C13_LUT4_2.F = F6 & ~R3C13_Q0` (main clock TRBDCLK0); PCM
    Q0=0 passes F6, DSD Q0=1 stops main clock.
  - `R4C17_LUT4_6.F = b1 & ~F6` (BRBDCLK0/DSD branch).
- Corrected divider law (PCLKB1 period 8, LB01=PCLKB1/2 period 16):
  `T_F6 = T_LB01` for f7=4; `T_F6 = 2*(f7+1)*T_LB01 = 32*(f7+1)`
  ticks otherwise. Equivalently `F6 = PCLKB1/2` for f7=4 and
  `F6 = PCLKB1/(4*(f7+1))` otherwise.
- Canonical stock results (`canon13.json/txt`): all 13 words have
  `R4C15_F6`/`R3C13_F2` periods 192 (32k f7=5), 128 (44.1/48 f7=3),
  96 (64k f7=2), 64 (88.2/96/DSD64 f7=1), 32 (176.4/192/DSD128 f7=0),
  16 (352.8/384/DSD256 f7=4), all 50% duty in PCM.
- Main machine (156 main-domain DFFs, 142 live after full startup):
  starts after completion latch `R8C13_Q0` asserts (~t=4067 for 32k);
  `R7C14_Q4 = 64*T_F6` in PCM; high counter `R7C12_Q2..5,R7C13_Q0/1`
  and low counter `R7C14_Q0..4` divide as a binary chain from main
  clock. In DSD main clock stops, main machine stays frozen
  (`R8C13_Q0=0`).
- Pad/OEN map (all stock PCM/DSD, full window):
  - `R10C1_IOA` data `R7C14_Q4` = `64*T_F6` in PCM, Hi-Z in DSD
    (OEN `R4C15_F1=b1`). **Not** MCLK; slow auxiliary.
  - `R10C1_IOB` data `R4C15_F6` = `T_F6` in PCM, Hi-Z in DSD (same
    OEN). True main-divider clock candidate.
  - `R1C10_IOB` data `R3C13_F3`; OEN `R3C13_F1=0` observed driven in
    both modes. In PCM `R3C13_F3` equals `F6` (same period/edges);
    in DSD it equals `R5C15_Q0` (period `2*T_F6`); so another active
    clock output in both modes.
  - `R1C10_OA` driven both modes; in PCM observed same slow period
    `64*T_F6` as R7C14_Q4 (phase equals R7C13_Q1 in checked cases;
    pad LUT depends on R8C13_Q0/R7C13_Q1), in DSD static 0. Not MCLK.
  - `R6C20_IOG` data `R4C15_F3=~F6`, OEN `R4C19_Q3=~b1`: Hi-Z PCM,
    driven DSD with period `T_F6`.
  - `R6C20_IOH` data `R5C17_Q5`, OEN `R4C19_Q2=~b1`: Hi-Z PCM,
    driven DSD with period `16*T_F6`.
  - DSD branch `R5C15_Q0` period `2*T_F6`; `R5C17_Q5` period
    `16*T_F6`.
  - `R2C20_OA = R5C15_F2 = R8C15_OF6` for valid words
    (`R7C15_F7=b2&~b0&~b1=0`); stock e6:
    `e6=0 -> LB01` (P16 = PCLKB1/2; 64k/88.2/96/DSD128);
    `e6=1 -> R8C15_Q0` (P32 = PCLKB1/4; 32k/44.1/48/DSD64);
    `e6=3 -> rPLL CLKOUT` (P4 = 2*PCLKB1; 176.4/192/352.8/384/DSD256).
    (e6=2 not stock; mux selects `R8C16_Q0` branch.)
  - `R11C11_OB=b9` (e5), `R7C20_OB=~b9`; `R7C1_OA=R4C19_Q0=1` for
    all stock words; `R6C1_IOC=1` observed with `R7C1_IB=0` (depends
    on R7C1_IB); `R4C20_OA=0` observed; `R1C10_OA` as above.
  - rPLL `CLKOUT` path therefore feeds `R2C20_OA` only in the e6=3
    configuration; it is absent from the F6 divider path.
- Table E / expB1 (`canon13_cf.json/txt`): table E PCM f7 values
  double `T_F6` vs stock (32k 384, 44.1/48 256, 64k 192, 88.2/96
  128, 176.4/192 64, 352.8/384 32); expB1 patches only PCM e7 and
  produces the same doubled F6 periods while DSD words stay stock
  (64/32/16). This matches the observed expB1 half-speed playback and
  proves f7 paces the chain.

## V1.1 canonical behavior

- `R5C11` bank negedge-clocked by PCLKB1 (`R11C11_IA -> DLLDLY ->
  SPINE25/tap c17`), not a separate GT00 spine. PCM divider law
  `'a' = R5C11_Q4 = PCLKB1/(2*(code+1))`, code=word[3:0]
  (canonical `canon11.json/txt`, all 16 words):
  code7 -> P128, code3 -> P64, code1 -> P32, code0 -> P16,
  code11 -> P192, code5 -> P96 ticks (PCLKB1 period 8).
- PCM pads: `R10C1_OB` and `R1C10_OB` both `'a'` for b5=0; b5=1
  (705.6/768k) both switch to PCLKB1 period 8 (2x 'a' for code0);
  `R10C1_OA` and `R1C10_OA` both `'a'/64` (P=64*T_a); `R2C20_OA` =
  PCLKB1 (P8); `R11C11_OB=b6`, `R7C20_OB=~b6`; `R1C11_OA` routes
  `R7C20_IA` (0 with our R7C20_IA=0 stimulus), `R6C1_IOC` routes
  `R7C1_IB` gated (0 with R7C1_IB=0).
- **DSD behavior restored (old retraction was a stale-model artifact):**
  with all 5 LSR-inverted banks and active-low reset, DSD words
  (b7=1) drive DSD clocks:
  - `R10C1_OB` is static high (DC high).
  - `R1C10_OB = R7C10_Q0` toggles: period ticks 128/64/32/16 =
    PCLKB1/16,/8,/4,/2 for DSD64/128/256/512 (code/b5 as tabled).
  - `R6C20_IOG` toggles at half that period (2x frequency):
    64/32/16/8 ticks = PCLKB1/8,/4,/2,/1; its pad source MUX uses
    b7/DSD state and phase-shifted DSD clock/source nets (observed
    double-frequency DSD clock).
  - `R6C20_IOH = R7C11_Q3` toggles at 8x that period
    (1024/512/256/128 ticks = PCLKB1/128,/64,/32,/16).
  - `R10C1_OA`/`R1C10_OA` static 0 during DSD; `R2C20_OA` remains
    PCLKB1; `R11C11_OB/R7C20_OB = b6/~b6` (0/1 for stock DSD words).
  - `R4C10_Q0` toggles (period equal to R7C10_Q0); `R4C10_Q1` static
    except DSD512 observed 1; old "bank dormant" text is withdrawn.
  - With `dff_init` true vs false the DSD/PCM periods are unchanged;
    only steady static phase/levels can differ.
- Gate-ratio relation to V1.3: for stock PCM, V1.1 code and V1.3 f7
  correspond as `code = 2*f7+1` (f7=0->1,1->3,2->5,3->7,5->11) and
  f7=4 <-> code0 bypass. Then V1.3 `F6 = PCLKB1/(4*(f7+1))` equals
  V1.1 `'a' = PCLKB1/(2*(code+1))` for every stock PCM rate; f7=4
  bypass equals V1.1 code0 `'a' = PCLKB1/2`. The old uniform-256fs
  V1.3 claim is not gate-validated; both versions have the same
  PCLKB1-relative divider ratio on stock PCM rates. Absolute
  frequencies/fs framing depend on what physically drives `R11C11_IA`
  and on board endpoint, which remain board-level unknowns.

## Gateware vs board-level unknowns

- Gate-verified: PCLKB1 routing (`R11C11_IA -> DLLDLY -> SPINE25`),
  V1.1 `'a'` divider ratio, V1.3 F6 divider law and all 15 hadder ALU
  chains, DSD branch/mux, CE/LSR polarity, pad data/OEN maps above.
- Board-level unknowns: physical all frequency/source of `R11C11_IA`
  (crystal vs 2× oscillator vs mux), DLLDLY fuse config (phase only),
  actual board endpoint of `R10C1_IOB` vs `R1C10_IOB` vs `R2C20_OA`
  as ES9038PRO MCLK, actual board use of DSD pads and aux pads,
  reset pad polarity at board level, rPLL jitter/scope behavior.
  Do not claim rPLL is the audio MCLK source without that endpoint
  evidence; the F6 divider path does not include it.

## Key scripts

- `/tmp/opencode/inject_lw.py`: decoded taps/DCS/longwire injection.
- `/tmp/opencode/model2.py`: corrected loader + clocks/word drivers +
  all 15 V1.3 hadder repair + all-tile CE/LSR inversion.
- `/tmp/opencode/scan_banks_all.py`: all-slice-tile scan producing
  `banks_all_V1.1.json`, `banks_all_V1.3.json`.
- `/tmp/opencode/canon13.py`, `canon13_cf.py`, `canon11.py`: canonical
  measurement scripts and JSON/text outputs (see harness section).
- `/tmp/opencode/sub1/findings.md`, `sub2/findings.md`,
  `sub3/findings.md`: detailed audits; note sub1/sub2/sub3 conclusions
  about 70/1 LSR banks and "DSD dormant" predate the all-tile scan and
  are superseded here.
