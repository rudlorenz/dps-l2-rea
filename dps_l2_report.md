# Oriolus DPS-L2 firmware analysis

Scope: the three stock firmwares in `dps-l2/firmware/` —
`L2-V1.1/update.upt`, `L2-V1.2/update.upt`, `L2-V1.3/update.upt`
(V1.3 = the product baseline; V1.1 = the "good-sounding" reference) —
plus the `custom/` dpsmod and experiment images. The V1.1 → V1.3
sound-signature investigation is **resolved and shipped**: the
mechanisms were confirmed on device (§24.7–§24.9), the structural
fix is the C1 clock-architecture transplant (§25), and the answer
ships as the settings layer on two firmwares (§29) — with the
remaining open items collected in §31.

- **Revision 4 (2026-12-16).** This revision makes this file the single
  comprehensive report. It merges the remainder of `sota_report.md`
  (§V20–§V26: the device-test rounds, the C1 clock-architecture
  transplant, the settings-surface deep dive, the kernel space survey,
  the settings layer and both shipped firmwares) plus
  `kernel_research.md` (the host-agent research brief) and
  `kernel_research_results.md` (its results) into the sections they
  belong to. **Correction convention change with this revision:**
  superseded claims are rewritten in place — the paragraph now states
  the corrected fact, not a pointer to a later section. The three
  source documents remain in the repo, unmodified, under **`docs/`**
  (alongside `mmsota_report.md`, the parallel-session evidence
  record merged at revision 3) as primary evidence;
  `sota_report.md`'s `§V…` numbering is preserved
  there and cited below only as "sota §V…" where the evidence trail
  matters. (Revision 3, 2026-12-13, had already merged sota §V1–§V19
  and `mmsota_report.md` and re-verified every load-bearing number;
  that ledger's substance is folded into §30.)
- Dates of analysis: 2026-12-09 (baseline, §1–§12), 2026-12-12/13
  (re-derivation, gateware decode, V1.2 bisect, experiment build),
  2026-12-13/14 (device-test rounds 1–2, the C1 transplant, the
  settings-surface decode, the kernel space survey), 2026-12-15
  (source hunt, settings spec), 2026-12-16 (settings layer v1/v1.1,
  the build host, both firmwares, this merge).
- Analysis environment: this repo's flake devshell (REA 7.0.0 MCP +
  binwalk 3.1.0 + binutils + rizin 0.9.1 + vendored `ubi_reader`
  0.8.16, see `pkgs/ubi-reader.nix`), the `.#fwbuild` devshell
  (zig 0.17.1 + mkfs.ubifs + python3/fontTools/Pillow — §29.2), plus
  a local apicula clone at `../apicula` for the FPGA bitstream work
  (§20.8).
- Artifacts: `dps-l2/analysis/` (deliberately untracked, §11).
- All digests below were verified against REA's independent ISO
  inventory and the vendor's own MD5 manifest inside each package, and
  re-verified across revisions (§30).

---

## TL;DR

`update.upt` is an **ISO 9660 image** (not a zip — 7-Zip opens it by
content sniffing) containing a complete Ingenic X1000 firmware set:
bootloader, Linux kernel, and a UBIFS root filesystem. The device is
built on **HiBy's Ingenic XBurst platform** (kernel compiled by
`fkp@HiBy-Linux`, project codename `X30`, board `AP60`; the same
platform serves other OEMs — `recovery_all.sh` references the SMSL
DP5). The root filesystem is Buildroot 2014.05 + one monolithic,
**unstripped** application (`hiby_player`) that contains the entire
product: UI ("litegui" over the "libsmartaudio" engine), playback,
audio routing, and settings. The ES9038PRO DAC is driven by a kernel
ASoC codec driver; the app controls it through tinyalsa.

The **DAC's master clock is not made by the SoC**: a companion FPGA —
a **Gowin GW1N-1**, customer-marked `HBC3000-1`, JTAG IDCODE
`0x0900281B` — generates MCLK, and *every* firmware generation
uploads its own configuration image into that same chip over
GPIO-bit-banged JTAG (§20.7, §20.8). "HBC2500" and "HBC3000" are
driver-generation names, not two different parts.

**Why stock V1.1 sounds different from V1.3** — the complete
first-order audio delta is exactly **two items**, and the shipped
V1.2 image bisects them cleanly (§13.5):

| step | what changed | reaches the analog output? |
|---|---|---|
| V1.1 → V1.2 | ES9038PRO `reg 7` `0x40`→`0x42` — the 8×-interpolation IIR low-pass moves **47.44 → 50 kHz** (cache + `Audio_FIR_Filter_Switch` force); codec input-select/SPDIF-in plumbing; a **dormant** userspace PEQ/pregain surface; MQA dropped. FPGA bitstream **byte-identical** to V1.1's | yes — the **IIR tap** |
| V1.2 → V1.3 | the companion's **gateware image + command protocol**: redesigned clock core with an **rPLL**, changed pad/DSD circuitry and a new **12-bit word protocol** (§20.9–§20.11). On all stock PCM words V1.1 and V1.3 have the **same PCLKB1-relative divider ratio**; the rPLL is not in the `F6` divider path and reaches only `R2C20_OA` on the `e6=3` mux case. Absolute MCLK source/ratio and the board endpoint remain board-level unknowns (§20.10.5) | yes — the **DAC MCLK** (endpoint-dependent) |

Because the ES9038PRO runs with its **jitter eliminator/DPLL
disabled** (`reg 13 = 0xC0`, never rewritten) in *every* version,
MCLK phase noise reaches the modulator unfiltered — which is why the
clock change is audible at all. No level/gain register changed, so
"louder" is most likely perceptual.

**This is no longer a hypothesis — it is settled by the device-test
rounds (§24.7–§24.9) and fixed in the shipped firmwares:**

1. **The phase-noise mechanism is supported by the listening tests
   and is endpoint-dependent.** Enabling the chip's DPLL at
   successively lower bandwidth (reg 13 → 0xE0, reg 12 → serial bw 5
   then 1) improves the sound monotonically, with no unlock at the
   lowest setting: stock V1.3's harshness/thinness is substantially
   **jitter reaching a DPLL-off modulator** — a confirmed, tunable
   2-byte kernel patch (the "A2l" set). The gateware alone does not
   establish that the audio MCLK is rPLL-derived: the rPLL only
   reaches `R2C20_OA` on the `e6=3` case and is absent from the `F6`
   divisor path; the physical board MCLK endpoint and rPLL jitter
   still require a scope/board check (§20.9, §20.10.5).
2. **The IIR bit is the "details" knob, not the harshness driver**:
   the zero-flash V1.2 listen showed 50 kHz reads as "tiny bit more
   details" with fine highs; the harshness tracks the clock chain.
3. **V1.3's I2S interface itself is paced by the FPGA's divided
   clock** (the "M-IF" model, confirmed by the B3 experiment): V1.1
   matches the ES9038PRO datasheet's synchronous-128fs design; the
   "rPLL-derived domain" wording is conditional on the board MCLK
   endpoint (§20.10.5). The ratio alone is not reachable from V1.3
   software — which is why the structural fix is a **clock-chain
   transplant**.
4. **The structural fix is built and device-verified**: **C1**
   (§25) = the V1.1 FPGA image + V1.1's 9-bit driver cluster ported
   into the V1.3-based dpsmod kernel — playback, NOS and shutdown all
   clean on silicon.

**Where the work stands:** the goal — *"1.1 sound with the details of
1.3"* — ships as a **settings layer on two firmwares** (§29):
`update_13_205.upt` (the 1.3-clock base; the DPLL/jitter/dither/THD
rows tame the synthesized chain) and `update_11_205.upt` (the C1
1.1-clock base). Five new play-settings rows (IIR Bandwidth and DPLL
Bandwidth as stock-style scale dialogs, three reg-13 toggles), all
applied live, persisted in `/data/mod`, silicon-verified via the
driver's own register read-back. Both images are built and byte-audited
(§29.5); the 1.3-clock variant's row machinery is device-validated on
the predecessor `update_205.upt` (§29.4).

### Contents

| § | subject |
|---|---|
| 1–3 | Package container · hardware ID · boot chain / flash map |
| 4–7 | Kernel · rootfs · app layer · audio pipeline |
| 8–12 | Update & recovery · security · methodology · artifacts · open questions |
| 13 | The V1.1 → V1.3 → (V1.2 bisect) diff — the two-step decomposition |
| 14 | Ghidra deep-analysis lane on `hiby_player` |
| 15 | The `custom/` firmwares: "dpsmod" — build system + device state |
| 16 | The sound change, precisely — corrected codec verdict + clock chain |
| 17–19 | dpsmod UI campaign history: 2.0.3 round, filter picker, litegui guide |
| 20 | The companion FPGA (GW1N-1): driver map, bitstreams, gateware, **clock laws**, protocols, the sa2k lane |
| 21 | The X30 board model (platform devices, pin maps, machine driver, CGU) |
| 22 | `hiby_player` internals: libsmartaudio pipeline, EQ/PEQ neutrality, the crossed filter labels |
| 23 | The litegui framework map (object model, activities, `lg_list`) |
| 24 | The experiment campaign: images, listening protocol — **and the device-test results (rounds 1–2, mechanisms confirmed)** |
| 25 | **C1** — the V1.1 clock-architecture transplant into the V1.3 kernel (build, failures, device-verified v4) |
| 26 | The settings surface: kernel control inventory, the 204 filter-menu audit, the FIR-table truth |
| 27 | Kernel space survey: free-space proofs, deadness standard, the hosting traps, new driver decodes |
| 28 | The kernel source hunt: HiBy GPL path, Ingenic SDK + exact toolchain, sibling devices |
| 29 | The settings layer (v1/v1.1), this machine as the build host, and the two shipped firmwares |
| 30 | Verification ledger (this revision) |
| 31 | Open items / next steps |
| 32 | Bluetooth / HiBy Connect (HiBy Link): stack map, DAP-side connection-failure and disconnect root causes |

## 1. Package container

`update.upt` (V1.3) — 46,360,576 bytes, ISO 9660 (volume `CDROM`,
genisoimage), **created 2021-06-04T16:10:31+08:00**, 6 members:

| Member        |     Offset |       Size | SHA-256                                                            |
| ------------- | ---------: | ---------: | ------------------------------------------------------------------ |
| `SYSTEM.UBI`  |     49,152 | 43,171,840 | `1d8d47a4cc9cb0653d09d93b940a0a0b4473a893b055e446124d7343215e9d01` |
| `UBOOT.BIN`   | 43,220,992 |    371,580 | `3195be887bebd29970367e843cc361c8fdfc51b3404cbd0c8b29024979b1988a` |
| `UIMAGE.BIN`  | 43,593,728 |  2,452,524 | `e489ba4724508b8a7e3ec0401f89f984699aa846f973465d5c696f93f1ff2b7c` |
| `UPDATE.TXT`  | 46,047,232 |        260 | `37aeff8ee41ef9a91999218ffce15a63609b1ad0a0562ba141e113b9aeaf07bc` |
| `VERSION.TXT` | 46,049,280 |         70 | `ebf04cb5d7308c3adef8153df37247f52cfdb02654e48ebae6d89b809f025c7e` |
| `_GITIGNO.`   | 46,051,328 |          4 | `45829324a2bd49aad033748ecac6467622a1b0317e284399abee4b68fc162c18` |

ISO itself: sha256 `e970a53064c2d75a474178c9fa277bb6e6fda7998e42cbfb0677cf4bea8e6524`.

All three stock containers (every value re-verified for this revision,
§25; V1.2 members/UPDATE.TXT first filled in by the 2026-12-12 work):

| | V1.1 | V1.2 | V1.3 |
|---|---|---|---|
| `.upt` size | 46,356,480 | 46,356,480 | 46,360,576 |
| `.upt` md5 | `fa4486a725690a23f781947019980966` | `5c104c6f1a755bf870a1eef112fb6a58` | `004a3df921f134c1d5ac61e0d7011a54` |
| `.upt` sha256 | `61ef3490a686720ea8e40215feb5efe3c79a0ba520ba5a6cb9092b6689c5c3ac` | `2c93d49d8f97bf35fec5b6ee1ef3b906d076c55441c0972487cb2ec5b9fc6504` | `e970a53064c2d75a474178c9fa277bb6e6fda7998e42cbfb0677cf4bea8e6524` |
| ISO created | 2021-01-22T15:34:29+08:00 | 2021-05-12T16:46:13+08:00 | 2021-06-04T16:10:31+08:00 |
| `UBOOT.BIN` | 371,484 | 371,580 | 371,580 |
| `UIMAGE.BIN` | 2,447,606 | 2,447,524 | 2,452,524 |
| `SYSTEM.UBI` | 43,171,840 | 43,171,840 | 43,171,840 |
| uImage entry | `0x803C9BE0` | `0x803CA000` | `0x803CA220` |
| vmlinux (gunzip) | 5,431,524 B | 5,431,524 B | 5,430,116 B |
| vmlinux md5 | `26a2b11e8b81ff609971e67045734f2d` | `aad9284251a0f95e58834f1fa11b0223` | `377e88b2c5af4917b5b8011bca76588d` |
| `UIMAGE.BIN` md5 | `b06f2f445a3315b7cb90ba78835f4bb4` | `6cb0dd21f747b11ec61b279fbf98d5d2` | `68cf94aa25d7be26e053856eb64aebe7` |
| `SYSTEM.UBI` md5 | `0b7b98263faf5bf6d641494866836d6f` | `207e54622ad3fecf86e1fd46fda1f48d` | `70c2ac138f178f7837f37f60bfb30300` |

The three kernels are distinct builds (V1.2's decompressed size
coincides with V1.1's; content differs — different md5, different
entry). V1.1 and V1.2 containers have the same total size but differ
from byte 32,943 (1-based) — a different kernel/rootfs payload, same
layout. `UBOOT.BIN` V1.1→V1.3 is a rebuild only (+96 B; string diff
shows nothing but the build timestamp — **U-Boot exonerated**).

`UPDATE.TXT` (the updater manifest) — kernel and rootfs MD5s match the
extracted payloads exactly (V1.3 shown; all three follow this form):

```text
kernel={ name=kernel       file_path=autoupdate/uimage.bin  md5=68cf94aa25d7be26e053856eb64aebe7 }
rootfs={ name=rootfs       file_path=autoupdate/system.ubi md5=70c2ac138f178f7837f37f60bfb30300
        full_upgrade=yes }
version={ name=x30         ver=2021-06-04T16:10:30+08:00 }
```

(`VERSION.TXT` carries the `version={...}` block; `_GITIGNO.` is the
vendor's own `.gitignore`, accidentally shipped — content `*.*`.)

The `file_path=autoupdate/...` entries tell us the **on-device updater
expects the payloads in an `autoupdate/` directory** (SD card), and
that the flasher validates them by these MD5s. The experiment-image
builder (`dps-l2/mod/build_exp_upt.py`, moved to the tracked build
tree — §29.11) recomputes exactly
this kernel-md5 line — the value the updater checks (§24.5).

## 2. Hardware identification

**CPU: Ingenic X1000 (XBurst, MIPS32 release 2) — confirmed, three
independent sources:**

1. U-Boot banner: `Board: AP60 (Ingenic XBurst X1000 SoC)`
2. Kernel source paths: `arch/mips/xburst/soc-x1000/common/gpio.c`,
   `arch/mips/xburst/soc-x1000/common/timer_sys_ost.c`
3. uImage header: architecture 5 (MIPS), load `0x80010000` (KSEG0),
   entry `0x803CA220` (V1.3)

Toolchain: `mips-linux-gnu-gcc (Ingenic 2015.02) 4.7.2`,
`GNU ld (Ingenic 2015.02) 2.24.51.20140512` (both U-Boot and kernel).

**RAM:** 32 MB (`bootargs mem=32M@0x0`).

**NAND flash: ATO25D1GA (1 Gbit / 128 MiB SPI NAND) — consistent.**
UBIFS geometry matches it precisely: min I/O 2,048 (page), erase block
128 KiB, LEB 126,976 (128 KiB minus EC+VID pages). Drivers: `sfcnand`
(Ingenic SFC), `env_sfcnand.c`, `NAND 128MiB` tables.

**Bluetooth: CSR8811** (corrected in this revision — earlier "Broadcom
via `brcm_patchram_plus`" was wrong). Boot chain: `S40bt_init` →
`bt_aptx_init` + `/usr/bin/bt_init`, which patches the device address
and name into `/etc/csr8811.psr` (from `sa_config`: `bt_addr_usr`,
`bt_csr_name`), then runs
`bccmd -t bcsp -d /dev/ttyS0 -b 115200 psload -r /etc/csr8811.psr` and
`hciattach -s 115200 ttyS0 any 3000000` (BlueZ stack; **aptX** support
via `bt_aptx_init`, `libbt-aptx-bridge.so` — real). `brcm_patchram_plus`
*ships* in `/usr/bin` but is invoked by **no script** in any version —
a multi-vendor leftover.

**WiFi:** `wpa_supplicant_default.conf`, `libwpa_client.so`,
`/firmware/wifimac.txt`.

**Clock/SPDIF companion: one Gowin GW1N-1 FPGA** in all firmware
generations (details §20.7): JTAG IDCODE `0x0900281B` read live by the
kernel (`hbc3000 id code:0x900281b` in the device logs), bitstreams
decode cleanly with apicula's GW1N-1 chipdb, customer top-mark
`HBC3000-1` (HiBy relabel), almost certainly QFN32 package. The
earlier "HBC2500 vs HBC3000 = two different companion chips" model is
**wrong** (§20.7, §25).

**A second JTAG lane exists in the kernel — `sa2k`/`SA2000` — and it
is an Altera MAX II/MAX V CPLD programmer** (expected IDCODE
`0x020A50DD`, 10-bit IR, silicon-ID signature matching a MAX V
5M40Z-class part, §20.12). It is **dynamically unreachable on this
board in both kernels** (the HBC-version gate is hard-wired to 3000),
so it is a shared-image leftover; whether any MAX V is physically
populated is a board question (§31). No CPLD was observed in the
owner's visual teardown (partial evidence, §20.7).

**Board inventory (owner's visual teardown — partial evidence only;
parts can sit under shields or on the reverse side):**

| marking (as read by eye) | part | role |
|---|---|---|
| `AXP202 L3154CB …` | X-Powers **AXP202** | PMIC / battery / LDOs — matches the kernel's `axp_*`/charger-LED code |
| `ES9038PRO` | ESS **ES9038PRO** | 8-channel DAC — matches the driver |
| `Ingenic X1000 0405…` | Ingenic **X1000** | XBurst MIPS SoC — confirmed |
| `ATO25D1GA-1 …` | ATO **ATO25D1GA** | 1 Gbit SPI NAND — confirmed (UBIFS geometry) |
| `HIBY MUSIC HBC3000-1 AP226622027` | **HiBy `HBC3000-1`** = Gowin **GW1N-1** | the clock/SPDIF companion FPGA |

**Provenance:** kernel compiled by `fkp@HiBy-Linux` (V1.1 by
`xjh@HiBy-Linux`); userland is **Buildroot 2014.05** (`os-release:
2014.05-00012-gd40d476-dirty`); the ES9038 driver greets
`es9038_pro_i2c_probe X30.`; `recovery_all.sh` carries a comment
"factory_mode file is special for **SMSL_DP5** project". Conclusion:
HiBy's multi-OEM Ingenic X1000 DAP platform (Oriolus DPS-L2 = project
`X30`, board `AP60`).

## 3. Boot chain and flash layout

```text
X1000 BootROM
  └─ SPL           (UBOOT.BIN offset 0, header magic "55 AA 55", DDR init)
       └─ U-Boot proper (Ingenic 2015.02; bootdelay=0, 115200 bd on ttyS2)
            ├─ normal:   sfcnand read 0x300000 0x400000 0x80600000 ; bootm
            └─ recovery: sfcnand read 0x900000 0x500000 0x80600000 ; bootm
                 ("Mod: Recovery boot mode." / "Mod: Normal boot mode.")
                 └─ Linux 3.10.14 (gzip uImage → 0x80010000, entry 0x803CA220)
                      bootargs: console=ttyS2,115200n8 mem=32M@0x0 no_console_suspend
                                lpj=5009408 ip=off init=/linuxrc
                                ubi.mtd=4 root=ubi0:rootfs ubi.mtd=5 rootfstype=ubifs
                                sn_no=... bt_mac=... wifi_mac=... rw
                      └─ /linuxrc → busybox init → /etc/inittab → /etc/init.d/rcS
```

NAND partition map (from U-Boot bootcmds + kernel `ubi.mtd=` args):

| Region             | Content                                                                     |
| ------------------ | --------------------------------------------------------------------------- |
| `0x000000`         | SPL + U-Boot                                                                |
| `0x300000` (4 MiB) | normal kernel                                                               |
| `0x900000` (5 MiB) | recovery kernel (**not part of any update.upt** — lives only on the device) |
| mtd4               | rootfs (UBIFS, `ubi0:rootfs`)                                               |
| mtd5               | UBI `data_vol` → mounted at `/data`                                         |

The `mtdparts` string is absent from the environment — the partition
table is defined in kernel/board code (`cmdlinepart` support is
compiled in).

## 4. Kernel (UIMAGE.BIN)

uImage header decode (V1.3; V1.1/V1.2 differ only as in the §1 table):

| Field                          | Value                                            |
| ------------------------------ | ------------------------------------------------ |
| Magic / header CRC             | `27 05 19 56` / `0x36E02971`                     |
| Created                        | `0x60B9DFDC` = Fri Jun 4 08:10:04 2021 UTC       |
| Data size / CRC                | 2,452,460 / `0xE131AC0B`                         |
| OS / arch / type / compression | 5 (Linux) / **5 (MIPS)** / 2 (kernel) / 1 (gzip) |
| Load / entry                   | `0x80010000` / `0x803CA220`                      |
| Image name                     | `Linux-3.10.14`                                  |

Banner: `Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02)) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021`
(V1.1: `(xjh@HiBy-Linux) #2 … Fri Jan 22 15:34:24 CST 2021`).

**Everything is built into the kernel — zero `.ko` modules in the rootfs.**
Notable built-in drivers:

- **ES9038PRO ASoC codec driver** (`es9038_pro_*`): I2C read/write,
  `set_lrch_volume` (per-channel volume), `set_mute`, `input_sel` /
  `set_input_source`, `set_digital_filter`, PCM/DSD format
  (`set_es9038_pcm_dsd_fmt`), PCM/DSD bandwidth, `trigger`, `shutdown`,
  `resume_es9038_pro_status`, sysclock. Debug hook:
  `[ES9038pro-codec] es9038_pro_i2c_probe X30.` and
  `example1: echo 10 0x1A > es9038_test`.
- **Companion-FPGA driver** (`hbc2500_*` in V1.1/V1.2, `hbc3000_*` in
  V1.3 — same chip, §20): GPIO-JTAG configuration upload, GPIO-SPI
  rate/command words, SPDIF routing. Full map §20.1.
- **A second CPLD programmer lane** (`sa2k_*`) — dead on this board,
  §20.12.
- X1000 SoC: GPIO, OST timer, SFC NAND, dwc2 USB (`early_mount` probes
  `/sys/devices/platform/jz-dwc2/...`).
- **Recovery/update machinery**: `set RECOVERY_SIGNATURE`, `tst_recovery`,
  `RECOVERY_MODE`, `chk_fs`, `ro_error`, `MMC_BOOT_AREA_OPENED`,
  `check wdt.` — plus the `/proc/jz/reset/reset` interface used by the
  init scripts to clear the boot flag.

**kallsyms recovery (all three kernels; the stripped symbol table is
compressed but present).** Layout, file offsets (V1.1/V1.3 shown;
V1.2 analogous):

| | V1.1 | V1.3 |
|---|---|---|
| `kallsyms_addresses` | `0x411450` (17,538 × u32, first `0x80010400`) | `0x4115d0` (17,541 × u32) |
| `kallsyms_num_syms` | `0x422660` = `0x4482` (17,538) | `0x4227f0` = `0x4485` (17,541) |
| `kallsyms_names` | `0x422670` | `0x422800` |
| `kallsyms_token_table` | `0x450e60` | `0x450f60` |
| `kallsyms_token_index` | `0x4511b0` | `0x4512b0` |

(V1.2: 17,544 symbols.) Two parse details that cost wrong answers
before being pinned down (and that the 2026-12-09 text omitted): the
**3 pad words between the addresses array and `num_syms`**, and the
decoded name's **first character being the symbol-type letter**
(`skipped_first` — it must be dropped). Tool:
`dps-l2/analysis/tools/kallsyms_extract.py` (self-locating; validates
the token index); maps at `dps-l2/analysis/V1.*/kernel/kallsyms.txt`
(the V1.3 map moved to `dps-l2/mod/V1.3_kallsyms.txt` with the C1
builder, §29.11).

## 5. Root filesystem (SYSTEM.UBI)

Despite the extension, **a raw UBIFS image** (UBIFS node magic
`0x06101831` at offset 0; binwalk agrees: one UBIFS region spanning the
whole file). Superblock:

| Field                 | Value                                  |
| --------------------- | -------------------------------------- |
| min I/O / LEB size    | 2,048 / 126,976                        |
| LEB count / max       | 340 / 1,024 (image = exactly 340 LEBs) |
| default compressor    | **LZO (1)**                            |
| fanout / jhead_cnt    | 8 / 1                                  |
| log / lpt / orph LEBs | 5 / 2 / 1                              |
| max journal budget    | 8 MiB                                  |
| UUID                  | `8c1e7be7-6c42-42d0-a355-dc1c6219e21b` |
| highest inode         | 1,271                                  |

Extraction: `ubireader_extract_files` → 62 MB. File counts:
**V1.1 = 739, V1.2 = 747, V1.3 = 739** (V1.2 adds 8 turntable frames,
V1.3 removes them again — §13.2).

Userland: **Buildroot 2014.05**, BusyBox (MIPS32r2, stripped;
`linuxrc → bin/busybox`), an `/init` shim (mounts devtmpfs, execs
`/sbin/init`).

`/etc/inittab` notable lines:

```text
::sysinit:/etc/init.d/rcS
::respawn:-/bin/sh          # ← unauthenticated root shell on the serial console (dev leftover)
```

Boot service chain (`rcS`, in order):

| Script                      | Responsibility                                                                                                                                            |
| --------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `S10mdev`                   | hotplug (`/proc/sys/kernel/hotplug`) + device nodes                                                                                                       |
| `S15boot.sysctl`            | `/etc/sysctl.conf`                                                                                                                                        |
| `S20urandom`                | RNG seed                                                                                                                                                  |
| `S30_mount_userdata`        | creates UBI volume `data_vol` on `/dev/ubi1` (mtd5) if missing, mounts **`/data`** (settings, `btmac.txt`, media DB)                                      |
| `S39_recovery`              | if `/data/recovery_all` exists → run `/usr/bin/recovery_all.sh` (factory reset, arg `1` = keep media DB) → `echo clear > /proc/jz/reset/reset` → `reboot` |
| `S40bt_init`                | `bt_aptx_init` + `bt_init` (CSR8811 psload + hciattach, aptX)                                                                                            |
| `S50sys_server`             | `/usr/bin/sys_server &` (dbus system daemon)                                                                                                              |
| `S91_early_mount.sh`        | `/usr/bin/early_mount` → mounts `/mnt/sd_0`, `/mnt/sd_1`, `/mnt/udisk_0..3`                                                                               |
| `S92_03_start_music_player` | **`/ui_data/player` if present (override), else `/usr/bin/hiby_player.sh`**                                                                               |
| `S99__99__end`              | `/tmp/start.ok`; clears `/proc/jz/reset/reset`                                                                                                            |
| `N0101logging`              | syslogd/klogd — no `S` prefix, so **not auto-run**                                                                                                         |

`hiby_player.sh` (the product's watchdog):

```sh
killall hiby_player
[ batd logging to /mnt/sd_0/batlog.txt if present ]
/usr/bin/hiby_player
sleep 1
reboot          # ← if the player ever exits/crashes: device reboots
```

`recovery_all.sh` (factory reset): wipes `/data` (keeping
`usrlocal_media.db` in mode `1`), deletes `/var/lib/bluetooth`,
`/var/lib/dbus`, `/usr/var`; preserves factory-mode calibration files
(`/data/factory_mode_c2/c3` ↔ `/usr/resource/` — "special for SMSL_DP5
project").

## 6. Application layer

| Binary        |      Size (V1.3) | ELF                                                     | Role                                                    |
| ------------- | ---------------: | ------------------------------------------------------- | ------------------------------------------------------- |
| `hiby_player` | 3,914,474 | MIPS32r2, dyn, **not stripped** (5,291 FUNC symbols) | the whole product: UI + playback + routing + settings   |
| `sys_server`  |    86,836 | stripped                                                | dbus system-service daemon                              |
| `early_mount` |    59,916 | not stripped                                            | SD/USB mounter (`/dev/sd*` → `/mnt/sd_0`, `udisk_0..3`) |
| `batd`        |         — | —                                                       | battery daemon, SD logging                              |

`hiby_player` sizes across versions: **V1.1 3,910,433 · V1.2
3,914,506 · V1.3 3,914,474**. Build provenance: `.comment` =
`GCC: (Ingenic 2015.02) 4.7.2` (mips-gnu, glibc 2.16), `cpic`/o32/
mips32r2, **non-PIE `EXEC` at 0x400000**; leaked paths
(`/home/fkp/project/X1000_git/…`, `/home/toolchains/r2.1/…`) confirm
a HiBy/Ingenic X1000 tree. Two LOAD segments: RO delta `0x400000`, RW
`.got/.data` delta **`0x410000`** (the classic trap for any
vaddr→file math on this binary).

`hiby_player` NEEDED libraries: `librt, libdl, libasound.so.2,
libdbus-1.so.3, libm, libgcc_s, libpthread, libc` — **no SDL, no
glib**: the UI renders directly and hardware access goes through ALSA
+ dbus only.

**`hiby_player` internals (from symbols/strings; full decode §22):**

- **libsmartaudio** (`sa_*`): HiBy's graph/pipe audio framework —
  modules → units → container → rendered path; the static module
  registry (`mod_demux_*`, `mod_decoder_*`, `mod_dsp_chain`,
  `mod_pp_*`, `mod_ot_alsa`, …) names every stage (§22.1).
- **litegui** — the UI framework is in-app: `lg_*` (634 FUNC symbols;
  60 classes; 28 activities — §23), resources in `/usr/resource/…`.
- **tinyalsa embedded**: `mixer_ctl_get_*`, `mixer_close`, … plus
  output topologies `construct_tiny_alsa`,
  **`construct_digital_alsa`** (internal ES9038PRO),
  **`construct_usb_alsa`** (the DPS-L2 doubles as a USB DAC),
  `construct_radio_alsa`, `bluetooth_set_alsa_name`.
- **Codecs**: built-in Fraunhofer **FDK-AAC** (`FDK_sbrDecoder_*`), plus
  `/usr/lib`: `libmad` (MP3), `libwma`, `libaac`, `libvorbis`,
  `libopus`, `libdsd2pcm` (DSD→PCM), `libmp3`.
- **DSD**: `system_if_dsd_output_type`, `system_if_set_dsd_gain`,
  `mod_pp_dsd_loader` (post-processing), `ot_set_dsd_volume`.
- **Equalizer**: `lg_write/read_equalizer_gain`, `sa_equalizer_set_gain`,
  `av_set_equalizer_gain`, `eqSetPreGain`, `eqSetBandGain` (the "TVE"
  engine, §22.3).
- **Update/recovery**: `echo recovery_all > /data/recovery_all` — the
  app plants the flag; `lg_get_update_name`, `lg_set_if_update`,
  `lg_recovery_sql_flag`.
- `libqrencode` — QR code rendering (BT pairing / app link).

`/usr/sbin` carries the full MTD service kit (`flash_erase`,
`nandwrite`, `flashcp`, `nanddump`, `mtd_debug`, `ubiformat`,
`ubiattach`, `ubimkvol`, `ubiupdatevol`, `ubinize`, `mkfs.jffs2`…) —
useful for servicing and for any future reflash work.

## 7. Audio pipeline (all versions; the routing is version-invariant)

```text
hiby_player (libsmartaudio graph → tinyalsa/ALSA mixer)
   └─ ASoC machine driver "xDoo-x30" (snd_hw_params / snd_output_put)
        ├─ X1000 AIC / I²S: BCLK · LRCK · data  ──► ES9038PRO serial port
        ├─ es9038_pro codec driver: I2C control (i2c-1, addr 0x48)
        └─ hbc companion driver ──► GW1N-1 FPGA ──► DAC MCLK (and SPDIF muxing)
```

Two facts corrected in this revision:

- **The SoC never supplies the DAC's master clock.**
  `es9038_pro_set_dai_sysclk` only logs
  (`"[ES9038pro-codec] es9038_pro_set_dai_sysclk set rate:%d"`) and
  stores nothing — the ES9038PRO is an I2C-controlled DAC whose MCLK is
  generated **inside the GW1N-1 companion** (§21.4). The X1000's
  AIC/CGU audio clock tree exists and is version-identical (§21.4), but
  it feeds the I²S transport, not the DAC's MCLK pin.
- The exact ALSA mixer control names exposed by the codec driver, and
  which of them userspace ever drives, are pinned in §16.4: exactly one
  (`ES9038_PRO Digital Filter`) — in every version.

Decode/DSP/output chain inside `hiby_player`: §22.2.

## 8. Update & recovery — two distinct flows

1. **Firmware update (SD)**: package with `autoupdate/uimage.bin` +
   `autoupdate/system.ubi` (+ `UPDATE.TXT` MD5 manifest) → the app
   plants a recovery signature → U-Boot boots the **recovery kernel**
   at `0x900000`, which flashes kernel (`0x300000`) and rootfs (mtd4).
   The recovery kernel/flashing logic ships **only on the device**,
   never in the update packages.
2. **Factory reset (app menu)**: `hiby_player` writes
   `recovery_all > /data/recovery_all` → next boot `S39_recovery` runs
   `recovery_all.sh` (data wipe, BT reset) → flag cleared → reboot.

The four experiment images of §24 satisfy exactly this contract (same
ISO layout/LBAs, recomputed kernel MD5, stock rootfs/bootloader;
same-version reflash proven fine by the already-flashed customs).

## 9. Security observations

- **Unauthenticated root shell** respawned on the serial console
  (`::respawn:-/bin/sh` in inittab) — with `bootdelay=0` and no
  console password, physical access owns the device. (For us: a
  convenient debug/patch entry point.)
- Ancient stack: Buildroot 2014.05, kernel 3.10.14 (Ingenic BSP, no
  upstream backports), **OpenSSL 1.0.0**, dbus 1.3.14, zlib 1.2.8.
- `hiby_player` is a 3.9 MB unstripped binary — full symbol map
  available; no hardening assessment performed yet (REA
  `inspect_binary_hardening` is available when wanted).

## 10. Methodology & reproduction

```sh
# container inventory (offsets, lengths, digests) — REA artifact graph
#   tools.rea.inspect_artifact(path: ".../update.upt")
# byte-exact carve, verified against REA digests:
dd if=update.upt of=SYSTEM.UBI bs=4096 iflag=skip_bytes,count_bytes \
   skip=49152 count=43171840
# signature scan (binwalk 3.1 sandboxed by REA):
#   tools.rea.inspect_firmware_regions(path: ...)
# kernel payload:
dd if=UIMAGE.BIN bs=64 skip=1 | gunzip -c > vmlinux.bin
# rootfs (UBIFS, LZO):
nix develop -c ubireader_display_info  carve/SYSTEM.UBI
nix develop -c ubireader_extract_files carve/SYSTEM.UBI -o rootfs
# symbols / strings:
nix develop -c nm -C --defined-only rootfs/usr/bin/hiby_player
nix develop -c strings -n 6 rootfs/usr/bin/hiby_player
# MIPS disassembly (host objdump cannot do MIPS):
nix develop -c rizin -q -a mips -b 32 -m 0x80010000 -c "pd 20 @ 0x…" vmlinux.bin
```

Tool inventory added by the 2026-12-12/13 campaign (all in
`dps-l2/analysis/tools/`, re-verified for this revision):

| tool | role |
|---|---|
| `kallsyms_extract.py` | recover the kernel symbol table (all 3 kernels) |
| `kernel_xref.py` | `lui+addiu` string/code xref scanner (sign-extension quirk documented in §25) |
| `verify_regcache.py` | ES9038 init-cache extractor/diff |
| `litegui_map.py`, `ApplyLiteguiNames.java` | UI framework map (§23; 60 classes / 28 activities / 634 funcs) |
| `gowin_fs_diff.py` | companion blob → apicula `.fs` + frame-aligned diff (§20.8) |
| `hbc_netlist.py`, `hbc_sim.py`, `hbc_run.py`, `hbc_run13.py`, `hbc_decode.py`, `hbc_netlist_analyze.py` | netlist loader, event simulator, V1.1/V1.3 scenario runners (§20.10) |
| `dps-l2/mod/build_exp_upt.py` | builds the four experiment images (§24); moved to the tracked build tree (§29.11) |
| `dps-l2/mod/build_c1_upt.py` | builds `update_c1.upt` — the C1 transplant; also emits the `runtime_patch_reserves` guard list (§25, §27); moved to the tracked build tree (§29.11) |
| `dps-l2/mod/build_c1s_upt.py` | builds `update_11_205.upt` — C1 kernel + the 45-word settings table (§29.5); moved to the tracked build tree (§29.11) |
| `dps-l2/mod/gen_settings_v1_words.py` | emits/proofs the 45-word C1-S settings table (§29.1); moved to the tracked build tree (§29.11) |
| `deadspace_scan.py` | kernel free-space survey (§27.3; full listing also preserved in `docs/kernel_research.md` Appendix A) |
| `upt_audit.py` | re-runs the static proofs (§30.1); audits/decodes any `.upt` |
| `tests/scale_harness.c` | the settings-block regression harness — the real mod source under `qemu-mipsel` against a fake framework at the real player addresses; scenario groups: the scale dialogs (§29.6), the play-settings list identity/rebuild contract (§29.7), the build-206 rows (§29.8), the 206r2 fake-ES9038PRO scenarios (§29.10: the end-state register assertions, the reapply state machine, the picker edges, the failure paths, the dispatch routing) and the negative patch-anchor controls + full row-1 label matrix; wired as `nix flake check` (`modules/tests.nix`) |
| `tests/init_scripts.sh` | the init-script semantic battery (§29.10) — S92/S93/S89adb/S95/hiby_player.sh unmodified under dash in a rebased sandbox root; `checks.init-scripts` |
| `tests/fir_gen_check.py` | the FIR generator golden check (§29.10) — embedded tables vs the generator, the Q31 invariants, the upload-protocol compare with the byte-register regression branch; `checks.fir-gen-golden` |
| `tests/firmware_audit.sh` | the LOCAL shipped-pair audit (§29.10) — ISO integrity, kernel byte-identity, the rootfs delta, binary content, the patcher's byte-for-byte reproduction, the kernel FIR tables vs the `.so` source; LFS content means it is not a nix check (`nix develop -c bash tests/firmware_audit.sh`) |
| `tests/upt_iso.py` | the `.upt` (ISO 9660) member helper the audit uses (list/md5/extract) |
| `dps-l2/mod/scrobbler/host_test.sh` | the scrobbled-1.5 host semantic battery (§29.8/§29.9/§29.10: inotify, watchdog, 30 s rule, pause/resume, polling fallback, legacy/timeless pending delivery + header-once append, SD mount/remove/reinsert, SD write failure retention, journal busy, DB replacement re-arm, missing→created DB, log trim/rotation/mirror, settime ignored, `-c`/`-n` rejected, SIGTERM stop) — `checks.scrobbler-host` |
| `dps-l2/mod/scrobbler/host_unit.c`, `unit_fixtures.py` | direct unit fixtures + checks for the scrobbler tag/length parsers (FLAC/Ogg Opus/Vorbis/MP3 ID3v2.2–2.4+v1/WAV/M4A/DSF/DFF/APEv2, corrupt/truncated, filename fallback) and minisql (UTF-8/UTF-16, overflow, multi-page b-trees, empty/missing/journal/corrupt DBs) — part of `checks.scrobbler-host` |
| `tests/scrobbler_qemu.sh` | the MIPS/qemu scrobbler gate (`checks.scrobbler-mips`): the real sources static-built with zig under `qemu-mipsel` — inotify → scrobble → timeless log, watchdog-only single-entry, removed clock strings, `-c`/`-n` rejection, SIGTERM clean stop |
| `BUILD_206_DEBUG.md` | the build-206/206r2 field debug guide for remote adb sessions (§29.8/§29.9) |

Mod-side generators (in `dps-l2/mod/`, not the analysis tree):
`gen_scale_pngs.py` (the IIR/DPLL scale bar PNGs, §29.5),
`gen_fir_personalities.py` (the FIR personality kernels: model
validation, Q31 tables, probe-upload emitters, §26.4),
`gen_turntable_hd.py` (§15.2), the theme tools (`fit_theme.py`,
`theme_tweaks.py`, `theme_font.py`, `seg7.py`).

REA notes: `inspect_firmware_regions`/`extract_firmware` require
`REA_FIRMWARE_PRLIMIT_COMMAND` (wired in `modules/devshells.nix`);
deep MIPS pseudocode needs the Ghidra lane (`nix develop .#ghidra`) —
see §14.

## 11. Artifacts

`dps-l2/analysis/` — **untracked by design** (`.gitignore`):

```text
analysis/V1.1/{container,kernel,rootfs,app}/   carve, vmlinux.bin, kallsyms.txt,
                                                rootfs/ (739 files), hbc3000_blob.bin,
                                                hbc3000.{fs,v} (netlist), app/litegui/
analysis/V1.2/{container,kernel}/              carve, vmlinux.bin, kallsyms.txt, hbc3000_blob.bin
analysis/V1.3/{container,kernel,rootfs,app}/   … (739 files), netlists, app/litegui/
analysis/tools/                                 the §10 tool inventory
```

`dps-l2/firmware/` is tracked (Git LFS for `.upt`); `dps-l2/firmware/custom/`
holds the dpsmod images and the four experiment images (§24).
The dpsmod build tree (`dps-l2/mod/`), the device-state mirror
(`dps-l2/dpsmod/` = `/data/mod`), the log corpus (`dps-l2/es9038log/`)
and the card mirrors referenced by §15–§19 are **not part of this
checkout**; those sections preserve the recorded results of that work.

## 12. Open questions — resolved and remaining

Resolved since the 2026-12-09 revision (evidence in the sections given):

1. ~~Which BT part is populated~~ → **CSR8811** (§2).
2. ~~Two companion chips, HBC2500 vs HBC3000~~ → **one GW1N-1 FPGA**,
   different gateware images + protocols per firmware generation
   (§20.7, §20.8).
3. ~~What the V1.3 HBC protocol words mean~~ → fully decoded, both
   generations, including rate tables and the enable choreography
   (§20.11).
4. ~~What the MCLK divider gateware actually is~~ → V1.1/V1.2
   `'a' = PCLKB1/(2·(code+1))`; V1.3 `F6 = PCLKB1/(4·(f7+1))`
   (f7=4: PCLKB1/2), gate-level validated after the CE/LSR/all-ALU/
   routing corrections (§20.10). On stock PCM both have the same
   PCLKB1-relative ratio; the rPLL is only on the `R2C20_OA` `e6=3`
   mux and not in the `F6` path. Absolute clock source and the board
   MCLK endpoint remain open (§20.10.5).
5. ~~Which kernel function carries the second reg-7 anchor~~ →
   `Audio_FIR_Filter_Switch` (the `ES9038_PRO FIR Filter` kcontrol
   put) — and in stock it is *dead wiring*; the cache anchor alone
   matters (§16.2).
6. ~~What V1.2 changed~~ → the codec step, isolated: reg-7 IIR +
   plumbing + dormant PEQ; FPGA image byte-identical to V1.1's
   (§13.5, §24.2).

Still open (details §31):

1. Whether a physical SA2000/MAX V CPLD exists on the board — the
   firmware can't answer (the lane is unreachable in both kernels,
   §20.12); needs a board re-check or a logging firmware on the
   `JTAG_*` pins.
2. Physical board endpoint of the audio MCLK among `R10C1_IOB`,
   `R1C10_IOB` and `R2C20_OA`, and the physical source/frequency of
   `R11C11_IA`; DLLDLY phase config, board use of DSD/aux pads, and
   rPLL jitter/scope behavior (§20.10.5). Gateware-level divider and
   pad behavior is now validated for both versions (§20.10).
3. Absolute confirmation of the board clock source/crystal pair
   (45.1584/49.152 MHz) by scope. The rPLL reference is gate-validated
   as PCLKB1 (`R11C11_IA → DLLDLY`), not the dedicated `R5C20_A` pin.
4. SPL/U-Boot boundary inside `UBOOT.BIN` (strings/CRC-table evidence
   puts U-Boot proper ≈0x45000+); the LZO block at `0x47058` is either
   U-Boot's embedded lzo magic or a small compressed payload —
   undecided. Recovery kernel contents (on-device NAND `0x900000`
   only).
5. On-device validation of the two shipped settings firmwares
   (`update_13_205.upt`, `update_11_205.upt`) and the
   suspend/resume + rate-change coherence pass (§31).
6. The GPL source request to HiBy (and optionally Cayin) — drafted,
   not yet sent (§28.2).

## 13. V1.1 → V1.3 diff — the sound-signature investigation, resolved into two firmware steps

The user's clue that launched this — stock V1.1 sounds best; V1.3 and
the V1.3-based customs sound "too rough, too loud, too messy" in the
highs — is now decomposed completely. The shipped **V1.2 image is the
bisect point**: it carries V1.2's codec change but V1.1's clock
chain **byte-for-byte**, so one flash of V1.2 separates the two
candidate mechanisms with no new tooling at all.

### 13.1 Container / build deltas

See §1 for the full three-version digest table. Build banners:

| | V1.1 | V1.2 | V1.3 |
|---|---|---|---|
| Kernel banner | `Linux 3.10.14 (xjh@HiBy-Linux) #2 PREEMPT Fri Jan 22 15:34:24 CST 2021` | `Linux 3.10.14 (fkp@HiBy-Linux) #1 PREEMPT Wed May 12 16:45:45 CST 2021` | `Linux 3.10.14 (fkp@HiBy-Linux) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021` |
| hiby_player build string | Dec 30 2020 | **Apr 29 2021 16:44:33** ("HiBy Engine") | Jun 4 2021 16:10:24 (same "HiBy Engine" resource build string as V1.2) |

All three kernels are distinct builds; `UBOOT.BIN` changed only by a
timestamp rebuild; `SYSTEM.UBI` keeps one size across versions.

### 13.2 Root filesystem diff — surgical, and now three-way

File-level UBIFS compare (739 / 747 / 739 files; V1.2 extracted and
compared for this revision, §25):

- **V1.1 → V1.2: 24 changed + 8 new.** Changed: `usr/bin/hiby_player`,
  `sbin/adb`, `sbin/adbd`,
  `usr/resource/litegui/theme1/playing/turntable/1..16.png`, 5 ×
  `usr/resource/str/japanese/*.ini` (wording; `eq.ini` decodes from
  UTF-16LE as `クローズ→無効`, `肉声→ボーカル` — cosmetic). New:
  `turntable/17..24.png`. **Every library, daemon, decoder and init
  script is byte-identical.**
- **V1.2 → V1.3: 17 changed + 8 removed** (removed: the
  `turntable/17..24.png` set added at V1.2 — hence 747 → 739 files;
  this corrects the "0 removed" reading of the 2026-12-12 pass).
  Changed: `usr/bin/hiby_player` + `turntable/1..16.png` (artwork).
  `adb`/`adbd` and the japanese inis are **identical V1.2↔V1.3** — the
  adb/adbd change is a **V1.2** change.

So the userspace audio path is unchanged except inside `hiby_player`,
and even there V1.3 is a rebuild of V1.2's feature set: the
meaningful-string delta V1.2→V1.3 is **only the build-date string**
(verified; §25).

### 13.3 Kernel-side audio delta — the corrected model

The 2026-12-09 model ("companion-chip generation switch HBC2500 →
HBC3000; V1.1 drives only the HBC2500, V1.3 carries both drivers and
picks at runtime") is **wrong in its central claim**. What is actually
true (all verified at instruction level, §20, §25):

1. **One companion FPGA in all versions** — a Gowin GW1N-1 (§20.7).
   V1.1's kernel already contains the full upload machinery
   (`Thbc3000_set_jtag_io` @ `0x80352da0`,
   `Thbc3000_program_ram` @ `0x80352dd0`) and logs
   `hbc3000 id code:0x%x` — the `hbc2500_*` names and `[HBC2500]` log
   tags are lineage, not topology. Every firmware generation takes the
   JTAG lane and uploads its own 44,032-byte configuration image
   (V1.1/V1.2 tag `0x1c8e`; V1.3 tag `0xa66c`; §20.8).
2. **The HBC-version gate is hard-wired.** `hw_version_detect`
   (@`0x805035e0`, board init, both kernels) calls
   `set_hbc_version(0xbb8 = 3000)` with a **constant** — no GPIO is
   read. The static `.data` default differs (V1.1: 2500, V1.3: 3000)
   but is overwritten before any audio path exists. The
   `sa2k`/SA2000 CPLD lane requires version 2000 and is therefore
   **dynamically unreachable in both kernels** (§20.12) — there is no
   "2500 fallback" on this board.
3. **The codec step landed at V1.2, not V1.3:** ES9038 init-cache
   reg 7 `0x40`→`0x42` (the *only* register change in the entire
   24-entry cache across all three kernels); new
   `es9038_pro_input_sel`, `es9038_pro_set_input_source`,
   `es9038_pro_set_spdif_in_put`, `es9038_pro_spdif_info_get`,
   `es9038_pro_i2c_read`, `es9038_pro_dump_reg` (the
   `ES9038_PRO Enable Spdif In` control + read/dump debug plumbing);
   `resume_es9038_pro_status` refactored (568 → 260 B, now calls
   `input_sel` and writes regs 0x36/0x27/0x28 after the cache burst);
   `debug_put` grew (ES9038 reg read/write sysfs plumbing);
   `set_es9038_pcm_bandwidth`/`set_es9038_dsd_bandwidth` gained debug
   prints + register renames only (thresholds
   `0x2B1100`/`0x562201` unchanged); `Audio_FIR_Filter_Switch`
   gained the reg-7 force discipline (§16.2); `axp_change` grew a
   **charger-LED** branch (PMIC, not audio).
4. **The clock step is entirely V1.3:** the HBC driver was rewritten
   (`hbc2500_*` → `hbc3000_*` internals behind the old entry-point
   names), the SPI word grew **9 → 12 bits**, the rate tables went
   from 2 (16-entry codec / 9-entry spdif, 12-byte records) to **7**
   (13-entry × 8-byte records, selected by codec_type/signal_type
   globals that are never set — §20.11), enable gained
   `spi_write(0xC00)` + `spi_write(0x400)` frames, the **bitstream
   changed** (235/274 config frames differ, §20.8), and the new
   gateware instantiates an **rPLL** where V1.1/V1.2's image has none
   (§20.9). Gate-level correction (§20.10): on all stock PCM words
   both versions have the **same PCLKB1-relative divider ratio**; the
   rPLL reaches only `R2C20_OA` on `e6=3` and is not in the `F6`
   path. Absolute clock source, MCLK endpoint and jitter remain
   board-level unknowns (§20.10.5).
5. **The SoC side is functionally identical V1.1 → V1.3** (verified by
   symbol-set diff + normalized instruction diff of every audio-path
   function): `jz_i2s_*`, `jz_aic_*`, `jz_pcm_*`,
   `cgu_audio_set_aic_mode`, `jz_spdif_*`, `sa_spdif_*`,
   `snd_hw_params`, `snd_output_put`, the `xDoo-x30` machine driver
   (code-identical — only relocated `jal` targets move), the board
   GPIO map and the 29-device platform table (§21). Only 11 of
   17,017 common functions changed structurally, and all of them are
   in the two clusters above (plus the PMIC LED and debug plumbing).

### 13.4 hiby_player delta — a dormant surface that landed at V1.2

Correcting the 2026-12-09 attribution ("new DSP stages, V1.3 only"):

- **Parametric EQ + per-codec pregain keys landed at V1.2**
  (`peq_param_set_{channel,gvalue,fvalue,pregain,qvalue}`,
  `aac_param_pregain`, `ape_param_pregain`, `aac_param_get`,
  `sa_get_cookie_ex_value`, `sa_meta_start_cookie_ex`,
  `METADATA_BLOCK_CUESHEET/PICTURE`) — all **absent in V1.1, present
  unchanged in V1.3** (verified by direct string compare of all three
  binaries, §25). V1.3's `hiby_player` is a rebuild of the same
  feature set (build-date string aside).
- **The surface is dormant and flat** (§22.4): the setters are reached
  only through `sa_control` command IDs `0x304–0x306`, which **no code
  path ever emits**; there is no PEQ UI screen (the shipped UI has
  only the 10-preset graphic EQ); `aac/ape_param_pregain` have zero
  references; the graphic EQ defaults to preset 0 (flat) and the
  module is disabled at ≥ 48 kHz content; a factory reset deletes
  `/data/eq.ini`, leaving the runtime table flat. The `peq_` vs
  `eq_` literal spellings even differ by a leading `p` between the
  emitter and the comparator — further evidence the path was never
  exercised on this product.
- **V1.1 → V1.2 also removed MQA** (`mqa_enable`, `mqa_max_rate`,
  `PCM Downmix Lib`, `m_meta_only` disappear; the DB-schema `mqa`
  columns and `meta_native_mqa.c` path string survive; V1.3 adds
  `ui_notify_uac_mqa_state` — USB-Audio metadata only).

No gain/volume control name changed in any step.

### 13.5 Ranked conclusions for the sound-signature change

The delta table, with evidence tiers (re-verified 2026-12-13, §25):

| # | delta | landed | tier |
|---|---|---|---|
| 1 | ES9038PRO `iir_bw` 47.44 kHz → 50 kHz (reg 7 `0x40`→`0x42`; cache + `Audio_FIR_Filter_Switch` force, §16.2) | **V1.2** | instruction-verified, all three kernels disassembled |
| 2a | MCLK generation: V1.1 `'a' = PCLKB1/(2·(code+1))` → V1.3 redesigned clock core with an rPLL (VCO = 16× reference); rPLL output reaches only `R2C20_OA` on `e6=3` and is not in the `F6` divider path (§20.9–§20.10) | **V1.3** | both sides gate-validated after CE/LSR/all-ALU/routing fixes; board MCLK endpoint/source unknown (§20.10.5) |
| 2b | MCLK/fs: on stock PCM both versions have the **same PCLKB1-relative divider ratio**; absolute 128·fs/256·fs labels are not gate-validated (§20.10) | **V1.3** | gate-validated ratio (V1.1 code `2·f7+1` ↔ V1.3 f7); absolute clock and board endpoint unresolved |
| 2c | protocol/choreography: 9-bit → 12-bit words, `0xC00`/`0x400` frames, 2 → 7 rate tables (§20.11) | **V1.3** | instruction-verified |
| — | shared, all versions: jitter eliminator/DPLL **off**, dither **off**, THD comp **off** (reg 13 = `0xC0` — three datasheet defaults disabled; §16.3) | — | cache-verified + datasheet-decoded — *not* a delta, but the reason the clock deltas reach the modulator unfiltered |

Not deltas (verified): everything else — SoC AIC/I²S/DMA/CGU (§21.4),
machine driver, board GPIO map, userspace DSP (graphic EQ
code-identical; V1.2+'s PEQ surface dormant and flat after factory
reset, §22.4), the companion chip itself (one GW1N-1 in all versions),
and **V1.2's FPGA image = V1.1's byte-for-byte**.

Ranked conclusions for the audible change — **resolved by the
device-test rounds** (§24.7–§24.9; the original pre-round ranking is
preserved in sota §V19.1):

1. **The V1.3 clock step — confirmed observationally as the harshness
   driver via its jitter/phase-noise component; gateware endpoint is
   qualified.** With the chip's jitter eliminator disabled in every
   version (§16.3), whatever clock imperfection the companion produces
   hits the modulator unattenuated. On-device A/B showed the
   improvement is **monotone in DPLL bandwidth** (stock serial bw
   15 → 5 → 1, no unlock at 1) — the tunable mitigation is the 2-byte
   A2l register set (reg 13 → 0xE0, reg 12 → 0x1A). Round 2
   established that V1.3's **I2S interface itself is FPGA-divider-
   paced** (the M-IF model). The gateware correction (§20.10.5)
   shows: both versions have the same PCLKB1-relative divider ratio
   on stock PCM, the rPLL reaches only `R2C20_OA` on `e6=3` and is
   not in the `F6` path; whether the audio MCLK actually traverses
   the rPLL (and its jitter) needs the board endpoint/scope check.
   The structural fix is the C1 transplant (§25), built and
   device-verified.
2. **The V1.2 IIR step — the "details" knob, not the harshness.** The
   zero-flash V1.2 listen: overall similar to V1.1, highs fine in both
   IIR positions, 47.44 kHz "a bit more pleasant", 50 kHz "tiny bit
   more details". V1.3's only reported advantage over V1.1 ("more
   details") is exactly this bit — so the detail delta and the
   harshness delta separate cleanly, and both are now UI rows on the
   shipped firmwares (§29).
3. **No static level/gain change anywhere** — "louder" is most likely
   perceptual (HF energy), not a gain step.

### 13.6 On-device verification checklist

The instrumented-verification work that used to live here (serial
console, amixer survey, V1.2-extraction bisect) is superseded: the
static picture is now complete, and the on-device phase is the
**listening experiment round** of §24, with the log-verification
recipe in §24.5. The codec-side silicon instruments
(`es9038_test`/`debug` sysfs) remain documented in §16.6, and the
live-chip baseline results in §16.7.

## 14. Proper deep-analysis lane: Ghidra 12.2 via REA on `hiby_player`

### 14.1 Infrastructure (what was built)

- **`scripts/add-mips-abiflags.py`** — synthesizes a `.MIPS.abiflags`
  analysis copy of a legacy MIPS ELF32 (the GCC-4.7/binutils-2.24-era
  binaries carry only `.gnu.attributes`). Values are taken from the
  binary's own declarations: `readelf -A` says
  `Tag_GNU_MIPS_ABI_FP: Hard float (double precision)`, so the record
  is `isa_level=32, isa_rev=2, gpr_size=1, cpr1_size=1, fp_abi=1`
  (REA's lane cross-checks it against the GNU attributes). The
  original binaries are never modified; the copies live beside them as
  `hiby_player.abiflags.elf` (all three versions).
- **`modules/devshells.nix`** — `.#ghidra` now exports
  `GHIDRA_INSTALL_DIR` (nixpkgs keeps the upstream-shaped install at
  `<ghidra>/lib/ghidra`) and `JAVA_HOME` (Ghidra 12.2 requires
  Java >= 25; `pkgs.openjdk25.home`).
- **`.opencode/opencode.json`** — the MCP registration records both
  paths (re-run `rea setup` inside `nix develop .#ghidra` after a lock
  bump). Result: REA's deep lane admits the target as
  `mips_support_lane: elf32-exec-o32-arch32r2-standard` with the full
  toolset (`procedure_pseudo_code`, `procedure_callers/references`,
  `analyze_function`, `read_bytes`, `search_bytes`, `xrefs`, …).
  First import+analysis of the 3.9 MB binary: ~1–2 minutes; ~5,792
  procedures, ~10,918 strings, 44 segments.

### 14.2 Method notes for this target (MIPS o32, cpic)

- **GOT slots are the liveness fingerprint**: calls and exported-data
  references go through cpic GOT/lazy stubs. A function with a
  `.got` slot (e.g. `eqSetPreGain` → `0x76aee8`) is called; a symbol
  with no slot, no direct `jal` and only `.eh_frame` entries (e.g.
  `aac_param_get`) is dead code.
- Raw `xrefs` on strings is often empty (lui+addiu computed
  references); the decompiler, however, resolves these — pseudocode
  shows the literal keys (e.g. `sa_equalizer_on` →
  `sa_fixed_path_set("geq_enable", …)`).
- The RW LOAD segment has a different vaddr→offset delta
  (0x410000) than the RX one (0x400000): `vaddr 0x74e610` = file
  offset `0x33e610` in V1.3 (use REA `address_to_file_offset`).

### 14.3 Findings (V1.3 app layer — and their V1.1 comparison)

1. **SA fixed-path DSP API**: `sa_fixed_path_set(name, value, n, id)` →
   `sa_path_get_unit(fixedPath)` → unit vtable `+0x20`. The complete
   set of fixed-path parameters is exactly: **`balance`,
   `geq_enable`, `geq_band_gain`** (writers: `sa_balance_set`,
   `sa_equalizer_on`, `sa_equalizer_set_gain`; reader:
   `sa_equalizer_get_gain`). No PEQ keys pass through it.
2. **The UI's EQ is the old 10-band graphic EQ**:
   `lg_set_equalizer(style)` → style table at **vaddr `0x74e610`**
   (V1.3; V1.1's identical copy at `0x74d810`) (confirmed in
   assembly: GOT anchor `0x750000` minus `0x19f0`) →
   `av_set_equalizer_gain(table + style*0x28)` →
   `sa_equalizer_set_gain` + `sa_equalizer_on(1)`. Style 0 or content
   above 48 kHz ⇒ EQ off. `lg_set_equalizer_db(style, band, value)`
   writes the "custom" row. `eqSetPreGain` clamps ±12 dB and
   linearizes with `pow(10, dB/20)`.
3. **Factory EQ curves are byte-identical between V1.1 and V1.3**
   (two copies per binary — const in `.rodata`, writable in `.data`;
   verified by float-pattern scan of both files). The shipped tuning
   did NOT change.
4. **The parametric EQ is dormant plumbing**: engine +
   `peq_param_set_{channel,fvalue,gvalue,pregain,qvalue}` keys exist
   since V1.2, but there is no UI control surface, the fixed path
   never carries them, and `system_if_set_equalizer` is a stub
   returning 0. `aac_param_get` is dead code (no GOT slot, no call
   refs).
5. **Cookie settings**: `sa_get_cookie_ex_value(list, key)` returns
   **0 when the key is absent** — codec-side parameters
   (`aac_param_pregain`, `ape_param_pregain`) default to 0 dB unless
   a settings store provides them; no writer for those keys was found
   in the app's control flow. (Final confirmation of "no hidden
   non-zero default" awaits the raw-disassembly cross-check.)
6. **MQA**: V1.1 UI flags (`mqa_enable`, `mqa_max_rate`) → V1.3
   `ui_notify_uac_mqa_state` (USB-Audio metadata only).
7. **The PEQ keys are wired into the SA framework's own dispatchers**:
   an instruction-level scan for the `lui+addiu` reference sites (the
   raw xref tooling misses computed string references in this cpic
   binary — §14.2) finds the literal `peq_param_set_{channel,fvalue,
   gvalue}` keys inside **`sa_control` (0x5b1890)** and
   **`sa_get_property` (0x5b2dc8)**, next to the cookie module. So the
   framework *can* route these parameters — but stock hiby_player's UI
   never sends them (no menu entry, §14.3.4), and the fixed DSP path
   never carries them. The parametric EQ remains complete-but-unused
   plumbing in the shipped app; nothing activates it by default.

### 14.4 Refined sound-signature conclusion (the Ghidra-lane contribution)

With the app layer's shipped tuning proven unchanged and the new DSP
machinery proven dormant-by-default, the audible V1.1 → V1.3 change
was attributed to the **kernel-side audio path** — the step the
device-test rounds then confirmed (§13.5, §16.5, §24.7–§24.9):

1. **The companion-clock generation (V1.3)** — new gateware,
   protocol and clocking for DAC MCLK and SPDIF, on the same GW1N-1
   chip in all versions (loaded with a different image; §16.3,
   §20.7, §20.10).
2. **Not the V1.2 codec plumbing**: the `Set Dpll`/`THD` controls
   exist in all versions and are never driven (§16.4); the
   input-select path is likewise never driven in stock. The only
   register-level V1.2 change is the reg-7 IIR bit (§16.1) — the
   confirmed "details" knob.

### 14.5 V1.3 factory EQ curves (dB, 10 bands, from vaddr 0x74e610)

```text
style      band0  band1  band2  band3  band4  band5  band6  band7  band8  band9
normal      0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0
rock       -2.0    0.0    2.0    4.0   -2.0   -2.0    0.0    0.0    4.0    4.0
classic     0.0    8.0    8.0    4.0    0.0    0.0    0.0    0.0    2.0    2.0
jazz        0.0    0.0    0.0    4.0    4.0    4.0    0.0    2.0    3.0    4.0
pop         3.0    1.0    0.0   -2.0   -4.0   -4.0   -2.0    0.0    1.0    2.0
dance      -2.0    3.0    4.0    1.0   -2.0   -2.0    0.0    0.0    4.0    4.0
voice      -4.0    0.0    2.0    1.0    0.0    0.0    0.0    0.0   -4.0   -6.0
blues      -2.0    0.0    2.0    1.0    0.0    0.0    0.0    0.0   -2.0   -4.0
metal      -6.0    0.0    0.0    0.0    0.0    0.0    2.0    0.0    2.0    0.0
custom      0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0
```

(The band↔frequency mapping follows the UI's eq.ini ordering;
the data itself is what the DSP consumes, and it is identical in
V1.1 and V1.3 — re-verified for this revision from both binaries.
Two corrections to the earlier text: the `blues` row's last two
bands are −2.0/−4.0, not 0.0/0.0; and `0x74e610` is the **V1.3**
copy — V1.1's identical table sits at vaddr `0x74d810`.)

## 15. The `custom/` firmwares: "dpsmod" — identified, mapped, live on the device

The three custom packages are one homebrew mod platform — **dpsmod** —
whose full build system is present in this workspace
(`dps-l2/mod/`: kernel patchers, `libdpsmod` sources, theme/font/
animation generators, build + repack scripts) along with a mirror of
the device-side state (`dps-l2/dpsmod/` = `/data/mod`).

### 15.1 Identification and lineage

| Build | Base | Kernel | Rootfs | ISO container |
|---|---|---|---|---|
| `customupdate.upt` | V1.1 | **stock V1.1 kernel** (digest matches) | rebuilt, 336 LEBs | rebuilt; volume date 2026-03-09T17:09:46+03:00 (template artifact) |
| `update_1.upt` | V1.1 | **patched** (287 B in 8 clusters) | rebuilt, 336 LEBs | same session as above |
| `update_2.upt` | V1.3 | **patched** (290 B in 9 clusters) | modified in place, 340 LEBs, 805 files | **in-place member surgery on the stock V1.3 ISO** (first 47,104 B byte-identical; volume timestamp preserved) |

- `hiby_player` itself is **byte-identical to stock** in every custom
  build — the mod never patches the player binary; all userspace
  behavior rides in via `LD_PRELOAD=/usr/lib/libdpsmod.so`
  (installed by `S92_00_dpsmod`, launched by the rewritten
  `hiby_player.sh` with a staged self-test and a crash safety net:
  two player exits < 90 s → mods auto-disable).
- The two ISO date flavors are explained by `repack_upt.py`: members
  are replaced inside a container template, so ISO volume dates
  reflect the template, not necessarily the final build time.
- UPDATE.TXT MD5s in each package match its payloads (self-consistent).

### 15.2 Userspace (libdpsmod v9 — source-verified mechanics)

`libdpsmod.c` (393 lines) + `keymap.inc` (221 lines), compiled with
zig cc for mipsel. A constructor runs only inside hiby_player
(`/proc/self/exe` check); mode bits from `/data/mod/mode`
(bit0 code patches + boot re-apply, bit1 label hooks, bit2 HD reel
animation; default 7). Every patch is verified against the expected
stock word first — any mismatch and nothing is written. Writing uses
`mprotect` RWX → store → restore RX → `SYS_cacheflush` (proper MIPS
cache coherency).

**Digital Filter menu (mode bit 0)** — six instruction patches:

- Menu toggle (`0x4a6864..74`): `next = (v+1) & 0x80000001` →
  `next = (v+1 < 8) ? v+1 : 0` — the menu now cycles 8 entries
  instead of the stock 2 ("Sharp"/"Slow").
- `system_if_set_digital_filter` (`0x48a4b4/0x48a54c/0x48a570`):
  the value-table 8th slot = 8 (NOS mixer value), range check
  `< 7` → `< 8`, debug-log name pointer fixed.
- UI index → mixer value `{2,3,0,1,4,6,7,8}` = reg 7
  `filter_shape` (datasheet: value 5 reserved, stock kernel ignores
  it), labels `{Fast Min-Phase, Slow Min-Phase, Fast Linear,
  Slow Linear, Apodizing, Hybrid, Brickwall, NOS}`; indices 0/1 are
  the stock entries with the same mixer values, so a saved stock
  setting keeps its meaning.
- Boot re-apply thread: 6 s after player start, runs
  `amixer -q cset 'ES9038_PRO Digital Filter' <value>` via
  `posix_spawn` with `POSIX_SPAWN_USEVFORK` (vfork: no address-space
  copy on the 32 MB box) and a scrubbed environment (no LD_PRELOAD
  for children) — so NOS is active even if the codec was
  re-initialised after the player's own apply.

**Label hooks (mode bit 1)** — the GOT-hooking technique, in two
steps: (1) the prologues of `lg_system_data_get` (0x4212c0) and
`lg_lv_set_textview` (0x41fa40) are patched to build gp from the
constant (player is non-PIE, gp = 0x772060) instead of the incoming
t9 — "hook prologues made t9-independent", because callers enter via
`lw t9, GOT(f); bal f` so t9 holds the GOT slot; (2) the two GOT
slots (writable data, no mprotect needed) are overwritten with the
wrapper addresses. The wrappers: `my_get` watches sysdata key 33 (the
filter setting) to arm a pending flag; `my_tv` intercepts the next
textview update (type 8) and substitutes the correct UTF-16LE label
of the 8 entries.

**Reel animation (mode bit 2)**:

- `lg_timer_deal` (`0x4908fc..04`): timers advance by the *real*
  elapsed ms instead of the gcd base period — a stock quirk fix:
  with a 10 ms timer every other UI timer (progress bar, clock)
  would run slow.
- Timer 14 interval `50 ms` → half the frame period (60 fps: 10 ms;
  30 fps: 16 ms).
- Frame-step block (`0x42d75c..78`, addresses filled in at runtime)
  → call to `hd_step(plane, state)`: time-based phase, one
  revolution per second, reversed while rewinding, picks one of 60
  HD frames (6° steps, `turntable/hd/00..59.png` from
  `gen_turntable_hd.py`), **returns NULL when the frame didn't
  change → no redraw**; falls back to stock 16-frame stepping if
  the HD frames are missing; keeps the stock frame index updated for
  the stock readers.
- `/data/mod/fps` ∈ {10,12,15,20,30,60} (must divide 60); only every
  (60/fps)-th frame is loaded — a RAM budget on the 32 MB box
  (60 fps ≈ 1.2 MB of decoded images, 30 fps ≈ 620 KB).

**Button remapping (`keymap.inc` — no code patches at all, runs
independent of the mode bits)**: `read()` interposed via
`dlsym(RTLD_NEXT)`; only reads from the `gpio-keys` input device
(verified via `EVIOCGNAME` + char-major-13, with a 1024-entry fd
cache that re-verifies cached hits) get their `EV_KEY` codes
translated through the map; "none" converts the event to `EV_SYN`
(so the button does nothing). Config: SD `dpsmod/keymap.txt` is the
source of truth while a card is mounted (mtime+size checked,
refresh ≤ 2 s on a button press); copied to `/data/mod/keymap.txt`
for card-less boots; a mounted card *without* the file resets to
stock. Buttons: enter 28, return 158, menu 139, prev 103, next 108,
power 116 (raw codes also accepted); play/pause lives on a separate
codec-driver device → not remappable.

**Daemons and theme** (from the overlay scripts): `scrobbled`
(scrobbling daemon), `S95_dpsmark` boot trace + log mirroring to
`/mnt/sd_0/dpsmod/`, diagnostics snapshots (`/proc` dumps at 2 and
10 min after player start), full litegui reskin (`fit_theme.py`,
`theme_tweaks.py`, `theme_font.py`, `seg7.py` — retro cassette-deck
7-segment time digits), new boot/shutdown animations, Sony SST font
merged into `msyh.ttf` (Latin/Cyrillic/Greek; YaHei keeps CJK).
`update_1` (V1.1 build, `libdpsmod_v11.c`) additionally adds
`S90adb` — ADB enabled (stock ships `adbd` but only ever kills it).

### 15.3 Kernel patches (authoritative source: `mod/patch_kernel_v13.py`)

Every patched word is CRC-anchored against the expected stock original
before writing. The full change set for the V1.3 build:

| File offset (1-based) | Bytes | Content |
|---|---|---|
| 3390553–3390556 | 4 | filter-put detour: `beqz v0,exit` (value ≥ 8 ignored) → `j` NOS entry in the cave |
| 3390649–3390652 | 4 | filter-put detour: `jal REG_WRITE(a0=7)` → `j` reg37=0 path (leaving NOS restores the built-in filter) |
| 3391301 | 1 | **fix 0 (IIR)**: FIR-disable path `ori v0,v0,0x42` → `0x40` (V1.1 behaviour, 47.44 kHz) — this is the `ES9038_PRO FIR Filter` kcontrol's disable branch, see §16.2 |
| 3394016–3394076 | 61 | **fixes 2/3/4**: PCM branch of `set_es9038_pcm_dsd_fmt` rewritten (reg 54 bit-7-only RMW; i2c success test `== 0`) |
| 3394136–3394188 | 53 | same, DSD branch (uninitialized-byte compare that could **skip the DoP bypass write** removed) |
| 3394353–3394360 | 8 | **fix 1 (DPLL)**: `set_es9038_dsd_bandwidth` — `reg12 = (reg12 & 0x0F) \| 0x50` instead of a sticky `\|= 0x50` |
| 3955617–3955824 | 208 | hand-written hook code in end-of-.text padding (stock: all nops): DPLL masked-write stub + **NOS path** (save volume, mute, 200 ms, `FIR_LOAD`, `FIR_EN(1)`, 200 ms, restore volume) + reg37=0 exit path |
| 4249097–4249124 | 28 | **NOS stage-1 FIR table rewrite** (the table lives @`0x8041d5a4`; these are taps 25–31): idx 25/28–31 zeroed, idx 26/27 ← `0x7FFFFFFF` (Q31 +1.0) — a 2-tap unity pulse at tap position 3 replacing stock's designed 8-phase minimum-phase pulse; stage-2 (idx 12/13 = +0.9359, `0x77ca8d00`) left stock. DC gain exactly 2.0 in both (§26.2) |
| 5104741 / 5104749 | 2 | driver register cache: **reg 6 `0x4a`→`0x4e`** (volume/soft-mute ramp rate 2→6: stock faded in ~0.37 s on every track start/resume; ~23 ms after) and **reg 7 `0x42`→`0x40`** (IIR bandwidth back to V1.1) |

The V1.1 build (`update_1`, from `patch_kernel.py`) carries the same
fixes 1–5 (driver code is instruction-identical between V1.1/V1.3;
only addresses move) but **not** the IIR revert or the ramp change —
V1.1 already initializes reg 7 to `0x40`, and its stock ramp was left
alone. Note the patcher's observation: *the stock ALSA control already
allows 0..15; only the kernel's put handler ignored ≥ 8* — so NOS
needed no control-range patch, just the put path and the FIR tables.

**Patcher provenance (resolved 2026-12-16, sota §V26):**
`mod/patch_kernel.py` is the **V1.1-kernel** patcher and
`mod/patch_kernel_v13.py` the **V1.3** one — same patch set, two
firmware bases (the v13 header documents the +0x78..+0x3f8 port
deltas). Proof: importing `patch_kernel_v13.py` and assembling its
cave program reproduces the shipped **204 and C1** cave bytes
word-for-word — 101 words, 0 mismatches — so `patch_kernel_v13.py`
*is* the patcher that built 204. The complete dpsmod hunk map as
decoded from the shipped 204 kernel (10 hunks, 436 B — including the
NOS entry's `Audio_FIR_Init` call path and the reg-54 DoP rework) is
§25.8; the settings-layer hunks it gained later are §29.1/§29.3.

### 15.4 Device state (dps-l2/dpsmod mirror = /data/mod)

The mirror shows the mod **running on the device** in early December
2026: `results` — all five self-test stages PASS (stock, load-only,
patches, hooks, full); `mode` = 7 (everything on); `crashcount` = 0;
`boot.log` — normal boots, player start (preload, mode 7);
`dpsmod.log` — hooks active and
**`reapply: saved filter 7 -> mixer 8`** — the device plays through
**NOS**. The installed init script identifies as mod version 7, i.e.
an earlier iteration than update_2's v9. (Re-verified for this
revision from the shipped images themselves: all three custom
kernels carry the reg-7 cache byte `0x40` — §24.2.)

### 15.5 Impact on the sound-signature question

- The reg-7 IIR bandwidth evidence (§13.5 item 1) is *independently
  corroborated* by the mod author: it is a real, audible DSP default
  change introduced with V1.2 and reverted by dpsmod for the V1.3
  build.
- The mod's fixes 1–4 (DPLL accumulation, DoP bypass skip, reg 54
  reserved bits, inverted i2c test) are **stock bugs present in all
  versions** — not V1.1→V1.3 deltas, but they change how the modded
  device sounds vs. stock, and the DoP one specifically affects DSD.
- The ramp-rate change (§15.3, reg 6) removes an ~0.4 s fade-in that
  stock applies on every stream prepare — present in *all* stock
  versions (0x4a in V1.1/V1.2/V1.3 alike), so also not a version
  delta, but audible versus stock.
- **Datasheet verification (ES9038PRO v3.6) — all register claims
  confirmed**:
  - reg 7 [2:1] `iir_bw`: 0x40 → `iir_bw=0` = 1.0757 fs
    (**47.44 kHz** @ 44.1 kHz, chip default, PCM-only per the
    datasheet) vs 0x42 → `iir_bw=1` = 1.1338 fs (**50 kHz**) —
    the modder's "47.44k" is the datasheet's exact figure.
  - reg 6 [2:0] `volume_rate`, rate = 2^rate · FSR/512 dB/s: stock
    rate 2 (≈ 344 dB/s @ 44.1 kHz ⇒ ~0.37 s fade from −127.5 dB) vs
    mod rate 6 (≈ 5.5 kdB/s ⇒ ~23 ms) — matches the patcher's
    numbers exactly.
  - reg 12 [7:4] `dpll_bw_serial`, default 4'd5: the stock cache
    holds **0xFA in all versions** — serial bandwidth already at
    the maximum (15), DSD bandwidth 10 — so stock's unmasked
    `|= 0x50` was a no-op on this device (the "only ever grows"
    bug masked by the all-ones cache), and the mod's masked write
    actually *lowers* serial bandwidth 15 → 5. Moot for playback
    either way: reg 13 = 0xC0 disables the jitter eliminator/DPLL
    entirely (§16.3), so reg 12 only matters on paths that
    re-enable it.
  - reg 37: `prog_en`[0] + `stage2_even`[2] (= 5) — engages the
    **custom 144-tap programmable FIR** (128-word stage-1 + 16-word
    stage-2; the loader protocol writes regs 32–36 = RAM address +
    data bytes, reg 37 `prog_we` per word); the stage-2 even-latch
    selects the cosine-symmetric coefficient pair (both known tables
    use the single pair idx 12/13 = +0.9359, `0x77ca8d00`).
    reg37=0 restores the built-in `filter_shape` filters; the
    datasheet's own `bypass_osf` path (external 8× oversampling) was
    deliberately not used — it requires 8×fs-oversampled input, which
    this transport cannot supply; dpsmod's NOS is built from the
    programmable FIRs instead (§25.8, §26.2).
  - reg 54: `DoP Bypass` bit 7 (0 = DoP transcoder enabled), reserved
    [6:0] default 1110000 (0xF0) — datasheet p. 36 ✓; the stock
    driver wrote 0x00/0x80, wiping the reserved bits, and the
    uninitialized-compare bug could leave the DoP transcoder enabled
    during native DSD — a real DSD-affecting defect.
  - "Seven pre-programmed digital filters … via `filter_shape` in
    Register 7" — the stock 7 filters; dpsmod's 8th entry (NOS) rides
    the programmable-FIR path instead.

## 16. The sound change, precisely — codec verdict corrected, clock chain decoded

Three evidence channels, combined: (1) the dpsmod sources — their
author audited the entire stock driver for bugs and chose exactly one
register to revert; (2) the complete register-cache diff of all three
stock kernels, decoded against the ES9038PRO datasheet v3.6; (3) the
live device dmesg corpus plus disassembly of the driver's debug
interfaces (§16.6/§16.7). To these, the 2026-12-12/13 campaign added a
fourth: instruction-level identification of every codec-driver
function (both kernels), and a fifth: the companion gateware itself
(§20.9, §20.10).

### 16.1 The complete register-cache diff — one register changed

The codec driver initialises the chip from a 24-entry `{u32 reg,
u32 val}` table at vaddr `0x804ee430` (file `0x4de430` — same file
offset in all three kernels; the init loop writes regs 1..23, the
reg-0 entry is never written — the table literally starts with a
`(0,0)` pair). Full dump, decoded (re-verified byte-for-byte for this
revision; **reg 7 is the only value that differs across versions**):

| reg | V1.1/2/3 | decode (datasheet v3.6) |
|---|---|---|
| 1 | `04` | auto_select=01: auto-detect **DSD vs serial** per stream |
| 2 | `3C` | serial: 32-bit words, 32 BCLKs, I²S mode; automute config normal |
| 3 | `00` | reserved ✓ |
| 4 | `00` | automute_time=0 → automute disabled |
| 5 | `36` | automute_level 0x36 (−54 dB) — moot, automute off |
| 6 | `4A` | de-emphasis bypassed; volume_rate=2 → ≈344 dB/s @44.1k (**≈0.37 s fade-in at every stream start**, all stock versions) |
| **7** | **`40`/`42`/`42`** | **filter_shape=2 (fast roll-off, min-phase) + `iir_bw` 0→1: IIR low-pass 47.44 kHz → 50 kHz (fs-scaled) — the only delta** |
| 8–9 | `88` | GPIO1–4 = standard inputs |
| 10 | `00` | slave mode, `128fs_mode=0`, lock_speed 16384 FSL edges |
| 11 | `80` | SPDIF decode from DATA8, GPIOs non-inverted |
| 12 | `FA` | dpll_bw_serial=**15 (maximum)**, dpll_bw_dsd=10 — constant in all stock |
| 13 | `C0` | **dither OFF, THD compensation OFF, jitter eliminator/DPLL OFF** (all three non-default) |
| 14 | `8A` | soft-start ramp to AVCC/2, time=10 (default) |
| 15 | `0D` | stereo_mode=1: ch1→DACs 1,3,5,7 / ch2→2,4,6,8; volume latch on |
| 16–21 | `16` | volume1–6 init −11 dB (overwritten by the ALSA volume at runtime) |
| 22–23 | `FF` | volume7–8 init muted |

Two new structural facts pinned by the 2026-12-12 pass (both
verified, §25):

- The table **doubles as the live register shadow**: the driver's
  write helper (V1.3 `es9038_pro_i2c_write` @ `0x8034b78c`; V1.1
  @ `0x8034b714`) reads `cache[reg].val`, so any later RMW (mute,
  filter) operates on this image.
- A **gate flag at `0x804ee4f0`** (value 1 at rest, right after the
  table) gates every write-from-cache: all four machine-driver sites
  that toggle it (identical arguments in all three versions, §16.2)
  choreograph *when* the cache hits the silicon — enable writes →
  `resume_es9038_pro_status()` (re-write **regs 1..23 from cache**,
  then reg 54 ← 0x00, a settle delay, reg 39 ← 0x10, another delay,
  reg 40) → enable the companion → **lock the cache**. So reg 7 (and
  reg 13 — §24) is re-imposed on the chip at **every output re-put**,
  not just at boot.

**23 of 24 registers are byte-identical across V1.1 → V1.3.** The
single register that changed is the mod's target. This is as clean as
a firmware sound-diff gets — and it landed entirely at V1.2.

### 16.2 The IIR delta — where the constant actually lives (corrected)

The 2026-12-09 text attributed the second reg-7 anchor to
`set_es9038_pcm_dsd_fmt`'s "PCM branch at `0x8034bf40`". That was
wrong. The corrected picture (function identification via the
driver's own debug-name strings; every element below re-verified at
instruction level, §25):

- The `andi/ori` code at `0x8034bf20..0x8034bf58` (V1.3) /
  `0x8034bb90..0x8034bbc4` (V1.1) is the body of
  **`Audio_FIR_Filter_Switch`** — the `.put` handler of the
  **`ES9038_PRO FIR Filter`** kcontrol, a control present in *both*
  versions that the 2026-12-09 report never mentioned. The earlier
  "9-pointer jumptable" hypothesis was also wrong: that array is
  kallsyms_addresses.
- It is **one `beqz` with two branches**, not a sequential pair, and
  both branches pair the reg-7 write with a **reg 37** write (raw I2C,
  bypassing the cache — consistent with the live log's reg37=0 during
  PCM, §16.7):

  ```text
  V1.1:  arg != 0:  reg7 &= 0x1f (clear shape bits); reg37 <- 5
         arg == 0:  reg7 |= 0x40 (force shape=2; iir_bw inherited
                    from cache = 0);                reg37 <- 0
  V1.3:  arg != 0:  reg7 &= 0x1f (identical);       reg37 <- 5
         arg == 0:  reg7 = (reg7 & 0x1d) | 0x42 (clear iir_bw,
                    force shape=2 + iir_bw=1);       reg37 <- 0
  ```

  So in V1.1 the PCM-path force *inherits* the cache's iir_bw bit
  (0 → `0x40`), while V1.2/V1.3 *hard-force* it — same net effect on
  stock, different mechanism.
- Datasheet decode of what the control does: value 0 = built-in
  filters (reg 37 ← 0); value ≠ 0 = **`prog_en` + `stage2_even`**
  (reg 37 ← 5) — engaging the *custom-FIR* machinery (reg 32 =
  programmable FIR RAM address; the dead `Audio_Filter_stage1/2`
  loaders write regs 32–36). This also refines dpsmod's NOS entry
  (§15.2): reg 37 = 5 rides the custom-FIR enable path, not
  `bypass_osf` (which would read 0x80+).
- **Nobody drives this control in stock**: no userspace binary in
  either rootfs contains the string (`hiby_player` carries only
  `ES9038_PRO Digital Filter`), and no kernel code calls the wrapper.
  The "second anchor" never fires in stock — the reg-7 value that
  reaches the silicon is set by the **cache** alone, re-imposed at
  every output re-put (§16.1). "Doubly anchored" was therefore wrong
  for stock; dpsmod's revert of both anchors remains correct and
  complete.
- The **real** `set_es9038_pcm_dsd_fmt` (V1.3 @ `0x8034c968`, V1.1
  @ `0x8034c594) writes **reg 54 only** (four `addiu a1,zero,54`
  sites, zero reg-7 sites, zero 0x40/0x42 immediates — verified):
  PCM (g_fmt < 0x30) writes reg 54 ← 0x00 *if an uninitialized stack
  byte compares nonzero* (the defect §16.7 #1), DSD (g_fmt == 0x80)
  writes reg 54 ← 0x80. It is opcode-identical across versions.

Acoustic effect (unchanged from the earlier reading, and it stands):
the IIR is the 8× interpolation low-pass — passband −3 dB at
1.0757 fs (47.44 kHz @ 44.1 kHz) vs 1.1338 fs (50 kHz), 18 dB/oct
stopband. In **PCM** it works behind the interpolation FIR, whose
stopbands are already −67…−120 dB from ~0.5 fs — subtle,
out-of-band. In **DSD** mode the datasheet says the FIR is bypassed
and "the frequency response is defined entirely by the 8× IIR" —
there the cutoff *is* the response. The 47.44 k setting is
datasheet-marked "PCM-only; recommended settings for DSD are 50k,
60k or 70k" — HiBy's change is the DSD-safe choice, and its landing in
V1.2 alongside the SPDIF-in/DSD driver work reads as DSD-compatibility
tuning with PCM as collateral. Under dpsmod's NOS (8× zero-order
hold), the FIR crushing is absent by construction and the IIR
position colors the ZOH image skirt directly — the mod's revert also
defines NOS's ultrasonic behaviour as "V1.1-style".

### 16.3 The clock chain — same chip, new gateware, and why it is first-order

Reg 13 = `0xC0` in every stock version and in the mod: bit 5
`jitterelim_en` = 0 — **the jitter eliminator and DPLL circuitry are
disabled** (datasheet default: enabled), alongside dither off (bit 7)
and THD compensation off (bit 6). A masked instruction scan of all
three kernels finds **no register-13 write other than the
cache-init/resume path** — nothing ever rewrites it. So on every
DPS-L2 firmware the ES9038PRO runs **clock-direct**: whatever MCLK
the companion delivers hits the modulator unattenuated. The intended
default operation (datasheet) is jitter-eliminator mode, tolerating
async MCLK; every DPS-L2 stock firmware (and the mod) turns this off.
`128fs_mode` (reg 10 bit 4, the documented DPLL bypass for exactly
MCLK=128fs) is **off in both versions** — neither firmware uses the
special 128fs path; both run the chip DPLL-less on integer×fs MCLK.

That makes the companion's MCLK the other first-order delta — and the
device logs prove the JTAG lane ran on this unit under every
generation (`hbc3000 id code:0x900281b`, `user code ok:a66c` on
V1.3-family boots; the `[HBC2500]`-tagged rate prints on V1.1 boots
are the *same lane* with the legacy names). What changed between the
auditioned firmwares is **what the kernel loads into that one chip and
how it commands it** (§20):

- V1.1/V1.2 image: fabric dividers only, **no PLL** — gate-validated
  `'a' = PCLKB1/(2·(code+1))` (§20.10);
- V1.3 image: an **rPLL** (VCO = 16× the reference) plus a re-timed,
  ~3.4× larger clock core — gate-validated `F6 = PCLKB1/(4·(f7+1))`
  (f7=4 bypass PCLKB1/2), which equals V1.1's `'a'` in PCLKB1-relative
  frequency at every stock PCM rate; rPLL reaches only `R2C20_OA` on
  `e6=3` and is not in the `F6` path, driven by a new 12-bit word
  protocol (§20.10, §20.11). Absolute clock source/ratio and board
  MCLK endpoint remain board-level unknowns (§20.10.5).

Dpsmod cannot revert this by patching data — the gateware image and
its driver cluster are one V1.3-only system — which is why §24 ships
*A/B images that address the two sub-mechanisms directly (jitter
eliminator re-enable; MCLK ratio) and why the §20.6-era "force the
2500 lane" proof could only produce silence (there is no second chip
to fall back to).

### 16.4 Cleared, corrected, and constant-background

- **kcontrol matrix, corrected and final**: `ES9038_PRO Set Dpll`,
  `THD C2/C3`, `System Registers`, `ES9038_PRO FIR Filter` exist in
  **all** versions (V1.1 included); only `ES9038_PRO Enable Spdif In`
  is new (V1.2+). `hiby_player` never drives any of them — its only
  codec control is `ES9038_PRO Digital Filter` (amixer-confirmed on
  all three firmwares, §16.7). The V1.2+ `set_input_source` path is
  likewise never driven.
- **reg 12 corrected (§15.5)**: stock cache is 0xFA — serial DPLL
  bandwidth already at the maximum 15 in every stock version, which
  also masks the mod's "accumulation" bug (the OR is a no-op on an
  all-ones field). The mod's masked write *lowers* it to 5. With the
  DPLL disabled (reg 13), all of this is inert for playback.
- **Constant background** (present in both auditioned versions, so
  not deltas, but part of the absolute character): the ~0.37 s fade-in
  at every stream start (reg 6 ramp 2); the reg-54 reserved-bit wipes
  + DoP uninitialized-compare (DSD-affecting); the inverted i2c success
  test; the DPLL OR. All fixed by dpsmod, none different between V1.1
  and V1.3.
- **Dead codec code (stock, both versions)**: the custom-FIR
  coefficient loaders `Audio_Filter_stage1/2` (zero callers —
  `prog_en` never set in stock), `set_es9038_dsd_bandwidth` (zero
  callers — explains the live observation that reg 12 never moves
  during PCM *or* DSD), `es9038_pro_trigger`/`_shutdown` (debug-print
  stubs), and the never-driven kcontrols above.

### 16.5 Verdict

Between the auditioned firmwares, on this unit, exactly two things
changed that reach the analog output — and they landed in **different
firmware steps**, which the shipped V1.2 image separates:

1. the ES9038PRO's IIR low-pass, widened 47.44 → 50 kHz (**V1.2**,
   DSD-motivated) — subtle for PCM, direct for DSD;
2. the DAC's clock generator (**V1.3**): same GW1N-1 chip, new
   gateware and a new 12-bit command protocol — gate-level correction
   (§20.10) shows both versions use the **same PCLKB1-relative divider
   ratio** on all stock PCM words; the new rPLL reaches only
   `R2C20_OA` on `e6=3` and is not in the `F6` path. With the chip's
   jitter eliminator disabled in both, the board MCLK endpoint and
   clock source still determine the audible mechanism (§20.10.5).

Everything else — app, EQ, PEQ, kcontrols, 23 of 24 chip registers,
the SoC audio path, the machine driver, the board map — is identical
or inert. The device-test rounds then split the two cleanly
(§24.7–§24.9): the IIR bit is the "details" knob (benign for the
harshness — the zero-flash V1.2 listen and the IIR-reverted customs
agree), and the clock step carries the harshness, **via its
phase-noise component** — confirmed by the monotone DPLL-bandwidth
response — with the further finding that V1.3's whole chain (I2S
interface included) is paced inside the synthesized domain. Both
mechanisms are now shipped as addressable settings rows on the two
firmwares (§29): the IIR Bandwidth scale, the DPLL Bandwidth scale,
and the reg-13 toggles on the 1.3-clock base; the C1 clock-chain
transplant (§25) as the structural alternative on the 1.1-clock base.

### 16.6 On-device verification — the instruments are already in the kernel

The stock codec driver (all three versions) exposes two write-only
sysfs attributes on its i2c device (attr table at `0x804ee670`;
names `debug` and `es9038_test`, mode 0x80 — handlers disassembled):

- `echo N > <dir>/es9038_test` (N decimal) → **live chip register
  read-back**; prints `es9038_i2c_read  index:N,data:0xN` to dmesg
  unconditionally (read path `0x8034b51c` → i2c read `0x802e5144`).
  ➠ **Corrected in place (§29.12, the 206r2 device session)**: the
  value prints `%x`-style with NO zero padding (`index:37,data:0x5`
  engaged, `data:0x0` clear) - the "0xNN" two-digit reading here was
  the assumption the 206r2 verify literal was built on, and the chip
  answered `0x5` forever unconfirmed.
- `echo N VV > <dir>/es9038_test` → raw hex register write,
  bypassing the driver's cache (avoid unless deliberate).
- `echo on > <dir>/debug` → sets the driver debug flag
  (`0x8058b560`), enabling the `(DEBUG)set_es9038_pcm_dsd_fmt
  g_fmt%d val%d` and `Automatic Set DPLL: 0x%02x` traces at stream
  starts; `echo off > ...` clears it.

Procedure (works on stock V1.1/V1.2/V1.3 and the modded builds
alike):

```sh
D=$(dirname $(find /sys -name es9038_test | head -1))
echo on > $D/debug
for r in 7 12 13 37 54 10 64; do echo $r > $D/es9038_test; done
# play a 44.1 kHz FLAC track, then:
dmesg > /data/mod/es9038_trace.log
amixer contents > /data/mod/amixer.log
ls -l /sys/bus/i2c/devices/ > /data/mod/i2c.log
echo off > $D/debug
```

This is also the **log-verification channel for experiment A** (§24.5):
with the debug flag on, the resume burst's reg writes are traced, so
`reg 13` shows `0xE0` on expA/expAB where stock shows `0xC0`.

Full attribute decode (write-only; store format `"<reg-decimal>
[<value-hex>]"`; the raw-write client-load site that dpsmod's merge
cave hooks; no register-range restriction): §27.2.

### 16.7 Live-chip verification — results (2026-12-03 round)

Read back from the ES9038PRO via the stock driver's own
`es9038_test` interface, on this unit, under real playback
(44.1 kHz/24-bit FLAC, then DSD64 DSF). Raw captures from the
`es9038log` corpus (boots 9/12/14 = dpsmod v7 / stock V1.3 /
stock V1.1; boots 0–8, 15 = the earlier unpowered-idle sessions
and USB reconnects; the corpus itself is not part of this
checkout — §11):

| register | dpsmod v7 | stock V1.3 | stock V1.1 | decode |
|---|---|---|---|---|
| 7 | `0x40` → `0x41` | **`0x42`** → `0x43` | `0x40` → `0x41` | shape 2 + `iir_bw` 0/1/0 = **47.44 / 50 / 47.44 kHz** — the V1.2 sound delta, live on silicon; the stop-mute RMWs bit 0 only, so the IIR state persists through it |
| 13 | `0xC0` | `0xC0` | `0xC0` | **dither off, THD comp off, jitter eliminator/DPLL off — version-constant, empirically confirmed** |
| 12 | `0xFA` | `0xFA` | `0xFA` | serial DPLL bandwidth 15 (max) everywhere; never moves during PCM *or* DSD playback — the bandwidth-setting paths do not fire in practice, and the DPLL is off anyway |
| 37 | `0x0` | `0x0` | `0x0` | built-in filters active (the saved filter setting was 0 in this session, so NOS was not engaged) |
| 54 | `0x0` → `0x80` | `0x0` → `0x80` | `0x0` → `0x80` | PCM path wipes reg 54 to 0x00, DSD path writes 0x80 — **reserved bits [6:0] wiped on both paths, on every firmware** (datasheet default 0xF0); the 0x80 persists after the DSD track ends |
| 10 / 64 | `0x0` / `0xa9→0xab` | same | same | slave mode; identical lock/automute bits across versions |

Additional outcomes from the same captures:

- **The clock-chain delta is confirmed live on this unit** — with the
  corrected reading: the V1.1 boots log the legacy-named lane
  (`hbc2500_probe` → `HBC2500 power on.` →
  `[HBC2500] … samplerate:44100` → power off, reprogramming to
  2822400 for the DSD track) while the V1.3/mod boots log the
  `[HBC3K] hbc3000_*` family with `hbc3000_program_ram` — **the same
  GW1N-1 FPGA, loaded with different configuration images** (§20.8),
  with the chip's jitter eliminator disabled (reg 13) under both.
- **Three stock driver defects are visible in the kernel traces,
  and their absence on the mod build is visible too**:
  1. the DoP-bypass uninitialized compare — the driver's own debug
     line prints the garbage byte (`val128` on the V1.3-family boots,
     `val0` on V1.1 — nondeterministic leftover stack; disassembly
     confirms `lbu a2,0x10(sp)` reads the slot before the I²C read
     fills it);
  2. the inverted I²C success test — `es9038_pro_i2c_write2
     set_es9038_pcm_dsd_fmt err` printed after a *successful* reg-54
     write on both stock kernels, absent on the mod (patch 4);
  3. the reg-54 reserved-bit wipes — 0x00/0x80 in every live read on
     all three firmwares.
- **The kcontrol matrix is confirmed empirically**: the amixer dumps
  show `ES9038_PRO Digital Filter` (value 0, range 0..15), `Set Dpll`
  (value 0, range 0..15) and `THD C2` present on **all three**
  firmwares, V1.1 included — never driven by anything (§16.4).
- Device facts established on the way: the codec sits at
  **i2c-1, address 0x48**; its I²C only ACKs once playback has begun
  (rails power up at the first stream — boot-time register reads
  NACK); this kernel has **no `/proc/asound` playback-status
  entries** (the mod's scrobbler had already worked around the same
  quirk).

### 16.8 The complete ALSA control inventory (decoded for the settings layer, 2026-12-14)

Registered by `es9038_pro_probe` @`0x8034bbd4`:
`snd_soc_add_codec_controls(codec, 0x8041d824, 9)` — nine records ×
**48 B** (this kernel's `struct snd_kcontrol_new`: `iface`@+0 (=2,
MIXER), `name`@+0xC, `info`@+0x1C, `get`@+0x20, `put`@+0x24,
`private_value`@+0x2C). `private_value` points at a
`struct soc_mixer_control {min, max, platform_max, …}` at
`0x804ee690 + 0x20/control` — the source of amixer's element-info
bounds. The count 9 is an immediate at `0x8034bc00`.

| control | `.put` (V1.3) | semantics | amixer max |
|---|---|---|---|
| Left/Right Playback Volume | `set_volume_left/right` | volume | 255 |
| **ES9038_PRO Digital Filter** | `digital_filter_put` @`0x8034bc14` | shapes 0–4/6/7, 8=NOS, 9/10=IIR (dpsmod dispatch) | **15** |
| ES9038_PRO THD C2 / C3 | `thd_c2_put` @`0x8034ce94` / `thd_c3_put` @`0x8034cff4` | 32-bit THD-compensation coefficient → regs 28/29 (C2), 30/31 (C3) | 65535 |
| ES9038_PRO FIR Filter | `fir_filter_put` @`0x8034bf84` | the programmable-FIR engage (§16.2, §25.8) | 2 |
| System Registers | `system_registers_put` @`0x8034b830` | value<<2 → **reg 0 [3:2] `clk_gear`** (cache-mediated + read-back) | 4 |
| **ES9038_PRO Set Dpll** | `set_dpll_put` @`0x8034cd58` | the DPLL bandwidth selector — §16.9 | 15 |
| ES9038_PRO Enable Spdif In | `set_spdif_in_put` | spdif input (V1.2+) | 5 |

**The Digital Filter control's amixer max was 15 all along** — values
9/10 (IIR) and 11/12 pass the stock info bound untouched, and the
dpsmod dispatch masks the value to 4 bits anyway. No "max-raise"
patch exists or was ever needed (an early reading that mistook the
mod's stage-1 FIR-table rewrite for a control-max patch is corrected
in §25.8, hunk 9).

### 16.9 `ES9038_PRO Set Dpll` decoded — the DPLL selector is (nearly) free

`set_dpll_put(value)`: stores the global at `0x8058b568`, then if
`value−1 < 15` (i.e. **1–15**) calls `set_es9038_pcm_bandwidth(value)`
@`0x8034cc0c`. **Value 0 is stored but never applied in stock.**

`set_es9038_pcm_bandwidth(value)`: RMWs the **reg-12 cache byte**
(`0x804EE494`): `reg12 = (value << 4) | (reg12 & 0x0f)` — the serial
DPLL nibble — plus a reg-1 [3:0] mode-fixup (cleared for PCM, `|=3`
in DSD), then `i2c_write(1)` + `i2c_write(12)` → **cache-coherent →
the resume burst carries it; suspend/resume-safe by construction**.
No mute (the vendor doesn't mute for DPLL changes). Two rate gates:

- current rate < `0x2B1100` (≈DSD64): the serial nibble = the manual
  value — the setting applies;
- at DSD rates the serial nibble is **not** applied; the vendor's
  automatic ladder lands on the DSD nibble instead: `0xa` at
  DSD64(44.1k), `0xe` below DSD128, `0xf` at/above.

Caller scan: **nothing else calls it** — no `hw_params`/automatic
path exists to stomp a manual setting. Dead siblings: `set_dpll_val`/
`get_dpll_val` @`0x8034c278/84` (their only "callers" are
kallsyms-address-array words — not references), the empty
`set_es9038_bandwidth_reg`, and `set_es9038_dsd_bandwidth` (never
called; its ladder lives inside `pcm_bandwidth`). The control's
*get* is `dummy_get` — `amixer cget` always reads 0, so a UI must
track its own state (exactly the IIR-row pattern, §17). The
settings-layer firmware adds a real readback get: a 3-instruction
stub returning the `0x8058b568` global, installed by repointing the
get field @`0x8041d994` (§29.1).

**The DPLL "Off" position (value 0 = datasheet `dpll_bw_serial`
4'd0) is one kernel word**: at `0x8034cd94` `sltiu v0, v0, 0xf`
(`0x2C42000F`, testing value−1) → `sltiu v0, s0, 0x10`
(`0x2E020010`, testing the value) — value 0 then applies serial
nibble 0 = DPLL off, cache-coherent like the rest. The word is
delay-slot-safe by construction: `addiu v0, s0, -1` sits in the
`beqz` delay slot at `0x8034cd78`, so both paths reach `0x8034cd94`
with v0 = value−1 and s0 = the control value — replacing the compare
source is the only change.

Datasheet scale (v3.6, re-verified 2026-12-14): `4'd0: DPLL Off`,
`4'd1: Lowest Bandwidth`, … 15 highest; **datasheet default 4'd5**.
Stock HiBy ships the serial nibble at **15 — the widest bandwidth**
(reg 12 = 0xFA), overriding the datasheet default; the A2l
experiments' 0x1A (serial 1) is the round-2-validated sweet spot
(§24.9).

**THD C2/C3 and System Registers (settings relevance):** the THD puts
split the 32-bit control value into hi/lo bytes and write **regs
28–31** via raw `i2c_smbus` byte writes (`0x802e50cc`) — *not*
cache-mediated, and outside the resume burst (regs 1–23), so
persistence across suspend depends on the codec keeping power; a
cold-boot reapply would be needed for UI persistence (the gets are
`return 0` dummies). System Registers = `clk_gear` (reg 0 [3:2]) —
cache-mediated, not needed by the settings plan but exposed.

### 16.10 Codec-driver function map (debug-name-verified)

Identification via the driver's own debug-name strings
(`lui+addiu` xrefs, `kernel_xref.py`; V1.1 heads shift ~−0x640):

| function (driver debug name) | V1.3 head | notes |
|---|---|---|
| `Audio_FIR_Filter_Switch` | `0x8034bee8` | the andi/ori fn — the `ES9038_PRO FIR Filter` put (§16.2) |
| `es9038_pro_i2c_write` | `0x8034b78c` | cache-write helper (§16.1) |
| `Audio_Filter_stage1/2` | `0x8034bfa4`/`0x8034c0f8` | custom-FIR RAM loaders — dead in *stock*, **live under dpsmod's NOS entry** via the `Audio_FIR_Init` trampoline @`0x8034c250` (§25.8) |
| `es9038pro_set_lrch_volume` | — | volume |
| `es9038_pro_set_digital_filter` | `0x8034bc14` | the Digital Filter `.put` |
| `es9038_pro_trigger` / `_shutdown` | — | debug-print stubs, no-ops |
| `es9038_pro_i2c_read` | `0x8034bd84` | **live** — jal callers in `spdif_info_get` and `set_input_source` (§27.2) |
| `es9038_pro_dump_reg` | `0x8034be0c` | live via `set_input_source` |
| `es9038_pro_set_mute` | `0x8034c31c`,`0x8034c380` | reg-7 bit-0 RMW (the live 0x42→0x43) |
| `resume_es9038_pro_status` | `0x8034c4cc` | rewrites cache regs 1..23, then reg54=0x00, ~11 ms, reg39=0x10 |
| `es9038_pro_input_sel` | — | |
| `es9038_pro_set_input_source` | `0x8034c5f0` | **V1.2+ only** (absent in V1.1); never driven in stock |
| `set_es9038_pcm_dsd_fmt` (the real one) | `0x8034c968` (V1.1 `0x8034c594`) | writes **reg 54 only** (§16.2) |
| `set_es9038_dsd_bandwidth` | `0x8034cac8` | reg 12 low nibble by rate — **dead code** (zero callers) |
| `set_es9038_pcm_bandwidth` | `0x8034cc0c` | reg 12 high nibble = arg (§16.9) |
| `es9038_pro_spdif_info_get` | — | the one stock control with a real get (reads the chip's SPDIF status) |
| `set_es9038_test` | `0x8034b51c` | the `es9038_test` sysfs store handler (§16.6, §27.2) |
| `jz_pcm_*` (open/hw_params/trigger/…) | `0x8034d31c`+ | the codec DAI ops |

The `es9038_test` write path's client load sits at exactly
`0x8034b704` — the single instruction the dpsmod MERGE cave replaces
with its jump (§15.2, §25.8 hunk 1): every `es9038_test` write passes
through the mod's reg-7/reg-13 fold.

## 17. The 2.0.3 feature round — v10/v10.1 post-mortem, the hiby_player UI framework map, and v11

The goal of the "2.0.3" package: a player-menu IIR bandwidth toggle
(instant while playing, persistent, **its own entry** — not mixed into
the filter cycler), plus the About rebrand. Two builds shipped to the
device and failed in instructive ways; a scoped Ghidra decompile pass
over the litegui listview framework (212 functions exported to
`/tmp/opencode/decomp`, archived at
`dps-l2/analysis/V1.3/app/decomp-cluster/`) root-caused all four
defects and produced the framework map that v11 — and any future UI
work, e.g. the filter-picker screen — is designed against. Method:
`analyzeHeadless` (Ghidra 12.2 from the `.#ghidra` shell) on the
abiflags-copy ELF, batch decompile via `ExportCluster.java`
(archived alongside), with `createFunction` forced at the
callback-style entries the widget table references (Ghidra's analysis
never sees them because nothing calls them directly).

### 17.1 The four defects, root-caused

**1 — v10's click crash was a patch-init off-by-one, not a framework
limitation.** The click handler (`0x4a6600`) dispatches
`table[lv+0x74]` (the *selection*) from the case table at `0x695274`,
bound `< 8`. v10 relocated the table into the .so, but its `row_init`
filled patch slots `[17]/[18]` with the `lui/ori` while the dispatch
entries live at `[16]/[17]` and `[18]` is the `sll s0,s0,2` that
scales the row index — the `ori` clobbered the `sll`, so the first
odd-row click read `my_click_table+1`: an **unaligned `lw` → SIGBUS**
before the case's first `data_get` (the same dispatch-point signature
the trace-round build died on). The stock table base and the entry
copy were always correct; only the init slots were wrong.

**2 — the left-channel volume bug (v10.1's IIR apply path).** The
stock filter put (values 0–7) saves both channel volumes from the
driver cache (`s1 = cache[0x84]`, `s2 = cache[0x8c]`), mutes both
channels, waits ~201 ms, writes reg 7; then `PUT_AFTER` (`0x8034bcc0`)
runs a *second* ~201 ms loop and restores `VOL_A(s2)` / `VOL_B(s1)`
before the epilogue. The v10.1 IIRAPPLY cave jumped straight to
`PUT_AFTER` with `s1/s2` never loaded → garbage written as channel
A's volume — to the chip **and** the kernel cache (VOL_A updates
slots `0x8c/0x9c/0xac`) → audible on the first IIR apply, persistent
across later filter changes, cleared only by reboot. Fix: the cave
now replicates the stock discipline (save → mute → ~200 ms → merge
reg 7 → write → `PUT_AFTER` restores).

**3 — the boot re-apply was silently dead in every v10.x boot.** The
reapply thread's log ends at the amixer cset; the "iir applied via
es9038_test" line never appears. The stock `es9038_test` write path
loads the i2c client at exactly `0x8034b704: lw a0,-0x4a9c(s1)` —
the **single instruction the MERGE cave replaced with its jump** →
every `es9038_test` write called `I2C_WRITE` with a garbage client
and killed the writer thread; the kernel diag corroborates
(`I2C_TXABRT_ABRT_7B_ADDR_NOACK` retry spam). IIR persistence never
worked in v10.1. Fix: the cave's first instruction now replays the
client load.

**4 — the first v10.1 flash appeared not to take.** v10 and v10.1
both identified as "mod version 10"; `S92_00_dpsmod` resets
`/data/mod` state only when the version *changes* — so v10's
crash-degraded state survived the v10.1 flash and the player ran
stock (EV1.3, two filters) until the factory reset manually wiped
`/data`. Fix: VER=11, and every future build bumps.

### 17.2 The litegui listview — framework map

The play-settings screen's callback functions are **not in the symbol
table** — they are referenced only from the widget/resource table at
`0x701260` (records `{name-id, function, size}`; the listview
dispatcher `0x4a5c00` at size `0x9f8`, the click handler `0x4a6600`
at `0x704`) and had to be force-created for decompilation.

- **Screen build** (`FUN_004a7020`): loads 18 images, creates the
  class-5 container and the class-5 **listview** (`screen+0x120`),
  installs `lv+0x98 = 0x4a5c00` (the row-create dispatcher) and
  attaches the adapter (a class-9 "list model" object) via the
  listview's own `+0x94` method — so at runtime the adapter is
  simply `*(lv+0x68)`.
- **Row creation** (`FUN_004a5c00(lv, row, existing, selected)`):
  creates a viewgroup + title textview fed by `adapter->m0x2c(row)`;
  rows `< 9` get per-row widget setup from the jumptable at
  `0x695250` (the old "table[row+9]" — the click cases at `0x695274`
  are the same table 9 slots in); rows `>= 9` take the generic
  NULL-guarded path — **a 10th row is safe iff `m0x2c(9)` works**.
- **Count protocol**: every consumer does
  `if (lv+0x7c < 0) count = adapter->m0x30() else count = lv+0x80`,
  and nothing in this cluster ever writes `+0x7c/+0x80` — the
  adapter is always live. Consumers: the refresh `FUN_0047cfe0`
  (create loop `for row < count`, viewport cutoff
  `content_h <= y` at `0x47d1e8`), select-with-scroll
  `FUN_0047d560` (clamps `first = count − created`),
  ensure-visible `FUN_0047e060`, wheel `FUN_0047d7c0` /
  `FUN_0047e320` (wraparound `% count`), and
  `set_next/prev_select_index` (their own inline `m0x30` calls).
- **Clicks** (`FUN_004a6600(rowview)`): the framework first moves
  the selection (`lv+0x74`) to the tapped row, then the handler
  dispatches `table[lv+0x74]` from `0x695274`, bound `< 8`; the
  cases receive their child views in `s1/s2/s3` and exit through
  the shared `return 0` epilogue at `0x4a6688`.
- **Why the v10.1 10th row never showed**: the count hook
  (one site, `0x47d380`) did report 10 (log: "play-settings list ->
  10 rows" ×3, rows 0–8 created), but ~13 `adapter->m0x30` call
  sites exist — the unpatched ones kept 9, so the scroll/selection
  math never demanded row 9 and the lazy create loop never built
  it. The trace cap (`tr_tv < 400`) also hid late-session creates,
  so the log alone was ambiguous; the decompile resolved it.

### 17.3 v11 — the shipped design

One intervention per concern, each verified against the decompiled
code:

- **The adapter-slot poke**: `tr_count` (fires at every screen open;
  identifies the play-settings list by row 0's "Up…" label) pokes
  the *adapter object* once — `+0x30 → wrap_cnt` (`orig+1`),
  `+0x2c → wrap_lbl` (row 9 → the IIR title). Every count/label
  consumer — create loop, scroll extent, selection, wheel, knob,
  the dispatcher's own title fetch — sees 10 rows and a safe row 9.
  No per-call-site patching.
- **The row-9 click**: bound `< 8 → < 10` at `0x4a667c`; the
  dispatch table relocated into the .so with the **correct** init
  slots (`[16]/[17]`; `[18]` keeps its `sll`); table `[0..7]` = the
  stock row cases copied from `0x695274`, `[8]` = the stock
  return-0 epilogue (`0x4a6688`), `[9]` = the trampoline → the C
  worker. The worker toggles `/data/mod/iir` and applies via
  `amixer cset "ES9038_PRO Digital Filter" 9|10` — the kernel cave
  folds only the iir bits into reg 7 with the full stock volume
  discipline; the ~0.5 s click cost equals a stock filter change.
- **The cycler reverted** to the mod author's 8 pure filters
  (7 + NOS) — no mixed semantics.
- **VER=11** everywhere (the S92 auto-reset fires on flash), the
  About rebrand kept, the boot re-apply through the fixed MERGE
  cave.

Package `update_2.0.3.upt` (v11): 46,360,576 bytes, md5
`e347beeb…`, kernel md5 `86a60706…` (the IIRAPPLY-discipline +
MERGE-replay build, every cave word verified), staged on the card at
`update.upt` and `firmware/custom/update_2.0.3.upt`.

### 17.4 The v11 on-device checklist

1. Flash; the S92 log line should read `mod version 11 installed
   (… dps-l2-rea v11: IIR row click)` — the version bump auto-clears
   any degraded state.
2. Playback Settings → Digital Filter: exactly the 8 pure filters
   again.
3. Scroll to the bottom: the 10th row `IIR Bandwidth: 47.44 kHz`
   (the mod default) is visible; the log line
   `v11: adapter slots poked (count -> +1, row 9 label ours)`.
4. Click it — also while playing: ~0.5 s, the title flips to
   `IIR Bandwidth: 50 kHz`, log line `IIR: row click -> 50 kHz
   (cset … ms)`. **The left channel must stay normal** — that is
   the discipline fix under test.
5. Change filters after the toggle: the IIR state must survive
   (the stock put's mask keeps the iir bits).
6. Reboot: the row shows the saved state and the sound matches; the
   reapply log line `reapply: iir … applied via es9038_test` must
   now appear (the MERGE fix).
7. About Me: `2.0.3`.

### 17.5 The v11 on-device round — results and the two residuals

The first v11 boot proved three of the four fixes end-to-end
(`dpsmod.log`, VER=11 install):

- **The MERGE fix works**: `reapply: iir 1 (50 kHz) applied via
  es9038_test` — the boot re-apply finally runs (it had been silently
  dead since the cave was introduced; §17.1 defect 3).
- **The adapter poke works**: `v11: adapter slots poked` →
  `TRACE count: play-settings list -> 10 rows` → and the 10th row
  **renders** (`TRACE tv: … 'IIR Bandwidth: 50 kHz'` — the value
  correctly persisted from the v10.1 session). The §17.1 defect of
  the invisible row is closed.
- The cycler is back to the 8 pure filters and cycles correctly.

Two residuals, both root-caused from the same session's log plus
targeted decompiles:

**1 — the row-9 tap did nothing** (no `IIR: row click` line; no
crash; the row inert). The framework routes taps **per view**
through the touch-listener slot `view->0x58`
(`lg_view_set_touch_listen` at 0x4764a0 stores exactly that slot).
The stock rows are wired by the framework's own row attach; the
dispatcher's generic path (`param_2 >= 9`) creates the viewgroup
**without a listener**, so a tap on row 9 passes through it and
nothing fires — the bound/case-table/interceptor design of §17.3
was mechanically correct but never reached. Fix (v11.1): `tr_create`
stores our own touch listener directly into row 9's
`viewgroup->0x58` — the tap calls the worker with no
selection/interceptor/node-store involvement at all, and the
worker is debounced (300 ms) so even a framework double-call
toggles exactly once.

**2 — About still showed EV1.3.** The log proves the About screen
was visited (its tv traces appear, well under the 400 cap) and the
version string **never passed through the hooked
`lg_lv_set_textview`** — the About screen renders it via
`obj->m0x74(str)` (`0x49c60c: m0x74(base+0x4574)` → the UTF-16
`"EV1.3"` at RW 0x694574), a different display API entirely. Fix
(v11.1): no hook at all — the string lives in the app's writable
RW data, so the .so overwrites it in place at init (`"2.0.3"` fits
the 6 UTF-16 units exactly, content-verified before writing; the
my_tv string match stays as belt-and-braces for any
set_textview-carried copy).

Also observed, benign, on the first boot only: cycling to NOS
before any playback misbehaved once (wrapped instead of showing
NOS) and worked correctly after playback started — consistent with
the codec rails powering up at the first stream (boot-time I²C
writes NACK, §16.7). Watch-list item; revisit only if it survives
a clean cold boot.

Package v11.1: `update_2.0.3.upt`, md5 `21cfefdb…`, kernel
unchanged (`86a60706…`), staged on the card at `update.upt` and
`firmware/custom/update_2.0.3.upt`.

**§17.6 addendum — the tap model decoded: swipe selects, tap
activates.** The listview's full method table (installed by its
constructor at 0x47cd20) is now decompiled. The decisive slots:
`+0x5c` → 0x47e4e0 = the pen handler — it acts only on *swipes*
(pen codes 4/8 = up/down) by calling the selection movers;
`+0x60` → 0x47e420 = the key handler (0x30/0x31 = up/down keys);
and the tap itself only reaches the container-level listener
(0x4a6600), which activates **`lv+0x74` — the currently
highlighted row**, not the touched one. There is no
tap-to-select anywhere in the listview's method table, and the
row views' `+0x58` slots are never consulted by the tap path
(which is why v11.2's per-view listener on row 9 was inert —
harmless, but useless). The selection movers read the adapter
count directly, so with the poke they park the highlight on row
9 just fine.

**Consequence: the IIR row is already fully functional on
v11.2** — the missing step is the framework's own UX: *swipe
down (or the up/down keys) until the highlight bar sits on
"IIR Bandwidth", then tap* — the interceptor fires with
selection 9, the bound/case patches dispatch our trampoline,
and the toggle runs. A direct-tap-activates-the-tapped-row
behavior would be a new (small) framework patch: hook the pen
handler (`+0x5c`) to hit-test the tapped row and move the
selection before the container listener fires.

**§17.5 addendum — the v11.1 crash, and the rebrand reverted.**
v11.1 crashed the player at every boot (crash loop → the mod's
fallback state). Root cause: the in-place About-string overwrite.
The `"EV1.3"` at 0x694574 is **not RW data** — its file offset is
0x694574 − 0x400000 = 0x294574, inside the executable LOAD
(file 0..0x30f810) — i.e. **rodata in the read-only RX segment**.
The v11.1 block wrote to it directly, without the `mprotect`-ing
`poke()` helper that every other in-memory patch uses → SIGSEGV
in `dpsmod_init`, before the player could start. (This is exactly
why the click-case table was *relocated into the .so* rather than
edited in place — same segment, same rule; the rebrand block
skipped the discipline.) v11.2 reverts the string overwrite
entirely (About shows the stock `EV1.3`; the inert `my_tv` string
match remains, provably never fired). The About rebrand is doable
correctly via `poke()`-style mprotect writes if it is ever wanted
again. Everything else from v11.1 stays: the row-9 touch listener
(never reached in the v11.1 crash loop, still untested on
device), the toggle debounce, and the working v11 base
(MERGE re-apply, adapter poke, row render, 8-filter cycler).
VER=13 — the bump auto-clears the crash-degraded `/data/mod`
state on first boot. Package v11.2: `update_2.0.3.upt`, md5
`f84a1075…`, kernel unchanged (`86a60706…`), staged on the card.

**§17.7 addendum — the ENTER routing solved: the `+0x8c` tail
(v11.15), and the press-only gate (v11.16).**

The v11.3–v11.14 diagnostic ladder eliminated, one build at a
time, every candidate activation path for row 9: the interceptor
wraps (ENTER never reaches them at row 9), the DSL `0x38` record
swap at 0x701318 (takes cleanly, never called), the extended case
table (bound `< 8` upstream), and the per-row widget slots
(byte-identical class defaults — there is no per-row handler slot
at all). v11.15 closed the hunt from the other end: the
listview's key handler (0x47e4e0) ends in
`if (lv->0x8c == 0) return 0; return (lv->0x8c)(lv, event);`,
`+0x8c` is NULL on this screen, and that tail is where row 9's
ENTER died. `tr_count` installs a pass-through into the slot at
screen-open — and the on-device log proved the whole chain in one
session: `KEY 28 (enter) v1` → `LV pass-through, code=16 sel=9`
→ `IIR: worker entered` → `row click -> 50 kHz`. **The instant,
in-UI, own-row toggle works.** Same session: the Digital Filter
row still cycles exactly once per ENTER, and the balance dialog
still opens at row 8 — the stock paths are untouched.

The same log decoded the tail's delivery contract (three facts,
straight from `dpsmod.log`):

1. **Both the press and the release of every key are delivered to
   `+0x8c`.** One ENTER tap = two `code=16` calls, ~460 ms apart
   (the button hold). v11.15's ungated `sel==9` toggle therefore
   ran twice per tap: press → 50 kHz, release → back to 47.44 —
   the user-visible "changed to 50 but after a second it changed
   back". No stock re-apply is involved at all.
2. **The movers reach the tail too, after updating `lv+0x74`.** A
   NEXT press that parks the highlight on row 9 arrives at the
   tail with sel already 9 → v11.15 toggled on navigation as well
   (the "sometimes flips to 50 while scrolling, even off the
   row"). Press+release again cancel.
3. RETURN at row 9 is likewise delivered (code 32) — same
   double-toggle.

Translated key codes seen at the tail: 8 = down/NEXT, 16 = ENTER,
32 = RETURN — the framework's own enum, not the raw Linux codes
(108/28/158) the keymap wrapper sees.

v11.16 adds the press-only gate: the keymap `read()` wrapper (same
input thread, a moment earlier — strict 1:1 ordering proven in the
log) records the app-facing ENTER press/release state into
`tr_enter_down`, and the pass-through fires the worker only on
`code==16 && sel==9 && enter-down`. Everything else returns 0 —
the exact stock decline. The pass-through keeps logging every
delivery (`code/sel/enter`), and dumps the event struct's first
four dwords on each ENTER delivery, so the event's own
press/release word can be located and the keymap coupling dropped
later if wanted. Expected proof in the next session's log: exactly
one `worker entered`/`row click` pair per ENTER press, none on
NEXT/RETURN, and the row title staying at the toggled value.

Package v11.16: VER=27, `update_2.0.3.upt` md5 `f678a677…`,
kernel unchanged (`86a60706…`), staged on the card at
`update.upt` and `firmware/custom/update_2.0.3.upt`.

**§17.8 addendum — v11.16 verified on device; the event struct
decoded; the silicon readback (v11.17).**

v11.16's on-device log closes the feature per spec. Exactly one
`worker entered`/`row click` pair per ENTER press (every
`enter=0` release delivery logged with no worker following), no
phantom toggles on NEXT/RETURN, the Digital Filter row cycling
normally in the same sessions. Persistence proven across reboots:
every `=== boot ===` shows `reapply: iir N …` matching the last
tap's state (both 0 and 1 observed), and after the state-1 boot
the row rendered the persisted value at screen build
(`TRACE tv: … 'IIR Bandwidth: 50 kHz'`). Instant, persistent,
its own row, cycler semantics untouched.

The v11.16 dword dumps also decoded the framework's key event
struct: `+0` a tick, **`+4` the phase word (1 = press,
2 = release — unanimous across every observed ENTER pair)**,
`+8` the translated code, `+0xc` a constant. v11.17's gate
therefore reads the event's own phase word (self-contained, no
cross-thread dependency); the raw-key flag remains as a logged
cross-check that flags any disagreement. Pass-through logging is
trimmed to the interesting deliveries (ENTER anywhere, anything
at row 9).

v11.17 also answers "is the register actually applied" with
silicon evidence instead of inference. The row-click path now
logs the amixer exit status (it previously didn't — the reapply
path always did), and after every toggle it performs a **live
reg-7 readback through the driver's own `es9038_test` single-arg
read** (§16.6; the read path is outside every kernel cave),
harvesting the kernel's `es9038_i2c_read  index:7,data:0xNN`
line from dmesg into `dpsmod.log` between marker lines.
Expected values from §16.7's verified table: reg 7 = `0x42`
(shape 2 + iir_bw 1 = 50 kHz) / `0x40` (iir_bw 0 = 47.44 kHz),
with bit 0 flipping only inside the stop-mute RMWs (`0x41`/`0x43`).
The readback is meaningful during playback — the chip's I²C
answers only with the rails up (§16.7) — so a NACK window while
paused documents the rails, not a failure. The boot `es9038_test`
merge now logs open failures too.

Package v11.17: VER=28, `update_2.0.3.upt` md5 `dc0a7628…`,
kernel unchanged (`86a60706…`), staged on the card at
`update.upt` and `firmware/custom/update_2.0.3.upt`.

**§17.9 addendum — silicon verification: the readback verdict
(v11.17 on device).**

The first genuine v11.17 boot (the staging round before it never
flashed — caught by the still-unconsumed `update.upt`, the
`mod version 27` boot-log line and the old-format `row click`
lines) delivered the register-level proof. Three ENTER taps on
the IIR row, each followed by a live reg-7 readback through the
driver's `es9038_test` read path, harvested from dmesg between
the marker lines:

| tap | direction | cset | readback | decode (reg 7) |
|---|---|---|---|---|
| 1 | → 50 kHz | 591 ms, status 0 | `data:0x22` | shape 1 + **iir_bw 1** |
| 2 | → 47.44 | 517 ms, status 0 | `data:0x20` | shape 1 + **iir_bw 0** |
| 3 | → 50, right after a pause | 495 ms, status 0 | `data:0x23` | shape 1 + **iir_bw 1** + mute bit 0 |

Per the ES9038PRO v3.6 datasheet, reg 7 = `[7:5] filter_shape`,
`[4:3] reserved`, `[2:1] iir_bw`, bit 0 the system-mute flip.
The `iir_bw` bit tracks the toggle direction exactly, every tap,
read back from the chip itself. One refinement over §16.7's
reference bytes: the base is `0x2X` here, not `0x4X` — §16.7's
captures ran with the saved filter "Fast Min-Phase" (mixer 2 →
shape 2 → 0x40 base), while this session's saved filter is
"Slow Linear" (mixer 1 → shape 1 → 0x20 base; the session's own
`reapply: saved filter 3 -> mixer 1` line agrees). The v11.17 log
markers say "expect data:0x42/0x40" — written against the
shape-2 base; cosmetic, but a future build should phrase the
expectation as "iir bit 0x02 set/clear" instead of absolute
bytes. The stronger result of the shape difference: the shape
bits are identical across all three readbacks while only bit 1
moved — direct silicon confirmation that the kernel cave's fold
touches **only** the iir bits and preserves the rest of the
register, including through both toggle directions.

The third window also settles the paused-tap question
empirically: its kernel lines show the play/pause IRQ and the
mute RMW at 51.4 s, and the readback at 55.7 s already shows the
new bit — with the stream open (pause, not stop) the chip's I²C
answers, so a toggle while paused lands live too. Only the
cold-boot case needs the reg-7 cache merge; pauses don't.

Also green in the same session: exactly one worker per press
(phase=1 gating; zero phase/enter mismatch lines), every release
logged `phase=2` with no worker behind it, all three csets
status 0, and the boot reapply re-applying the persisted state.

**The 2.0.3 feature set is complete and silicon-verified end to
end**: the IIR bandwidth toggle is instant (live chip write
during playback and pause), persistent (state file + boot
reg-7 merge), on its own row (the +0x8c tail), the 8-filter
cycler is preserved, and the register effect is confirmed by
reading the chip back through the stock driver's own debug
interface.

## 18. The Digital Filter picker — the submenu mechanism, decoded

Design locked with the user: a **library-style submenu**
(ENTER on Digital Filter opens a list of the 8 filters,
PREV/NEXT moves, **ENTER applies once and backs out**, RETURN
cancels). The RE sweep that produced it (waves 2–5 of the
Ghidra cluster export; `00_manifest_activities/wave3/wave4/
wave5.txt` in the decomp dir):

**The activity framework.** Every screen is an activity:
descriptors `{name, base="lg_activity", class 4, instance
size, current-instance slot, initializer, teardown}` are
registered by `lg_reg_class` (0x45b0e0) and instantiated at
boot into a static `{instance, name}` table at **0x74DDC0**
(`lg_activity_mng_init`, 0x45a320). Starting one is a 16-byte
request `{1, name, name, extra}` → `lg_start_activity` /
`lg_start_activity2` (0x45a400/0x45a540) — a name lookup that
parks the instance as pending; `lg_activity_mng_running`
(0x45aca0) swaps screens via the instance's method table
(instance+0x104). The Music Library row → the category
activities is exactly this.

**The in-activity sub-list idiom (the picker's recipe).** The
settings sub-lists — main settings → "Up…"-fronted sub-lists
like Playback Settings and the language list — do NOT swap
activities. The language picker (builder 0x4a50e0, the
in-settings list) creates a list (`lg_list_create(n,
item_size)`), fills it (`lg_get_text_to_list` → per row
`list->m0x18(list, utf16_text)` — **any UTF-16 string can be
fed directly, no resource file needed**), a class-5 listview
with `+0x98` row-create, `+0x94` list, `+0x9c` start index,
and its own key tail at `+0x8c`. Its row-create (0x4a4cc0) is
fully generic — it reads row labels through `lv->0x68 +
0x2c` and counts through the same adapter contract the
play-settings adapter exposes (+0x2c/+0x30), so **an lg_list
object can serve as a listview adapter directly**. Its key
tail (0x4a55a0) acts on the ENTER **release** (event+4 == 2,
event+8 == 0x10 — the phase/code words confirmed from the
stock side), reads the selection at `lv+0x74`, applies via
`lg_system_data_set`, and returns.

**The "Up…" case (0x4a47a0) closes the loop**: going back to
the parent list reconfigures the *existing* listview in place
— new `+0x98` row-create, new list via the `+0x94`/`+0x9c`
methods, scroll reset (`+0xcc`), re-add, re-show. No teardown
of the screen, no activity restart. So the picker is:

1. **Open** — from the ENTER intercept at the Digital Filter
   row (our +0x8c pass-through, returning handled to suppress
   the stock cycle for that tap): reconfigure `tr_lv` per the
   "Up…" idiom — `+0x68` → an `lg_list` of the 8 `label_of[]`
   names, `+0x9c` → the current filter index (via
   `language_type_to_index`-style mapping), `+0x8c` → our
   picker tail, refresh.
2. **ENTER** (release) — apply the selected index through the
   stock `system_if_set_digital_filter` (0x48a4a0: mixer write
   + persistence + display coherence), then restore the
   play-settings list config (adapter back to
   `tr_poked_adapter`, `+0x8c` back to the IIR pass-through,
   selection to the Digital Filter row) and refresh.
3. **RETURN** — restore + refresh, nothing applied.

The play-settings click case table (0x695274) decoded while
sweeping: entries are **gp-relative** (`entry + 0x772060`),
`[0]` = the "Up…" rebuild case 0x4a47a0, `[1]` = the filter
cycle 0x4a685c, `[2]/[4]` = the return-0 stub, `[8]/[9]` = the
second dispatcher 0x4a6e68 (rows ≥ 8, whose jumptable holds the
balance-dialog opener).

Remaining unknowns for the first build (instrument, don't
assume): the lg_list slot layout beyond +0x18/+0x2c (the +0x30
count especially), the exact refresh call that rebuilds
visible rows after an in-place reconfig, and whether the
outer viewgroup's key handler needs the per-screen value the
"Up…" case sets (`base+0x3ba0`) or is safe untouched.

*(All three are now closed — §23.5: `+0x30` is the adapter's
`get_count()` returning the `+0xc` field; the in-place reconfig
refresh is the call at `0x47cfe0`, reached via the `+0x94`
adapter setter after `lg_viewgroup_clear_view`; and the outer
key handler is exactly the speculated `0x4a3ba0`, per-screen
value required.)*

**§18.1 addendum — the picker, landed (v12.0–v12.12, twelve
on-device rounds).**

Design (user-locked): a Music-Library-style in-place submenu
on the settings screen — ENTER on Digital Filter turns the
list into the 8 filters (same LV, adapter slots swapped
live), PREV/NEXT moves, ENTER applies via the stock path
(data 33 + the Digital Filter mixer) and returns, RETURN
cancels. The screen is the unified settings list
(`Update Library`, `Digital Filter`, `DSD Gain`, `DSD Output
Mode`, `Equaliser`, `Play Mode`, …, `Gapless`, `Channel
Balance`, + our IIR row) — tr_count's `U`,`p` identification
matches "Update Library", not a "Playback Settings" list as
the v11 analysis had assumed.

The build ladder, every step log-proven:

1. **v12.0** — opening from the LV tail's handled-return
   proved the row-1 click dispatch runs PARALLEL to the tail
   and ignores its return value; the handled-return only
   swallows the release's tail delivery.
2. **v12.1/v12.3** — the open moved into case[1] itself (the
   stub pattern, like the balance dialog's case); the whole
   click table neutralized while open (entries =
   `TR_EXIT_STUB − GP_APP`, literally the stock inert-case
   encoding), restored lazily at the next passthru key so
   the closing tap's parallel dispatch can't reopen; the
   counted swallow consumes exactly the first ENTER-release
   after an open (the opening tap's release reliably arrives
   at the fresh tail — the adapter swap re-arms the delivery
   mid-tap).
3. **v12.4–v12.6** — the repaint: `lg_activity_set_content_view`
   whose decompiler rendering hid its second argument (the
   dropped-a1 artifact, third time it bit this project);
   resolved live-chain (`*(*(0x76a214)−0x4d0)`, the accessor
   chain of lg_get_cur_activity_name) and called TWO-arg as
   stock does: `(instance, instance->0x11c)`.
4. **v12.7/v12.8** — the render: the refresh (0x47cfe0)
   reuses CACHED row views matched by row index (the LV's own
   prep-list at +0x6c, the getter FUN_0047c8c0); the stock
   prep_list_clear clears a different list (reached via the
   global context) — direct invalidation (zero each item's
   view field, the exact field the getter tests) forces fresh
   rows whose labels come from the live adapter slots.
5. **v12.9** — the row factory (0x4a5c00) wires stock
   per-row widgets for rows < 9 (the bound `sltiu v0,s2,9` at
   0x4a6214, word 0x2e420009): poked to a 0-bound while the
   picker lives, every row takes the plain viewgroup+title
   path (the IIR row's own creation path). This killed both
   the phantom stock widgets in the picker's view and the
   selection-hijacks (the DSD-gain dialog at row 2, the
   Equaliser launch at row 4 — stock wiring firing by row
   index).
6. **v12.10/v12.11** — the settings screen's key router
   (outer VG +0x5c = 0x4a6d20): a RELEASE-phase dispatch over
   the screen's own second case table at 0x695294 (entries
   gp-relative, +0x772060) plus the activity back
   (`lg_start_activity2` to the launcher). Its return value
   GATES the framework's view-tree delivery — wrapping it
   with "handled" starved our tail (an openable, navigable,
   but unstoppable picker); the fix skips the stock router
   for ENTER/RETURN and returns not-handled: the tail is fed,
   the stock activations and the back never run. The complete
   key-flow model: keys hit the router first, then (on
   not-handled) the view chain delivers to the LV tail.
7. **v12.12** — the focus quirk: stock's "Up…" sets the
   scroll BEFORE the selection; ours reversed let the
   selection-mover clamp against the picker's stale viewport
   after scrolled sessions. Plus a reg-7 readback window on
   every filter apply (the IIR's silicon instrument) — the
   shape bits [7:5] read straight from the chip.

Verified state (user-confirmed at v12.11): open → navigate →
apply → cancel all work; five applies in the confirmation
session alone (`data33 + mixer N, status 0` for NOS, Slow
Linear, Fast Min-Phase, Apodizing, Slow Min-Phase), each
re-open highlighted on the previously applied filter
(persistence round-trip), and the close rebuilds the
settings rows stock-complete (`Update Library` … `Play Mode`,
the balance dialog's wiring included).

Package lineage: v12.0 md5 `7be29465…` → v12.11 `53c121fc…`
→ v12.12 `53d9bc41…`, VER 29→41, kernel unchanged
(`86a60706…`), staged as `update_204.upt` per the user's
test flow (renamed to update.upt to flash).

**§18.2 — the 2.0.4 FINAL build (v12.13).** One compile-time
switch (`DPSMOD_FINAL`, in libdpsmod_trace.c): the FINAL
build makes `L()` a no-op macro and gates out the log open
and both reg-7 readback shells, so the shipped `.so` carries
only the functional patches (verified: zero debug strings in
the binary, md5 `10b954da…`). Everything instrumentation
side remains in the source — flip the define to 0 and
rebuild to get the full diagnostic instrument back. Package
`ac37892d…`, VER=42, staged as `update_204.upt`. This is
the production firmware: the 8-filter cycler, the IIR
bandwidth row (instant, persistent, silicon-verified), and
the Digital Filter picker, with the stock sound-change
matrix preserved throughout.

## 19. The litegui hacking guide — the UI map, hooks, quirks, and recipes

Written for handoff: everything an agent needs to modify
this UI without redoing the campaign. All addresses are
V1.3 hiby_player (cpic, non-PIE); the analysis copy is
`dps-l2/analysis/V1.3/app/hiby_player.abiflags.elf`.

### 19.0 The toolchain and the loop

- **The .so**: `dps-l2/mod/libdpsmod/libdpsmod_trace.c` →
  `zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2
  -Os -shared -fPIC -s` → `/usr/lib/libdpsmod.so`, loaded by
  `hiby_player.sh` via LD_PRELOAD. Self-contained: no player
  code is patched on disk; everything is in-memory at init.
- **Calling app code from the .so**: the app is cpic — every
  function computes its gp from t9 at entry. A casted-pointer
  call (`((fn_t)0xADDR)(args)`) makes the compiler load t9,
  so direct calls work. Method calls through object slots are
  naturally safe. **Never** return into app code from an asm
  stub without first restoring the app gp
  (`lui gp,0x77; addiu gp,0x2060`).
- **Segments**: exec 0x400000–0x70F810 (file delta 0x400000),
  RW 0x71F810–0x797B70 (delta 0x410000). Text writes need
  `poke()` (mprotect + write + cacheflush). GOT slots around
  0x76axxx are the liveness fingerprint. "Unmapped gap"
  between the LOADs — never write there.
- **Packaging**: overlay rootfs → `mkfs.ubifs` → `repack_upt.py`
  (ISO member replacement) → the .upt. Roundtrip-verify with
  `ubireader_extract_files` + md5 compare + VER grep. **The
  build gate**: hard-fail if the freshly built `.so` md5
  equals the previous build's — a silent compile failure once
  shipped a mismatched package (§18.1 v12.4).
- **The flash/test loop**: stage to the card, rename to
  `update.upt`, flash, test, power off, pull the card. The
  VER bump in S92 wipes `/data/mod` diagnostics on the first
  boot (fresh log + crash-state recovery). The crash safety
  net in hiby_player.sh disables the mod after repeated
  crashes; the next VER bump auto-recovers.
- **The logs** (debug builds only): `/data/mod/dpsmod.log`,
  append-mode, mirrored to the card by S95 (boot+20s) and
  `tosd()` at player exit. Grep with `-a` (a stray NUL).
  Plugging the DAP into USB *without* powering off may leave
  the last session unmirrored. The `tr_tv < 400` cap can hide
  late-session TRACE lines — absence of a TRACE line is not
  evidence.
- **Debug vs final**: `DPSMOD_FINAL 0` = the diagnostic
  instrument (every hook narrates itself); `1` = production.

### 19.1 The screen architecture (activities)

Screens are activities: descriptors
`{name, base="lg_activity", class 4, instance size,
current-instance slot, initializer(+0x18), teardown(+0x1c)}`
registered by `lg_reg_class` (0x45b0e0); instances created at
boot into the `{instance, name}` table at **0x74DDC0**
(`lg_activity_mng_init`, 0x45a320). Starting one is a 16-byte
request `{1, name, name, extra}` → `lg_start_activity` /
`lg_start_activity2` (0x45a400/0x45a540); the run loop
`lg_activity_mng_running` (0x45aca0) swaps via the instance's
method table (instance+0x104). The current instance:
`*(*(0x76a214) − 0x4d0)` (the accessor pattern of
`lg_get_cur_activity_name`, 0x45b020 — read the base pointer
live, never pin it).

**The in-activity sub-lists** (the settings family) do NOT
switch activities: the same listview is reconfigured in place
— the "Up…" case (0x4a47a0) is the reference recipe: set the
row-create (`lv+0x98`), the data source (`lv+0x94`), the
**scroll** (`lv+0xcc`), **then** the selection (`lv+0x9c`),
reload the images, re-add, set the outer key handler
(`outer+0x5c`), and end with
`lg_activity_set_content_view(instance, content)` — **two
arguments**; the content viewgroup is `instance+0x11c`
(0x457e80; both stock call sites decompile as one-arg — a
known decompiler artifact).

### 19.2 The settings screen and its listview

The settings screen is ONE unified list (the v11 analysis
mistook it for a "Playback Settings" sub-list; `tr_count`'s
`U`,`p` identification matches "**Up**date Library", not
"Up…"): rows `Update Library, Digital Filter, DSD Gain, DSD
Output Mode, Equaliser, Play Mode, …, Gapless Playback,
Channel Balance`, + our IIR row 9.

The listview (class 5; constructor 0x47cd20) — the slots that
matter:

| slot | meaning |
|---|---|
| `+0x5c` | the per-screen key router (see §19.3) |
| `+0x60` | the key handler (0x47e420): movers inline, rest → `+0x8c` |
| `+0x68` | the adapter: label `+0x2c(row)`, count `+0x30()` — read live by every consumer (`lv+0x7c < 0` ⇒ always live; nothing ever writes `0x7c/0x80`) |
| `+0x6c` | the prep-list: the row-view cache, items `{view, hits, row, created, selected}` via `+0x2c(i)`, count `+0x30` |
| `+0x74` | the selection |
| `+0x8c` | the key tail: `if (NULL) return 0; return slot(lv, event)` — the per-screen key hook; stock screens install theirs here |
| `+0x94` | set_adapter (0x47d960): stores `+0x68`, clears the rows container (`+0x64`), zeroes the selection, runs the refresh, arms a 1 s timer |
| `+0x98` | the row-create dispatcher (0x4a5c00) |
| `+0x9c` | the selection setter (0x47d7a0 → 0x47d560) |
| `+0xa0` | get-selection (0x47ca00) |
| `+0xcc` | the scroll offset — **set before the selection**, per stock's order |

**The row factory** (0x4a5c00): creates the viewgroup + title
textview (label from the adapter `+0x2c` via the call site at
0x4a61e4), then `sltiu v0,s2,9` at **0x4a6214** (word
`0x2e420009`): rows < 9 get the stock per-row widget jumptable
(0x695250, entries gp-relative) — value labels, the DSD-gain
dialog wiring, the Equaliser launch; rows ≥ 9 take the plain
path (no stock widgets). **Poke the bound to `0x2e420000` to
make every row plain; restore `…09` afterwards.**

**The refresh** (0x47cfe0): reads the count, clears `+0x64`,
then per visible row: the cache getter (0x47c8c0) — matched by
row index; a hit re-attaches the old view, a miss creates via
`+0x98`. **The cache is why an in-place data swap renders
stale**: same indexes ⇒ old views. Invalidate by zeroing each
prep-list item's view field (the exact field the getter
tests) — the stock `lg_activity_prep_list_clear` (0x41f740)
clears a *different* list (via the global context) and does
not reach `lv+0x6c`.

### 19.3 The complete key-event model

- **Raw**: gpio-keys, wrapped at `read()` (keymap.inc).
  ENTER 28, RETURN 158, MENU 139, PREV 103, NEXT 108, POWER 116;
  value 1 = press, 0 = release (repeat value 2 never observed).
- **Translated**: the event struct
  `{+0 tick, +4 phase (1 press / 2 release), +8 code (4 up,
  8 down, 16 enter, 32 return), +0xc ctx}`.
- **The flow, proven v12.0–v12.11**: every key first hits the
  screen's **router** — the outer viewgroup's `+0x5c`; on the
  settings screen it is 0x4a6d20: a **release-phase**
  dispatcher over the screen's own case table at **0x695294**
  (entries gp-relative: `entry + 0x772060`), plus the activity
  back (`lg_start_activity2` to the launcher) on RETURN. The
  row-1 case lands on the interceptor 0x4a6600 whose dispatch
  block (0x4a66b0/b4, patched) reads **our relocated
  `my_click_table`**. The router **does not forward keys**;
  its return value **gates** the framework's continuation into
  the view chain — the LV's `+0x60` handler → movers inline,
  everything else delivered to the `+0x8c` tail (both press
  and release).
- **Return-value semantics per consumer**: handled(1) at the
  router stops everything (starves the view chain); handled(1)
  at the tail swallows only the release's tail delivery — and
  a mid-tap LV state change (an adapter swap) re-arms that
  delivery. When in doubt: suppress via your own bookkeeping
  (the counted swallow) rather than return values.
- **Inert case encoding**: `0x4a6688 − 0x772060` =
  `0xffd34628` — the stock return-0 epilogue; use it to
  neutralize table entries.
- Case tables on this screen: the interceptor's at **0x695274**
  (dispatch redirected to ours) and the router's at
  **0x695294**. Per-row DSL `0x38` records and per-row view
  slots are dead ends — proven inert (v11.11–v11.13).

### 19.4 The mod's hook inventory

| hook | install point | function |
|---|---|---|
| data_get / set_tv | GOT slots (0x76axxx) | the filter label mapping (my_tv), the tracers, the IIR title belt-and-braces |
| cycler arithmetic | patches[] @ 0x4a6864–78 | the 8-filter cycle math |
| system_if_set_digital_filter | patches[] @ 0x48a4a0+ | the 8-entry value table (NOS ride-along) |
| tr_create / tr_lbl / tr_count | 0x4a6170 / 0x4a61e4 / 0x47d380 | row bookkeeping (`tr_row_vg[]`, `tr_cur_row`), the adapter poke (count +1, row-9 label), the `+0xa0`/`+0x8c` installs |
| case stubs | my_click_table[1]/[9] via the patched dispatch | [1] → the picker worker; [9] → the IIR worker (asm stubs: patch %hi/%lo at init, restore the app gp, exit via 0x4a6688) |
| adapter slots | `tr_poked_adapter` +0x30/+0x2c | count→10 / labels; the picker swaps them to its own (count→8, `label_of[]`) and back |
| LV tail `+0x8c` | installed by tr_count | `lv_passthru`: the IIR row (ENTER press, sel 9), the picker-open swallow at sel 1, the lazy click-table restore, the phase cross-check |
| picker machinery | the case path + the tail + the router | open: slot swap, cache clear, bound poke, router wrap, counted swallow; pick: data33+mixer, close, restore |
| keymap | `read()` wrapper | remap from `dpsmod/keymap.txt`, the ENTER-state flag |
| boot reapply | pthread at init | the saved filter + the saved IIR via `es9038_test` |
| S92/S93/S95 | init scripts | version wipe/reset, the scrobbler, the log mirror |
| anim | anim_patches[] | the reel timer |

### 19.5 The quirks and traps (each one cost a round)

1. **The decompiler drops function arguments.** Three separate
   incidents: `lg_create_object`'s name arg, `lg_activity_mng_init`'s
   create call, and `lg_activity_set_content_view`'s content arg
   (the last one shipped a crash). Cross-check every decompiled
   call site against the disassembly before trusting it.
2. **The parallel key paths**: the router and the view chain
   both see keys; the row-1 case dispatch and the tail are
   independent consumers. The v12.0 "handled-return" and the
   v12.10 "router swallow" both failed because of this.
3. **The mid-tap re-arm**: the press's handled-return does
   not survive an adapter swap inside the same tap — the
   release still arrives at a freshly installed tail. Hence
   the counted swallow (exactly one ENTER-release consumed
   after each open, logged with elapsed-ms so a swallowed
   *real* pick would be identifiable).
4. **The row cache matches by index** — the plain adapter slot
   swap renders stale until the cache is invalidated.
5. **The row factory wires stock widgets by index** — plain
   rows need the bound poke.
6. **Stock's phase discipline**: the router and the language
   screen act on releases; our tails act on the press (IIR,
   proven) or the release (picker, proven) — either works,
   but be consistent about which tap phase you consume.
7. **Scroll before selection** (case 0x4a47a0's order) — the
   reverse clamps the selection against a stale viewport.
8. **The trace caps** (`tr_tv < 400`) and the log mirror
   timing can hide or delay evidence.
9. **`lg_list_create`-style objects expose the adapter
   contract** (+0x2c/+0x30) — any object with those slots can
   be a listview data source; the settings screen's stock
   adapter is itself one (built from resource strings via
   `lg_get_text_to_list` → per-row `list->m0x18(list, utf16)`).
10. **The ES9038 I²C answers only with the rails up** (post
    first stream); idle readbacks NACK (§16.7).
11. **Reg 7 packs three fields** — `[7:5]` filter_shape,
    `[2:1]` iir_bw, `[0]` the mute flip: preserve what you
    don't own. The kernel caves (IIRAPPLY/MERGE) fold only
    the iir bits with the stock volume discipline; the raw
    `es9038_test "7 N"` write is a full-byte write — avoid.
12. **Calling a method through an object slot: the dereference is
    not optional — and the compiler will not warn.**
    `(*(tr_vmethod_t)((char *)obj + off))(obj, arg)` casts the
    slot's *address* to a function pointer and calls it — `*f` on a
    function pointer is a no-op in C, so this jumps to the object's
    bytes and executes data as code (silent, instant death). The
    correct forms (all device-proven): read first —
    `tr_vmethod_t m = *(tr_vmethod_t *)((char *)obj + off);
    m(obj, arg);` — or deref inside the cast:
    `(*(tr_vmethod_t *)((char *)obj + off))(obj, arg);` /
    `((void (*)(void *)) * (void **)((char *)obj + 0x40))(obj);`.
    This exact bug shipped in the scale dialogs (8 sites) and
    crashed the player on row press (§29.6); it compiles cleanly
    and no runtime guard can catch a segfault. When writing slot
    calls, diff against the v12 idiom — and when reviewing, grep
    for the single-star call form `(\*(tr_vmethod_t)(`.
13. **Never guard a re-install by object identity when the framework
    rebuilds objects.** The play-settings screen's `on_create` runs
    on EVERY entry and backs out through activity exit — its adapter
    is freed and re-created at the same heap address, so
    `obj != cached_obj` is FALSE for a fresh, un-modified object and
    an identity check silently skips re-installing our hooks (§29.7:
    the PREV-wrap fell back to the stock 9 rows, sticky across
    re-entry). The correct guard verifies the INSTALLED STATE —
    "is our function still in the slot?" — and the installs must be
    idempotent (never wrap a slot onto itself, never re-capture an
    original from an already-hooked slot).

### 19.6 The recipes

- **Add a settings row** (the IIR recipe, §17): poke the
  adapter slots (count +1, label N), install the case entry
  via an asm stub into `my_click_table`, handle ENTER in the
  `+0x8c` tail (press, phase-gated), persist via a state file
  + a boot reapply through `es9038_test`, update the label via
  `orig_tv(child_view, 3, utf16, 1)`.
- **Add a submenu/picker** (the v12 recipe, §18): the case
  entry opens; swap the adapter slots; invalidate the row
  cache; poke the row bound for plain rows; wrap the router
  (skip ENTER/RETURN, return not-handled); counted-swallow the
  opening release; close = restore slots, restore the bound,
  re-clear the cache, scroll-then-select,
  `set_content_view(instance, instance+0x11c)`; restore the
  click table lazily at the next tail key.
- **Hook a key**: the router (`+0x5c` wrapper: inspect, skip,
  forward) for screen-level decisions; the `+0x8c` tail for
  row-level ones (the event words are at `+4`/`+8`).
- **Verify a register change**: `echo N > es9038_test` (a
  live read, printks `es9038_i2c_read  index:N,data:0xN` to
  dmesg - no zero padding, §29.12's correction); harvest with `dmesg | tail >> /data/mod/dpsmod.log`
  between marker lines (debug builds ship this in both
  workers).
- **Decompile more**: the reusable Ghidra project lives at
  `/tmp/opencode/ghidra_proj` (project `dpsl2`); the wave
  scripts `ExportCluster.java` + `ExportActivities*.java` in
  `/tmp/opencode/ghidra-scripts` model any targeted batch —
  `analyzeHeadless /tmp/opencode/ghidra_proj dpsl2 -process
  hiby_player.abiflags.elf -noanalysis -scriptPath …
  -postScript <Script>.java` (Ghidra 12.2 via
  `nix develop .#ghidra`; the launcher is
  `$GHIDRA/lib/ghidra/support/analyzeHeadless`). The exports
  land in `/tmp/opencode/decomp/` with per-wave manifests.

### 19.7 The file map

- `dps-l2/mod/libdpsmod/libdpsmod_trace.c` — the entire mod
  (patches, hooks, the picker, the IIR, the keymap include,
  `DPSMOD_FINAL`). `keymap.inc` — the read() wrapper.
- `dps-l2/mod/overlay/` — S92 (version reset/sysctl), S93
  (scrobbler), S95 (log mirror), `usr/bin/hiby_player.sh`
  (the preload + crash safety net).
- `dps-l2/mod/{patch_kernel_v13,repack_upt,build_v13}.py|sh`
  — the kernel patcher, the ISO replacer, the build driver.
- `dps-l2/analysis/V1.3/app/hiby_player.abiflags.elf` — the
  analysis copy (with the `.MIPS.abiflags` that Ghidra's MIPS
  lane needs; `scripts/add-mips-abiflags.py` makes fresh ones).
- `dps-l2/analysis/V1.3/app/decomp-cluster/` — the archived
  decompile exports; `/tmp/opencode/decomp/` — the live ones
  (per-wave manifests `00_manifest*.txt` index every function).
- `/tmp/opencode/ghidra_proj/` — the analyzed project;
  `/tmp/opencode/ghidra-scripts/` — the batch exporters.
- The report cross-references: §12 boot map; §15.5 the
  datasheet-verified register semantics; §16.6–16.7 the
  `es9038_test` instruments and the verified register table;
  §17 the IIR row campaign; §18 the picker campaign.
- On the card: `update_204.upt` (rename to `update.upt` to
  flash), `dpsmod/` the log mirror, `dpsmod/keymap.txt` the
  optional remap config.

Everything above was proven on-device across the v10–v12
campaigns: 40+ flash/test rounds, every mechanism named in
this section has a log line or a user confirmation behind it.

## 20. The companion FPGA — one GW1N-1, three gateware generations, and the clock-lane proof

The other first-order V1.1→V1.3 sound delta (§13.5) is the DAC's MCLK
generator. This section maps that machinery end to end — and corrects
the 2026-12-09 model that framed it as "HBC2500 → HBC3000 silicon
swap". The corrected model: **one Gowin GW1N-1 FPGA (§20.7), loaded
with a different configuration image and driven by a different
command protocol at V1.3** (§20.8, §20.11). The earlier "force the
2500 lane" proof experiment (§20.3–§20.6) is preserved below as
history — its negative result is now fully explained by this model.

### 20.0 Kallsyms extraction — the kernel's own symbol table, cracked

The stripped kernels carry compressed kallsyms; the layout, offsets,
symbol counts and the two parse traps (3 pad words before
`num_syms`; the decoded name's first character is the symbol-type
letter and must be dropped) are in **§4**. Tools:
`dps-l2/analysis/tools/kallsyms_extract.py` (self-locating,
token-index-validated), maps at
`dps-l2/analysis/V1.*/kernel/kallsyms.txt` (V1.1 17,538 / V1.2
17,544 / V1.3 17,541 symbols). Two further traps recorded for
posterity: the marker-scan once failed to an operator-precedence slip
(`~3 + 0x400` binds as `(-4)+1024` — an empty `range()`), and every
hand-counted `od -c` column offset cost a wrong xref target before
being re-derived from a known reference — the AGENTS.md "validate a
new mask on a known reference" rule applies to plain offsets too.
(The `lui+addiu` xref scanner had the mirror-image bug: its first
version missed every reference with low half ≥ 0x8000 through
sign-extension — also validated on a known reference before use.)

### 20.1 The HBC driver map (all kernels; kallsyms-verified)

The HBC is HiBy's clock/routing companion: the DAC's MCLK generator
and SPDIF handling, reprogrammed per sample rate. **Both name
families (`hbc2500_*`, `hbc3000_*`) exist in both kernels, and both
are live interfaces to the same chip** — V1.1's driver already
contains `Thbc3000_set_jtag_io` (`0x80352da0`) and
`Thbc3000_program_ram` (`0x80352dd0`; V1.2/V1.3:
`0x803531c0`/`0x803531f0`) and logs `hbc3000 id code:0x%x`. V1.3 kept
the old entry-point names (`hbc2500_set_samplerate`, `enable`,
`start/stop`, `disable`, `done`, `set_spdif_mode`) and swapped the
internals — the V1.2→V1.3 diff renames `thbc2500_probe/remove/init`
→ `thbc3000_*` and replaces `set_gpo`/`set_gpo_adv`/`set_pll` with
`set_gpo_v2`/`set_codec_type`/`set_signal_type`.

Core map (V1.3 addresses; V1.1 shifts by ~−0x640 in this cluster):

| function | addr (V1.3) | role |
|---|---|---|
| `thbc2500_port_init/done` | `0x80011da4`/`0x80011cf0` | pin ownership (port setup/teardown) |
| `thbc2500_hw_enable` | `0x80011d18` | **the pdata power callback**: GPIO 53 + GPIO 64; on: both 1, prints `HBC2500 power on.`; off: both 0 |
| `Thbc3000_set_jtag_io` | `0x803531c0` | JTAG pin config (TCK/TDI/TDO/TMS) |
| `Thbc3000_program_ram` | `0x803531f0` | **the firmware uploader**: JTAG op `0x11` reads the ID, compared against **`0x0900281b`** (GW1N-1, §20.7); JTAG op `0x13` reads the user-code register — V1.1/V1.2 expect **`0x1c8e`** (skip upload if it matches), V1.3 expects **`0xa66c`** and re-reads after upload to verify; uploads the kernel-resident 44,032-byte blob (172 pages × 256 B) bit-by-bit; returns −1 on mismatch, 0 on success |
| `thbc3000_spi_write` | `0x8035375c` | **12-bit** GPIO bit-bang writer (V1.1's `hbc2500_spi_write` @ `0x803530e8` is **9-bit**) — §20.11 |
| `Thbc2500_start/stop` | `0x803538dc`/`0x80353904` | `gpio(pdata+0x34, 1/0)` — the **CS framing** around each rate word (not a clock gate; the names are a red herring) |
| `Thbc2500_disable` | `0x8035392c` | pins low + power-down + state=0; prints `[HBC3K] hbc3000 disable` |
| `thbc3000_poweroff`/`_suspend` | `0x803539b0`/`0x803539e4` | print + `hbc2500_disable` (gated on state) |
| `Thbc2500_set_samplerate` | `0x80353a28` | **the unified rate entry** (name kept from V1.1; V1.1: `0x803534b4`): mode/table walk (§20.11), then `stop` → `spi_write(word)` → `start` |
| `Thbc2500_enable` | `0x80353c2c` | **the bring-up** (V1.1: `0x80353600`): if already enabled → `spi_write(0xC00)` refresh + `spi_write(last\|0x400)` + re-apply rate; else JTAG GPIOs up, power callback, 51 ms, **≤3 × program_ram** (power-cycling between attempts; V1.3 re-verifies the tag), then `spi_write(0xC00)`, `spi_write(0x400)`, re-run `set_samplerate(last)`, state=1; all-3-fail → power-down, clean return |
| `thbc3000_resume` | `0x80353e1c` | if state≠0 → `hbc2500_enable` (full re-upload) |
| `Thbc2500_set_spdif_mode` | `0x80353edc` | SPDIF routing (the one setter the machine driver actually uses — 6 call sites per version, always paired with `set_samplerate`) |
| `set_codec_type` / `set_signal_type` | `0x803538ac`/`0x803538c4` | **dead** — zero `jal` callers; the globals keep their static values (3 / 0) |

State block: `0x8058b840` pdata ptr; `0x8058b844` enabled byte; 
`0x8058b845` signal type; `0x8058b846` u16 "GPO word" cache (only
ever written by dead `set_gpo_v2`, so always 0); `0x8058b848` spdif
mode word.

**The runtime selection question is closed**: the kernel also carries
a function-pointer table in `.data` (V1.1 @`0x8042f5d0`, V1.3
@`0x8042f760`) that enumerates the whole op surface — and **nothing
in either image references it** (full delay-slot-aware `lui+addiu`
scan: zero hits; raw aligned-word scan: zero). It is a HiBy refactor
leftover / dead data. Dispatch is by direct `jal` throughout. And the
HBC *version* word is written only by `set_hbc_version`, whose only
caller is `hw_version_detect` (`0x805035e0`, board-init ops table,
**identical in form in both kernels — 2 differing words of 14, the
relocated `jal` target**), which calls it with the **constant 3000**
— no GPIO is read. The static `.data` defaults (V1.1 `0x9c4` = 2500
@`0x804f9a70`; V1.3 `0xbb8` = 3000 @`0x804f9a90`) are overwritten
before any audio path exists; the runtime value is 3000 in both, so
V1.1's `enable()` version gate (`0x80353690`) always takes the 3000
branch too.

Dead code (zero `jal` callers, both versions unless noted):
`set_gpo`, `set_gpo_adv`, `set_pll` (V1.1: 2-insn `return -1` stub),
`set_gpo_fun`; V1.3's `set_gpo_v2` (its string-compare target
`"IOL11A"` is a Gowin pad name that does not exist on a GW1N-1 —
§20.7), `set_codec_type`, `set_signal_type`; V1.1's `Thbc2500_start`
(V1.3's `start`/`stop` are called from `set_samplerate` — as CS
framing). `sa2k_*`: §20.12.

Audio chain (callers, kallsyms-labeled): `snd_hw_params`
(`0x80354ff8`) → `hbc2500_set_samplerate`; `snd_output_put`
(`0x80355b88`) → `hbc2500_enable` on **every** output branch (4
sites, no state guard) and `hbc2500_disable` on the un-route path;
`sa_spdif_snd_hw_params` (`0x80356054`) → `set_samplerate`;
`x30_shutdown` → `disable`.

### 20.2 The first-stream choreography (device log ↔ disasm)

From the device's `diag.log`, every step mapped:

```
34.8 [HBC3K] hbc2500_set_samplerate 44100   ← snd_hw_params
35.1 HBC2500 power on.                      ← hbc2500_enable: callback(1) = GPIO 53+64
35.3 [HBC3K] hbc3000_program_ram 0          ← attempt 1 of ≤3
35.3 hbc3000 id code:0x900281b              ← JTAG 0x11 read; the chip answers
35.5 user code ok:a66c                      ← firmware verified (a6/6c)
36.0 [HBC3K] hbc2500_set_samplerate 44100   ← enable's success re-apply
```

(The V1.1 boots in the corpus show the same dance under the legacy
names — `HBC2500 power on.`, `[HBC2500] hbc2500_set_samplerate
samplerate:44100 07 End` — same JTAG lane, same chip, image tag
`0x1c8e`.) There is **no "2500-only hardware" fallback**: if the
program attempts fail, the companion stays unprogrammed and powered
down — which is exactly the silence the §20.6 proof produced when the
ID check was forced to fail. The earlier reading ("on 2500-only
hardware the audio runs on the 2500 lane") described code for other
HiBy boards, not this one.

### 20.3 The proof patch (v13, `--hbc2500-proof`) — history

Design (Dec-11 round): force the 2500 lane by the driver's own error
path — the ID comparison never passes — plus one insurance patch
against the all-failed tail powering the rail down:

```
0x8035324c: 0x12020005 (beq s0,v0,+5) -> 0x00000000 (nop)
0x80353db8: 0x8c990008 (lw t9,8(a0))  -> 0x00004421 (move v0,zero)
0x80353dbc: 0x00002821 (move a1,zero)-> 0x00000000 (nop)
0x80353dc0: 0x03200008 (jr t9)        -> 0x03e00008 (jr ra; sp delay kept)
```

Build verified surgically: the patched vmlinux differs from the
previous mod kernel by exactly these 4 words; the patcher's ANCHORS
gained two layout checks (`0x80353d94: 0x1622000c`,
`0x80353dc4: 0x27bd0030`). Package `update.upt` md5 `f74629ff…`
(VER=43, base `update_2.upt`, harvester thread on).

### 20.4 The proof build (v13, VER=43) — history

Kernel: stock V1.3 + IIRAPPLY/MERGE + NOS + the 4 HBC words, uImage
md5 `2fd0f85c…` (prev `86a60706…`). Rootfs: the debug instrument back
on (`DPSMOD_FINAL 0`), VER=43; the boot `reapply` thread gained a
dmesg harvester (+56/+106/+156 s, greps `hbc|id code|user code|
samplerate` into `/data/mod/dpsmod.log` and mirrors to the card).
Expected on flash: `id code:0x900281b` + `id code error` ×3 (power
cycles between), NO `user code ok`, rail held up — then either audio
on "the 2500 lane" or silence. Both outcomes were called decisive.

### 20.5 What phase 2 (the "HBC Mode" row) was designed to need — history

If the proof had yielded audio: the 4 words become a cave consult —
a mode global (cave space, `0x803D5F10`-area free) pushed from the
existing `es9038_test` sysfs channel, read at the `0x8035324c`
branch: 0 = stock `beq`, 1 = force-fail, 2 = force-pass (the
user-code checks at `0x803533d8/0x803533e4` bypassed for a hard
force-3000, 2 more words — mapped and waiting). The UI row (row 10,
IIR recipe) cycles Auto → HBC 2500 → HBC 3000, persisted to
`/data/mod/hbc_mode`. §20.6 is what actually happened.

### 20.6 The proof on device — negative, and why (corrected root cause)

Flashed as `update.upt` (md5 `f74629ff…`, VER=43) and tested:

- **The patch behaved exactly as designed.** The captured dmesg:
  `id code:0x900281b` answered **all 3 attempts** (the chip is alive
  and never flakes), `id code error` ×3 with the stock power cycles
  between retries, **no** `user code ok` — and the final
  `HBC2500 power on.` at 34.30 s is the last line: the insurance
  patch held the companion rail up, as intended.
- **No audio.** The player UI entered play mode but the progress
  stayed 00:00 (the decode thread blocked on an ALSA buffer nothing
  drains — no system audio clock); a DSD attempt wedged the player
  (frozen position polls, no kernel signature; forced power-off).
- **Root cause, corrected by the §20.7 model:** there is no separate
  "2500" to fall back to. The board has **one** GW1N-1, and the
  pdata pins that the low-text `hbc2500_port_*` helpers request
  (GPIO 53/64 power rails, §20.1) plus the `GPIO_HBC3000_PIN_*`
  SPI/JTAG pins (§21.2) all belong to that one chip. Forcing the ID
  check to fail leaves it **powered but unprogrammed** — no
  configuration image, no MCLK, silence by design. The 2026-12-09
  reading ("the 3000 sits series in the MCLK path; port the V1.1
  driver's own register protocol into a cave") had the right
  instinct but the wrong topology: V1.1's "register protocol" *is*
  the same GW1N's 9-bit word protocol + `0x1c8e` image. Making
  V1.3 drive the V1.1 clock chain therefore means the **image +
  driver-cluster transplant** — exactly experiment **C** of §24.4,
  which stays deferred behind the A/B images.
- **Revert staged:** the card's `update.upt` was restored to the
  2.0.4 production image (md5 `ac37892d…`); the next power-cycle
  re-flashes it.

### 20.7 The companion silicon, identified: Gowin GW1N-1

| evidence | result |
|---|---|
| JTAG IDCODE read by the kernel's `program_ram` (op `0x11`), printed `hbc3000 id code:0x%x` — live on this unit | `0x0900281B` |
| apicula `_chip_id` (via openFPGALoader `fsparser.cpp`) | `0x0900281B` = **GW1N-1** |
| both bitstreams decode cleanly with apicula's `GW1N-1` chipdb (274 frames × 152 content bytes; 274/274 frame CRCs validate; die 11×20 tiles; rPLL site R1C18) | corroborates GW1N-1 |

Excluded by IDCODE: GW1NZ-1 `0x0100681B`, GW1N-2 `0x0120681B`,
GW1N-4 `0x0100381B`, GW1NS-4 `0x0100981B`, GW1N-9 `0x1100581B`.
apicula's `doc/device_grouping.md` shows `GW1N-1.fse` and
`GW1NR-1.fse` are byte-identical (same device descriptor), so the
bitstream alone cannot distinguish GW1N-1 from GW1NR-1 (the "R" is
the same die with wire-bonded SDRAM).

**Package: almost certainly QFN32.** apicula's `.cst` output gives
the exact die IO sites each gateware version uses — V1.1 18 sites,
V1.3 the same 21 minus three spares (`IOT10A/B IOT11A IOR2A/B IOR5A/B
IOR6F/G/H IOR7A/B IOL6C IOL7B IOL10A/B IOB11A/B` + V1.3's
`IOR4A IOB16A IOL7A`). Against apicula's five GW1N-1 package
pinouts, QFN32 (26 IO) fits with 5 spare; QFN48/LQFP100/WLCSP30 are
missing sites; LQFP144 fits but would be absurd (21 of 117 IO used).
The owner's teardown reads the top mark as **`HIBY MUSIC HBC3000-1
AP226622027`** — a HiBy customer label on a Gowin die (the
conclusion rests on IDCODE + bitstream decode, not the teardown).
Likely full part number: `GW1N-LV1QN32C6/I5`-class (voltage/speed
grade are not in the bitstream).

**Do not trust two names in the binary:** the V1.1 symbol
`gw1n4_set_done_pin.part.0` (sets the DONE GPIO) and V1.3's dead
`set_gpo_v2` string `"IOL11A"` — there is no `IOL11` site on a
GW1N-1 (left side is IOL2…IOL10). Both are cross-product /
reference-design leftovers, expected in a shared HiBy `x30` image.
For any bitstream work, the parser is apicula (`-d GW1N-1`,
`GW1N-1.msgpack.xz`); the datasheet is Gowin's "GW1N series of FPGA
Products"; `nextpnr-himbaechel` has a GW1N-1 target for the reverse
direction; `openFPGALoader` can identify/program the part.

### 20.8 The three configuration images (bitstreams)

Each kernel embeds exactly one 44,032-byte (172 × 256 B) blob —
`"GW1N"` magic, Gowin `.fs`-format command stream:

| | blob vaddr / file off | md5 (44,032 B) | USERCODE tag |
|---|---|---|---|
| V1.1 | `0x804eee70` / `0x4dee70` | `3e1c9453dfc2a2e6dd402b4d3ef7130f` | `0x1c8e` |
| V1.2 | `0x804eee90` / `0x4dee90` | `3e1c9453dfc2a2e6dd402b4d3ef7130f` | `0x1c8e` |
| V1.3 | `0x804eee90` / `0x4dee90` | `9d73a4c04e792dbb9d07512110bbcc5e` | `0xa66c` |

**V1.2's image is byte-identical to V1.1's** (0 of 44,032 bytes
differ — an early reading of a 9,189-byte delta was an extraction
bug; the pointer decode is `lui v0,0x804f` + `addiu v0,v0,-0x1170` →
`0x804eee90` in V1.2/V1.3, `…-0x1190` → `0x804eee70` in V1.1). The
kernel-side expected user code and the image's embedded `0x0a`
USERCODE record agree in every version.

Container structure (identical command sequence in both, byte-level
differences noted): `"GW1N"` · preamble (V1.1: `1c 8e ff ff` — 2
bytes that happen to equal its USERCODE, early-vendor format; V1.3:
20 × `ff`) · sync `ff ff a5 c3` · IDCODE check
`06 00 00 00 09 00 28 1b` · options `10 …` (loading-rate byte:
V1.1 `00 78`, V1.3 `00 00`) · compress keys `51 …` (uncompressed) ·
`0b` · SPI-address `d2` · `12` · **load-config `3b 80 01 12` = 274
frames**, each exactly 160 B (152 B data + 2 B CRC-16/ARC + 6 × FF)
· 18 × FF + end-CRC `34 73` · **set-USERCODE `0a 00 00 00 00 00
<tag>`** · `08` · FF pad to 172 × 256 B. All 274 frame CRCs validate
in both images (`gowin_fs_diff.py`).

**V1.1 vs V1.3, frame-aligned** (the V1.3 header is 0x12 bytes
longer, so naive byte diffs overcount — 10,220 raw bytes differ):
config-frame content **10,282 bits / 333,184 = 3.09%** differ
(5,378 of 41,648 data bytes; 235 of 274 frames touched, 39 frames
completely identical); headers identical except the preamble and the
options byte; tails identical except the USERCODE tag. Neither image
contains "slot" commands (`0x6a`/`0x6b`) — but that does **not** mean
"no PLL": on GW1N-1 the rPLL's fuses live in the main grid, and
apicula decodes a fully configured rPLL in the V1.3 image (§20.9).
V1.1/V1.2 configure no PLL at all.

So the entire clock-chain change (image + protocol + tables) is a
single **V1.2→V1.3 step** — exactly the firmware step where the
owner reports the sound degrading.

### 20.9 Gateware decode (apicula netlists, bitstream-corrected)

Method: blob → `.fs` (`gowin_fs_diff.py`, header split validated
against the stored CRC-16/ARC) → `python3 -m apicula.gowin_unpack -d
GW1N-1`; netlists at `dps-l2/analysis/V1.*/kernel/hbc3000.v`
(17,885 vs 50,487 lines). The raw netlist counts are:

| | V1.1 (= V1.2) | V1.3 |
|---|---|---|
| DFFs (all variants) | 174 | 600 |
| LUT4 / LUT2 | 42 / 1 | 319 / 47 |
| ALU | 7 | 15 |
| MUX2 (routing) | 232 | 800 |
| rPLL | **0** | **1 (`PLL_0` @ R1C18)** |

V1.3 is a ~3.4× larger sequential design — a redesign, not a tweak.
The corrected simulation model (including synthetic clock/reset
registers, decoded routing and polarity repairs) has 19,252 gates /
601 DFFs for V1.3 and 7,280 gates / 175 DFFs for V1.1.

Three apicula recovery defects had to be corrected against the
bitstream/vendor library before gate-level statements were valid:

1. **Slice CE/LSR polarity.** Apicula's `parse_attrvals()` keys rows
   by shared FSE fuses, so `CEMUX_1='0'` aliases `CEMUX_CE='INV'` and
   `LSR_MUX_1='0'` aliases `LSR_MUX_LSR='INV'`. Vendor `libgowin.so`
   (`fusegenMem::setClsCemux` @0x30b57ca, `setClsLsrmux` @0x30b635e)
   gives the intended polarity. The correction must be scanned across
   **all slice-bearing chipdb tile types (12/13/14)**, not just type 12:
   row-7 tiles are types 13/14 and carry the counter/DSD banks.
2. **V1.3 ALU semantics.** All **15** named V1.3 `ALU` primitives are
   bitstream-decoded Gowin hadders (LUT4 init `0xf000`, LUT2 G init
   `0x0`, physical C=1; `P=D`, `G=0`, `SUM=D⊕CIN`, `COUT=D&CIN`).
   Apicula emits mode 0 with a bogus `I0=B` local alias; all 15 are
   repaired to `I0=0, I1=D`. V1.1's one mode-0 ALU (`R5C12_ALU_0`)
   has LUT4 init `0x606a` and is a genuine mode-0 ALU, not a hadder;
   it is not repaired.
3. **Clock routing.** Apicula `clock_pips` GT00/GT10 source labels are
   unreliable; physical taps/DCS selects/longwire edges are decoded
   from the bitstream. Longwire activation fuses are active-low;
   `UNK154..UNK169` are virtual clock-source IDs from historical Gowin
   `UfbIns`, not wirenames. `DLLDLY` is modeled as a frequency-preserving
   path in the harness (phase/delay not decoded); `prim_sim.v` DFF
   INIT defaults are seeded in the canonical runs.

**Slice CE/LSR and reset polarity (the old "frozen f7" blocker):**

- **CE=INV banks.**
  - V1.3: 3 banks (`R4C15 CLS1`, `R4C16 CLS0/1`) affect 6 DFFs
    (`R4C15_DFFE_2/3`, `R4C16_DFFE_0..3`); effective CE is
    `~R3C17_Q1`, where `R3C17_Q1` is the `f7==4` bypass detector.
  - V1.1: 5 banks (`R4C11 CLS1/2`, `R4C12 CLS1`, `R4C19 CLS0`,
    `R5C13 CLS1`) affect 10 shift/control DFFs; effective shift CE is
    `~CS`.
- **LSR=INV banks** (all SR nets driven from `LB11`):
  - V1.3: **90 banks** on 41 tiles (70 ttyp12 + 9 ttyp13 + 11 ttyp14),
    95 inserted SR-inverter LUTs. Critical row-7 banks include
    `R7C12 CLS1/2`, `R7C13 CLS0/2`, `R7C14 CLS0/1/2`, plus
    `R7C5..R7C10` type-14 banks. Missing them held the main counter in
    preset after reset and produced the false narrow `R7C14_Q4` strobe.
  - V1.1: **5 banks** on 4 tiles (1 ttyp12 + 3 ttyp13 + 1 ttyp14),
    8 inserted SR-inverter LUTs, including `R7C10 CLS0` (ttyp14),
    `R7C11 CLS0/1` and `R7C12 CLS0` (ttyp13), plus `R4C10 CLS0`.
    Missing row-7 banks made the old V1.1 "DSD dormant" retraction an
    artifact.
- **Reset polarity and startup.** `R5C20_IA=0` asserts reset and `1`
  releases it. With the corrected LSR inversion: `R5C20_F0` (sampled
  on PCLKB1) rises at t≈105, `R5C18_Q0`/raw `LB11` rises at t≈113,
  the inverted slice SR releases at t≈113, and `R4C15_Q4` rises at
  the first `LB01` edge (t≈130). This matches the V1.3 firmware
  choreography: `stop()` writes RESET GPIO(+0x34)=0 before the SPI
  frame and `start()` writes 1 after. `R5C20_IA` is the reset/control
  input in both images, **not** the rPLL reference.

**The rPLL — V1.3 only** (defparams in the netlist; verified against
apicula's own formulas — `gowin_pll.py:283-286`, enforced in
`gowin_pack.py:2477-2483`):

```
rPLL PLL_0:  IDIV_SEL=0 (÷1 in), FBDIV_SEL=1 (×2 fb), ODIV_SEL=8,
             DYN_SDIV_SEL=2, DUTYDA_SEL="1000", DEVICE="GW1N-1"
  CLKOUT = FCLKIN·(FBDIV_SEL+1)/(IDIV_SEL+1) = 2×FCLKIN
  VCO    = FCLKIN·(FBDIV_SEL+1)·ODIV_SEL/(IDIV_SEL+1) = 16×FCLKIN
```

The reference is **PCLKB1**, not `R5C20_A`: `R11C11_IA → IBUF →
DLLDLY → SPINE25/tap c17 → rPLL`. The netlist ties `CLKFB=VCC`,
`RESET=VSS`, and drives `RESET_P` from `R7C15_F2` (a LUT, not a
constant), so the old "never reset" shortcut is not asserted. The
`CLKOUTD`, `CLKOUTP` and `CLKOUTD3` outputs have no fabric consumers
in the decoded netlist. `CLKOUT` reaches the fabric through the
SPINE30 DCS path → `R8C15_LUT4_7.I3` → `R8C15_F7` input of the
`R8C15_OF6` mux, and is selected to `R2C20_OA` only for the `e6=3`
word case. **The rPLL output is not in the `F6` main-divider path.**
The old claim that the rPLL "synthesizes on-chip the doubled clock
V1.1 received from off-chip" is withdrawn: the netlist does not
identify the absolute frequency/source of `R11C11_IA`.

**Pin/pad set correction.** Both images use the same core input set
and command pads, but the rPLL reference claim for `R5C20_A` was
wrong. `R5C20_IA` is the reset/control input in both versions; the
PCLKB1 input is `R11C11_IA`. Netlist pad-direction delta: V1.3 adds
`OBUF` outputs at `R7C1_A`, `R11C16_A` and `R4C20_A`; converts
`R10C1_A/B` to IOBUFs `R10C1_IOA/IOB` and `R1C10_B` to `R1C10_IOB`;
keeps `R6C1_C`/`R6C20_F/G/H` as the command IOBUFs and
`R6C20_IOG/IOH` as additional bidirectional pads. Pin-to-pad
mapping/physical board wiring is still outside the netlist.

### 20.10 The clock laws — gate-validated dividers and board-level unknowns

Methods note (this subsection's credibility rests on it): the original
hand-decoded LUT INITs were superseded by a purpose-built event
simulator over the netlists (`dps-l2/analysis/tools/hbc_netlist.py`,
`hbc_sim.py`), now with the bitstream/vendor corrections of §20.9:
directional `WIRE` assigns, bitstream-decoded clock taps/DCS/longwaves,
active-low reset, all-slice-tile `CE/LSR` inversion, all-15 V1.3 hadder
repairs, and DFF INIT seeding. The canonical results are in
`docs/fpga_research.md` (uncommitted lab notebook). The old
`hbc_run.py` / `hbc_run13.py` runners are stale and non-authoritative.

Notation: **PCLKB1** is the gate-internal clock arriving from
`R11C11_IA → IBUF → DLLDLY → SPINE25/tap c17`; canonical ticks use
`T_PCLKB1 = 8`. Ratios below are relative to PCLKB1. The absolute
physical frequency/source of `R11C11_IA` is a board-level unknown.

#### 20.10.1 The V1.1 word register and bit roles

The 9-bit SSPI word lands in an 8-stage shift register (bit 8 is
sacrificial — never set in any table). Word bits:

| bit | role | evidence |
|---|---|---|
| 0–3 | divisor code (`'a' = PCLKB1/(2·(code+1))`) | feeds the R5C11 divider comparator |
| 4 | lane/control bit (spdif path, §20.11); 0 in all stock codec words | firmware table bit |
| 5 | 16×-rate lane (705.6/768k) | switches `R10C1_OB`/`R1C10_OB` mux from `'a'` to PCLKB1 |
| 6 | 48k-family flag | output pads only (`R11C11_OB`=b6 / `R7C20_OB`=~b6) |
| 7 | DSD | selects DSD clock branch / pad enables (see §20.10.3) |

#### 20.10.2 The V1.1 divider — validated law

The `R5C11` counter bank is **negedge-clocked by PCLKB1** (the same
`R11C11_IA → IBUF → DLLDLY → SPINE25` tap, not a separate GT00
source). Its CE is a plain 4-bit equality comparator on the code bits;
the T-FF `'a'` (`R5C11_Q4`) toggles once per counter wrap:

```
'a' = PCLKB1 / (2·(code+1))
T_a = 2·(code+1)·T_PCLKB1
```

Canonical simulation across all 16 codec words (PCLKB1 period 8):
`code=7 → T_a=128`, `code=3 → 64`, `code=1 → 32`, `code=0 → 16`,
`code=11 → 192`, `code=5 → 96` ticks. The gateware therefore fixes
the **PCLKB1-relative** law only. The old absolute statement
`MCLK = crystal/(code+1) = 128·fs` assumed what physically drives
`R11C11_IA` (and an off-chip ×2 source); it is not a gate-validated
absolute frequency. If the board's `R11C11_IA` is later measured to
be twice a family crystal, the familiar 128·fs arithmetic follows as
a board-level consequence, not a netlist fact. No separate GT00
input exists in the decoded V1.1 clock tree.

#### 20.10.3 V1.1 per-rate pad behavior, restored DSD clocks, and the passthrough pads

Canonical per-rate results for all 16 codec words:

- **PCM pads:** `R10C1_OB` and `R1C10_OB` both equal `'a'` for b5=0;
  with b5=1 (705.6k/768k) both switch to PCLKB1 (period 8; for code 0
  this is 2×`'a'`). `R10C1_OA` and `R1C10_OA` both equal `'a'`/64
  (period `64·T_a`). `R2C20_OA = PCLKB1` (period 8).
  `R11C11_OB=b6`, `R7C20_OB=~b6`.
- **External-clock router pads:** `R6C1_IOC` is an IOBUF driving
  `R7C1_IB` gated by control state (`R6C1_A2 = LUT4_cc00(R7C1_IB,
  R4C11_Q3)`; static 0 with `R7C1_IB=0`). `R1C11_OA` selects between
  `R7C20_IA` and `R7C1_IB` paths (`R1C11_A0 = R4C12_Q2 ?
  LUT4_ee22(R7C20_IA,R7C10_Q0,R7C20_F0) :
  LUT4_0a0a(R7C1_IB,R4C11_Q3)`); with both input pads low in the
  canonical stock stimulus it is static 0. An externally generated
  clock can enter/exit here, but it is not the divider's own clock.

**DSD behavior restored (the old "DSD retraction" is withdrawn):**
the earlier claim that the DSD/DCK machinery was dormant/undriven was
an artifact of omitting the row-7 LSR-inverted banks and the active-low
reset. With all 5 LSR-inverted banks corrected:

| word | DSD | `R10C1_OB` | `R1C10_OB = R7C10_Q0` | `R6C20_IOG` | `R6C20_IOH = R7C11_Q3` |
|---|---|---|---|---|---|
| `0x080` | DSD64 | static high (DC) | period 128 ticks = PCLKB1/16 | period 64 = PCLKB1/8 | period 1024 = PCLKB1/128 |
| `0x081` | DSD128 | static high | period 64 = PCLKB1/8 | period 32 = PCLKB1/4 | period 512 = PCLKB1/64 |
| `0x0A0` | DSD256 | static high | period 32 = PCLKB1/4 | period 16 = PCLKB1/2 | period 256 = PCLKB1/32 |
| `0x0A1` | DSD512 | static high | period 16 = PCLKB1/2 | period 8 = PCLKB1/1 | period 128 = PCLKB1/16 |

`R6C20_IOG` toggles at twice the frequency of `R1C10_OB`; `R6C20_IOH`
period is 8× `R1C10_OB` period. During DSD `R10C1_OA`/`R1C10_OA` are
static 0, `R2C20_OA` remains PCLKB1, and `R11C11_OB`/`R7C20_OB` =
b6/~b6 (`0/1` for stock DSD words). `R4C10_Q0` toggles at the
`R7C10_Q0` period; `R4C10_Q1` is static except DSD512 observed 1.
Periods are unchanged between `dff_init=True/False`; only static
phase/levels can differ.

The physical board endpoint of `R10C1_OB`/`R1C10_OB` as the
ES9038PRO MCLK is still a board-level unknown; these are clock-output
candidates, not a netlist proof of which pad reaches the DAC.

#### 20.10.4 V1.3: the rPLL, the new word, gate-validated divider and pads

V1.3's 12-bit word (fields decoded from the sender at
`0x80353bc4..0x80353bf8` and verified against the capture chain):
`[2:0]` lane/mode base, `[6:3]` **f7 divisor code**, `[8:7]` **e6
output-config bits** (`b7=e6[0]`, `b8=e6[1]`), `[9]` **b9/e5
48k-family flag**, `[11:10]` block-capture control. Active table A
(`codec_type=3`, `signal_type=0`, `0x8041e204`) stock words:

| rate | word | b9 | f7 | e6 | F6 ratio (PCLKB1-relative) |
|---|---|---|---|---|---|
| 44.1k | `0x09D` | 0 | 3 | 1 | PCLKB1/16 |
| 48k | `0x29D` | 1 | 3 | 1 | PCLKB1/16 |
| 88.2k | `0x00D` | 0 | 1 | 0 | PCLKB1/8 |
| 96k | `0x20D` | 1 | 1 | 0 | PCLKB1/8 |
| 176.4k | `0x185` | 0 | 0 | 3 | PCLKB1/4 |
| 192k | `0x385` | 1 | 0 | 3 | PCLKB1/4 |
| 352.8k | `0x1A5` | 0 | 4 | 3 | PCLKB1/2 (f7=4 bypass) |
| 384k | `0x3A5` | 1 | 4 | 3 | PCLKB1/2 (f7=4 bypass) |
| 32k | `0x2AD` | 1 | 5 | 1 | PCLKB1/24 |
| 64k | `0x215` | 1 | 2 | 0 | PCLKB1/12 |
| DSD64 | `0x08F` | 0 | 1 | 1 | PCLKB1/8 |
| DSD128 | `0x007` | 0 | 0 | 0 | PCLKB1/4 |
| DSD256 | `0x1A7` | 0 | 4 | 3 | PCLKB1/2 (f7=4 bypass) |

The 12-stage shift chain is clocked on `R5C20_IB`; `R2C20_IB` rising
edge latches: b0→`R7C17_Q1`, b1→`R3C13_Q0` (DSD flag),
b2→`R5C15_Q3`, b3→`R3C16_Q4`, b4→`R3C17_Q2`, b5→`R4C17_Q0`,
b6→`R4C16_Q4`, b7→`R7C16_Q2`, b8→`R8C15_Q3`, b9→`R8C15_Q2`.
`stop()=RESET 0 → spi_write(word) → start()=RESET 1` is the firmware
choreography (§20.11).

**Capture/FSM equations:**

- `R3C17_Q1 = (f7==4)` (`f7==4` bypass detector).
- `R4C16_F3 = F7 | F6 | (Q2 xor Q4)` (general form; after startup
  with Q2=Q4=0 this reduces to the earlier b3|b4|b6 view).
- `R4C15_F5 = ~R3C17_Q1 & ~R4C16_F3`; effective CE of the six
  CE-inverted prescaler DFFs is `~R3C17_Q1`.
- `R4C15_Q0` is DFFNPE on negedge LB01, `D=~Q0`, `CE=F5`, async
  PRESET=LB11 (inverted); `R4C15_Q4` is DFFNCE D=1, CE=1,
  CLEAR=LB11 (inverted), and becomes 1 after reset.
- `R4C15_LUT4_6` exact: `~Q4 ? 1 : (LB01 ? (Q1|Q0) : (~Q1 & Q0))`;
  after Q4=1: `F6=Q0` for f7≠4, `F6=LB01` for f7=4.
- `R3C13_LUT4_2.F = F6 & ~R3C13_Q0` = main clock `TRBDCLK0`; PCM
  Q0=0 passes F6, DSD Q0=1 stops the main clock.
- `R4C17_LUT4_6.F = b1 & ~F6` = DSD branch `BRBDCLK0`.

**Corrected divider law** (PCLKB1 period 8; LB01 = PCLKB1/2, period
16): `T_F6 = T_LB01` for f7=4, otherwise
`T_F6 = 2·(f7+1)·T_LB01 = 4·(f7+1)·T_PCLKB1`; equivalently

```
F6 = PCLKB1/2             (f7=4)
F6 = PCLKB1/(4·(f7+1))    (f7≠4)
```

Canonical stock simulation (`canon13.json/txt`, all 13 words):
`R4C15_F6` and `R3C13_F2` periods are 192 (32k f7=5), 128 (44.1/48
f7=3), 96 (64k f7=2), 64 (88.2/96/DSD64 f7=1), 32 (176.4/192/DSD128
f7=0), 16 (352.8/384/DSD256 f7=4) ticks, 50% duty in PCM. The old
table-pinned V1.3 `256·fs` / `crystal/(f7+1)` law was not
gate-validated and is withdrawn; the corrected gateware law is
PCLKB1-relative.

**Main machine and DSD gating:** the main domain (156 DFFs, 142 live
after full startup) starts once completion latch `R8C13_Q0` asserts
(~t=4067 for 32k). In PCM, `R7C14_Q4 = 64·T_F6`; the six-bit high
counter (`R7C12_Q2..Q5`, `R7C13_Q0/Q1`) and low counter
(`R7C14_Q0..Q4`) divide as a binary chain from the main clock. In DSD
the main clock `F6 & ~R3C13_Q0` stops, `R8C13_Q0` remains 0 and the
main machine stays frozen; the DSD branch (`R5C15_Q0` period
`2·T_F6`, `R5C17_Q5` period `16·T_F6`) runs separately.

**Corrected V1.3 pad/OEN map** (canonical full-window results; OEN
active high = Hi-Z):

| pad | data source | PCM | DSD | OEN |
|---|---|---|---|---|
| `R10C1_IOA` | `R7C14_Q4` | `64·T_F6` slow aux | Hi-Z | `R4C15_F1`=`b1` |
| `R10C1_IOB` | `R4C15_F6` | `T_F6` (main-divider clock) | Hi-Z | same (`b1`) |
| `R1C10_IOB` | `R3C13_F3` | equals `F6` (same period/edges) | equals `R5C15_Q0` (`2·T_F6`) | `R3C13_F1=0` observed (driven) |
| `R1C10_OA` | `R1C10_A0` | slow `64·T_F6` (phase = `R7C13_Q1` in checked cases; pad LUT depends on `R8C13_Q0`/`R7C13_Q1`) | static 0 | driven |
| `R6C20_IOG` | `R4C15_F3=~F6` | Hi-Z | driven, period `T_F6` | `R4C19_Q3=~b1` |
| `R6C20_IOH` | `R5C17_Q5` | Hi-Z | driven, period `16·T_F6` | `R4C19_Q2=~b1` |
| `R2C20_OA` | `R5C15_F2=R8C15_OF6` | e6=0: LB01 (PCLKB1/2); e6=1: `R8C15_Q0` (PCLKB1/4); e6=3: rPLL CLKOUT (`2·PCLKB1` in harness); e6=2 (not stock): `R8C16_Q0` branch | same mux | driven |
| `R11C11_OB` | `R8C15_Q2` | `b9` | `b9` | driven |
| `R7C20_OB` | `R7C15_Q0` | `~b9` | `~b9` | driven |
| `R7C1_OA` | `R4C19_Q0` | 1 for all stock words | 1 for all stock words | driven |
| `R6C1_IOC` | `R6C1_A2` | 1 observed with `R7C1_IB=0` (depends on `R7C1_IB`) | same | driven |
| `R4C20_OA` | `R7C16_F4` | 0 observed | 0 observed | driven |
| `R1C11_OA` | `R7C16_F7` | 0 observed | 0 observed | driven |
| `R11C16_OA` | `R8C16_F1` | 0 observed | 0 observed | driven |

In particular, **`R10C1_IOA` is not MCLK**: it is the slow
`64·T_F6` auxiliary in PCM and Hi-Z in DSD. `R10C1_IOB` is the
main-divider clock candidate (PCM only); `R1C10_IOB` is another
active clock output in both modes; `R2C20_OA` carries the `e6` mux
output and reaches the rPLL only in the `e6=3` configuration. The old
claim `R7C1_OA = live word bit 0` is corrected: it is `R4C19_Q0`,
observed 1 for all stock words.

**Table E / expB1 counterfactuals** (`canon13_cf.json/txt`): the
firmware's internal table E PCM words use larger f7 codes (for
example 32k f7=11, 44.1/48 f7=7, 64k f7=5, 88.2/96 f7=3,
176.4/192 f7=1, 352.8/384 f7=0), doubling `T_F6` relative to stock:
384 (32k), 256 (44.1/48), 192 (64k), 128 (88.2/96), 64 (176.4/192),
32 (352.8/384) ticks. The expB1 patch (PCM e7 fields only) produces
the same doubled `T_F6` periods while DSD words stay stock
(64/32/16 ticks). This matches the observed expB1 half-speed playback
and shows the f7 divider output paces the chain; it does not by itself
establish an absolute 128fs/256fs label.

#### 20.10.5 What this means for the sound question

Gate-validated clock-path facts:

1. **Same PCLKB1-relative divider ratio on stock PCM.** V1.1 code and
   V1.3 f7 correspond as `code = 2·f7+1` for f7=0,1,2,3,5
   (f7=4 ↔ code 0 bypass). Thus V1.1
   `'a' = PCLKB1/(2·(code+1))` and V1.3
   `F6 = PCLKB1/(4·(f7+1))` (or PCLKB1/2 for f7=4) are **equal in
   PCLKB1-relative frequency at every stock PCM rate** (44.1/48,
   88.2/96, 176.4/192, 352.8/384, 32k, 64k). The old uniform V1.3
   "256·fs vs V1.1 128·fs" claim is therefore withdrawn as a
   gate-validated fact; both versions' divider gates have the same
   ratio to the clock entering at `R11C11_IA`.
2. **The rPLL is not in the F6 divider path.** V1.3's rPLL output is
   selected only to `R2C20_OA` for the `e6=3` word case; it does not
   feed `F6`. `R10C1_IOA` is a slow auxiliary, not MCLK. V1.3 adds
   an active DSD branch (`R1C10_IOB`/`R6C20_IOG`/`R6C20_IOH`) and a
   changed pad set, while both generations remain integer dividers
   (no fractional spur generation in the gateware).
3. **Board-level endpoint is required before claiming audio MCLK.**
   The netlist does not say which of `R10C1_IOB`, `R1C10_IOB`, or
   `R2C20_OA` physically reaches the ES9038PRO MCLK pin, nor what
   drives `R11C11_IA` (crystal vs 2× oscillator vs board mux), nor the
   DLLDLY phase setting, nor rPLL jitter/scope behavior, nor the board
   use of the DSD/aux pads and reset mapping. Consequently:
   - if the audio MCLK endpoint is the PCM divider output
     (`R10C1_IOB` or `R1C10_IOB`), both versions are direct PCLKB1
     divider paths and the rPLL is not in the MCLK path;
   - if the endpoint is `R2C20_OA`, the rPLL is selected only for the
     `e6=3` words (176.4/192, 352.8/384, DSD256), not uniformly for
     every rate;
   - no claim that V1.3's audio clock is uniformly "rPLL-synthesized"
     or has a uniform different fs ratio can be made from the
     gateware alone.

The device-test observations (§24.7–§24.9) remain the listening
record, but their causal attribution is qualified by these
board-level unknowns. In particular, expB1's half-speed result is
consistent with the gate-validated doubling of `T_F6` in table E/expB1
and confirms that the f7 divider output paces the whole chain (the
M-IF effect); attributing the V1.3 harshness specifically to rPLL
phase noise or to a uniform fs-ratio change requires the actual board
MCLK endpoint and a scope/jitter measurement. The pad-level routing
also changed (V1.3 adds IOBUFs and extra outputs; V1.1's external
passthrough pads are not preserved identically), so V1.3 generates
where V1.1 also routed external clocks.

#### 20.10.6 Reproduction

The canonical corrected harness lives in the uncommitted lab notebook
(`docs/fpga_research.md`) and `/tmp/opencode/`:

```sh
# scan all slice-bearing chipdb tile types (12/13/14) for CE/LSR inversion
nix develop --accept-flake-config /tmp/opencode/dpsl2-hbc/apycula-dev \
  -c python3 /tmp/opencode/scan_banks_all.py
python3 /tmp/opencode/canon13.py       # V1.3 13 stock words
python3 /tmp/opencode/canon13_cf.py    # V1.3 table E / expB1
python3 /tmp/opencode/canon11.py       # V1.1 16 codec words
```

`dps-l2/analysis/tools/hbc_run.py` and `hbc_run13.py` are retained as
historical scripts but are **not** authoritative after the
CE/LSR/all-ALU/bitstream-routing corrections.

### 20.11 The command protocols (both generations, fully decoded)

**V1.1 & V1.2** (`hbc2500_set_samplerate` @ `0x803534b4` /
`0x803538d4`): 12-byte table entries, **9-bit SPI words**
(`hbc2500_spi_write` @ `0x803530e8`: loop count 9, bit test
`andi 0x100`, `__ndelay(10)` per edge, MSB-first on pdata pins
+0x30/+0x2c/+0x28 data/clock/CS, pdata global `0x8058b840`). Two
tables selected by the spdif-mode word at `0x8058b848`: codec 16
entries @`0x8041e200`, spdif 9 entries @`0x8041e194` (both
verified):

| rate → | 32k | 44.1k | 48k | 64k | 88.2k | 96k | 176.4k | 192k | 352.8k | 384k | 705.6k | 768k | DSD64 | DSD128 | DSD256 | DSD512 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| codec word | `04B` | `007` | `047` | `045` | `003` | `043` | `001` | `041` | `000` | `040` | `020` | `060` | `080` | `081` | `0A0` | `0A1` |
| spdif word | `055` | `013` | `053` | — | `011` | `051` | `010` | `050` | `030` | `070` | — | — | — | — | — | — |

Word = `e[4]<<8 | e[5]<<7 | e[6]<<6 | e[7]<<5 | e[8]<<4 | e[9]`;
sequence: GPIO(CS) → `__udelay(1000)` → `spi_write(word)` → GPIO;
print `[HBC2500] %s samplerate:%d %02x End`. **V1.2's tables and
words are identical to V1.1's** — V1.1 and V1.2 drive the FPGA with
the same image and the same commands; their clock chains are
indistinguishable.

**V1.3** (`hbc2500_set_samplerate` @ `0x80353a28`): 8-byte entries
`{u32 rate; u8 e4,e5,e6,e7}` (loop stride `addiu v1,v1,8`
@`0x80353bc0`), **12-bit SPI words** (`hbc3000_spi_write`
@`0x8035375c`: loop count 12, `andi 0x800`, `__udelay(1000)` per
edge). A 6-way jump table (`0x8041e1a0`, index = codec_type−1)
selects one of seven 13-entry tables; a spdif-flag global
(`0x8058b848`) flips to the 11-entry spdif table. Word =
`mode | (e7&0xF)<<3 | (e6&3)<<7 | (e5<<9) | (e4&3)<<10`.

Two globals select the case, and both are **static, never set**
(§20.1): `codec_type` = 3 (`.data` @`0x804f9ae8`, file `0x4e9ae8`)
and `signal_type` = 0 (`.bss` @`0x8058b845`). Therefore: **active
case = ct3 @`0x80353ac4` → table A @`0x8041e204`** (the default
falls into the same case). The search count is **13 for every
codec-lane request** (the `addiu a1,zero,0xd` sits in the `beqz`
delay slot @`0x80353b6c` — executes on both paths), and in-range
rates (**32,000 ≤ fs ≤ 384,000**: `fs−32000 < 0x55F01`) **override
the mode to 5** (`signal_type=0`) / 0 (`sig=1`) regardless of the
case — the per-case mode values (4/6/7/6/7/6) apply only
out-of-range. **DSD goes out with mode 7** on this device (lane 6 =
the ct∈{2,4,6} out-of-range mode — never sent here; its pad behavior
is the §31 open item).

Rate tables (verified from the image; bases are without the mode
bits — OR the mode in; every table A–F physically carries 13
records, G carries 11 + 2 string bytes):

| table (case) | base @ | 32k | 44.1k | 48k | 64k | 88.2k | 96k | 176.4k | 192k | 352.8k | 384k | DSD64 | DSD128 | DSD256 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| **A (ct3, active)** | `0x8041e204` | `2a8` | `098` | `298` | `210` | `008` | `208` | `180` | `380` | `1a0` | `3a0` | `088` | `000` | `1a0` |
| B (ct1) | `0x8041e26c` | `328` | `118` | `318` | `290` | `088` | `288` | `000` | `200` | `020` | `220` | `088` | `000` | `020` |
| C (ct2) | `0x8041e2d4` | byte-identical to B, all 13 records |  |  |  |  |  |  |  |  |  |  |  |  |
| D (ct4) | `0x8041e33c` | `228` | `018` | `218` | `210` | `008` | `208` | `000` | `200` | `020` | `220` | `008` | `000` | `020` |
| **E (ct5) — internal alternate (old "128·fs" label; doubles `T_F6` vs stock, §20.10.4)** | `0x8041e3a4` | `258` | `038` | `238` | `228` | `018` | `218` | `008` | `208` | `180` | `380` | `018` | `188` | `180` |
| F (ct6) | `0x8041e40c` | `2d8` | `0b8` | `2b8` | `2a8` | `098` | `298` | `088` | `288` | `080` | `280` | `088` | `080` | `080` |
| G (spdif, 11 entries) | `0x8041e474` | `210` | `008` | `208` | — | `000` | `200` | `020` | `220` | `020` | `220` | (+705.6k `020`, 768k `220`) |  |  |

The **e7 (MCLK divisor) columns are IDENTICAL in A/B/C/D** for all
shared rates — PCM {5,3,3,2,1,1,0,0,4,4}, DSD {1,0,4} — the tables
differ only in the e6 output-config bits and which DSD entries
exist. **Table E is the internal alternate divisor table** (e7 =
{11,7,7,5,3,3,1,1,0,0} for 32k→384k), historically called the
"128·fs" table; corrected gateware shows its PCM f7 codes double
`T_F6` relative to stock A (§20.10.4) — the source of experiment
B1's values (§24.4). G's 705.6k/768k entries **alias** 352.8k/384k
(identical data bytes) — the command cannot distinguish them; latent,
unreachable unless something records 16×-rate spdif.

**Words actually transmitted, stock V1.3 (codec lane, in-range mode
5, DSD mode 7)** — and what the experiment images send (§24):

| rate | stock word | expB1 word (table-E f7; doubles `T_F6`) |
|---|---|---|
| 32k | `0x2AD` | `0x2DD` |
| 44.1k | `0x09D` | `0x0BD` |
| 48k | `0x29D` | `0x2BD` |
| 64k | `0x215` | `0x22D` |
| 88.2k | `0x00D` | `0x01D` |
| 96k | `0x20D` | `0x21D` |
| 176.4k | `0x185` | `0x18D` |
| 192k | `0x385` | `0x38D` |
| 352.8k | `0x1A5` | `0x185` |
| 384k | `0x3A5` | `0x385` |
| DSD64/128/256 | `0x08F` / `0x007` / `0x1A7` | unchanged (8·fs) |

Send choreography: `hbc2500_stop` (CS-low, GPIO +0x34) →
`hbc3000_spi_write(word)` → `hbc2500_start` (CS-high) — per §20.1
this is **CS framing** around the 12-bit frame, identical to V1.1's
inline toggles (the `Thbc2500_start/stop` names are a red herring;
the generator is not gated on rate change). Print: `[HBC3K] %s
samplerate = %d spdif:%s`. The `enable()` choreography adds the two
image-specific frames: **`0xC00`** (bits 11+10, zero payload — an
init/refresh frame, sent right after a fresh bitstream load) and
**`0x400`** (bit 10 = a commit/enable marker OR'd onto the last
word) — §20.1.

**Capability deltas (stock, codec lane):** V1.3's active table drops
**705.6k, 768k and DSD512** (13 entries, max 11.2896M) where
V1.1/V1.2 carried all 16 rates incl. DSD512; DSD rates in V1.3 are
reachable only via the codec lane. The `100m sel` board GPIO
(§21.3) switches a board-side clock mux from the stream parameters
— unchanged across versions.

### 20.12 The second JTAG lane: `sa2k` = an Altera MAX II / MAX V CPLD programmer — unreachable on this board

Both kernels contain a *second*, independent JTAG lane —
`sa2k_program`, `sa2k_check_user_code`, `sa2k_jtag_port_init`, raw
bit-bang primitives (`jtag_tms0/1`, `jtag_shif_n8`, `jtag_shif_16`)
and vector helpers — with strings `sa2k user code:…`, `sa2k jtag
id:…`, `start erase sa2k…`, `sa2k program ok.`, `silicon d_out:%04x`.
It is a real, identifiable device:

- **It answers an Altera MAX II / MAX V IDCODE**: after a TAP reset
  it shifts 128 DR bits with no IR loaded (reset-default DR =
  IDCODE) and compares the first four bytes against `dd 50 0a 02`
  (@`0x8041e390` V1.1 / `0x8041e510` V1.3 — byte-identical) =
  LSB-first IDCODE **`0x020A50DD`** — the MAX II `EPM240Z` / MAX V
  `5M40Z/5M80Z/5M160Z/5M240Z` group (JEDEC manufacturer `0x06E` =
  Altera). Corroborated by the **10-bit IR** (every IR op in the
  lane uses exactly 10 bits).
- **Cross-validated point-for-point against an open MAX V ISP
  loader** (PortaPack H1/H4M, GPL `cpld_max5.{hpp,cpp}` — its part
  is a 5M40ZE64C5N): IR length 10 ✓, IDCODE ✓, IR opcodes
  `0x2CC/0x203/0x2F4/0x2F2/0x205/0x201/0x007/0x3FF` =
  ISC_ENABLE/ADDRESS_SHIFT/PROGRAM/ERASE/READ/DISABLE/USERCODE/
  BYPASS ✓, 13-bit sector select with IDs `0x0000/0x0001/0x0089` ✓,
  and the **Silicon ID** `8232 2AA2 4A82 8C0C` (u16 LE at
  `0x8041e538` V1.3) — byte-for-byte the 5M40Z signature the open
  code lists. The Silicon ID is device-specific, so `sa2k` is an
  **Altera MAX V, leading candidate 5M40Z**-class (density/package
  are board choices, not in the vectors — read the laser marking if
  it matters).
- **What it does**: read IDCODE → `start erase sa2k` → play a
  ~`0xF06`-entry vector table of `(isIR, bitlen, 16-bit data)`
  triples (@`0x804f9b30` V1.1 / `0x804f9b50` V1.3) → verify the
  32-bit USERCODE (against `02 57 18 00` @`0x804fd748` V1.1 /
  `0x804fd768` V1.3) → `sa2k program ok`. Erase/program/verify
  vectors and every constant are **identical between V1.1 and
  V1.3**.
- **Where it sits — and why it never runs**: the single `jal` to
  `sa2k_program` (V1.1, from `hbc2500_driver_init`) sits behind the
  HBC-version test that requires **2000**:

  ```text
  0x80523d5c  lw    v0, -0x6590(s2)     # hbc-version global (0x804F9A70)
  0x80523d60  addiu v1, zero, 0x7d0     # 2000
  0x80523d64  bne   v0, v1, …           # only the "2000" case falls through
  0x80523d90  jal   sa2k_jtag_port_init
  0x80523d98  jal   sa2k_program
  ```

  But `hw_version_detect` (§20.1) hard-writes the version to 3000 at
  board init in **both** kernels, and the static defaults are
  2500/3000 — so the reachable set is {2500, 3000} and **2000 is
  never produced**. `sa2k_program` is dynamically unreachable in
  V1.1 as well as V1.3 (V1.3 additionally deletes the caller);
  `sa2k_jtag_port_init` has exactly the one caller in the same dead
  branch; the sa2k ops-table pointers are never called either. The
  neighbouring big "Actel/Microsemi DirectC/STAPL" programmer-string
  block ("ActID", "Flash Pro", "Libero 8.2", …) has **zero code
  references** — another shared-image leftover, unrelated to sa2k.

**What the firmware therefore says about a physical SA2000/MAX V on
the DPS-L2: nothing, either way.** The lane cannot run on this board
under either firmware; it matches other HiBy X1000 products. No CPLD
was observed in the owner's visual teardown (partial evidence,
§2). Settling presence/absence needs a board re-check around the DAC
or a logging firmware that probes the `JTAG_*` pins (§31).

## 21. The X30 board model (recovered from firmware; V1.1 ≡ V1.3)

With the audio delta pinned to the gateware (§20) + one ES9038 bit
(§16), the remaining question was whether *anything else* on the
audio path changed. It did not — the board model below is identical
in both images (same platform table, same structs, same addresses).

### 21.1 Platform-device inventory

`board_base_init` @`0x80503624` walks a fixed array of
`struct platform_device *` (@`0x80531ecc` V1.1 / `@0x80531954` V1.3)
and registers **29 devices** — the array and every device it points
to sit at the same addresses with the same contents in both images:

| # | device name | role |
|---|---|---|
| 0 | `gpio-keys` | buttons |
| 1,2 | `jz-uart` 0 / `jz-uart` 2 | console / BT |
| 3 | `jzmmc_v1.2` | SD / eMMC |
| 4 | `bt_power` | Bluetooth power |
| 5–8 | `jz-asoc-aic`, `jz-asoc-aic-dma`, `jz-asoc-pcm`, `jz-asoc-pcm-dma` | X1000 AIC / I²S / PCM |
| 9,10 | `pcm dump`, `spdif dump` | debug taps |
| 11 | **`xDoo-x30`** | the ASoC **machine driver** (§21.3) |
| 12,13 | `sa_dummy`, `sa_sound_switch` | HiBy audio glue |
| 14–19 | `jz-dwc2`, `jz-pwm`, `jz-fb`, `pwm-backlight`, `jz-dma`, `jz-rtc` | USB / display / timers |
| 20 | `jz-sfc` | SPI-NAND controller |
| 21,22 | `jz-i2c` 1 / `jz-i2c` 2 | I²C (DAC + PMIC) |
| 23,24 | `adc_key`, `earpods_adc` | keys / jack detect |
| 25 | `gpio-sw-regulators` | rails |
| 26 | `sa-config` | HiBy board config |
| 27 | **`hbc2500`** | the companion driver (driver *name* kept in both kernels) |
| 28 | `sa_pwm_led` | LED |

Note: the companion registers under the driver name `hbc2500` in both
kernels, and there is **no separate CPLD / `sa2k` device** —
consistent with §20.12.

### 21.2 The companion's SoC↔GW1N pin map

The `hbc2500` platform device's `platform_data` (`0x804b90ac`,
identical in both images) carries
`{port_init @0x80011da4, port_done @0x80011cf0, hw_enable
@0x80011d18, 0,0,0, then eight GPIO numbers}`; the probe requests
them by name:

| signal | JZ GPIO | bank-1 pin | dir | used by |
|---|---|---|---|---|
| `JTAG_GPIO_PORT_TDI` | 46 | PB14 | out | bit-banged JTAG (§20) |
| `JTAG_GPIO_PORT_TDO` | 44 | PB12 | **in** | bit-banged JTAG |
| `JTAG_GPIO_PORT_TMS` | 45 | PB13 | out | bit-banged JTAG |
| `JTAG_GPIO_PORT_TCK` | 47 | PB15 | out | bit-banged JTAG |
| `GPIO_HBC3000_PIN_RESET` | 39 | PB7 | out | SPI lane (§20.11) |
| `GPIO_HBC3000_PIN_SDO` | 40 | PB8 | out | SPI lane |
| `GPIO_HBC3000_PIN_CLK` | 42 | PB10 | out | SPI lane |
| `GPIO_HBC3000_PIN_CS` | 41 | PB9 | out | SPI lane |

(JZ GPIO numbering = `bank*32 + pin`; 39–47 are all bank 1.) The
four `JTAG_*` wires load the GW1N bitstream; the four `PIN_*` wires
carry the 12-bit rate/`0xC00`/`0x400` frames. **Same wires in V1.1
and V1.3** — which is what makes a device-side scope capture
concrete: clip the SPI pins to decode the frame, and the FPGA clock
pin to see the result.

### 21.3 The `x30_es9038pro` ASoC machine driver (code-identical)

Device 11 (`xDoo-x30`): `snd_probe` @`0x803551a8` (V1.1
`0x80354b68`), `snd_hw_params` @`0x80354ff8` (V1.1 `0x803549b8`),
plus the codec glue (`es9038pro_initial`, `snd_output_put`,
`set_hp_mute`, `set_dac_pwr`, `bt_hw_det_*`, `play_pause_key_*`,
`switch_*`). The two images differ only in relocated `jal` targets
(e.g. `snd_hw_params` is 372 B and differs in exactly 10 words, all
relocations).

`snd_probe` requests the X30 board GPIOs by name:

| GPIO | name | role |
|---|---|---|
| 9 | `coax opt det2` | coax/optical jack detect (+ threaded IRQ) |
| 67 | `po pwr` | phone-out amp power |
| 69 | `lpf pwr` | LPF power |
| 65 | `dac power` | DAC analog power |
| 101 | `dac pdn` | DAC power-down |
| 84 | `hp mute` | headphone mute |
| 100 | `line mute` | line-out mute |
| 80 | `bal mute` | balanced mute |
| 19 | `spdif line` | SPDIF line out (driven **high** at init) |
| **43** | **`100m sel`** | **rate-dependent board clock select** |
| 14 | `gpio opt en` | optical enable |

The runtime rate path (identical in both versions):

```text
snd_hw_params(rtd, params):
  rate = params_rate(params);
  mclk_like = f(rate, params->channels/width);   # same clz-based format calc
  gpio_direction_output(43 /* "100m sel" */, mclk_like >= THRESHOLD);
  hbc2500_set_spdif_mode(0);
  hbc2500_set_samplerate(rate);                  # → the §20.11 word
```

So the runtime path is **ALSA → `xDoo-x30` → `hbc2500_*` → GW1N
companion** (SPI + JTAG), with a board-side `100m sel` clock mux set
from the stream parameters. The `100m sel` name implies a 100 MHz
clock domain exists on the board; its exact destination is not
resolvable from firmware (needs the schematic or a scope).

### 21.4 The X1000 audio-clock tree — present, symmetric, and *not* the DAC's MCLK

The SoC side exists at the **same addresses** in both kernels:
`cgu_audio_get_rate` @`0x80016318`, `cgu_audio_set_rate`
@`0x80016714`, `cgu_audio_enable` @`0x8001648c`,
`cgu_audio_set_parent` @`0x800165b4`, `cgu_audio_set_aic_mode`
@`0x80016b68`, `pll_get_rate` @`0x80016e30` (base `0x10000000`);
`i2s_start` @`0x80017060` / `i2s_stop` @`0x800170e0` (AIC
`0x1002002c`/`0x1002003c`); `init_cgu_audio_clk` @`0x80504034`. None
of it is structurally different between versions (§13.3 item 5).
Crucially, **the codec driver never receives an MCLK from the SoC**:
`es9038_pro_set_dai_sysclk` @`0x8034b400` only logs
(`"[ES9038pro-codec] es9038_pro_set_dai_sysclk set rate:%d"`) and
stores nothing. The clock that reaches the ES9038 modulator is
generated *inside the GW1N gateware* (§20.10).

## 22. `hiby_player` — the userspace audio stack (V1.1 vs V1.2 vs V1.3)

§6/§13.2 established that `hiby_player` is the only userspace audio
file that ever changes, and that V1.3 is a rebuild of V1.2's feature
set. The binary is **not stripped** (5,291 FUNC symbols in V1.3;
source paths embedded), so it reads almost like source.

### 22.1 It is HiBy's "libsmartaudio" graph framework

`hiby_player` is built on **`libsmartaudio`** (`sa_*`): a
graph/pipe framework of modules → units → a container → a rendered
path. The static module registry names every stage:

| class | modules |
|---|---|
| demuxers | `mod_demux_{aac,aif,ape,asf,dff,dsf,flac,m4a,mp3,ogg,sacd,wav}` |
| decoders | `mod_decoder_{alac,demac(APE),dts,flac,pandora}`, `mod_parser_dts` |
| DSP chain | `mod_dsp_chain`, `mod_graphic_equalizer` |
| post-proc (`pp_`) | `mod_pp_resample`, `mod_pp_reformat`, `mod_pp_balance_external`, `mod_pp_dsd_loader` |
| I/O | `mod_ot_alsa` (ALSA out), `mod_file_stdio`, `mod_unit_misc` |

Embedded source paths confirm the tree:
`source/unit/{demux,decoder,postproc,misc}`, `3rd_party/fdk-aac`,
`libALAC`, `libdca` (DTS), `libdemac` (APE), `libFLAC`; UI under
`app/eq`, `litegui/x1000` (`eq_graphic.c`, `system_if.c`,
`balance.c`); the EQ DSP under `jni/tveX/src/AudioProcess/libEq/
equalizer.c`.

### 22.2 The audio pipeline

```text
file → mod_file_stdio → mod_demux_* → mod_decoder_* / libFLAC / libALAC / FDK-AAC
     → mod_dsp_chain ─┬─ mod_pp_reformat
                      ├─ mod_pp_resample   (target 32k…192k, "dsd_bypass")
                      ├─ mod_pp_dsd_loader (DSD→PCM path)
                      ├─ mod_graphic_equalizer  (eqProcess/eqSetBandGain)
                      └─ mod_pp_balance_external
     → mod_ot_alsa (pcm_alsa_plugin_write / pcm_tiny_alsa_write / pcm_usb_alsa_write)
     → ALSA → xDoo-x30 machine driver → X1000 I²S (§21) → GW1N companion (§20) → ES9038PRO
```

`sa_render` drives the graph; `sa_set_property`/`sa_get_property`
configure it by name; `mod_dsp_chain` owns the `pp_*` stages (the
exact internal order is inferred from the module set, not read from
a chain-config blob). The resampler UI exposes a fixed rate list
(32000…192000) plus a *DSD bypass* toggle; the Balance form is
−20…+20 dB in 0.5 dB steps.

### 22.3 The EQ / gain surface

The **graphic EQ is the HiBy "TVE" engine** (`tveX`): C++ symbols
`eqCreate` (2388 B), `eqProcess` (1220 B), `eqSetBandGain` (240 B),
`eqSetPreGain` (152 B), `eqGetBandGain`/`eqGetPreGain`, `eqDestory`,
wrapped by `sa_equalizer_on/_set_gain/_get_gain`,
`av_set_equalizer[_gain]`, and the `lg_*equalizer*` UI glue. Every
one of these is byte-for-byte the same size in V1.1 and V1.3, and a
normalized disassembly diff shows only shifted `.rodata`/GOT
constants — **the graphic-EQ DSP is unchanged**. The preset table is
§14.5; both copies (`.rodata` + `.data`) are byte-identical across
versions.

### 22.4 The exact userspace delta, and why the new surface is neutral

Symbol-table diff (5,288 → 5,291 FUNCs across V1.1→V1.3): only **13
functions change size**, all in the *framework*, none in the DSP
(`sa_set_property` 228→1472 B, `sa_get_property` 272→540,
`sa_meta_start_ex` 2768→68 + new `sa_meta_start_cookie_ex` 2836,
`sa_render` 2380→2644, `sa_control` 536→576, new `sa_get_cookie_ex_value`,
new `aac_param_get`, plus metadata/misc ±4–104 B). All the growth
**landed at V1.2** (§13.4); the new strings are the PEQ/pregain keys.

The neutrality trace (V1.2+ code, identical in V1.3):

1. The new keys are **setters**, reached only through the command
   dispatcher: `sa_control` maps IDs `0x304/0x305/0x306` to
   `sa_set_property("peq_param_set_{channel,gvalue,fvalue}", …)`;
   `sa_set_property` is one inlined 5-way name switch (comparing the
   `eq_param_set_*` spellings — note the leading-`p` mismatch with
   its own callers).
2. **Nothing in the firmware ever emits those commands**: a
   full-`.text` scan for `li $reg, {0x304,0x305,0x306}` finds no
   producer (the only hits are `sa_control`'s own case constants and
   an unrelated APEv2 tag id); the public UI wrappers top out at
   `av_*` codes `0x200–0x205`; there is **no parametric-EQ screen**
   (`eq.ini` holds only the 10 graphic presets).
3. `aac_param_pregain`/`ape_param_pregain` are referenced by
   **nothing** (no `lui/addiu`, no GP-GOT load, no data pointer) —
   dead strings from the shared framework.
4. The graphic EQ itself defaults to **flat + disabled**: preset 0
   ("Off") is all zeros; `lg_read_equalizer_gain` loads
   `/data/eq.ini` into the runtime table, and a factory reset
   deletes `/data` (§5) → the table stays `.bss`-flat;
   `lg_set_equalizer` disables the module for style 0 or content
   ≥ 48,001 Hz; `geq_pre_gain` is referenced by nothing in either
   version.
5. The smart-audio context grew slightly (`smart_audio_init`
   memset 104→112 B; `eqProcess` member offsets +0xE00) — added PEQ
   fields, zero-initialized: a neutral PEQ if it were ever run.
6. `sa_get_cookie_ex_value` returns **0 for an absent key** — so even
   a hypothetical reader of the pregain keys defaults to 0 dB.

**Conclusion:** after a factory reset, the EQ/pregain surface is
neutral on V1.2/V1.3 — no listening-test confounder. The earlier
"V1.3 adds DSP stages" reading is corrected: the surface landed at
V1.2 and is never driven (it cannot explain the signature *unless*
a unit ships a non-reset `/data/eq.ini`, which the owner's factory
reset rules out).

### 22.5 The stock filter wiring — the crossed labels (decoded 2026-12-14)

`system_if_set_digital_filter` @`0x48a4a0` builds a stack-local
`labels[]` (the seven datasheet descriptions in order — the 7th,
"fast roll-off, minimum phase filter", is a string-suffix of the
hybrid label at `0x6883a0`) and `values[] = {2, 3, 0, 1, 4, 6, 7}`,
validates 0 ≤ index < 7, logs `labels[index]`, and tail-calls
`ot_set_analog_ctrl("ES9038_PRO Digital Filter", values[index])`.

**The stock table crosses the linear/min-phase pairs against the
chip.** `values[0] = 2` carries the label "fast roll-off, *linear*
phase", but mixer 2 = shape 010 = "fast roll-off, *minimum* phase"
(chip truth: the kernel writes reg7[7:5] = value, the datasheet
defines the shapes, and the §16.7/§17.9 silicon readbacks confirm:
mixer 2 → 0x4X base, mixer 1 → 0x2X). Likewise idx 1 (label
"slow…linear") → mixer 3 = slow *min*-phase, idx 2 (label
"fast…minimum") → mixer 0 = fast *linear*, idx 3 → mixer 1 = slow
*linear*. The stock cycler (`lg_system_data_get(33)` →
`next = (cur+1) & 0x80000001` — a 0↔1 toggle with a bit-31 guard)
cycles data33 {0,1} → mixers {2,3} = the **min-phase pair, displayed
with linear labels**.

204's `hiby_player` is **byte-identical** to stock V1.3's — every
app-side change is an in-memory `.so` patch. The mod's picker
compensates the crossing **by list order** (its label array is
min-phase-pair-first, so every label lands on its datasheet-correct
shape without touching the value table) — audit in §26.1; the same
crossing is why the stock "Sharp/Slow Decay" menu shows only two
entries.

## 23. `litegui` — the in-app UI framework (map; V1.1 ≡ V1.3)

The product UI is **HiBy `litegui`**, compiled into `hiby_player`
(not a library). The source tree leaks in the binary
(`../litegui/…`, 69 files) and the symbol table keeps **634 `lg_*`
FUNC symbols** — and the framework is **identical across V1.1 and
V1.3** (same 60 registered classes, same 28-entry activity table,
same addresses modulo the binary's growth; the only class-size
change is `lg_view_charge` 188→196 B). The UI is not a sound-delta
vector. The dpsmod recipes of §19 stay valid against this map.

### 23.1 The object model

Every UI thing is a **class** described by a static descriptor
(≥ 0x20 bytes: `char* name`, `char* base` (metadata only — no
automatic inheritance), `u32 class_id`, `u32 instance_size`,
`void* instance_slot`, `void* init`, `void* done`). Descriptors live
in a contiguous table based at **`0x720000`** (found via the GOT slot
`0x76a238` that `lg_viewgroup_init` loads). Registry core:
`lg_reg_class` (`0x45b0e0`), `lg_get_class_node` (`0x45b040`),
`lg_get_class` (`0x45b3a0`), `lg_create_object` (`0x45b240`: find →
`malloc(instance_size)` → `memset 0` → copy the 0x20-byte header →
call `init`), `lg_destroy_object` (`0x45b320`). Class ids in this
build: 2 = `lg_render`, 3 = `lg_event_source`, 4 = `lg_activity`,
5 = `lg_view`, 6 = `lg_font`, 8 = `lg_dialog`.

### 23.2 Class inventory (60 classes, both versions)

| id | base | n | members |
|---|---|---|---|
| 4 | `lg_activity` | 29 | see §23.3 |
| 5 | `lg_view` | 22 | `lg_viewgroup`, `lg_listview`, `lg_textview`, `lg_imageview`, `lg_imagebutton`, `lg_numview`, `lg_adjust_bar`, `lg_scrollbar`, `lg_progress_bar`, `lg_progress_view`, `lg_loadview`, `lg_msg_view`, `lg_alert_view`, `lg_select_dialog_view`, `lg_view_topbar`, `lg_lyric_view`, `lg_id3msg_view`, `lg_view_gallery`, `lg_view_gallery_list`, `lg_view_filesystem`, `lg_view_charge`, `lg_usb_plane` |
| 8 | `lg_dialog` | 4 | `lg_dialog_msg`, `lg_dialog_alert`, `lg_dialog_common`, `lg_dialog_volume` |
| 6 | `lg_font` | 3 | `lg_font_ft2`, `lg_font_log`, `lg_font_def` |
| 3 | `lg_event_source` | 1 | `lg_event_x1000` |
| 2 | `lg_render` | 1 | `lg_render_mpf` |

Full descriptors per version: `dps-l2/analysis/V1.*/app/litegui/
litegui_classes.txt`.

### 23.3 The activity system (screens)

A screen is an **activity** (class 4). At boot
`lg_activity_mng_init` (`0x45a320`) walks the static instance table
@`0x74ddc0` (V1.1: `0x74cfc0`), stride 8 `{instance, name}`, and
pre-instantiates **28 activities**: `music_playing, usb, filesystem,
charge, music_update, explorer, category, collect, launcher,
sys_set, boot_language, play_settings, fast_picking, about_device,
equalizer, dac_playing, staff, main_category, main_explorer,
m3ulist, m3ufile, m3ufile_name, m3ufile_add, m3ufile_type,
bluetooth_list, bluetooth_input, id3_info, lock_key`
(`lg_activity_gallery` is registered but not in the boot table).
Lifecycle: `lg_start_activity[_2[_nosame]]` (`0x45a400`/`0x45a540`/
`0x45a580`); the run loop `lg_activity_mng_running` (`0x45aca0`)
swaps via `instance+0x104`; per-frame dispatch
`lg_activity_on_running` (`0x458e60`, 4.7 KB) + `_on_create`
(`0x457ae0`) / `_on_destroy` (`0x45a260`).

**The screen §17–§19 mapped** (Digital Filter picker, the
"Up…"-fronted list, the IIR row) is the **play-settings** activity:
`lg_activity_play_settings` (id 4, size 392, init `0x4a5940`); its
build function `0x4a7020` calls `set_playset_topbar` and owns the
row-factory/click cluster (`0x4a47a0` "Up…", `0x4a5c00` factory,
`0x4a6600` click, `0x4a6d20` screen router, tables `0x695274`/
`0x695294`). `lg_activity_sys_set` (init `0x499220`) is the separate
system-settings screen.

### 23.4 The view / widget API (free functions the §19 recipes used)

Geometry/state: `lg_view_set_view_range[2]`, `…get_view_range[2]`,
`lg_view_set_visible`, `lg_view_set_background[_noalpha]`,
`lg_view_set_container`, `lg_view_get_size`, `lg_view_redraw`,
`lg_view_set_data/get_data`, `lg_view_set_on_draw[_rect]`,
`lg_view_set_key_listen/_ring_listen/_touch_listen`. Tree:
`lg_viewgroup_add_view/insert_view/set_view/clear_view/remove_view/
get_child_view/dfs_tree`. Row content: `lg_lv_set_textview`
(`0x41fa40`), `lg_lv_set_imageview` (`0x41fda0`). Draw/font/image:
`lg_fill_rect*`, `lg_draw_image_bitmap*`, `lg_bitmap_*`,
`lg_image_load[_uncache[_color]]`, `lg_image_cache_*`, `lg_font_*`.
Dialogs: `lg_dialog_init/set_view/clear_dialog`,
`lg_common_dialog_create`, per-screen `*_dialog_create` helpers.

### 23.5 The `lg_list` object — the adapter contract, resolved

`lg_list_create2(n, a1, item_size)` (`0x46e440`) allocates a
0x38-byte object; `lg_list_create` (`0x46e6a0`) = `create2` with
item_size 10. Layout (V1.3 addresses):

| off | meaning | fn |
|---|---|---|
| `+0x00/+0x08/+0x0c` | data blob ptr / byte size / **count** | |
| `+0x10/+0x14` | field a1 (cols) / stride (item size) | |
| `+0x18` | **add(text)** | `0x46d560` |
| `+0x1c/+0x20/+0x24` | insert-set / accessor / clear (count:=0) | `0x46d360`/`0x46cf80`/`0x46cec0` |
| `+0x28/+0x2c` | accessor / **at(row) → row value** | `0x46d260`/`0x46cee0` |
| `+0x30` | **get_count() → +0xc** | `0x46d580` |
| `+0x34` | accessor | `0x46d5e0` |

The adapter contract is exactly **`+0x2c(row)` = label, `+0x30()` =
count** — consumer-verified (the listview row factory reads
`lw a0,0x68(listview)` then `lw t9,0x2c(a0); jalr`; the refresh reads
`lw t9,0x30(a0); jalr`). Because `lg_list` implements both slots, it
is directly usable as a listview adapter. `lg_get_text_to_list`
(`0x41f940`) opens an INI, fetches UTF-16 strings, and calls
`list->+0x18(list, text)` — **any UTF-16 string can be added
directly, no resource file needed**.

The three §18 open items are closed by this map: `+0x30` is
`get_count()`; the in-place reconfig refresh is the **`0x47cfe0`**
call reached via the `+0x94` adapter setter (`0x47d960`: store
adapter at `listview+0x68`, `lg_viewgroup_clear_view` on `+0x64`,
zero the selection, refresh if count > 0 — the `+0x6c` row cache
still needs invalidating for fresh labels, the v12.7/8 finding); and
the outer viewgroup key handler the "Up…" case installs is exactly
**`0x4a3ba0`** (`sw v1,0x5c(v0)`, `v1 = 0x4a0000+0x3ba0`), the
per-screen value being required.

### 23.6 Resources, persistence, input, windows

- **Strings/INI**: `/usr/resource/str/<lang>/<screen>.ini` —
  `playing, play_set, sys_set, eq, m3u, m3u_type, media_info,
  bluetooth, explorer, category, launcher, about_dev, restore,
  update, usb, exception, format, system_ui, config`. Parsers:
  `lg_ini_file_open` (`0x41d4c0`), `lg_get_text_from_data_file`
  (`0x41d7a0`), `lg_get_text_to_list` (`0x41f940`),
  `lg_get_text_to_data_list` (`0x41da40`), `lg_get_res_str`
  (`0x41e020`), `lg_config_data_init` (`0x41e620`),
  `lg_activity_data_init` (`0x41ea00`).
- **Coordinates**: `lg_get_list_xy`/`lg_get_dialog_xy`
  (`0x41dd20`/`0x41de40`) from `coordinate/list.ini`,
  `dialog.ini`, `topbar.ini`.
- **Dynamic widget forms**: small JSON records
  `{"item":[{name,type,title,left,top,width,height,data_type,…}]}`
  with `type ∈ {Self, Static, CheckBox, HScroll, ListBox}` — the
  Balance and Resampler dialogs are built from these; device list:
  `ot_devices.json`.
- **Persistence**: `lg_system_data_set/get` (`0x4209c0`/`0x4212c0`),
  `lg_get_system_attribute`, `lg_system_reset_setting`.
- **Input**: `lg_ial_init(fd)` (`0x46bf60`) creates the class-3
  `lg_event_x1000` (+ mutexes); `lg_ial_deal_keyevent_imm`
  (`0x46c140`), `lg_ial_send_ring` (`0x46c1a0`). Translated event:
  `+0 tick, +4 phase (1 press / 2 release), +8 code (4 up / 8 down /
  16 enter / 32 return), +0xc ctx`; raw keys: ENTER 28, RETURN 158,
  MENU 139, PREV 103, NEXT 108, POWER 116 (§19.3).
- **Windows/render/threads**: `lg_render_mpf` (class 2, init
  `0x48fde0`), `lg_window`/`lg_win_mng`, `lg_messager_open/send/
  receive/clear/close` (`0x46ca20`…), `lg_timer_*`.

### 23.7 Toolkit

```sh
python3 dps-l2/analysis/tools/litegui_map.py \
    dps-l2/analysis/V1.3/rootfs/usr/bin/hiby_player \
    --outdir dps-l2/analysis/V1.3/app/litegui            # or --diff <v11>
```

Writes `litegui_classes.txt`, `litegui_activities.txt`,
`litegui_symbols.h` (descriptor base + activity table + the 634
function addresses/sizes), `litegui_names.txt` (for Ghidra),
`litegui_map.md`. `ApplyLiteguiNames.java` is the Ghidra
post-script that applies the names:

```sh
analyzeHeadless /tmp/opencode/ghidra_proj dpsl2 -import <hiby_player> \
  -scriptPath dps-l2/analysis/tools \
  -postScript ApplyLiteguiNames.java dps-l2/analysis/V1.3/app/litegui/litegui_names.txt
```

Recipe for future UI work: find the screen's activity in
`litegui_activities.txt` → its class descriptor (id 4) → the nearby
`lg_*_init`/build function; rows/submenus go through the listview
slots (`+0x68` adapter with `+0x2c`/`+0x30`; `+0x94` setter →
refresh `0x47cfe0`; `+0x98` row factory; `+0x8c` key tail; `+0x5c`
outer key router); strings via `lg_get_text_to_list` (or any UTF-16
literal); persistent options via `lg_system_data_set/get`; live DAC
applies via the existing `ES9038_PRO Digital Filter` / `es9038_test`
paths (§16.6).

## 24. The experiment campaign — design, images, listening protocol, and the device-test results

Everything static analysis can do was done (§13.5); the campaign then
*heard* which mechanism carries the signature. All experiments were
**reversible** (reflash the stock image) and needed no FPGA bitstream
work. §24.1–§24.6 are the design and build record as executed;
§24.7–§24.10 record what the device rounds actually established —
the confirmed model that §25 (the transplant) and §29 (the settings
layer) then act on.

> **Reader note (2026-12-19 gateware correction, §20.9–§20.10.5).**
> The listening observations in §24.7–§24.10 are preserved as recorded.
> The absolute `128·fs`/`256·fs` labels and the claim that the audio
> clock uniformly traverses the rPLL were later found not to be
> gate-validated: on stock PCM both versions have the same
> PCLKB1-relative divider ratio, and the rPLL reaches only `R2C20_OA`
> on `e6=3` and is not in the `F6` path. Causal attribution of the
> observed harshness to rPLL phase noise is therefore conditional on
> the physical board MCLK endpoint and a scope check.

### 24.1 The two testable mechanisms

- **A — re-enable the ES9038PRO jitter eliminator** (reg 13 →
  `0xE0`, i.e. `jitterelim_en=1` — dither/THD bits unchanged):
  restores the chip's own clock regeneration (DPLL), which by
  default tolerates async/jittery MCLK. If V1.3's roughness is rPLL
  phase noise reaching a clock-direct modulator, this filters it.
  Cheap and decisive either way: smoothing ⇒ phase-noise mechanism
  confirmed; no change ⇒ the MCLK/fs ratio is the suspect (→ B1).
- **B1 — move the codec lane to the table-E f7 codes** (the design
  was called "128·fs" before the gateware correction): a 10-byte
  kernel-data patch of the active table's PCM `e7` bytes to the
  firmware's internal table E codes (§20.11). Corrected gateware
  (§20.10.4) shows these values double `T_F6` relative to stock for
  all PCM rates, explaining the observed half-speed pacing; DSD and
  spdif untouched.
- (B2 — flipping the table-case load immediate to select table E —
  is **disqualified**: a full A→E swap also changes the DSD e7 codes
  (E's {3,1,0} vs A's {1,0,4} → DSD DCK 4·fs regression). C — the
  V1.1 image + driver-cluster transplant — was deferred behind A/B
  at design time; the confirmed M-IF result (§24.9) then made it the
  structural fix, and it is built and device-verified as **C1**
  (§25) — the only way to remove the rPLL itself.)

A/B decomposition: A on stock 256·fs, B1 alone, then A+B1 — three
listens separate "DPLL-off phase noise" from "256·fs modulator
OSR" from "both".

### 24.2 Prior evidence already in hand (before flashing anything)

- **The customs the owner already listened to carry `reg 7 = 0x40`**
  (IIR reverted — verified in the `update_2.upt`/`update_2.0.3.upt`/
  `update_204.upt` kernels by `upt_audit.py`, together with the
  code-side `0x42→0x40` force patch, §15.3). They were still judged
  "rough/loud/messy" ⇒ **`iir_bw` is not the sole culprit** — the
  V1.3 clock chain carries (or hides) the signature.
- **V1.2 is a free IIR isolate**: it shares V1.1's FPGA image
  byte-for-byte (§20.8) but carries V1.2's `0x42` reg 7 (§16.1). A
  stock **V1.2 listen needs no new flashing**: V1.2 ≈ V1.1 ⇒ IIR bit
  benign (expected, consistent with the customs); V1.2 ≈ V1.3 ⇒ the
  IIR bit matters after all — then reconcile with the customs data.
- Userspace/SoC exonerated statically (§13.3, §22.4) — no confounder
  from EQ, pregain, resampler or volume handling.

### 24.3 The protocol and decision matrix

The pre-round design, kept as the matrix the outcomes below are read
against (outcomes: §24.7–§24.9). Fixed, familiar track set; one image
at a time; note **character** (rough/messy/sibilance, treble decay)
and **loudness** separately — no delta predicts a level change, and
roughness easily reads as loudness, so volume-match by ear (or RMS)
before judging character. 44.1k–192k material carries the B1 verdicts
(32k rides the not-gate-verified ÷12 tap; DSD is untouched by
design). Order: **stock V1.3 (re-anchor) → expA → expB1 → expAB →
expA_v11**, ending on stock V1.1 as the reference sound — plus the
zero-flash V1.2 listen as the IIR isolate.

| result | conclusion | next |
|---|---|---|
| expA smooths the highs | rPLL phase-noise mechanism **confirmed** (the DPLL filters it) | refine with A2 (§24.4); expAB shows the ratio's residual share |
| expA: no change | phase noise not dominant *as filtered by this DPLL* (asymmetric — not an absolute exoneration) | weigh expB1 |
| expB1 moves the character toward V1.1 | MCLK/fs ratio mechanism **confirmed** | expAB decomposes; consider making B1 permanent |
| expB1: no change | ratio exonerated | if expA also flat → clock path exonerated (last row) |
| expAB | the two effects in combination | — |
| expA_v11: little/no change (expected) | V1.1's clock is clean → little for the DPLL to filter; expA's effect on V1.3 is attributable to V1.3's MCLK | — |
| expA_v11: audible change | the DPLL's re-timing itself has a signature | interpret expA-on-V1.3 *relative* to this control |
| everything flat | clock path + IIR exonerated as audible factors | the delta lives outside the analyzed set (board/analog/PSU, or perception) — go to the scope capture (§31) before believing any static claim |

### 24.4 The images, their addresses, and the contingency knobs

- **EXP-A** — the reg-cache records are `{u32 reg_no; u8 value;
  pad[3]}` with sequential reg_no, so reg 13's value byte is at
  vaddr `0x804ee438 + 12·8 + 4` = **file `0x4DE49C`**, `0xC0 →
  0xE0`. Soundness: reg 13 has no other writer (the helper reads the
  cache, §16.1; the only kcontrols that could touch it are never
  driven; the live reg-stream logs show reg 13 static at 0xC0), and
  the resume burst re-writes it to the chip at every output-put —
  stronger than a one-shot runtime hook. Bit decode: `[7]
  ns_dither_enb`, `[6] thd_enb`, `[5] jitterelim_en` — 0xE0 flips
  only bit 5.
- **EXP-B1** — ten e7 bytes of **table A**: file offsets
  `0x40E20B + 8·i` (i = 0..9 = 32k…384k), old {5,3,3,2,1,1,0,0,4,4}
  → new {11,7,7,5,3,3,1,1,0,0}. All ten PCM rates → MCLK =
  crystal/(e7+1) = **128·fs** (§20.11 word table). Divisor risk
  note: ÷2/÷4/÷8/÷1 are measured live taps (§20.10.4); ÷6 is
  stock-proven (stock 32k uses e7=5); **÷12 (32k) is only
  firmware-sanctioned** (table E's own 32k entry) — if 32k misbehaves
  under B1, that is why; 44.1k–192k ride purely on measured taps.
  DSD records 10..12 and the spdif table untouched.
- **EXP-AB** = union of A+B1 on the V1.3 base. **EXP-A-V1.1
  control** = the same reg-13 patch on the stock V1.1 kernel
  (crystal-divided MCLK, no rPLL — isolates the jitter-eliminator
  variable on the "good-sounding" baseline).
- **Contingencies (not built; each is a 2-minute
  `build_exp_upt.py` edit):**
  - **A2 — DPLL bandwidth.** With the jitter eliminator on (expA),
    the serial-port DPLL runs at `dpll_bw_serial = 0xF` — the
    **maximum** (stock reg 12 = 0xFA; datasheet default 5, guidance
    "minimum bandwidth that keeps the DPLL reliably in lock"). If
    expA helps imperfectly or adds artifacts: patch the reg-12
    cache byte at file **`0x4DE494`** (`0xFA` → `0x5A` = default,
    then step down `0x4A`, `0x3A`… while confirming lock/playback).
    (`dpll_bw_dsd` = low nibble 0xA is already the default.)
  - **A3 — full reg-13 defaults.** Stock 0xC0 also disables dither
    and THD compensation (identical in all versions, so not a
    sound-question delta); the datasheet default register value is
    `0x20` (all three enabled). As a separate quality knob: reg-13
    byte `0xC0/0xE0` → `0x20`.

### 24.5 Build record, flashing & post-flash verification

Tool: `dps-l2/mod/build_exp_upt.py` (moved from analysis/tools, §29.11) — verify-then-patch
on the gunzipped stock kernel (stock kernel md5 asserted first),
re-gzip (python framing mtime=0/OS=255, matching the
on-device-proven customs), uImage header dsize/dcrc/hcrc rebuilt
(hcrc formula self-tested against stock), in-place ISO surgery:
member rewritten at its LBA, ISO directory-record size field patched
(LE+BE), **UPDATE.TXT kernel md5 recomputed** over the exact new
member (the updater's check — semantics verified against all four
customs), everything else byte-identical (full-image diff audit +
independent `isoinfo` re-verification, incl. "no stray kernel diffs"
and "slack untouched").

Outputs in `dps-l2/firmware/custom/` (total sizes identical to their
stock bases; all four re-audited OK for this revision, §25):

| image | base | patches | kernel-md5 line (UPDATE.TXT) | gunzipped kernel md5 |
|---|---|---|---|---|
| `update_expA.upt` | V1.3 | reg13 → 0xE0 | `a9c859f14e7949b44571984d9352f7a0` | `92c97a83bfdc5c68bf41640e09ef63b8` |
| `update_expB1.upt` | V1.3 | 10× e7 → 128·fs | `ecb8bda85ba652ad0ad5d655d8ae0f15` | `c22dfb458eeaa72dc46ced965c4bb043` |
| `update_expAB.upt` | V1.3 | both | `8925b39ff20435ae99a5421ef24fcd1f` | `41d508297e35bd506d4814726b7a3572` |
| `update_expA_v11.upt` | V1.1 | reg13 → 0xE0 | `816b3e4361bb59306cd911a602e0bc6b` | `0ded487897e3cf7e94726bb1da772e23` |

Stock references: V1.3 UIMAGE md5 `68cf94aa25d7be26e053856eb64aebe7`
/ kernel `377e88b2c5af4917b5b8011bca76588d`; V1.1 UIMAGE
`b06f2f445a3315b7cb90ba78835f4bb4` / kernel
`26a2b11e8b81ff609971e67045734f2d`.

Procedure: same as any previous update (§8). Revert: reflash the
corresponding stock `update.upt`.

The patches change **no log output** (no printk bytes touched), so:

- **expA is log-verifiable**: the §16.6 debug channel (flag
  `0x8058b560`) will show `reg 13` written as **0xE0** in every
  resume burst — positive on-device proof the patch is live (stock
  shows 0xC0).
- **expB1 has no log signature** (the V1.3 samplerate print carries
  no word value); rely on the flash md5s above, or scope MCLK
  (§21.2) if a physical measurement is wanted. If shell access is
  available, a dump of the flashed kernel partition (boot map §3)
  should hash to the kernel-md5 column.

### 24.6 Reproduction

```sh
# static proofs + experiment-image audit (jump tables, rate tables,
# codec_type global, ops-struct deadness, reg-cache, customs reg-7
# prior-evidence check, then verify + fingerprint all images):
python3 dps-l2/analysis/tools/upt_audit.py all
# device-view decode of any .upt (words the driver would send):
python3 dps-l2/analysis/tools/upt_audit.py decode dps-l2/firmware/custom/update_expB1.upt
# (re)build the images (verify-then-patch + full ISO/uImage/MD5 audit):
python3 dps-l2/mod/build_exp_upt.py
```

### 24.7 Device-test round 1 (2026-12-13) — results and the pacing discovery

**Results (owner's listening):**

- **expB1 / expAB — untestable: playback runs at ~0.5× speed** (pitch
  dropped an octave). The B1 word change is the only common factor
  (expAB = A + B1 and also half-speeds ⇒ reg 13 exonerated).
- **expA** (V1.3 + DPLL on, *stock max* bandwidth): "not really
  audible — something changes, but it's still 1.3"; highs still
  harsh with "zing", grainy; lows/mids less defined/lush than V1.1.
- **expA_v11**: good, close to V1.1 (maybe a bit clearer — needs a
  longer A/B against V1.1). The control is clean.
- **V1.2 (stock listen)**: similar to V1.1 overall, differs in
  details — 47.44 kHz "a bit more pleasant", 50 kHz "ok, tiny bit
  more details"; highs fine in both (unlike V1.3).
- Overall verdict: **V1.1 is great; V1.3's only sound advantage is
  "more details"** — which matches the V1.2 finding (V1.3 carries the
  same 50 kHz IIR bit), so the "detail" delta and the "harsh" delta
  separate cleanly: **details ≈ IIR bandwidth; harshness/lushness ≈
  the clock chain.**

**What the half-speed result establishes:**

1. The f7 divider output is **load-bearing for the playback rate
   itself**, not just a DAC-side MCLK/OSR knob — halving it halves
   the pace of the whole chain.
2. One model is eliminated: a DAC that blindly computed
   `FSR = MCLK/128` in the DPLL-off corner would make *stock* V1.3
   (256·fs) play 2× **fast** — it plays correctly. Two models
   survived the round:
   - **M-256** — in the undocumented corner (`jitterelim_en=0`,
     `128fs_mode=0`) the chip's timing assumes `MCLK = 256·FSR`
     (stock correct; 128·fs → half-speed); corollary: V1.1's DAC
     MCLK would be 256fs-class, fed by the external-clock path
     (`R7C1_B → R1C11_OA`, §20.10.3) — and the "128 vs 256·fs
     modulator OSR" delta evaporates.
   - **M-IF** — the V1.3 chain paces the **I2S interface itself**
     (BCLK/LRCK generation derived from an FPGA-fed clock; the SoC's
     `cgu_audio` "ext1" parent and the board's `100m sel` mux are
     the candidates). Halving the FPGA output halves LRCK → the
     slave DAC plays half-rate cleanly. Under M-IF, V1.1's `'a'`
     128·fs output is plausibly the *SoC AIC's* master/reference
     clock, and the datasheet's synchronous condition
     (MCLK = 128·FSR + DPLL bypass) is exactly the V1.1 system
     design.
3. Either way, **the B1-style ratio experiment is not directly
   runnable via the f7 table** (pacing follows it). The
   datasheet-sanctioned way to run 128·fs is `128fs_mode` (reg 10
   bit 4, "synchronous mode: the DPLL can be bypassed if the incoming
   PCM audio is synchronous to MCLK with MCLK=128FSR") — **B3**
   (§24.8) tests that *and* discriminates the models.

**Why expA's null does not exonerate phase noise:** expA enabled the
DPLL at the **stock** `reg 12 = 0xFA` → `dpll_bw_serial = 0xF` =
**maximum** bandwidth. Per the datasheet, "For best performance, the
DPLL bandwidth should be set to the minimum setting that will keep
the DPLL reliably in lock" — at maximum bandwidth the DPLL tracks
jitter almost transparently and filters almost nothing. expA ≈
still-1.3 is therefore the *expected* result under the phase-noise
hypothesis, not evidence against it. Note also that stock V1.3 runs
the DAC in an **undocumented corner** (`jitterelim_en=0`,
`128fs_mode=0`, MCLK = 256·fs — the documented DPLL-bypass condition
is 128·fs only); both A2 and B3 move the chip from that corner into
*documented* operating modes (jitter-eliminator mode /
synchronous-128·fs mode respectively).

### 24.8 Round-2 images (built + verified, same pipeline as round 1)

| image | patches (file offsets) | tests |
|---|---|---|
| `update_expA2d.upt` | reg13 `0x4DE49C` → 0xE0; reg12 `0x4DE494` `0xFA→0x5A` (bw 5 = datasheet default) | jitter eliminator ON at a *filtering* bandwidth |
| `update_expA2l.upt` | reg13 → 0xE0; reg12 `0xFA→0x1A` (bw 1 = lowest) | maximum jitter filtering (unlock → fall back to A2d) |
| `update_expB3.upt` | B1's ten e7 bytes + reg10 `0x4DE484` `0x00→0x10` (128fs_mode) | speed/pacing discriminator + sanctioned 128·fs run |

Fingerprints (`upt_audit.py verify`): A2d kernel
`0abe1ea4f0dcf4d445b9fed62352b8a2`, member
`3229f28724c446c3a493b156aa1823f9`; A2l kernel
`c1c88c29b8870c784c07325c21d74d76`, member
`755efab02fda171f0ba869b7cb0be6ea`; B3 kernel
`f9d64b03567223f1f1eaa3fea028c439`, member
`4491edc8d4d41fcef85ed1db22e2cbdc`. Unlock behavior note: reg 14 =
`0x8A` → `soft_stop_on_unlock=0`, so a DPLL unlock at A2l degrades
audibly (clicks/dropouts) rather than muting — that itself is a
diagnostic (the input clock is too jittery for bw 1; record it and
use A2d).

### 24.9 Device-test round 2 (2026-12-13) — mechanisms confirmed

**Results (owner's listening):**

- **expA2d** (DPLL on, bw 5): sounds good — treble a bit better, not
  as thin or as bright as stock V1.3.
- **expA2l** (DPLL on, bw 1): even better — more bass, treble
  controlled much better, background more detailed, sounds smooth.
  **Both A2 configs stayed locked.** Residual: still some harshness
  on treble-heavy tracks that V1.1 doesn't show.
- **expB3** (B1 + `128fs_mode`): **still slowed down** — "a bit
  differently", still not listenable.

**Interpretation — the model is settled:**

1. **Phase-noise mechanism CONFIRMED.** The improvement is monotone
   in DPLL bandwidth (stock 15 → 5 better → 1 better still), with no
   unlock at bw 1. Stock V1.3's harshness/thinness/brightness is
   substantially **jitter from the synthesized clock domain reaching
   a DPLL-off modulator** — and it is filterable. The mitigation is a
   confirmed, tunable **2-byte kernel patch** (reg 13 → 0xE0, reg 12
   → low `dpll_bw_serial`).
2. **M-IF CONFIRMED.** B3 told the DAC "MCLK = 128·fs" and the
   playback rate stayed halved (with a changed artifact character —
   the DAC's internal ratio handling shifted while the interface
   stayed half-paced). So in V1.3 **the I2S interface itself is paced
   by the FPGA's divided, rPLL-derived clock**, and the datasheet's
   synchronous-128·fs DPLL-bypass design describes the **V1.1 system
   architecture**. Consequences: (a) the MCLK/fs ratio is not
   testable or changeable from V1.3 software; (b) V1.3's *entire*
   audio chain — interface clocks included — runs in the synthesized
   domain (broadband exposure, consistent with the grainy/less-
   defined character); (c) the **V1.1 clock-chain transplant** is
   the structural fix, with confirmed motivation (→ §25).
3. **The residual gap** (A2l still harsher than V1.1 on treble-heavy
   content): the part the DPLL cannot filter. Candidates: the
   disabled dither/THD-comp (stock `0xC0`; datasheet defaults = on),
   the 50k IIR's interplay with a cleaned-but-not-clean clock, and
   the DPLL's own floor. The DPLL is a bandage on a synthesized
   domain — it fixes most of the symptom, not the source.

### 24.10 Round-3 images and the path to "1.1 sound with 1.3 details"

| image | patches (file offsets) | probes |
|---|---|---|
| `update_expA3L.upt` | reg13 `0x4DE49C` `0xC0→0x20` + reg12 `0x4DE494` `0xFA→0x1A` | A2l + full datasheet reg-13 defaults (jitter elim ON, dither ON, THD comp ON) |
| `update_expA2l47.upt` | reg13 `0xC0→0xE0` + reg12 `0xFA→0x1A` + reg7 `0x4DE46C` `0x42→0x40` | A2l + V1.1's 47.44 kHz IIR — the "pleasant vs details" knob on the cleaned clock |

Notes: A2l/A2l47 keep V1.1's dither/THD *state* (off) — matching the
reference sound; A3L deviates toward datasheet defaults. The reg-7
patch is cache-byte-only: the code-side `0x42` force lives in the
never-driven `ES9038_PRO FIR Filter` put (§16.2) — the live writer is
the resume cache loop (§16.1), so the cache byte alone carries it
(the customs' extra code-side immediate patch was belt-and-braces on
a dead path). Fingerprints (`upt_audit.py verify`): A3L kernel
`421a128fad87de707a19f2802b809b53`, member
`ebc0538c354545b57be331222f6bd4e0`; A2l47 kernel
`1c62402aaefe0031a1328242dd26fd08`, member
`468d6c3e47d98e7012ab519c980aeab3`. (The round-1 images were removed
from `custom/` after testing — every image is reproducible from its
spec via `build_exp_upt.py`; their fingerprints stay recorded in
§24.5.)

**The goal decomposed** (owner: *"1.1 sound with the details of
1.3"*): *1.3 details* = the 50 kHz IIR bit (the V1.2 finding) +
V1.3 userspace (identical DSP anyway, §22.4); *1.1 sound* = the V1.1
clock-chain architecture — interface + MCLK from divided crystals,
chip in its documented synchronous mode — approximated by A2l's DPLL
bandage (close, residual harshness remains). Two paths were laid
out: a keeper selection among A2l/A3L/A2l47 (a 2–3-byte permanent
patch), and **C1 — the V1.1 clock-chain transplant into the V1.3
kernel** as the structural fix. C1 was built, debugged on device and
verified (§25); the shipped answer became the **two-firmware settings
layer** (§29): the 1.1-clock base is C1 itself, and the 1.3-clock
base ships the A2l register set as its default, with every knob
(IIR bandwidth, DPLL bandwidth, the reg-13 bits) now a UI row —
so the "keeper" question is answered per-listener, per-track, in the
settings menu instead of in a reflash.

## 25. C1 — the V1.1 clock-architecture transplant into the 204 custom (`update_c1.upt`)

The structural fix for the confirmed clock-chain mechanism (§24.9):
overwrite the 204 custom's (V1.3 + dpsmod) FPGA image with **V1.1's**
and port V1.1's driver cluster, so the companion runs the
divided-crystal chain while everything else stays V1.3/dpsmod.
Builder: `dps-l2/mod/build_c1_upt.py` (moved from analysis/tools, §29.11) (verify-then-write
throughout). The build went through four revisions — each failure is
documented because each one taught a device-proven lesson that is now
a builder invariant.

### 25.1 Scope and the 204 IIR audit (the verification half)

- **204's IIR switch is correct.** With the round-2 writer map (live
  writer = the resume cache burst, §16.1; the code-side `0x42` forcer
  is the never-driven FIR Filter put, §16.2; `set_mute` RMWs only bit
  0 from the cache): 204's reg-7 cache byte = **0x40** (shape 010,
  iir_bw = 00 → 47.44 kHz — V1.1's setting), the dead-path immediates
  were also patched belt-and-braces (`andi 0x1d→0x1f` @`0x8034bf40`,
  `ori 0x42→0x40` @`0x8034bf44` — matching V1.1's own values), and
  the full reg-cache diff vs stock V1.3 shows **only one other
  delta: reg 6 = 0x4e** (bits [2:0] `volume_rate` 2→6 — the dpsmod
  volume-ramp speedup, ≈375 → ≈6000 dB/s at 48 kHz; audio-neutral in
  steady state, deemph bits untouched). The 204 image carries exactly
  what it should.

### 25.2 What the recon changed vs the original sketch

1. **The "expected tag" is not an `ori 0xa66c` constant.** V1.3's
   `program_ram` (`0x803531f0..0x8035346c`) reads the FPGA image tag
   via a register read `f(0x13)` and compares it as **two byte
   immediates** (`>>8 == 0xa6`, `&0xff == 0x6c`) — at the *pre-upload*
   "skip if already running this image" check (`0x80353270/0x80353278`)
   and again at the *post-upload* verify (`0x803533d4/0x803533e0`).
   The tags live in the images themselves at offset 0xab90 (V1.3:
   `a6 6c`, V1.1: `1c 8e`; V1.1 also carries it in its header word
   @4). C1 patches the four byte-immediates `0xa6→0x1c`,
   `0x6c→0x8e`. Both directions stay correct: cold boot → no tag
   match → upload → verify 0x1c8e; warm reboot → the FPGA still
   reports 0x1c8e → skip upload. (The first check, `f(0x11) ==
   0x0900281b`, is the FPGA's IDCODE — version-independent,
   untouched.)
2. **The dead region ends earlier than remembered.** The dead
   `Audio_Filter_stage1/2` span is `0x8034bfa4..0x8034c26c` — live
   snd-layer functions at `0x8034c26c`/`0x8034c290` (jal'd from
   `0x803553xx/0x80355bxx/0x80355exx`) bound it; zero outside
   references into the true span (branch/jal scan). **Corrected again
   in §25.8:** "dead" was judged from *stock* liveness only —
   dpsmod's NOS entry resurrects the stock `Audio_FIR_Init` trampoline
   @`0x8034c250`, whose two targets sit inside this span, so v1/v2
   wedged the player on NOS select; v3 moved the cluster out and left
   the span stock.
3. **V1.3's enable has an already-enabled short path** (flag
   @`0x8058b844`) that tail-jumped to `spi_write(0xC00)` — a
   V1.3-blob re-init word — and skipped the saved-rate re-apply.
   Simply NOPing it (as first sketched) would lose the rate on
   resume. **v1** turned the short path's `beql` into an
   unconditional `b` to the full power-up path; **v2** (the kept
   design, §25.7) instead re-applies only the saved rate — matching
   V1.1's own enable semantics.
4. **V1.1's enable sends no FPGA words** (verified by disassembly:
   its only spi_write callers are `set_samplerate` and a separate
   "set_gpo" helper @`0x803531f4`), confirming the design's premise
   that the V1.1 image needs no enable-time init frames. The three
   V1.3 init sends (the 0xC00 tail-jump — now dead code — and the two
   jals at `0x80353dc8/0x80353ddc`) are neutralized;
   `set_signal_type`'s site `0x80353ebc` stays untouched (dead
   function, §20.1).
5. **Compatibility facts established by disassembly:** pdata layout
   identical (pins at +0x28/+0x2c/+0x30/+0x34, power fn-ptr at +0x8,
   pdata global `0x8058b840`, spdif-flag global `0x8058b848` — the
   latter *written by a live setter* @`0x80353edc` with 6 jal
   callers, so the ported table-select works for SPDIF too); helpers
   `0x801f9850` (gpio), `0x801e6c10` (udelay 10), `0x801e6be0`
   (udelay 1000) **byte-identical** in V1.1 and 204 (their jals copy
   unchanged); V1.3's saved-rate global is `0x804f9aec` (V1.1 used
   `0x804f9ac8`) — the ported store's offset is remapped; the ops
   struct @`0x8042f760` confirmed dead with a window-based pointer
   scan (re-verified after fixing the adjacent-pairs-only scanner bug
   that also hid the blob pointer: `lui 0x804f + addiu -0x1170`).
6. **Tables:** V1.1's two 12-byte-entry rate tables (16-entry PCM/DSD
   @`0x8041e200`, 9-entry SPDIF @`0x8041e194`; word =
   `rec[8]<<4 | rec[7]<<5 | rec[9] | rec[6]<<6 | rec[5]<<7 |
   rec[4]<<8`) are hosted verbatim in the dead V1.3 codec-table
   rodata @`0x8041e26c/0x8041e32c` (tables B..G die with V1.3's
   `set_samplerate`; table A left intact anyway; the only other
   reference in the span — the spdif setter's printk string
   @`0x8041e4cc` — lies outside the hosted range and is preserved).
   The V1.1 table's own divisor codes match the corrected
   PCLKB1-relative law at a glance: e.g. 352.8 kHz carries code 0
   (`'a' = PCLKB1/2`) where V1.3's table A carries f7=4
   (`F6 = PCLKB1/2`), the same ratio (§20.10.2/§20.10.4).

### 25.3 The patch manifest (all verify-then-write)

| # | change | where |
|---|---|---|
| 1 | FPGA image ← V1.1's (44,032 B, md5 `3e1c9453dfc2a2e6dd402b4d3ef7130f`) | file `0x4dee90` |
| 2 | expected image tag `0xa66c→0x1c8e` (4 byte-immediates) | `0x80353270/78`, `0x803533d4/e0` |
| 3 | V1.1 `spi_write` (9-bit, 268 B, 0 remaps) relocated (v1/v2 @`0x8034bfa4`; **v4: `0x80353a28`**, §25.9) | → dead home |
| 4 | V1.1 `set_samplerate` (83 words / 332 B) relocated, 12 word-remaps: table ptrs → `0x8041e26c/0x8041e32c`, saved-rate sw → `0x804f9aec`, `jal spi_write` → cluster, `jal printk` ×2 → `0x803cb4c8`, 3 string ptrs → hosted rodata (v1/v2 @`0x8034c0b0`; v3 @`0x80024d38`; **v4: `0x803d5d34`**, §25.9) | → dead home |
| 5 | V1.1 tables + printk strings hosted in dead rodata | `0x8041e26c..0x8041e3fa` |
| 6 | `set_samplerate` callers redirected (enable/snd/spdif) | `0x80353de8`, `0x803550d4`, `0x80356088` |
| 7 | enable: init-word jals NOPed; short path → rate re-apply only (v2) | `0x80353dc8`, `0x80353ddc`, `0x80353c60` |
| 8 | A2l register set: reg13 `0xC0→0xE0`, reg12 `0xFA→0x1A` | file `0x4de49c`, `0x4de494` |

Kept from 204: reg 7 = 0x40 (V1.1's 47.44 kHz IIR), reg 6 = 0x4e
(dpsmod volume ramp), rootfs/userspace, all other dpsmod kernel
hunks (the hunk map proves none intersect C1's write regions).

### 25.4 Audit performed

- Pre-write: every patched word asserted against the 204 kernel
  (values recorded in the builder); cluster/hosting/blob destinations
  asserted **byte-identical to stock V1.3** (proving no dpsmod hunk
  intersects); source anchors asserted (prologues, tail delay slots,
  string contents, blob md5s).
- Post-write: kernel diff vs 204 = **0 bytes outside the declared
  spans**; ISO diff = member span + dir-record size + md5 line only;
  slack untouched; uImage hcrc/dcrc recomputed; the relocated cluster
  disassembled from the built image and read back instruction-by-
  instruction (9-bit loop, hosted table pointers with counts 9/16,
  the `0x804f9aec` store, the internal `jal` to the spi_write home,
  printk retarget); tag sites read back as `addiu …, 0x1c / 0x8e`;
  enable region read back; reg bytes read back
  `0x1a/0xe0/0x40/0x4e`.
- One build-time assert fired and was fixed before any write: V1.1's
  `set_samplerate` is 83 words (332 B), not 84 — the tail check caught
  the off-by-one against enable's prologue.

### 25.5 Fingerprints & reproduction

```text
update_c1.upt  (v4, playback + NOS fix)   kernel md5 f9e7e7df2948a8f44495cb39a6a70d3e
                                         member md5 654f46785d058a4eb1be06818e354461
(v1: kernel 8982ffe693f4b69a4b8a3a6a7089da74 — NOS hang, §25.8;
 v2: kernel bac2b4035f9ad133574f9923fd5dc621 — NOS hang, §25.8;
 v3: kernel 2ae0cf2014d38e9c0aa1544cf8b8c618 — playback dead, §25.9)
rebuild: python3 dps-l2/mod/build_c1_upt.py
```

Post-flash device log check (§16.6 debug flags): V1.1-style
`[HBC2500] hbc2500_set_samplerate …` lines from the ported code, and
program_ram's "already this image" skip path on warm reboots.

### 25.6 Expected behavior, failure modes, and variants

- **Expected**: boot as 204/V1.3 does (all userspace identical); FPGA
  programmed with the V1.1 divided-crystal chain; PCM and SPDIF rate
  words in V1.1's 9-bit format; DPLL on at bw 1 (A2l) as a
  belt-and-braces filter on top of the clean chain; IIR 47.44 kHz.
  Failure mode is audio-path-only (probe-time, not boot); stock or
  204 reflash recovers.
- A flagged enable re-applies **only the saved rate** (fast, no FPGA
  config-bus traffic, no power calls) — V1.3's short-path philosophy
  with V1.1's rate re-apply. Neither stock version ever runs
  `program_ram` mid-session (V1.3's flagged path sends a single
  12-bit word; V1.1's enable never calls program_ram at all) — a
  latent hazard in v1's "replay the full path" design, fixed in v2
  and kept in v3/v4 even though it turned out not to be the NOS
  hang's cause.
- **Variants** (each a 2-byte change to the builder): *pure C1* —
  reg13/reg12 back to `0xC0/0xFA` (V1.1's own DPLL-off state;
  isolates the transplant's effect from the A2l filter); *C1 + 50 kHz
  IIR* — reg7 `0x40→0x42` (the "1.3 details" bit). The shipped
  settings firmwares make both of these UI rows instead (§29).
- Known residual unknowns (listening questions, not correctness
  questions): whether the FPGA retains its runtime word across
  suspend (handled either way by the rate re-apply), and how much of
  A2l's filter is still wanted on top of the clean chain.

### 25.7 Device round 1 (C1 v1): the NOS hang — the v2 enable hardening

**Finding (owner's device, C1 v1):** selecting NOS froze the player —
UI unresponsive, no button reaction, but the backlight timeout still
fired (kernel alive; one app thread blocked forever). IIR selections
did not hang; NOS hung identically with IIR 50 and 47.44.

**Initial diagnosis — wrong, kept for the record.** The first theory
was that the NOS *selection* forces an audio-pipeline restart which
re-enters `enable()` with the already-enabled flag set, and v1's
merged short path then replayed the full cold sequence
(`program_ram`'s GPIO tag-readback and 44 KB re-upload against a
*streaming* FPGA) mid-session. **Wrong — the NOS path never calls
`enable()` at all; superseded by §25.8** (the real cause: the v1/v2
cluster overwrote the `Audio_Filter_stage1/2` bodies that dpsmod's
NOS entry calls via `Audio_FIR_Init`). The mechanism was never
exercised — but the *design error it exposed was real*: neither
stock version ever runs program_ram mid-session. The v2 hardening
fixes that latent hazard and stays in v3/v4.

**Hardening (built as v2, kept):** restore the original `beql` flag
check (cold path untouched: power-up + program_ram + rate) and rewire
the flagged path — the old restore block at `0x80353c68` — to jump
directly to the saved-rate re-apply:

```text
0x80353c60  beql v1, zero, 0x80353c90   (original, restored)
0x80353c68  move s3, v0                 (epilogue flag-store needs s3)
0x80353c6c  b    0x80353dc8             (-> nop, nop, jal set_samplerate(saved))
0x80353c70  nop                         (delay slot)
```

The rest of the old restore block (`0x80353c74..0x80353c8c`, incl.
the dead `j spi_write(0xC00)` tail) is unreachable (verified: no
branch targets into it). Verified in the built image by disassembly;
cold path byte-identical to v1's.

Along the way the settings layer's kernel surface was mapped for the
audit trail: the live ALSA control puts (`ES9038_PRO FIR Filter` put
@`0x8034bee8` — the reg-7 shape/IIR setter, ending in an immediate
`es9038_pro_i2c_write` @`0x8034b78c` = the cached value pushed via
the real I2C stack at `0x802e50cc`; `Set Dpll` put @`0x8034cd58`;
`Enable Spdif In` get @`0x8034bea0` reads the read-only regs 73/74;
the DoP transcoder toggle @`0x8034c968` = RMW of reg 54 bit 7 "DoP
Bypass", called from the snd layer on format changes), the control
table at `0x8041d980+`, and the "Automatic/Manual Set DPLL" strings
are dead (zero live references — no DPLL polling anywhere). The
complete control decode is §16.8–16.9.

### 25.8 The real NOS root cause: dpsmod decoded from its artifact — the complete hunk map (v3)

**Trigger.** The owner corrected the record: stock V1.3-base images
(incl. A2l) show only "Sharp Decay"/"Slow Decay" in the filter menu —
**NOS and every extra filter entry are the owner's own dpsmod
additions** (present only in 204-based images), so the proposed
A2l-fallback test was impossible. The mod sources are not part of the
analysis tree, so the mod was decoded from its artifact: a full
byte-diff of the 204 kernel vs stock V1.3.

**The complete dpsmod kernel patch set** (first full enumeration:
10 hunks, 436 bytes):

| # | site | change |
|---|---|---|
| 1 | `0x8034b704` | `lw a0, i2c_client` → `j 0x803d5c74` — IIR-merge stub: on reg-7 writes, merge the caller's `iir_bw` bits [2:1] into the cached value |
| 2 | `0x8034bc58` | `beqz` → `j 0x803d5bac` — filter-menu value dispatch (below) inside `es9038_pro_digital_filter_put` |
| 3 | `0x8034bcb8` | `jal i2c_write(7)` → `j 0x803d5c44` — stub: raw-write reg 37 = 0 (programmable FIR off), then push cached reg-7 |
| 4 | `0x8034bf40` | `andi 0x1d` → `andi 0x1f` — the FIR-put "NOS off" restore path keeps the IIR bits (stock clears them) |
| 5–6 | `0x8034c9dc..0x8034ca18`, `0x8034ca57..0x8034ca8b` | DoP handler reworked: reg 54 written as an RMW of the read-back byte with bit 7 (DoP Bypass) forced clear in one branch, set in the other (V1.3 wrote a fixed 0) |
| 7 | `0x8034cb30` | `b +0xd` → `j 0x803d5ba0` — DoP tail inserts `v1 = (v1 & 0xf) \| 0x50` |
| 8 | `0x803d5ba0..0x803d5d2f` | **400 B of new code** (+ a scratch byte @`0x803d5f00`) in the dead zero gap `0x803d5b9c..0x803d6000` — past `_etext` (`0x803d4144`), i.e. in rodata territory, but executable (MIPS kernel image, no NX) and device-proven |
| 9 | `0x8041d608..0x8041d623` | the **stage-1 FIR table rewrite** (the table lives @`0x8041d5a4`; these are taps 25–31) — idx 25/28–31 zeroed, idx 26/27 ← `0x7fffffff` (Q31 +1.0). (An earlier pass misread these 7 words as a control-max raise — no max-raise exists or was needed; §16.8) |
| 10 | `0x804ee464/0x804ee46c` | reg-cache bytes: reg 6 `0x4a→0x4e` (volume ramp), reg 7 `0x42→0x40` (47.44 kHz IIR) |

**The mod's filter menu, decoded** (`es9038_pro_digital_filter_put`,
control value 0–10):

- **0–4, 6, 7** — the stock shape dance, unchanged: reg 7 =
  `(reg 7 & 0x1f) \| (value << 5)`, with stub #3 also raw-writing
  reg 37 = 0 on the way; mute (reg 16/17 = 0xff) → 201 ×
  udelay(1000) ≈ 200 ms → write → 200 ms → unmute.
- **5** — skipped (stock gap).
- **8 = NOS** — save reg 16/17, mute, 200 ms, **`jal Audio_FIR_Init`
  @`0x8034c250`**, **`jal 0x8034bee8` with value 1** (the FIR-put
  body), 200 ms, unmute. Two stock functions do the real work:
  - `Audio_FIR_Init` = `{ Audio_Filter_stage1();
    Audio_Filter_stage2(); }` — uploads the 128-word and 16-word
    coefficient tables (stock rodata @`0x8041d5a4`/`0x8041d7b8` — the
    data of the never-wired `Audio_FIR_Filter_Switch`/`stage1/2`
    controls) into the ES9038's programmable-FIR RAM: codec I2C
    regs 32–36 = address + 4 data bytes per word, reg 37 = `prog_we`
    per word, final reg 37 = the even-latch value;
  - the FIR-put body with value 1 clears the reg-7 shape bits
    (shape 000 = the programmable-FIR position) and writes
    **reg 37 = 5 = `prog_en` \| `stage2_even`**.
  So dpsmod "NOS" is the ES9038's **custom 144-tap programmable FIR**
  — not raw OSF bypass (the datasheet's `bypass_osf` requires
  8×fs-oversampled input, which this transport cannot supply). Pure
  codec I2C: no FPGA words, no spi_write, no enable. The table
  *contents* are the mod's own 2-tap unity pulse — the stock tables
  they displaced are decoded in §26.2.
- **9/10** — IIR corner 47.44 / 50 kHz: reg 7 bits [2:1] ← 00/10,
  the same mute/write/unmute dance (these jump to `0x8034bcc0` and
  never touch the old cluster span — which is why they worked on
  v1/v2 while NOS hung, with either IIR value).

**Why v1/v2 hung.** The C1 cluster was placed at
`0x8034bfa4..0x8034c1fc` — exactly the bodies of `Audio_Filter_stage1`
(`0x8034bfa4..0x8034c0f7`) and the head of `Audio_Filter_stage2`
(`0x8034c0f8..`). "Dead" was judged from stock liveness (no stock
caller) — but dpsmod's value-8 path resurrects `Audio_FIR_Init`,
whose two targets are precisely those bodies. On v1/v2, selecting
NOS therefore (1) called the relocated V1.1 `spi_write` with the NOS
path's leftover register state as arguments — a garbage runtime word
to the FPGA, reconfiguring the clock chain mid-stream — and (2)
tail-jumped to `0x8034c0f8` = set_samplerate+0x48, executing the V1.1
function from an arbitrary interior entry with garbage registers.
Both inside the amixer ioctl (process context) → the app thread
blocked forever: frozen UI, live kernel (the backlight timeout still
fired) — exactly the reported symptom. A second channel exists — a
dead, unreferenced function-address array at `0x8042f580..0x8042f7bc`
also lists stage1/2/`Audio_FIR_Init` — inert (0 refs), and correct
again once the bodies are restored.

**Fix (C1 v3).** Relocate the cluster out of the codec driver
entirely. v3's chosen home (the dead .text span
`0x80024c2c..0x80025170`) turned out to be fatally wrong — §25.9;
the v4 homes are there. `Audio_Filter_stage1/2` + `Audio_FIR_Init`
are left stock (now a builder assertion).

### 25.9 Device round 2 (C1 v3): the copy_page reserve — mechanism-level homes (v4), device-verified

**Findings (owner's device, C1 v3):** on every digital filter, press
play → progress bar stays 00:00, the playing animation runs, no
sound. NOS itself applied (mute gap + custom FIR engaged) but
playback stayed dead. Shutdown after any play attempt hung at the
SEE YOU screen — without a play attempt, shutdown was clean.
Flashing another firmware crashed the updater.

**Root cause.** The v3 home `0x80024c2c..0x80024e84` sits inside
`__copy_page_start..__copy_page_end` — kallsyms: `copy_page` =
`__copy_page_start` @`0x80024c28`, `__copy_page_end` @`0x80025170`
(the twin `clear_page` reserve is `0x80024b00..0x80024c28`). Those
bracket symbols exist precisely so the MIPS uasm patchers can fill
the region at boot: `build_clear_page()`/`build_copy_page()`
(`0x80527b28`/`0x8052808c` in kallsyms) generate the real page-copy
routine into the placeholder (`j .` = spin-if-called-before-patch,
then the reserved nop tail) during early CPU init — **every boot**.
Boot-time patching overwrote the relocated `spi_write` and the head
of `set_samplerate` before the audio driver ever ran. Symptom
mechanics: the rate word never reached the FPGA → no I2S clocks →
DMA never advances → 00:00/no sound with the animation running;
every audio-touching path then wedged (the SEE YOU shutdown hang
after a play attempt, and the flash crash downstream of the same
state). NOS still applied because that path is pure codec-I2C and
never touches the cluster.

**The scanner lesson (cost: one device round).** A `j .` entry + a
long nop tail + a kallsyms name is not a "neutralized removed
function" — it is **reserved scratch for runtime code generation**.
Static dead-space claims must additionally check (a) kallsyms for
`__x_start..__x_end` bracket pairs and `build_*` patcher functions,
and (b) references to the *entry* address, not just into the span.
Both are now permanent builder invariants (an explicit reserve check
from kallsyms, applied to every home) — codified in §27.4.

**Fix (C1 v4).** Two homes whose deadness is **mechanism-level, not
scan-level**:

```text
spi_write       -> 0x80353a28  (268 B)
  inside V1.3's own hbc2500_set_samplerate body (0x80353a28..0x80353c28)
  — dead *because C1 redirects its only three callers*; the switch
  jump-table @0x8041e1a0 and the dead ops-array word @0x8042f7a4 are
  the only other references, both inert. Real compiled .text;
  204 == stock V1.3 there; ends 0x80353b34, clear of enable (0x80353c2c).
set_samplerate  -> 0x803d5d34  (332 B)
  the tail of the dpsmod's own hosting gap (0x803d5b9c..0x803d6000):
  all-zero in 204 and stock V1.3, zero references under the full
  six-lens scanner, no kallsyms symbol inside (not a patch target),
  and device-proven executable — the mod's own code runs at its head
  (0x803d5ba0). Ends 0x803d5e80, clear of the mod's delay slot
  (0x803d5d30) and scratch byte (0x803d5f00).
```

Everything else is unchanged from v3 (the v2 enable hardening, the
stage1/2 restoration, tag repoint, blob swap, A2l regs, rodata
hosting). Verified in the built image by disassembly: both homes'
prologues, the internal `jal 0x80353a28`, the three redirects →
`0x803d5d34`, the copy_page reserve left stock, the `Audio_FIR_Init`
trampoline + stage1/2 prologues, and the v2 enable region.

**v4 verified on device (2026-12-14):** playback clean on every
filter, NOS applies with the expected two-stage ~0.5 s gap (mute →
stage-1 upload → brief sound → stage-2 upload + engage → sound
restored) and plays normally, shutdown clean. **C1 v4 is the working
base** — the 1.1-clock half of the settings-layer firmware pair
(§29.5) is built on exactly this kernel.

## 26. The settings-surface deep dive and the 204 filter-menu audit (2026-12-14)

Before building the settings layer, three decode jobs: the kernel's
ALSA control surface (→ §16.8–16.9: the DPLL selector needs zero
kernel work; THD C2/C3 controls already exist; amixer max was 15 all
along), the app-side filter wiring (→ §22.5: the stock labels are
crossed and the mod's picker already compensates), and the FIR-table
truth (§26.2, correcting §25.8's first table attribution). Everything
here is static analysis of the stock V1.3 kernel/`hiby_player` plus
the artifacts extracted from `update_204.upt` itself.

### 26.1 The 204 filter-menu audit — verdict: done properly

The shipped `libdpsmod.so` (21,160 B, stripped, `DPSMOD_FINAL`) was
extracted from `update_204.upt`'s rootfs and decoded:

- **Patch discipline intact**: the patch descriptors are
  `{app_addr, stock_word, mod_word}` triples; **54/54 orig words
  match the stock binary exactly** — verify-then-patch, the same
  discipline as the kernel patcher.
- **The picker mapping is 100% correct.** The label array (.so
  vaddr `0x245e0`) is in data33 order: {Fast Min-Phase, Slow
  Min-Phase, Fast Linear, Slow Linear, Apodizing, Hybrid, Brickwall,
  NOS} → the stock values `{2, 3, 0, 1, 4, 6, 7}` + the mod's 8.
  Because the list is ordered min-phase-pair-first, every label
  lands on its datasheet-correct shape — the mod **compensated the
  stock crossing (§22.5) by list order** instead of patching the
  value table. Silicon-corroborated: 'Fast Min-Phase' = mixer 2 =
  0x4X base (§16.7), 'Slow Linear' = mixer 1 = 0x2X (§17.9).
- **The NOS slot trick**: the patch at `0x48a4b4` turns
  `addiu v0,v0,−0x7d04` (labels[0] := "fast roll-off, linear phase")
  into `addiu v0, zero, 8` — labels[0]'s stack slot doubles as
  `values[7] = 8` (NOS); the index bound widens `sltiu a0, 7 → 8`
  @`0x48a54c`. Safe: `labels[]` is stack-local and its only other
  reader, the log's label fetch @`0x48a570`, is pinned to a constant
  (`lw a3, 0x38(sp)`). Consequence: the *stock* log line now prints
  one label for every apply — cosmetic; `DPSMOD_FINAL` gates the
  mod's own logging anyway.
- The click machinery matches the §19.4 inventory exactly (dispatch
  relocation with `sll s0, t0, 2` kept and the stock table-base load
  neutralized @`0x4a66b0`; row bound `sltiu s1,v1,8 → 0xa` @`0x4a667c`;
  the `tr_count`/`tr_lbl`/`tr_create` hook sites), and the
  `lg_system_data_get` (`0x4212c0`) / `prep_list_clear` (`0x41fa40`)
  prologues are pinned to the app gp constant `0x772060` — the "call
  app code from the .so" enabler (§19.0).

**Warts (all non-blocking, in rough order of worth-fixing):**

1. The cycler patches (`0x4a6864–74` — the original 8-filter cycle
   math, restored at v11) are still applied, but the v12 picker owns
   the Digital Filter row (case[1] = the picker trampoline).
   **Confirmed dead on device (2026-12-14)**: the row opens the
   picker on ENTER, no button combination does one-press stepping
   (the UI is the 5 front + 5 top buttons, no touchscreen), and other
   rows (Update Library: Manual/Auto) still cycle fine — the stock
   case machinery is healthy; only the filter row's entry was
   repointed. The three patched words are dead patch surface: a
   cleanup candidate, or a future "step mode" by repointing case[1]
   back.
2. The stock crossed table remains underneath everything — the
   `my_tv` display hook is load-bearing; any unhooked display path
   would show crossed names.
3. The app-log label is now constant (above).
4. The IIR row labels ("47.44 / 50 kHz") don't note the fs/44100
   scaling — at 48k-family rates the corners are 51.6 / 54.4 kHz.
5. Architectural: shapes + NOS + IIR multiplex one control's value
   space. It works and is silicon-verified, but the settings layer
   uses dedicated surfaces where they exist (`Set Dpll` §16.9; the
   reg-13 merge cave §29.1).

**About-rebrand history — closed.** The display-time matcher
(`my_tv`) never fired for the About screen's version string (that
screen renders through a different litegui call than the
`lg_lv_set_textview` GOT slot the hook wraps), and the earlier direct
overwrite of the value source crashed the firmware outright (§17.5
addendum) — it never worked, and is parked by owner decision (skip
until everything else is done). The leftover '2.0.3' UTF-16 string in
the `.so` is inert. If ever revived: find the About screen's actual
render call first; do not patch the value source.

**Kernel side** (§25.8): the dispatch (0–4/6/7 shapes, 8 = NOS,
9/10 = IIR fold), the volume-save/mute/write/unmute discipline, the
reg-7 cache coherence, and the reg-37 stub are all correct; the
reg-cache diff vs stock is exactly reg 6 (volume ramp) + reg 7 (the
mod restored the datasheet-default 47.44 kHz IIR — stock V1.3 ships
50 kHz as its default).

### 26.2 The FIR-table truth (corrects §25.8's first table attribution)

The "stock tables are degenerate" reading in §25.8 took the tables
from **204** — i.e. after dpsmod's hunk 9. The real stock V1.3
stage-1 (`0x8041d5a4`, 128 words) is a **designed 8-phase
minimum-phase pulse**, which the mod replaced with the 2-tap unity
pulse to build NOS:

| | stock V1.3 | 204 (dpsmod) |
|---|---|---|
| stage-1 nonzero taps | idx 25–31 (7) | idx 26, 27 (2) |
| values (Q31) | +0.2118, +0.6521, +0.7116, +0.3357, +0.0812, +0.0122, −0.0046 | +1.0, +1.0 |
| structure | one coefficient per output phase (1–7), tap position 3 | phases 2–3 only, tap position 3 |
| DC gain | 2.000000 | 2.000000 |
| passband (44.1k) | −0.14 dB @10k, −0.57 dB @20k, −0.68 dB @22.05k | −0.03 dB @10k, −0.17 dB @22.05k |
| first image (10k tone → 34.1k) | −1.52 dB re carrier | −0.37 dB re carrier |

Stage-2 is identical in both: idx 12/13 = +0.9359 (`0x77ca8d00`) ×2.

- **The stage-1 layout convention, revealed by both tables**:
  `idx = tap_position × 8 + phase` (16 tap positions × 8 phases). Both
  known-good tables are single-position pulses at position 3 with DC
  gain exactly 2.0 → **any 8-sample pulse at position 3 summing to
  2.0 is a valid stage-1** — the mod's authors evidently decoded
  this from the vendor table. The FIR-"personality" probe plan
  shrinks to one confirmation image (normalization + whether
  multi-position kernels work as the polyphase math says).
- The mod's NOS pulse is *narrow* (2/8 of a period): almost no droop
  (−0.17 dB @22.05k) but near-full-strength images at every 44.1k
  spacing — textbook NOS character, matching the owner's listening
  impression. Under it, the IIR corner (§16.2) is the response —
  which is why the IIR row colors NOS so strongly.
- Image rejection at the pulse level is weak in *both* tables
  (vendor −1.5 dB at the first image) — in custom-FIR mode the
  anti-imaging burden sits on the IIR corner and downstream stages.
- **Consequence**: the vendor's designed FIR personality is displaced
  on 204 — the stock `ES9038_PRO FIR Filter` control now engages the
  degenerate kernel. It is trivially recoverable as a table pair + a
  personality dispatch (the same mechanism the settings layer uses),
  which also gives a personality lineup a vendor-designed reference
  filter for free.

### 26.3 What this means for the settings layer (the two-firmware plan)

- **DPLL selector: zero kernel work** for levels 1–15 —
  `amixer cset 'ES9038_PRO Set Dpll' N` is live, cache-coherent and
  resume-safe on both clock bases (C1 never touched this driver
  region). The Off position = the one-word bound patch (§16.9), if
  wanted. Cold-boot persistence = state file + boot reapply (the
  IIR-row pattern) or the image's reg-12 cache byte as the default
  (the A2l pattern).
- **reg 13 (jitter eliminator [5], dither [7], THD-enb [6])**: no
  existing control writes it. Two clean routes: (a) **new
  kcontrols** — host 48-B records + `soc_mixer_control`s in free
  kernel space and add a second `snd_soc_add_codec_controls` call at
  the probe tail (~5 instructions) — amixer-visible, orthogonal
  names; (b) the **es9038_test + merge-cave pattern** extended to
  reg 13 (fold-only-own-bits), reusing the IIR persistence
  infrastructure — less kernel surgery, no new controls. Both are
  cache-coherent if written like the IIR cave. **Chosen: the merge
  cave** (≈64 B, fits C1's last free fragment with room to spare; a
  clone of the device-proven reg-7 fold) — §29.1.
- **IIR 60/70 kHz**: values 11/12 through the established dispatch
  (same cave pattern as 9/10); the row cycles 4 states.
- **THD C2/C3** are already exposed — future advanced rows; note the
  raw-write persistence caveat (§16.9).
- **Kernel-space budget**: the settings v1 additions fit comfortably
  in the gap fragments left above C1's `set_samplerate` home
  (`0x803d5e80..0x803d5f00` = 128 B and `0x803d5f04..0x803d6000` =
  252 B) — **C1's home need not move for settings v1** (the wider
  survey: §27.3).
- **Two-firmware invariance**: `hiby_player` is byte-identical on
  both images, so every `.so` patch address is valid on both; the
  kernel caves sit in regions C1 never touched — one `.so` + one
  kernel hunk set serve both clock bases.

**Owner decisions (2026-12-14):** the DPLL row ships as a picker with
states **{15, 10, 5, 1, Off}**, default 1 (the A2l value) — the Off
word is in. **All three reg-13 rows** ship (Jitter Elim / Dither /
THD). The reg-13 write route: merge-cave. Cheap optional line item:
**readback gets** — `Set Dpll`'s put already stores its value at
`0x8058b568`, so a 3-instruction get plus one control-record word
patch (get field @`0x8041d994`, currently `dummy_get`) yields a real
`amixer cget`; the Digital Filter can read the truth from the reg-7
cache the same way.

### 26.4 The FIR personality round (2026-12-17): the upload protocol decoded, the kernels designed

The §26.2 "personality lineup" became a designed feature: eight
kernels computed and quantized
(`mod/gen_fir_personalities.py`), a delivery route chosen, and the
spec written (`specs/fir_personality_spec.md`, the "settings v2"
candidate). Nothing is built — the feature launches only after the
v2 pair's device validation plus one **adb-only probe round** on
it. What the round added to the record:

**The vendor upload protocol, decoded verbatim from the 205p1
kernel** (the loaders are dead in stock but present and readable;
all addresses V1.3/205p1): `Audio_Filter_stage1` @`0x8034bfa4` —
128 words from `0x8041d5a4`, per coefficient `reg32←idx`,
`reg33..36←word` **LSB-first**, `reg37←0x02` (prog_we pulse), loop
end `reg37←0x04`; `Audio_Filter_stage2` @`0x8034c0f8` — 16 words
from `0x8041d7b8` (all zero but idx 12/13 = `0x77CA8D00`), same
byte sequence with `reg32←0x80|idx` (coeff_stage=1), same ending;
`Audio_FIR_Init` @`0x8034c250` = stage1 + tail-jump stage2.
**No address auto-increment** — the address register is rewritten
per coefficient. `FIR_EN` @`0x8034bee8` (the live `ES9038_PRO FIR
Filter` kcontrol's engine): enable → `reg37←0x05` **and the driver
cache's reg-7 shape bits cleared** (iir bits preserved); disable →
`reg7←cache7|0x40` (shape 2 restored — the recorded "leaving NOS
restores the built-in filter"), `reg37←0`. The NOS cave entry's
mute discipline decoded @`0x803d5bc0`: save the channel volumes
from the driver cache (`+0x84`/`+0x8c`), volume setters ← `0xFF`
(both channels), 200 ms, FIR_Init, FIR_EN(1), 200 ms, restore.
**The volume setters — the round-5 read of this passage was
truncated and is corrected here in place (§29.13, the round-7
device probe + the completed disassembly)**:
`es9038pro_set_lrch_volume` `0x8034b96c` (ch1) stores the
value into the cache slots for regs 16/18/20/22 and chip-writes
**regs 0x14/0x16/0x10/0x12 (20, 22, 16, 18)**; `0x8034b8d8` (ch2)
mirrors it with regs 21/23/17/19 — each through the helper
`0x8034b78c(reg ← cache[reg].val)`. The round-5 reading stopped
after the first two calls per channel ("chip-writes only
0x14/0x16 and 0x15/0x17") and concluded the cave's mute and
restore reach the chip only through **regs 20–23 (volume5–8)**
— the two post-epilogue `jal`s were missed in the linear read.
Every cave discipline (shape, NOS, IIR) therefore mutes and
restores **all eight** volume registers, device-probed in
round 7 (reg 16 `0x16 → 0xFF → 0x16` across the cset window).
The ES9038PRO has eight volume regs (16–23 = volume1–8, 0.5 dB
steps, §15.5; stereo_mode maps ch1 to DACs 1,3,5,7 and ch2 to
DACs 2,4,6,8), and with `latch_vol`=1 any volume-reg write
re-latches the whole set — the setters' four-slot cache store
plus four per-channel chip writes is the kernel's complete mute
discipline.
The merge-cave fragment @`0x803d5c74` re-confirmed at the
instruction level: only `a1==7` and `a1==0xd` are intercepted —
**regs 32–37 pass through raw**, so the entire loader sequence is
replicable from userspace via `es9038_test` (and a corollary for
the record: the raw reg-7 path takes the mute bit **from the
cache** — reg 7 cannot be muted from userspace; the volume mute
through regs 20–23 is the kernel cave's own channel, and a
userspace mute must use the same set for the kernel restore to
reach it — the round-5 stuck-mute was exactly this mismatch
(§29.9)).

**The design model, validated**: the §26.2 response model
(`|H(f)| = |Σ c[d]·e^{-j2πfd/(8fs)}|`, DC gain 2.0, one-period
pulse at position 3) reproduces all seven recorded §26.2 numbers
for both device-proven tables to ≤0.01 dB, and the stock Q31 words
sum to exactly 2³² ulp (the shipped NOS unity pulse lands 2 ulp
short — `0x7FFFFFFF` cannot represent +1.0; both conventions are
now recorded). A design-space scan (Pareto over droop budgets ×
{unconstrained, min-phase, symmetric} families) showed: short
pulses cannot reject images at all (a decaying tail buys <1 dB);
the **geometric-decay ("leaky-hold") family `g[p] ∝ r^(p−1)`**
dominates below −3 dB droop — one parameter spans narrow-pulse NOS
(r→0) to uniform 7-phase ZOH (r=1) with monotone passband and no
pre-ring; the symmetric family only wins deeper (and zoh7 beats
it at its own knee). The designed lineup (spec §2): `nos_pulse`
(the shipped unity pulse), `hiby_ref` (the exact stock words —
HiBy's designed minimum-phase pulse, displaced on every modded
kernel by hunk 9, restored as a selectable character), `nos_mild`
(r=0.70: −1.65 dB @20k, images −4…−6 dB), `nos_soft` (r=0.85:
−2.16 dB, −6…−9 dB), `zoh` (uniform hold: −2.33 dB, −7…−11 dB —
the classic staircase; distinct from the shipped narrow-pulse
NOS), `deep_soft` (symmetric, −3.00 dB, −6…−24 dB), plus two
**probe-gated** designs: `zoh8` (true 8-phase ZOH — tests the
`idx24=0` convention both known tables share) and `apod_long`
(a 64-tap Hann-sinc, cutoff 20.9 kHz: −0.6 dB @15k, −4.6 dB @20k,
images −38…−61 dB — a genuine linear-phase apodizing filter,
answering §26.2's multi-position question by adb instead of a
confirmation image). Multi-position kernels shorter than ~64 taps
are not worth it: window transition dominates below that
(measured, §26.2's "shrinks to one confirmation image" refined to
"one adb session").

**The route decision**: userspace push (the .so replicates the
vendor loader byte-for-byte through `es9038_test`; 864 single-byte
writes per apply, one helper script, mutes included) — zero kernel
changes, identical on both shipped kernels, probe = adb only, and
the kernel tables stay untouched so the picker's NOS entry keeps
its device-proven route. The kernel-resident alternative (values
13–15 + 512 B/table in the §27.3 space) is recorded in the spec as
the future fallback. Resume volatility is the one open behavior —
probe step 7, and it answers the standing NOS-suspend/resume
question (§31) for free.

## 27. Kernel space survey, dead-space proofs, and the hosting traps


Trigger: the settings layer's "proper ALSA" route (~850 B) exceeds the
380 B of proven-safe gap left on C1, and the FIR-personality feature
(512 B/table) needs far more — so the free-space problem and the
kernel-source question (a matching config + source would give the
dead-space map wholesale, §28) were both attacked. The binary-side
survey ran here; the source hunt was delegated to a host agent
(§28.1).

### 27.1 The kernel build, identified from its own banner

`Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic
2015.02)) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021` — Ingenic SDK
lineage, single-core PREEMPT, board-file style platform code
(`x1000_pm_enter` @`0x80019150`, `x1000_pm_init` @`0x80504b3c`), no
appended DTB, no embedded `.config` (IKCFG absent). Image layout:
`_stext` `0x80010400` (first 0x400 bytes = exception vectors),
`_etext` `0x803d4144`, `__init_begin` `0x80502000` (freed at boot),
file ends `0x8053db64` (bss beyond file end); 17,541 kallsyms symbols;
the kallsyms address array is at `0x8042f500..0x80440714` (**must be
excluded from any liveness scan — it references everything**). The
MIPS `sys_call_table` lives at a text-range address, `0x800219a8`,
with `{function, arg-shift}` entry pairs.

### 27.2 New symbol discoveries (2026-12-14)

- **`set_es9038_test` @`0x8034b51c` — decoded** (the `es9038_test`
  sysfs node's store handler, extending §16.6). The attribute struct
  @`0x804ee680` = {name "es9038_test" @`0x804a487c`, mode 0x80
  (S_IWUSR — **write-only**), show = NULL, store = `0x8034b51c`}:
  `cat` is impossible; reads ride the store's one-field mode.
  Format: **`"<reg-decimal> [<value-hex>]"`** — the vendor's own
  usage strings are in the image ("example1: echo 10 0x1A >
  es9038_test", "example2: echo 10 > es9038_test"). Two fields →
  printk + **raw** write via `0x802e50cc(client, reg, 1, &val)` — the
  same primitive the THD puts use; the cache is bypassed by design,
  and dpsmod's hunk 1 hooks exactly this write's client-load at
  `0x8034b704` (§25.8) — the merge-cave mechanism confirmed at the
  instruction level. One field → raw read via
  `0x802e5144(client, reg, 1, &val)` + printk of reg/value →
  **read-back via dmesg, any register** — no range restriction in the
  parse, so FIR RAM (regs 32/33… + 37) is userspace-reachable: a
  pure-userspace personality push is viable as a fallback.
- **`es9038_pro_i2c_read` @`0x8034bd84` / `es9038_pro_dump_reg`
  @`0x8034be0c` — live, not dead**: jal callers sit in
  `spdif_info_get` (the one stock control with a real get — it reads
  the chip's SPDIF status) and `set_input_source` (input-switch
  reads + register dumps). The read-back channel is wired into live
  paths.
- **`sa2k_program` @`0x80354630` (~1,568 B)** and **`switch_report`
  @`0x803564a0` (~268 B)** — HiBy-specific functions **proven dead
  at the full reference-class standard** (zero j/jal, branch,
  pointer-word — anywhere in the image, text-located tables included
  — and computed-address references): 1,836 B of text, and no custom
  hunk touches them (the builders' site assertions cover the
  customs). Identification of what they *were* awaits sources; the
  source hunt contextualizes them inside HiBy's
  companion/output-switch cluster (§28.3). Deadness-for-hosting is
  established regardless.
- reg 37 fields pinned from the datasheet: [7] `bypass_osf`, [4]
  `filter_length`, [3] `prog_ext`, [2] `stage2_even`, [1] `prog_we`,
  [0] `prog_en`; reg 32 = "Programmable FIR RAM Address" [7:0] —
  the personality-upload protocol.

### 27.3 Free-space survey, first pass — and the per-gap proofs

Tool: `dps-l2/analysis/tools/deadspace_scan.py` (pure Python, no
deps; the full listing is also preserved in `docs/kernel_research.md`
Appendix A). Reference model: j/jal targets, branch/bal targets,
pointer words outside text and the kallsyms array, lui+addiu/ori-
computed addresses; uasm runtime-patch reserves excluded via the C1
builder's guard.

- **Zero runs ≥64 B — per-gap proof complete**: 1,135 runs,
  219,752 B total — ~185.6 KB in the post-text pre-init region
  (rodata + data mix; data zeros are live variables, trap 3 below),
  ~31.5 KB inside `__init` (freed — unusable), ~1.6 KB inter-function
  text padding, 1,024 B pre-text (vectors). The nine rodata-class
  gap candidates were proofed individually ("no reference points
  into the gap": computed references from text-located instructions —
  j/jal, branches, lui+addiu/ori, lui+mem — plus pointer-words
  anywhere outside the kallsyms array): **four gaps are CLEAN** —
  `0x803e0430` (1,020 B), `0x803e0dc8` (872 B), `0x803ff934`
  (1,020 B), `0x80410274` (664 B) = **3,576 B**, proven to the same
  static standard the device-proven gap met (the checker reproduces
  `0x803d5b9c`'s cleanliness as its sanity check). Five gaps are
  **excluded — live**: `0x803e19d4` (a live code reference targets
  `0x803e1a30` inside it), `0x803f3058`/`0x803fe37c`/`0x803fe88c`
  (pointer-table words at `0x803e20c0`/`0x803e23a0`/`0x803e2428`
  reference objects inside them), `0x803ff034` (a .data word at
  `0x804f6a40` points inside) — live zero-filled data (sparse-table
  tails / empty strings), exactly the trap class.
- **Dead-function candidates — refined scan**: pointer words are
  counted at any image location (including text-located pointer
  tables such as `sys_call_table` @`0x800219a8`), which pruned only
  2 of 226: **224 candidates ≥24 B, ~44.5 KB**, each pointed at by
  nothing anywhere in the image. Validation: the method reproduces
  every session-proven dead function (`hbc2500_set_samplerate`,
  `set_es9038_dsd_bandwidth`) and correctly keeps
  `i2c_read`/`dump_reg` off the list (live jal callers). Residual
  risk classes are the flagged runtime-wired names and exception
  vectors.
- **Free-space outlook (the strategic result)**: proven-class space
  now totals ≈ **6.4 KB on the 13 kernel / 6.0 KB on the 11** — the
  known gap's 380 B free (after the
  settings-layer additions: 128 B + 252 B fragments, §29.3) +
  3,576 B of newly proven-clean gaps + the dead rate-table region
  (tables B..G, `0x8041e26c..0x8041e4e4`; codec_type is statically
  3 and `set_codec_type` has zero callers; **corrected in place,
  §33.2: the region is 632 B gross, but the live string
  `hbc2500_set_spdif_mode` @`0x8041e4cc` trims the dead span to
  608 B, and C1 hosts 398 B of it in the 11 kernel — 192 B `T16` +
  108 B `T9` + 98 B of strings, `0x8041e26c..0x8041e3fa` per
  `build_c1_upt.py` — leaving 210 B there and 608 B on the 13
  kernel; this line previously read "≈6.3 KB… the 536 B left…
  C1 already hosts 192 B"**) + the 1,836 B of
  `sa2k_program`/`switch_report` — before touching the remaining
  ~42 KB of leads. The "new-kcontrols" settings route (~850 B) fits
  without relocation, and a resident FIR personality (512 B/table)
  fits in the proven-clean gaps (§33.2). Caveat: the new regions
  are proven to the
  same *static* standard the `0x803d5b9c` gap met before its device
  proof — device-confirm each region at first use (the builders'
  staged assertions cover this).

### 27.4 The hosting traps (each one is a device-proven lesson)

1. **Never place code in a MIPS uasm runtime-patch reserve.**
   Functions like `__copy_page` have kallsyms names but their bodies
   are rewritten at boot by `build_*()` code generation. Signature: a
   `__x_start`/`__x_end` bracket symbol pair in kallsyms (the
   builder derives the list). Hosting code there killed playback on
   device — the C1 v3 round, §25.9. The reserves found so far:
   `__clear_page` `0x80024b00..0x80024c28`, `__copy_page`
   `0x80024c28..0x80025170`, `cgroup_iter` `0x8007ebc0..0x8007f0a0`,
   `blk_queue_bypass` `0x801c358c..0x801c3608`, `tty_port_close`
   `0x80219504..0x802196cc`, `dpm_resume` `0x802407cc..0x80240bd8`,
   `dpm_suspend` `0x80241124` region, `sfc` `0x80277ff0..0x80278308`,
   `__sched_text` `0x803ce9a0..0x803d11f0`, `__lock_text`
   `0x803d11f0..0x803d1b18`, `__kprobes_text`.
2. **Never place runtime-called code in `__init` sections** (from
   `__init_begin` = `0x80502000` onward): freed at boot, pages
   recycled.
3. **Zero regions in `.data` are live variables** (initialized-to-
   zero storage, runtime-writable). The rodata/data boundary is
   unknown (no `_sdata` symbol in kallsyms) — treat zero runs past
   the kallsyms data (~`0x80440714`) as **live until proven
   otherwise**. Zero gaps in rodata (before that, same class as the
   device-proven gap) are the safe candidates.
4. **The deadness standard**: a function is dead only with zero live
   references of ALL kinds: (a) j/jal computed targets; (b)
   branch/bal targets; (c) function-pointer words in rodata/data
   **and in text-located pointer tables** (`sys_call_table`); (d)
   lui+addiu/ori-computed addresses; (e) not an exception vector,
   uasm block, or runtime-selected implementation (memcpy variants…);
   **excluding the kallsyms address array** (`0x8042f500..0x80440714`
   in this image), which references everything. Then check
   transitivity (referenced only by dead code = still dead) — and
   *mod-awareness*: what is dead in stock may be live under dpsmod
   (§25.8's NOS lesson) or under your own patch.
5. Any hosting still requires the verify-then-patch discipline
   (original-word assertions) — a free region is not a license to
   skip them.
6. **References to the *entry* count too**: the v3 failure was missed
   because the scanner's spans started at +4 and never saw the
   reference to the function *entry* (`0x80024c28`, the `j .`
   word). Include entry addresses in every reference scan.

**Known-live zones (never host):** codec driver
`0x8034b300..0x8034d100`; reg cache `0x804EE438+`; kcontrol array
`0x8041d824`; FIR tables `0x8041d5a4`/`0x8041d7b8`; rate table A
`0x8041e204`.

## 28. The kernel source hunt — GPL path, Ingenic SDK, and sibling devices

The source question matters because a matching source + `.config`
would (a) give the dead-space map wholesale (§27's heuristics
replaced by ground truth), (b) hand over the exact struct layouts
(the "new kcontrols" route is currently hand-derived:
`snd_kcontrol_new` = 48 B, `soc_mixer_control` = 32 B), (c) give the
hbc2500/hbc3000 protocol and the FIR upload sequence in C, and (d)
long-term enable rebuild-from-source. **A V1.1 source tree would also
let the C1 transplant (§25) be audited against the actual C code**
instead of decompiled approximations. The hunt was delegated to a
host-machine research agent (brief: `docs/kernel_research.md`,
2026-12-14; results 2026-12-15: `docs/kernel_research_results.md` —
both preserved in the repo, and their substance is this section).

### 28.1 The brief (what was asked, and how to verify a candidate)

Two missions: **A — find Linux kernel sources** (priority; the
analysis box has no internet), **B — binary-side support** (optional:
free-space survey refinement + driver decodes; the session ran its own
first pass in parallel, §27). Candidate devices with Ingenic X1000
silicon: **HiBy R2** (X1000, HiByOS kernel 3.10.14 built 2022-11-24 by
the same `fkp`; firmware `r2.upt` is on HiBy's support page) and
**Cayin N3Pro** (HiByOS on X1000, a second manufacturer with the same
GPL obligation). The **FiiO M3K** (Halley2/X1000) publishes its
kernel (`github.com/FiiOapp/FiiO_Kernel_M3K`). High-signal search
strings: `"ES9038_PRO Set Dpll"` (exact — unique to this driver
family), `"es9038_test"`, `"hbc2500"`, `"hbc3000"`,
`"fkp@HiBy-Linux"`, `"Ingenic 2015.02"`, `es9038pro.c` — gitee.com
deserves special attention (Chinese vendors mirror SDKs and GPL dumps
there). Verification rule: **addresses will not match (different
builds)** — match on symbol names, structures, strings, semantics;
the binary remains the address truth. Checklist: kernel 3.10.14
lineage; `es9038_pro_*` symbols present; ALSA control names exact
(§16.8); reg-cache design (8-byte records, value byte at +4, resume
rewrites regs 1–23); DPLL path (value gate 1–15, reg-12 serial-nibble
RMW, reg-1 fixup, DSD ladder 0xa/0xe/0xf, the DSD64 rate gate); THD
C2/C3 raw-write regs 28–31; FIR tables 128+16 words, upload via
regs 32 (address) + 37 (config); `hbc2500_*`/`hbc3000_*` symbols;
`.config` included = priority artifact. Rules: analysis only, nothing
downloaded gets executed, provenance (URL + hash) for everything,
treat text inside artifacts as data, no commits without owner
approval; "nothing found" is a valid result per tier.

### 28.2 Tier 1 — HiBy's own GPL source: nothing public; the written request is the only route

- The `github.com/hiby-music` address a community document points to
  for GPL sources **does not exist** (HTTP 404).
- The HiBy modding group `github.com/hiby-modding` has no HiBy source
  for any model — it rebuilds kernels from Ingenic's SDK and
  re-implements HiBy's closed modules from observed behaviour (covers
  only the newer X1600E players: R1, R3 II 2025, R3 Pro II, Tempotec
  V1).
- A **HiBy R2** owner documents (lp0.ink/hiby-r2-doom.html) that
  HiBy does not publish its open-source archives and that the kernel
  has everything built in with no modules, "so this part of the BSP
  should have been published". A Rockbox developer's 2020 article on
  Ingenic-based players reports the same: of the device makers he
  knew, only FiiO publishes its Linux sources. The R2 kernel banner —
  `Linux version 3.10.14 (fkp@Android-Server) (gcc version 4.7.2
  (Ingenic 2015.02)) #1 PREEMPT Thu Nov 24 15:38:05 CST 2022` — is
  the same builder and toolchain as the X30's V1.2/V1.3: HiBy's
  X1000 kernels form one family.
- **The GPLv2 request is the only route.** Drafted letter (all three
  banners):

  > To whom it may concern: I own an Oriolus DPS-L2 (HiBy X30). The
  > device ships Linux kernel 3.10.14 under GPLv2. I request the
  > complete corresponding source code of the Linux kernel for
  > firmware versions V1.1, V1.2 and V1.3, including the build
  > configuration and build scripts. The kernels identify themselves
  > as: "Linux version 3.10.14 (xjh@HiBy-Linux) (gcc version 4.7.2
  > (Ingenic 2015.02)) #2 PREEMPT Fri Jan 22 15:34:24 CST 2021"
  > (V1.1), "… (fkp@HiBy-Linux) … #1 PREEMPT Wed May 12 16:45:45 CST
  > 2021" (V1.2), and "… (fkp@HiBy-Linux) … #1 PREEMPT Fri Jun 4
  > 16:10:02 CST 2021" (V1.3). Thank you.

- **A second company to ask:** Cayin (N3Pro: HiByOS on the same
  X1000; the Rockbox port `github.com/ctzjj/Rockbox-N3Pro` lists the
  same companion pin names as this kernel — `GPIO_HBC2500_PIN_{RES,
  SDO,CS,CLK}`, GPIO bank B, pins 39–42). Same GPL obligation, same
  driver family. Not yet contacted (§31).

**The three kernel banners, verbatim** (read with `strings` from the
local images — closes the old "V1.1 banner not extracted" gap):

```text
V1.1  Linux version 3.10.14 (xjh@HiBy-Linux)  (gcc version 4.7.2 (Ingenic 2015.02) ) #2 PREEMPT Fri Jan 22 15:34:24 CST 2021
V1.2  Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02) ) #1 PREEMPT Wed May 12 16:45:45 CST 2021
V1.3  Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02) ) #1 PREEMPT Fri Jun  4 16:10:02 CST 2021
```

**V1.1 — the best-sounding, clock-architecture donor — was built by a
different engineer (`xjh`) than V1.2/V1.3 (`fkp`).**

### 28.3 Tier 2 — no public ESS driver; two open HBC3000 re-implementations confirm the protocol

GitHub code search: **no kernel source matches** any of
`"ES9038_PRO Set Dpll"`, `"es9038_test"`, `"fkp@HiBy-Linux"`,
`"Ingenic 2015.02"`, `es9038pro.c` — HiBy's ES9038PRO codec driver
has no public source. `hbc2500` matches only an OEM dump (below), the
HiBy R5 config and the Rockbox N3Pro notes; `hbc3000` only the open
re-implementations and their copies.

**Two open re-implementations of the HBC3000 driver** (both written
for the HiBy R3 Pro II, Ingenic X1600, kernel 4.4.94 — semantic
references for the V1.3-era `hbc3000_*` family only; neither covers
the older `hbc2500` 9-bit path V1.1 uses):

- **`sa_sound_hbc3000.c`** (`hiby-modding/hiby-custom-kernel`): powers
  the FPGA, loads HiBy's configuration over JTAG into the FPGA's
  SRAM (lost whenever the FPGA loses power), then drives it with
  12-bit words, MSB first, over three of the JTAG pins. JTAG load
  sequence: reset, REPROGRAM ×2, CONFIG_ENABLE, ERASE_SRAM ×2,
  CONFIG_DISABLE, CONFIG_ENABLE, WRITE_SRAM, shift the configuration
  (MSB first), CONFIG_DISABLE + NOOP, then read USERCODE. (Its
  comment notes the GW1N-1 reports a user code that does not match
  and still works; pin tables for both GW1N-1 and GW1N-9, because the
  R3 Pro II ships with either — the X30 has the GW1N-1.)
- **`hbc3000.v`** (`seilent/funeos`): a Verilog model of the
  companion written with Gowin GW1N primitives — the same family as
  the X30's chip — with a constraint file, pin table, and scripts
  using the same apycula tools this project used (§20.9).

**Register map — the three sources agree:**

| Bits 11:10 | Register | Contents |
|---|---|---|
| 0 | clock word | bit 9 crystal select, bits 8:7 clock mode, bits 6:3 bit-clock divider, bits 2:0 format |
| 1 (`0x400`) | GPO group 0 | ten output bits (`gpo0 <= s[9:0]`) |
| 2 (`0x800`) | GPO group 1 | ten output bits (`gpo1 <= s[9:0]`) |
| 3 (`0xC00`) | misc | bit 9 module power-down (active low), bits 8:7 crystal power-downs, bit 6 set after loading, bit 5 clock output off |

This matches the `0x400`/`0xC00` frames of §20.11. **Word layout
independently confirmed**: the open driver builds
`(reg & 3) << 10 | xtal << 9 | (mode & 3) << 7 | (div & 15) << 3 |
(low & 7)` — the same five fields, positions and masks as the §20.11
decode of the V1.3 sender. **The values are firmware-specific** (the
R3 Pro II uses a different FPGA config and crystals; its divider
codes are documented as "0 ÷1, 1 ÷2, 2 ÷4, 3 ÷6, 4 ÷8, 5 ×2, 6 ÷12,
7 ×4" — consistent with this project's reading of odd codes
÷(code+1) plus code 4 as bypass, and with HiBy's R5 Kconfig offering
`SA_HBC3000_FW_QCOM_45_49MHZ`: several FPGA configurations exist,
selected by crystal frequency). The crystal column matches the X30's
exactly: the second crystal for the 48 kHz family and its multiples.
**The Verilog model has the FPGA generating the BCLK and LRCK that go
to the SoC** — the FPGA is the I2S master — independent supporting
evidence for the M-IF finding (§24.9).

**Ingenic's own "smart audio" reference BSP.** An OEM X1000 dump
(github `YuanhuanLiang/X1000`, board `idriver` / `BOARD_X1000_IDRIVER_
V10`) carries files with the same `sa_` prefix as the HiBy drivers
(`sa_sound_switch`, `sa_sound_setting`, `sa_earpods_wire.h`,
`sa_keypad_ring.h`), and one codec file (`ak4490-i5-snd-soc.c`) calls
`hbc2500_set_samplerate()` and includes `plat/hbc2500.h` (header not
in the tree). So the `sa_*`/`hbc*` interface — even the V1.1-era
HBC2500 one — originates in **Ingenic's reference code for audio
players**, which HiBy built on; more OEM dumps may carry the actual
`hbc2500` driver source (a concrete round-2 lead). The dump also
contains `sound/soc/ingenic/asoc-v13/` — the SoC side of this audio
path. It contextualizes the dead leads: `sa2k_program` and
`switch_report` sit inside HiBy's companion/output-switch cluster
(`0x80352e00..0x80356ad0`, 96 symbols: `hbc2500/3000_*`, `jtag_*`,
`switch_*`, `sa_*`, `sa2k_*`) — output-switch/companion code, matching
`sa_sound_switch`, which hiby-modding re-implemented for the newer
players (an open semantic reference for identifying them).

**Sibling devices (corrected):**

| Device | What it is | Value |
|---|---|---|
| **HiBy R2** | Ingenic X1000, HiByOS, kernel 3.10.14 built 2022-11-24 by `fkp`, same toolchain | a later HiBy X1000 kernel from the same engineer — a symbol-table diff against the X30's would separate shared HiByOS code from X30-specific code |
| **Cayin N3Pro** | HiByOS, Ingenic X1000 | a sibling from a second manufacturer with the same GPL obligation |
| **HiBy R5** | Snapdragon arm64 (kernel 3.18), **not** Ingenic | its kernel config (github `snoopy112/hiby_r5_kernel_module`) shows HiBy's own options: `SA_HBC2500`, `SA_HBC3000`, `SA_HBC3000_FW_QCOM_45_49MHZ`, `SND_SOC_ES9028Q2M_DUAL`, … — the HBC driver family is shared across HiBy's Snapdragon and Ingenic products |
| **FiiO M3K** | Ingenic X1000 on the Halley2 reference design | a DAP vendor's GPL kernel for the same SDK (`halley2_linux_sfcnand_mass_defconfig`); no ESS codec driver in it |
| iBasso DX200 | **Rockchip** Android device | **not** a sibling — an early list had it as Ingenic X1000 in error |
| HiBy R3 Pro II / R1 | Ingenic X1600E | the source of the open re-implementations |

### 28.4 Tier 3 — the Ingenic X1000 SDK and the exact toolchain (found, from the official server)

**Ingenic's Git server is alive** (`http://git.ingenic.com.cn:8082/gerrit/`,
anonymous read; the older `git1.ingenic.cn` no longer resolves):

| Repository | Contents |
|---|---|
| `Manhattan/platform/manifest` | SDK manifests, 312 branches. The X1000 kernel-3.10.14 line: `halley2-v2.0-20160411`, `phoenix-v3.0-20160411`, `pansy-v1.0-20160801`, `x1000-v4.0-20160918`, `v5.0-20161213`, `v6.0-20170428`, `v7.0-20170919`, `v8.0-20180316`, `v8.2-20181116`, `v9.0-20191212`; plus Halley3 and kernel-4.4.93 branches |
| `AOSP/kernel/mips` | the kernel repo for SDK versions up to v6.0 (1,086 refs; also 2015 tags Halley-v2.0/2.1/2.2, Phoenix-v1.0/2.0) |
| `kernel/kernel-3.10` | the kernel repo from v7.0 on, branch `ingenic-kernel-3.10.14` |
| `bootloader/u-boot` | U-Boot, branch `ingenic-master` |
| `toolchains/install/mips-gnus/mips-gcc472-glibc216` | **the gcc 4.7.2 toolchain** — branches `linux_r1.0`, `r2.0`, `r2.0-32bit`, `r2.1`, `r2.1-32bit`, `r2.2`, `r2.2-32bit` |
| `toolchains/install/mips-gnus/mips-gcc520-glibc222` | gcc 5.2 (v7.0+) |
| `toolchains/install/mips-gnus/qemu-ingenic` | a QEMU build |

**The exact compiler HiBy used is available for Linux**: branches
`linux_r2.1` (x86-64, 546 MB) and `linux_r2.1-32bit` (i386, 619 MB)
both carry `--with-pkgversion='Ingenic 2015.02'` — an exact match to
all three kernel banners (all are gcc 4.7.2 / CodeSourcery 2012.09,
glibc 2.16, mips32r2 hard-float). A Windows-hosted copy sits on
Ingenic's FTP (`ftp://ftp.ingenic.com.cn`, guest credentials
`ingenic_public`/`BFdg2f9B12` as published in the README of
`hiby-modding/hiby_os_crack`). **A rebuild-from-source path now
exists** (the long-term endgame; not needed for the current
firmware work).

**Which SDK version HiBy's kernel comes from** (function-name
comparison, 17,394 text symbols vs three official trees):

| SDK version | Names explained | Explained only by this version/group |
|---|---|---|
| April 2016 (`halley2-v2.0-20160411`) | 15,385 of 17,394 (88.5%) | 7 names (`x1000_pm_enter`, `x1000_pm_init`, 5 × dwc2 USB controller) |
| v6.0 (2017-04-28) | 15,390 (88.5%) | 5 names (`ssi_underrun`/`overrun`, `rxfifo`/`txfifo_rreq`, `sfc_end`) |
| v9.0 (2019-12-12) | 15,359 (88.3%) | none on its own |

The kernel carries names unique to the April 2016 tree **and** names
that only exist from v6.0 on (`dmic_*`, `softclk_enable`, `ecm_*`,
`jz_pcm_prepare`, …), plus 28 `sfc_*` names in the pre-v9.0 form.
Reading: **HiBy's base is an SDK of the v3.0–v6.0 era with a few
later pieces merged** (fits the gcc 4.7.2 toolchain, which Ingenic
replaced at v7.0); the April 2016 tree is the closest reference for
PM/USB, everything else is near-identical across versions.

### 28.5 How the SDK tree relates to the V1.3 kernel — HiBy's own code localized

Method: every text symbol name looked up for a definition in the SDK
tree. 15,390 of 17,394 names (88.5%) are explained; the remaining
2,004 sit in 212 contiguous clusters (macro-generated names —
`SyS_*` stubs, `.isra` suffixes, exception handlers — count as
unexplained but are ordinary kernel code). **The genuinely HiBy
clusters**, largest first:

| Address range | Size | Symbols | Content |
|---|---|---|---|
| `0x80518194..0x80523c34` | 47,776 B | 178 | `__init` functions of the HiBy drivers (`es9038_pro_i2c_driver_init` … `sa_sound_setting_init`) — freed at boot |
| `0x80198324..0x801a0340` | 32,796 B | 132 | exFAT (53 symbols) + FAT/buffer helpers |
| `0x80191860..0x8019779c` | 24,380 B | 105 | exFAT driver |
| `0x802e71f0..0x802eb310` | 16,672 B | 89 | AXP power-management chip driver |
| `0x80352e00..0x80356ad0` | 15,568 B | 96 | companion + output-switch code (§28.3) |
| `0x8034b2f0..0x8034d080` | 7,568 B | 56 | **ES9038PRO codec driver** |
| `0x8024d2e0..0x8024e7b0` | 5,328 B | 17 | `sa_config_*`, `sa_pwm_led_*` |
| `0x802dcaf0..0x802dd9c0` | 3,792 B | 14 | `earpods_adc_*`, `adc_key_*` |
| `0x802cd44c..0x802cdba8` | 1,884 B | 3 | `uac_sa_*` USB-audio gadget |
| `0x8030f5c0..0x8030fbd0` | 1,552 B | 8 | `sau_*` verification driver |

Several have the same names as modules hiby-modding re-implemented
for the X1600 players (`uac_sa`, `sau`, `sa_config`, the earpods
ADC) — those open sources are semantic references for this kernel
too. **No module support** (`CONFIG_MODULES` off): everything is
built in — which corroborates the zero-reference candidate list
(compiled-in, unreachable subsystems).

**Configuration inferred from the symbol table** (no `.config`
available; `config_infer.py` over 7,590 options, approximate):
compared with Ingenic's `halley2_linux_sfcnand_ubi_defconfig` — 57
reference-enabled options are absent (camera, Ethernet, netfilter,
USB NICs, `PERF_EVENTS`, `SECCOMP`, LED framework — things a player
doesn't have), and 418 options are compiled in although the reference
lists them not-set (mostly sub-options, but real additions like the
regulator framework for the AXP chip). Largest compiled-in
subsystems: USB 107 KB (incl. the Android gadget: ADB, mass storage,
ECM/RNDIS/ACM/functionFS), sound 80 KB, TTY/VT 66 KB, cgroups 46 KB,
regulator+regmap 48 KB, crypto ~60 KB, serial 36 KB, I2C 16 KB, raw
MIDI 14 KB, debugfs 13 KB. Cgroups, the terminal layer, raw MIDI,
RFKILL and several USB gadget functions are plausibly unused on a
music player — removable only by rebuild, not by binary patching
(§31).

### 28.6 What the hunt did not cover (round-2 leads)

Not searched yet: gitee, Head-Fi, Opus #1/#2, code-search services
other than GitHub; the HiBy R2 `r2.upt` (kallsyms diff vs the X30);
the full `idriver` OEM dump (hunt `hbc2500`/`hbc3000` sources across
Ingenic's git branches and other dumps); hiby-modding's
`sa_sound_switch` re-implementation (to identify
`sa2k_program`/`switch_report` exactly); the X1000 software manual's
audio/BSP chapters; a trial SDK build with the official toolchain
(reproducibility probe for the rebuild endgame). Not contacted: HiBy,
Cayin. Nothing downloaded was executed; nothing committed.

### 28.7 Artifacts, provenance, and reproduction

All host-side downloads live under `/tmp/opencode/kernel_research/`
(outside the repo; ephemeral) with `SHA256SUMS` — key items: the SDK
v6.0 kernel tree (GitHub mirror `hx1056211238/…` commit
`4f1a99e1…` + the official copies from Ingenic Git, commits
`552c0a8f…`/`6cb86f14…`/`7eb1f76c…`), both official toolchains
(commits `206cfb1c…`/`a41d3344…`), the OEM dump (commit
`d0001592…`, incl. the X1000 software manual PDF), the two open
HBC3000 sources (commits `80db6993…`, `hbc3000.v` sha256
`e8eca7c8…`), and the analysis scripts (`lineage_overlap.py`,
`config_infer.py`, `extract_rate_tables.py`, `version_diff.py` —
regenerable). Reproduction:

```sh
# official kernel versions (anonymous read access)
git clone --depth 1 --branch ingenic-linux-kernel3.10.14-x1000-v6.0-20170428 \
    http://git.ingenic.com.cn:8082/gerrit/AOSP/kernel/mips v6.0
# official toolchain, 64-bit Linux host
git clone --depth 1 --branch linux_r2.1 \
    http://git.ingenic.com.cn:8082/gerrit/toolchains/install/mips-gnus/mips-gcc472-glibc216
# function-name / config comparison against our kallsyms
python3 lineage_overlap.py dps-l2/analysis/V1.3/kernel/kallsyms.txt src out.txt
python3 config_infer.py dps-l2/analysis/V1.3/kernel/kallsyms.txt src out.tsv \
    src/arch/mips/configs/halley2_linux_sfcnand_ubi_defconfig
```

**Corrections the results applied to the brief** (kept for the
record): the FPGA is a **Gowin** GW1N-1 (the brief had said Lattice);
iBasso DX200 is Rockchip, not Ingenic; only the X1000 HiBy models
(R2, Cayin N3Pro) are siblings, the R5 is Snapdragon. Everything else
in the brief checked out against this machine's artifacts.

## 29. The settings layer (v1/v1.1), this machine as the build host, and the two shipped firmwares

The deliverable plan (§26.3) became a spec —
**`specs/settings_v1_spec.md`** (ferryable): Part 1 kernel words for
both clock bases, Part 2 `.so` rows, Part 3 build/flash/test plans,
Appendix A the V1.1-kernel port table. The word generator lives at
`dps-l2/mod/gen_settings_v1_words.py` (moved from analysis/tools, §29.11) (needs the
`/tmp/opencode/k204.bin`/`kc1.bin` kernel images as inputs). This
section records what was verified to write it, the build-host work,
and the shipped results.

### 29.1 The spec's kernel contracts (all pinned by disassembly)

- **The patcher discrepancy is resolved — there was none.**
  `patch_kernel.py` is the **V1.1-kernel** patcher and
  `patch_kernel_v13.py` the **V1.3** one (§15.3) — the encoder proof:
  importing `patch_kernel_v13.py` and assembling its cave program
  reproduces the shipped 204 and C1 cave bytes word-for-word.
- **Kernel contracts**: put value at `ucontrol+0x48`; the put
  epilogue's `move v0,zero` → v0 dead at both exits (the IIR ladder
  rewrite is unconstrained); the DPLL put's stored-value global
  `0x8058b568` (→ the readback get, §16.9); `pcm_bandwidth` writes
  `reg12 = (reg12 & 0x0F) | (v << 4)` for rates < 2.826 MHz and
  forces 0xE/0xF above (**DPLL Off is a PCM state**); kcontrol `.get`
  at entry+0x14, Set Dpll field `0x8041d994` = `dummy_get`; the
  `es9038_test` buffer byte = sp+0x11 (`0x8034b714`).
- **reg-13 polarity, corrected from the datasheet** (v3.6 p.27): bits
  [7] `ns_dither_enb` / [6] `thd_enb` are *disable* bits. **A2l
  `0xE0` = jitter eliminator ON, dither OFF, THD OFF** — the earlier
  "all three on" shorthand was wrong (ESS default `0x20` is all-on;
  HiBy ships `0xC0` = all-off). The shipped firmware keeps the
  listened-and-chosen `0xE0` default and the UI labels tell the
  truth. The composed-byte UI convention that follows from the
  polarity: default `0xE0`; jitter off → `0xC0`; dither on → `0x60`;
  THD on → `0xA0`; all three on → `0x20`.
- **C1-S**: the reg-13 merge stub + readback get fit the C1 image's
  last free fragment **exactly** (`0x803d5e80..0x803d5f00`, 128 B:
  26-word MERGE13 + 6-word get, scratch byte untouched); the IIR
  ladder rewrite is in-place (10 words at `0x803d5cb4`, external
  branch targets preserved). The full 45-word table with
  verified-against-image originals is the spec §1.1–1.4;
  `build_c1s_upt.py` applies it (verify-then-write per word, audit:
  0 stray diffs vs the C1 kernel outside the 5 declared settings
  spans). **v205**: same hunks as patcher-source edits; the new cave
  layout ends `0x803d5d64` (412 B still free).
- Stock defaults re-verified on all three kernels: V1.3 and V1.1 both
  ship `reg12 = 0xFA` / `reg13 = 0xC0` (→ the 2-byte A2l patch);
  **C1 v4 already carries the full A2l set** (`0x40/0x1A/0xE0`).
- **The .so source inventory** (2026-12-16): the repo now carries the
  v12 source — `libdpsmod/libdpsmod_trace.c` (VER 42,
  `DPSMOD_FINAL 1`, the Digital Filter picker + IIR row + cycler +
  keymap + boot reapply), restored to the production configuration
  by commit `131ccf6` after the tree had been left in the v13
  HBC-proof configuration (VER 43, debug build) — a fresh clone
  builds 2.0.4 out of the box, and the restored source rebuilds
  **byte-identical** to the shipped 2.0.4 binary. The v9
  (`libdpsmod.c`) and v5 (`libdpsmod_v11.c`) sources remain for the
  older bases. One build-flow catch: `build_v13.sh` still compiles
  `libdpsmod.c` (v9) — retarget it to `libdpsmod_trace.c` or new
  rows won't exist in a full-flow build (not used for the 205/11_205/
  13_205 images, which drop the built .so into 204's extracted
  rootfs instead).

### 29.2 This machine builds the firmware

A `fwbuild` devshell was added to the flake (`modules/devshells.nix`:
zig 0.17.1, mkfs.ubifs via mtd-utils 2.3.1, python3 + fontTools +
Pillow; all nix invocations on this host must pass
`--accept-flake-config`). Proven on the first try:

- **`libdpsmod.so` builds here byte-identical** to the shipped 2.0.4
  binary (`zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2
  -Os -shared -fPIC -s libdpsmod_trace.c -ldl` → md5
  `10b954da8928518d6aa74023581b2e0e` — nixpkgs' zig 0.17.1 bundles
  the same clang/LLD the original WSL build used, per the
  `.comment` fingerprint). (Side finding: `libdpsmod.c` v9 no longer
  compiles standalone — the shared `keymap.inc` evolved with the v12
  source and references `tr_enter_down`.)
- **The kernel side reproduces 204 byte-for-byte here**:
  `patch_kernel_v13.py` on the stock V1.3 UIMAGE (extracted from
  `dps-l2/firmware/L2-V1.3/update.upt`) → vmlinux md5
  `fe0507feace92327e8bf0b72b4038146`, 5,430,116 B, **0 differing
  bytes vs the shipped 204 kernel**. (The committed `out/v13_mod/`
  artifacts are an older patcher state — not a mismatch.)
- That whole-image proof settles a default-behavior nuance: **204's
  cold cache defaults are stock** — reg12 = 0xFA (DPLL 15), reg13 =
  0xC0 (jitter/dither/THD all off), reg7 = 0x40 (the one patcher
  fix). The A2l set exists only in the expA/C1 lineage — so the
  settings firmwares genuinely need the spec's H5 byte patches, and
  by design change cold-boot behavior from DPLL 15/0xC0 to DPLL
  1/0xE0.
- **The theme tree is not needed to build firmware**:
  `update_204.upt`'s SYSTEM.UBI extracts to the complete themed
  rootfs (62 MB: fitted theme, SST font, 60 HD reel frames, V1.1
  English strings, DPSMOD_FINAL .so, S92 VER 42, scrobbled) — v205
  builds from 204's rootfs directly; the theme sources are only
  needed to *re-design* the theme. Recipe in spec §3.1.

Consequence: the settings-layer implementation loop (edit the .c →
`zig cc` → verify → drop into the rootfs → repack) runs entirely on
this machine with the same byte-identical toolchain as the shipped
firmware.

### 29.3 Part 1 — the kernel words, the v205p1 boot-loop incident, and the fixed pipeline

Spec §1.1–1.5 applied to `mod/patch_kernel_v13.py` (the `beq`/`sll`/
`jr` kinds, the 7-word arithmetic IIR ladder, MERGE13 replacing
MERGE, DPLL_GET + the `W(0x8041D994, …)` get-field repoint in
`build()`, the DPLL-Off word, the A2l default bytes, three new
ANCHORS). Verified on the built kernel:

- vmlinux diff vs shipped 204 = **exactly 62 words**: 58 in the cave
  (the reshuffled program; FIX1+NOS prefix unchanged) and 4 outside —
  `0x8034cd94` (DPLL check → `sltiu v0,s0,0x10`), `0x8041d994`
  (get → `0x803d5d50`), `0x804ee494` (`0xFA→0x1A`),
  `0x804ee49c` (`0xC0→0xE0`). Nothing else.
- Cave disassembly checked block by block: MERGE13 @`0x803d5c74`
  (27 words — reg-13 fold, reg-7 fold, shared tail), ladder
  @`0x803d5ce0` (`sltiu v0,s0,13` / delay `addiu v1,s0,-9` /
  `sll v1,v1,1` / `j :iir_do`), DPLL get stub @`0x803d5d50`; cave ends
  `0x803d5d68`, 372 B clear of CAVE_BUF.

**`update_205p1.upt`** (46,360,576 B, md5
`fc564f55be4b3a9a163cc1021768bb0f`): 204's exact themed rootfs +
S92 VER 42→43 + the part-1 kernel. **It did not boot** — and the
failure taught the pipeline's hardest lesson:

- **The boot loop.** First flash lands in a recovery reflash loop:
  updater flashes OK → reboot → logo → click → straight back to the
  updater. Any boot that fails to reach S99 (`echo clear >
  /proc/jz/reset/reset`) leaves the reset cause armed, and the SPL
  re-enters recovery, where the .upt on the SD reflashes the same
  broken image — an infinite loop. (The SD-log evidence — no
  `mod version 43` line, no 6th boot section, no player-exit lines —
  proved no 205p1 boot ever started `hiby_player.sh`: death was in
  early init or the kernel, before S92_03. Also corrected along the
  way: the shipped S92 v8 does **not** arm the staged self-test on a
  VER bump — on mismatch it writes `stage=done` and just resets
  state; the self-test is manual-only, `echo 1 > /data/mod/stage;
  reboot`.) Recovery at any time: reflash `update_204.upt`; `/data`
  survives reflashes.
- **Root cause — the `-k` trap.** `ubireader_extract_files` without
  `-k` **drops every file's mode and ownership** (all regular files
  → 0644, dirs → 0755, symlinks → 777). The rebuilt image therefore
  contained a **non-executable `/etc/init.d/rcS`** (and busybox, and
  every script/binary) — busybox init could not exec rcS, nothing
  ran, S99 never cleared the reset flag → the loop. Mode histograms
  (raw UBIFS inode scan): 204's image has 744×486, 775×323, 777×312,
  664×80, 755×72 …; the broken 205p1 had **644×805**. The earlier
  "extraction fidelity" check missed it because it compared two
  identically-broken extractions.
- **The fixed pipeline** (recorded in AGENTS.md + spec §3.1):
  `fakeroot -s STATE -- ubireader_extract_files -k 204_SYSTEM.UBI
  -o tree` (fakeroot satisfies the "as root" requirement), edits in
  the tree, then `fakeroot -i STATE -s STATE -- MAXLEB=1024
  build_ubifs.sh` — and verify by raw-scanning the image's inode mode
  histogram against the source image. Bisect images built on the way
  (`update_test2_205p1k.upt`, part-1 kernel + the shipped 204 rootfs,
  md5 `38c6cc29…`) proved the part-1 kernel, the locally-wrapped
  uImage and the ISO repack path were all fine — the local UBIFS
  packing was the sole guilty artifact.
- **`update_205p1r.upt`** (46,360,576 B, md5
  `241e9bbf39b6545335be6b3f92c40982`): the corrected pipeline +
  **`S89adb`** — adb re-enabled (stock V1.1 ships `S90adb`, started
  at boot; V1.2+ ship it as `K90adb`, never started — HiBy killed it;
  the fix is V1.1's start recipe plus a storage-mode watcher that
  re-adds the adb gadget function). Host side: `nix shell
  nixpkgs#android-tools` (+ a udev rule for `18d1:d002`, or run adb
  as root).
- **Flashed: boots, adb works, acceptance PASS.** The live acceptance
  run (spec §3.3, via `adb shell` — the command set as recorded in
  the testing-batch commit):

  ```sh
  adb shell cat /data/mod/stage /data/mod/results   # self-test: 1=stock, 2=load-only,
                                                    # 3=patches, 4=hooks, 5=full
  T=/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test
  amixer cset name='ES9038_PRO Digital Filter' 12   # H1: IIR 70 kHz (11 = 60 kHz)
  echo 7 > $T; dmesg | tail -n 3                    #   reg-7 truth: bits [2:1] = 3
  amixer cset name='ES9038_PRO Set Dpll' 0          # H3: Off — now accepted
  amixer cget name='ES9038_PRO Set Dpll'            # H4: -> values=0 (the readback get)
  echo "13 0x20" > $T; echo 13 > $T; dmesg | tail -n 3   # H2: fold — 0x20, others cleared
  echo "13 0xE0" > $T; echo 13 > $T; dmesg | tail -n 3   # H2: full pattern -> 0xE0
  echo "7 0x06"  > $T; echo 7  > $T; dmesg | tail -n 3   # H2: reg-7 fold, shape preserved
  echo 12 > $T; dmesg | tail -n 3                   # H5: cold default 0x1A
  echo 13 > $T; dmesg | tail -n 3                   # H5: cold default 0xE0
  ```

  Results on hardware: **H1** ✅ (70k → `0xE6`, 60k → `0xE4`,
  47k → `0xE0`; value 13 ignored — stock behavior); **H3** ✅
  (value 0 accepted; electrically DPLL-off for PCM → silence,
  expected — a diagnostic setting, not a listening one; 1/5 resume
  audio); **H5** ✅ (reg12 = `0x1A`); **H2** ✅ (reg-13 verbatim
  [7:5] fold with [4:0] preserved; reg-7 shape preserved); **H4** ✅
  (`cget Set Dpll` → the true last-set value via the `0x8058b568`
  global); **UI regression** ✅ (NOS via the picker and the shipped
  IIR row work unchanged); **S92 first-boot** ✅ ("mod version 43
  installed", player start, init reached S95 at up=5–6 s).

### 29.4 Part 2 — the UI rows; `update_205.upt` flashed and validated

Spec §2.1–§2.6 implemented in `libdpsmod_trace.c` (all
clone-of-proven-pattern edits; .so VER 42→43, S92 VER 44):

- **§2.1 IIR 4-state**: `iir_lbl[4]` (+60/70 kHz), state clamp 0..3,
  cycle worker `(state+1)&3` → `amixer cset 9+v`, boot reapply
  `v<<1`, readback window generalized.
- **§2.2 plumbing**: a spec off-by-one corrected — **14 rows**
  (stock 0..8 + rows 9..13), so `tr_wrap_cnt`→14, click bound
  `sltiu v1,s0,14` = word `0x2e03000e` (the spec's "13" would have
  left row 13 undispatchable), tables `[14]`, the row-create
  handler install generalized to every row ≥ 9, and a unified
  `row_enter_dispatch` behind all three ENTER paths (widget record /
  wrapped interceptor / LV tail).
- **§2.3 DPLL picker**: the v12 picker parameterized into
  `picker_inst_t` instances — filter (row 1) + DPLL (row 10,
  `{15,10,5,1,Off}` → `amixer cset '…Set Dpll'`, state file
  `/data/mod/dpll`, absent = 1); close restores the opener row.
- **§2.4 reg-13 rows 11–13** (Jitter Eliminator / Dither / THD
  Compensation): cycle workers via one composed byte through
  `es9038_test` (`reg13_apply`:
  `(dith?0:0x80)|(thd?0:0x40)|(jit?0x20:0)`, defaults compose to
  `0xE0`; the correct disable-bit polarity), 300 ms debounce, live
  title updates.
- **§2.5 reapply order**: filter → IIR → DPLL (only if the state file
  exists) → reg-13 (only if any of the three exist).

Verification: compiles clean with the byte-identical toolchain
(26,504 B); all 14 UTF-16 row labels present; the four new row stubs
resolve; no dangling references. **`update_205.upt`** (46,360,576 B,
md5 `0eaf827a39443aaad64d8dacef3d746a`) = part-1 kernel + this .so
+ S92 44 + S89adb; rootfs via the `-k` pipeline with an explicit
all-root fakeroot chown (mode histogram = the booting 204 image plus
exactly one 0755 file (S89adb), all 1278 inodes root:root); ISO
members byte-verified.

**Flashed — the settings layer is live end-to-end.** All four new
rows render and toggle correctly (IIR cycle, DPLL picker,
Jitter/Dither/THD). Two behaviors confirmed as designed: (a) the
reg-13 rows cause **no mute pause** — they apply as single i2c writes
via `es9038_test` (only the IIR row rides the cset/cave mute
discipline); (b) DPLL Off = silence with playback continuing (the
serial-audio DPLL disabled for PCM — no recovered clock; restores
instantly on 1/5/10/15). Reg-13 composed-byte table for adb checks:
`0xE0` default / `0xC0` jit-off / `0x60` dith-on / `0xA0` thd-on /
`0x20` all-on; reg12 upper nibble = the DPLL pick. Remaining open at
that point: suspend/resume + rate-change coherence with settings
applied (expected to pass — the resume burst re-writes the cache),
then C1-S.

### 29.5 Settings v1.1 — the DSD-Gain-style scale dialogs, and the two-firmware pair

User request: both IIR Bandwidth and DPLL Bandwidth get "the DSD
Gain picker style (a scale with values)", plus the two-firmware set
(11_205 = the 1.1 clock, 13_205 = the 1.3 clock). The stock mechanism,
decoded to the instruction/asset level:

- The DSD Gain "scale" = **`lg_adjust_dialog_create` @`0x4730e0`**
  (opened by the play-set key router `0x4a6d20`'s case table
  @`0x695294`: case 2 → DSD gain (type 1), case 8 → Channel Balance
  (type 0), case 4 → the Equaliser activity). The creator:
  `lg_create_object(8, "lg_dialog_msg" @`0x680c6c`)`; build/close
  callbacks stored at `dlg+0x7c/+0x80` via vtable `+0x70`
  (`0x478b80`); a 0x88-byte struct at `dlg+0x48` (+0x80 = type →
  per-type thumb image / tick-x-table / sysdata key, +0x84 = step
  count: 21/7/6); the `+0x5c` vtable call (`0x478e20`) = full open —
  `lg_dialog_init` child window on the activity's window (geometry
  `(0, 0xd2, 0x140, 0xf0)` — the bottom strip), frame views (bg image
  0x17), then the build callback runs INSIDE it; `+0x74`
  (`0x478dc0`) = `lg_view_set_key_listen(content, fn)`; `+0x78`
  (`0x478d60`) = the ring listener; `lg_dialog_set_timeout(dlg,
  3000)` = idle auto-close.
- **The build** (`0x472d20`): content bg = `adjust\bg.png` (id 0xc3);
  ONE bar imageview at (0,0) with the type's 320×30 scale image
  (type 1 = `dsd_scale.png` — the ticks AND the value text ("0dB…")
  are drawn INTO the PNG; pixel-dumped to confirm); N 8×10 pointer
  imageviews (`adjust\pointer.png`, id 0xc9) at `x = tick_x−3`
  (type-1 tick table @`0x686c10`: `0x38+40i`, matching the PNG's
  ticks at image x = 59+40i), y=5; a value-label TEXTVIEW (class
  `"lg_textview"` @`0x680664`, bg image id 0x91 =
  `playing\menu\list_play1.png`) at (5,5,44,20), text set via its
  `+0x74` slot with UTF-16.
- **Key handler** (`0x472a60`, receives (dialog, event)):
  release-phase ENTER/0x1000/0x2000/RETURN → `(*(dlg+0x40))(dlg)`
  (the default close `0x476fa0` — flags it; the list manager tears it
  down and calls the close callback `0x472c80`, which frees the
  struct and RESTARTS the activity to repaint); PREV/NEXT (4/8) →
  the move `0x4725a0`; phases 3/4 (repeat) also move.
- **Move** (`0x4725a0`, per type): read sysdata (type 1 = key 0x35),
  clamp, `lg_system_data_set`, apply live
  (`system_if_set_dsd_gain`), then the pointer-visibility update
  `0x472160` — show ptr[cur−1] + ptr[cur+1], HIDE ptr[cur]: steady
  state = **all pointers visible EXCEPT the current step** (the
  current shows the bar's own thin tick — the "notch"), then the
  label update `0x4723e0` ("+%ddB" via `lg_bytes_to_unicode`), then
  timeout reset.
- **Image-id → path**: `lg_image_load(id)` → `lg_get_res_str`
  (`0x41e020`) = the string table @`0x729344` (stride 0x108, ids
  0..0xca, prefix `z:\litegui\themeN\`) — but `lg_image_load`
  (`0x45e5e0`) also has a **PATH mode**; the clone loads its own
  files by path, zero table edits.

**The `.so` clone** (`libdpsmod_trace.c` "settings v1.1" block,
VER 44 — crashed, fixed to VER 45 in §29.6): same dialog class, same
slots, same images/geometry, our
data — step counts 4 (IIR) / 5 (DPLL), the new bar PNGs
`iir_scale.png` (ticks 59/139/219/299, values 47.44/50/60/70) and
`dpll_scale.png` (ticks 59/119/179/239/299, 15/10/5/1/Off), derived
from `dsd_scale.png` by `mod/gen_scale_pngs.py` (left
bracket/track block copied verbatim; canvas/tan-line/tick/text colors
from the stock pixels); our state files + apply paths; **NO stock
sysdata writes** (the DSD gain state is untouched); close refreshes
the row title via the proven `TR_GET_CHILD`/`orig_tv` idiom instead
of stock's activity restart (a restart would lose the v12 adapter
poke). Guards: the opening ENTER's release swallowed (the v12.3
lesson, 400 ms), `lv_passthru` returns handled while the dialog owns
the screen, 400 ms open debounce, fallback to the old cycle/picker
on any open failure. `row_enter_dispatch` cases 9/10 now open the
scales. Zero binary patches — everything is direct calls. Operation
on the 5-button UI: ENTER opens the scale, PREV/NEXT step the
pointer (each step writes the state file and applies immediately —
IIR via the cset/cave path with its ~200 ms mute, DPLL instantly),
ENTER closes, 3 s idle auto-close.

**The firmware pair** (v2, both 46,360,576 B; ISO member
audit: UBOOT/VERSION/`_GITIGNO.` identical to the earlier v1 pair and the
UIMAGE members byte-identical to the device-proven kernels — only
SYSTEM.UBI replaced, shared by both images, md5 `383a9ec0…`, 43,171,840 B;
rootfs verified by a full `-k` extraction round-trip — content + mode +
path listing identical to the source tree, mode histogram = 204 + 1×0755
(S89adb) + 3×0644 (204's own + the two scale PNGs); S92 VER 46 → first
boot resets `/data/mod` — the A2l defaults apply: IIR 47.44, DPLL 1,
reg-13 0xE0):

- **`update_13_205.upt`** (md5
  `ecc704212ad09c9572196bfcf2f20efe`): the device-proven part-1
  1.3-clock kernel (UIMAGE md5 `80012db2…`) + the v2 rootfs
  (`.so` VER 45, S92 46 — the scale-dialog fix, §29.6).
- **`update_11_205.upt`** (md5
  `edf036ad435c58d6e9058fae7b31848d`): the C1 1.1-clock kernel
  (UIMAGE md5 `032fdad1…`; built via `build_c1_upt.py` +
  `build_c1s_upt.py`, all audits green — H1 ladder rewrite in place,
  H2 MERGE13 @`0x803d5e80` + hook repoint, H3 DPLL-Off word, H4
  readback get, ending exactly at the `0x803d5f00` scratch byte, as
  spec'd) + the same rootfs.

Superseded: the VER-44 pair (`update_13_205` md5 `2cfb06e9…`,
`update_11_205` md5 `18e3f9ec…`) — its scale dialogs crashed on device
(§29.6) and the build was replaced.

The 11_205 kernel differs from 13_205's **only in the clock
machinery** (C1's FPGA image/transplants/redirects + the settings
table's addresses); the UI is identical. adb verification per §29.3
unchanged; the scale dialogs are additionally verifiable by watching
reg7/reg12 via `$T` while stepping the scales. Expected on flash:
the scale dialogs (open, step — live apply, close), the "notch"
pointer look matching the stock DSD Gain dialog (flip the pointer
discipline to show-only-current is a one-liner if the device look
disagrees), and the reg checks of §29.3.

### 29.6 Device round 3 (2026-12-16/17): the scale dialogs crashed on open — the missing-deref idiom, fixed and emulated

The first flash of the VER-44 pair crashed: pressing ENTER on **IIR
Bandwidth** (row 9) or **DPLL Bandwidth** (row 10) killed `hiby_player`
instantly and the device rebooted — 100% reproducible, both rows, on
`update_13_205` (and by shared rootfs, `update_11_205`). Everything
else in the settings layer was unaffected.

**Root cause — a missing dereference that compiles silently.** The
scale block's framework-slot calls were written as
`(*(tr_vmethod_t)((char *)dlg + 0x5c))(dlg, …)` — that casts the
slot **address** to a function pointer and calls it (`*f` on a
function pointer is a no-op in C), so the code jumps to the dialog
object's heap bytes and executes the method-pointer words *as MIPS
code*. The shipped VER-44 `.so` contains exactly that at the crash
site: `addiu t9, v0, 0x5c; jalr t9` — `jalr` to a data address. The
correct idiom (used everywhere in the device-proven v12 code, e.g.
`tr_vmethod_t m94 = *(tr_vmethod_t *)((char *)lv + 0x94); m94(lv,
row);`) reads the slot first. Eight call sites carried the bug (the
`+0x5c` open, the `+0x74`/`+0x78` listener installs, the imageview
`+0x64` set-image, the textview `+0x74/+0x7c/+0x80` slots); the first
one executed (`+0x5c`, inside `scale_open`) is the crash — which is
also why the "fallback to the old cycle/picker on open failure" guard
never fired: a segfault is not a failure return. The two structurally
correct sites in the same block (`dlg+0x40` close,
`lbl+0x78`) use the `* (void **)` / `int (**)` forms — the author knew
the idiom and applied it inconsistently.

**The instruction-level decode that localized it** (REA/Ghidra on the
V1.3 `hiby_player`, after the source review showed the open path
decode-faithful): the dialog's `+0x5c` slot is `0x478e20`, a
self-contained open — `lg_dialog_init` @`0x477380` (window, content
VG at `dlg+0x28`, view-data = dialog, list registration), the frame
views, then the build callback invoked via `lw t9, 0x7c(s0); jalr t9`
@`0x478f58` — confirming the slots hold direct function pointers and
the whole call convention. The `+0x70` method (`0x478b80`) is a pure
two-word store, so the clone's direct `+0x7c/+0x80` pokes are
equivalent; `lg_create_object(id, name)` selects the class **by
name** (id 5 for imageview/textview, exactly as the clone passes);
image loading by path with cmode 0 is stock's own recipe
(`lg_image_load2` @`0x41f920` tail-jumps to
`lg_image_load_cmode_byid(id, 0)`, and `lg_image_load(path, 0)` is
the same entry the stock build uses for these very PNGs); the ring
predicate `0x472120` reads only event codes; and nothing in the
open/key/close path reads the stock 0x88 struct at `dlg+0x48` — so
the clone's 56-byte state was never the problem. Everything else in
the v1.1 block was verified faithful; the bug was purely the C
idiom.

**Fix** (VER 45, S92 46): insert the missing dereference at all 8
sites — `(*(tr_vmethod_t *)((char *)obj + off))(...)`. The fixed
`.so` is 30,680 B (+32 B = the eight `lw`s); disassembly shows
`lw t9, off(reg); jalr t9` at every site.

**Validation without the device** (before rebuilding/reflashing):

- *Disassembly proof, both binaries:* the shipped VER-44 shows
  `addiu t9, reg, off; jalr t9` (call-to-data) at all 8 sites; the
  fixed build `lw t9, off(reg); jalr t9` (call-through-slot) at all
  8 — including the exact crash site.
- *The QEMU-mipsel harness* — kept in the repo as the permanent
  regression gate for the dialog block: **`tests/scale_harness.c`**,
  wired into the flake (`modules/tests.nix`): `nix flake check` runs
  it, `nix run .#scale-harness` prints the full call log, and it
  builds with the same zig toolchain as the shipped `.so` (the
  static MIPS binary is linked at 0x12000000 so the whole
  0x400000..0x7a0000 player image area stays free for the fake
  framework). It compiles the real mod source and runs
  `scale_open/scale_key/scale_close` against a fake litegui
  framework mapped at the real player addresses
  (`lg_create_object` @`0x45b240`, `lg_image_load` @`0x45e5e0`, the
  `lg_view_*` setters, hand-assembled trampolines), replicating the
  decoded object model (slots hold direct function pointers; the
  open stub calls the build callback through `dlg+0x7c` exactly as
  `0x478f58` does). The full sequence passes with 0 check failures:
  open (3 image loads, dialog create, geometry
  `(0, 0xd2, 0x140, 0xf0)`, build through the slot, bar + 4/5
  pointers at the tick x-positions, textview slots, the notch
  visibility at the current step), moves (correct amixer csets —
  IIR 10/11/12, DPLL incl. `Off` — pointer + label updates), clamps
  at both ends, phase-3 repeats, close through `dlg+0x40` → the
  close callback → image unload, reopen + debounce swallow. A
  *negative control* (the single `+0x5c` site reverted in a copy)
  reproduced the device crash at the same point — proving the
  harness detects the class. Not covered by emulation: real
  rendering, the player's PNG decode of our generated images, and
  any framework behavior beyond the decoded contract — those remain
  for the flash.

### 29.7 Device round 4 (2026-12-17): the PREV-wrap sometimes loses the custom rows — the rebuilt-adapter identity skip, caught by the harness

**The owner's report (VER-44/45 pair, on device):** the Playback
Settings screen shows only the first 7 rows (the display constraint);
pressing PREV on the first row *sometimes* wrapped to a "last row"
that was **Channel Balance** — the stock last row, not our row 13 —
and from then on the custom rows were unreachable: even backing out
and re-entering the menu showed nothing past Channel Balance.

**The decode round (REA/Ghidra + rizin over the V1.3 player, all
addresses device-decoded).** The count consumers split in two classes
around the LV's `+0x7c/+0x80` pair ("use the live adapter" vs "use
the cached fixed count", born `−1`/`0` by the constructor 0x47cd20 —
`+0x88`/`+0x84` are *setter method slots*, 0x47ca60/0x47ca80, which
refuse negative values: once a fixed count is installed it cannot be
turned off through the slot; no LV-context caller exists in this
flow, so the cached path is real but dormant):

- **Class A** — the refresh (0x47cfe0), the select (0x47d560), and
  the PREV/NEXT movers (0x47e320/0x47d7c0) — read
  `if (lv->0x7c < 0) adapter->m0x30() else lv->0x80`. The refresh's
  read is the ONE site the mod patches (0x47d380 → `tr_count`); the
  select and the movers call the adapter's `+0x30` slot as-is.
- **Class B** — `set_data_list` (0x47d960, the `lv+0x94` method) and
  the knob `set_next/prev_select_index` (0x47e1a0/0x47e260) — call
  the slot raw, always.

The movers wrap with `target = (count + sel − step) % count` against
a 3-entry row-exclusion table at `lv->0xec/0xf0/0xf4`; the select's
scroll math clamps the window (`first = count − visible` on the
bottom-anchor path). The screen is built by `on_create`
(FUN_004a7020): a fresh LV **and a fresh adapter every entry**
(`lg_list_create(9, 0x208)` filled from `play_set.ini`), and backing
out exits the activity — so every re-entry re-runs the same
allocation sequence and the fresh adapter lands at the **same heap
address** as the previous one.

**Root cause.** `tr_count`'s re-poke block was guarded by
`adapter != tr_poked_adapter` — an *object identity* check. On a
rebuilt screen whose fresh adapter lands at the recycled address,
the guard is false, the re-poke is **skipped**, and the fresh
adapter keeps its stock slots: the refresh (through the patched
site) still reports 14 and renders a full list, but the movers and
the select read the stock count **9**. PREV on row 0 then wraps to
row 8 and the scroll math sets `first = 9 − 7 = 2` — the window
renders rows 2..8, **exactly the reported "last row is Channel
Balance" geometry** — and the state is sticky because every
subsequent rebuild repeats the same-address skip. The whole skipped
block also loses the ENTER routing on the rebuilt LV (the `+0x8c`
pass-through and the interceptor wrap). "Sometimes" = the heap
address lottery: a rebuild whose adapter lands elsewhere re-pokes
cleanly and heals.

**Fix (`.so` VER 46 / S92 47): verify the SLOTS, not the pointer.**
The guard is now `cnt != tr_wrap_cnt` — the re-poke runs whenever the
adapter's `+0x30` slot is not ours, covering fresh adapters,
same-address rebuilds, and any slot reset. The LV-side installs are
idempotent (the `+0xa0` getsel wrap only when the slot is not
already `wrap_getsel`, so it can never chain onto itself; the
interceptor hunt accepts an already-wrapped slot; the `+0x8c`
install is unchanged — a re-poke can never run while a picker holds
the slots, since the picker's count read is 8, never 9).

**Caught by the harness first** (`tests/scale_harness.c`, the §29.7
scenario, now part of `nix flake check`): a fake play-settings list
replicating the decoded contract — the two count classes (the
refresh through the patched-site contract, the movers through the
raw slot), `set_data_list`, the wrap/scroll math, the 7-row screen,
and `on_create`'s rebuild at recycled addresses over a fake device
heap. The scenario runs: fresh build (identified, 14 rows, window
0..6) → 9×NEXT reaches row 9 → NEXT wraps 13→0 → destroy + rebuild
at the same addresses → **PREV on row 0**: wrap must reach 13 with
window 7..13 and the `+0x8c` tail reinstalled → a second rebuild
(stickiness) must behave identically. Before the fix the scenario
reproduced the device state exactly (wrap to 8, window 2..8, tail
dead, sticky); after the fix all checks pass. The pre-fix RED run
is preserved in §30.2's ledger.

Device expectation after the fix: the wrap from row 0 lands on the
**Scrobbler row (15)** with the window at rows 9..15, on every entry, and
the ENTER routing survives re-entry. (Written at §29.7 time with the
then-current 14-row list: "the THD row (13), window 7..13"; build 206
grew the list to 16 rows, so the wrap target is now the last row, 15.)
The fix rides **build 206** (`update_13_206`/`update_11_206`, §29.8);
the VER-45 v2 pair in flight was unaffected by this finding (its scale
dialogs remain the validation target).

### 29.8 Build 206: the FIR personalities + scrobbler + rename + adb-off bundle

One build, one version step from the shipped v2 pair: **`.so` VER 47 /
S92 VER 48** (`scrobbled` 1.3 → 1.4; the v3 "personality pair" numbering
of both feature specs collapsed into this single delta). Both kernels
**byte-identical to the device-proven v2 pair** (UIMAGE md5s `80012db2…`
/ `032fdad1…` re-embedded from the shipped images). The owner's four
decisions going in: straight-to-build (no v2 probe round), the safe-six
FIR menu (probe-gated kernels stay out), SD-flag-only adb re-enable, and
renaming the SD mirror dir with the state dir.

**The FIR personality feature (row 14, "Filter Character")** — picker
instance #3 of the struct-driven v12 machinery (`fir_inst`, 7 entries:
Standard + the safe six), `row_enter_dispatch` case 14, `tr_case14_stub`.
Apply paths (`fir_apply`, all in the `.so`):

- *personality pick*: write `/data/.dpsmod/firchar`, regenerate
  `/data/.dpsmod/fir.sh` (~30 KB of echo lines) and run it with `sh()`.
  The script follows the vendor loader protocol — per coefficient
  `reg32←idx` / `reg33..36←word LSB-first` / `reg37←0x02`; **both stage
  loops end `reg37←0x04`** (the §26.3 "same ending" — the generator's
  `--sh` emitter was missing the stage-1 ending and was fixed); stage-2
  is the vendor's own 16-word image; engage `reg37←0x05`. ⚠ **Corrected
  in place (§29.10)**: the shipped 206 emit did NOT match this protocol
  — `fir_emit_word`'s `"3%d"` with `j+1` wrote the data bytes to **regs
  31–34**, so byte0 spammed reg 31 (THD Compensation C3's high byte)
  and byte1 overwrote the RAM *address* before every `prog_we` pulse:
  every personality landed as a scrambled filter (engaged and audible,
  but not the designed character). The §29.10 fake-chip harness caught
  it and the emit was fixed to regs 33–36 before the first 206r2 flash.
  The volume
  restore rode the device-proven IIR cave
  (`amixer cset 'ES9038_PRO Digital Filter' 9+iir` at the script's end,
  re-asserting reg 7's iir bits as a bonus). **Both mute-restore halves
  of this shipped design were wrong, and are §29.9's round-5 finding**:
  the script raw-muted regs 16/17 believing the cave restore reached
  them — the cave's setters chip-write only regs 20–23 (the §26.3
  correction), so the raw-mutated regs 16/17 stayed muted until the next
  `resume_es9038_pro_status` re-sync (the stuck-mute), and the 206r2
  script mutes exactly regs 20–23 (the setters' own set) so the cave
  restore is its exact inverse. Coefficient tables embedded in the `.so`
  exactly as emitted by `gen_fir_personalities.py --c` (verified
  programmatically word-for-word against the generator — the first
  hand-typed attempt was wrong and the check caught it).
- *Standard pick*: through the same generated script (mutes regs
  20–23, raw `reg37←0x00` disengage while muted, the closing IIR cave
  for the volume restore + reg 7 coherence). The 206 build's raw
  disengage ran unmuted; the 206r2 route gives it the same mute
  discipline as a personality pick.
- *cross-row coherence*: every Digital Filter picker pick (shapes 0–7
  and the picker's own NOS) resets `firchar` to Standard — the kernel
  re-routes oversampling through its own path, so the custom table is
  no longer what plays. Known cosmetic edge: after the picker's own
  NOS (whose kernel engage clears the cache shape bits), firchar
  Standard lands on shape 0 (Fast Linear) — re-pick the shape once.
- *boot reapply*: `reapply()` re-runs `fir_apply(state)` after the
  reg-13 block when `firchar` ≠ 0 — a **t+6 s one-shot, which round 5
  (§29.9) proved doubly wrong**: the codec rails are still down at
  t+6 (the writes NACK silently) unless playback has already started,
  making the engagement a timing lottery; the 206r2 reapply waits for
  the first audio DMA activity and verifies the engagement through
  the reg-37 readback. *Suspend/resume*: reg 37 is
  RAM-volatile and unprobed — a resume may silently fall back to the
  built-in shape until re-pick (documented, not a launch blocker;
  the standing NOS-resume open item covers the same question).

**The scrobbler (row 15 + the 1.4 rework)** — Part A per spec §2: the
`reg13_case_worker` recipe, `/data/.dpsmod/scrobble` (absent = Off,
survives version resets), live apply via `killall` / S93 (gated on the
state file, default-off at boot). Part B per spec §3, implemented in a
full `scrobbled.c` rewrite: inotify DB watch (+ non-blocking fd — the
drain loop's second `read()` was a blocking-read hang caught by the
host test), `poll()`-based monotonic scheduler, the fixed 30 s rule
(±5 s samples), no `S` lines, timeless output only (`#TZ/UNKNOWN`,
timestamp 0; legacy 1.3 queues still delivered), the clock subsystem
deleted, per-destination durability (no global `sync()`), housekeeping
at 5 s active / 30 s idle (a deliberate deviation from spec §3.4's flat
"5 s": `status_dirty` with no card can never clear, and the fallback's
idle DB poll needed its own deadline — both caught by the host tests).
One spec bug fixed in `minisql.c` (declared "unchanged" in the spec): a
genuinely **empty** HISTORY_TABLE returned −1 (busy), so the caller's
baseline loop swallowed the first-ever row — an empty-history device
would never scrobble its first track. An empty leaf root now returns
the valid "nothing new" (rc 0).

**The rename** — `/data/mod` → `/data/.dpsmod`, `<SD>/dpsmod` →
`<SD>/.dpsmod`, every literal swept (the `.so`, `keymap.inc`, S92/S93/
S95, `hiby_player.sh`, `adbserver.sh`, `keymap-example.txt`,
`scrobbled.c`'s default state dir). The `.so` gained `MODDIR`/
`SDMODDIR` macros — the QEMU harness now points the mod at a scratch
directory, making the row workers testable on the host. S92's
version-mismatch block runs the migration **before** the reset:
the surviving user files (keymap, iir/dpll/jit/dith/thd, fps, scrobble,
the nod* flags, the scrobbler history) are copied to the new dir and
`/data/mod` is removed; the SD keymap migrates once. `ver` is not
copied, so the reset fires on the first 206 boot as always.

**The adb gate** — decode finding first: `/sbin/adbserver.sh` is the
respawn loop every armer funnels into (`K90adb`, `hiby_player`,
`early_mount`, our `S89adb`); nothing spawns `/sbin/adbd` directly, so
one gate covers the chain. The shipped `adbserver.sh` now exits 0
unless `/data/.dpsmod/adb` exists (absent after the reset = default
off); `S89adb` is a no-op without the flag (stock keeps managing the
USB gadget, so mass storage is untouched); S92 consumes the SD-card
boot flags `adbon`/`adboff` (writes/removes the state file and starts
`adbserver.sh` immediately — no second boot needed). The
`mass_storage,adb` gadget config stays armed everywhere, so SD/USB
transfer survives; only the daemon is gated. The one flagged caveat:
flag present + adbd unable to run = a 1 Hz respawn loop (kill
`adbserver.sh`, debug adbd — `BUILD_206_DEBUG.md` §5).

**Gating** — `nix flake check` now runs **three** checks. The scale
harness grew the 206 scenario set: the §29.7 list re-targeted to 16
rows (which exposed a fidelity gap in the fake select — the stock
`row == first+visible` rescroll branch, invisible at 14 rows, decides
whether the last row of a 16-row list scrolls into view; the fake now
models it), plus picker-instance #3 end-to-end (open → 7 entries →
navigate → opening-release swallow → pick → close → slots restored),
the upload-script content audit (144 `0x02` pulses, 2× `0x04` endings,
1× `0x05` engage, both mutes, the baked IIR-cave restore, stage-1 idx
`0x7F` + stage-2 idx `0x8C` addressing), the cross-row reset, and the
scrobbler toggle round-trip. The new **`checks.scrobbler-host`**
(`dps-l2/mod/scrobbler/host_test.sh` in the flake) runs the 1.4
semantics on the host against a real SQLite DB and a fake interrupt
file: inotify event → track start, the 30 s threshold, early-abandon
(no entry, no `S`), pause accounting, the SCROBBLED_POLL fallback, and
greps proving the 1.3 clock machinery is gone.

**The build** (the proven §29.5 pipeline, on the audited v2 tree):
clone `rootfs_v205` → install the VER-47 `.so` (the production `zig cc`
command; both `usr/lib` and `usr/lib32` copies are hardlinks — one
in-place write updates both, matching v2), `scrobbled` 1.4, the overlay
scripts (`dash -n` clean, CRLF handling per the build script), new
`S89adb` 0755. `SYSTEM.UBI` 43,171,840 B (the v2 size; the
42,663,936 B guard belongs to the old V1.1 `build_all.sh` slot, not
this flow), md5 `fe89fca4cf9918f803e37a4b09dda582`. **Audits**: a
`-k` extraction round-trip — content, mode and path listing identical
to the source tree; the rootfs delta vs v2 = exactly the ten intended
files (the `.so` counting twice via its hardlink); the ISO member
diff vs the v2 pair = SYSTEM.UBI + its UPDATE.TXT md5 line only
(UBOOT/VERSION/`_GITIGNO.` byte-identical, UIMAGEs byte-identical to
the device-proven kernels).

- **`update_13_206.upt`** (md5 `de9fe7a1046423aebdd04ceb040ed63a`):
  the 1.3-clock kernel + the 206 rootfs.
- **`update_11_206.upt`** (md5 `f7c63eac9308c1d508c8f258ae8cf035`):
  the C1 1.1-clock kernel + the same rootfs.

Both installed in `dps-l2/firmware/custom/` (LFS-staged). **First-try
assessment, written before the flash** (the owner asked): the menu
fix, rename, scrobbler Part A, the FIR row UI and the adb gate are
harness- or decode-backed and should be first-try; the FIR **upload
runtime** is the one genuinely unprobed surface (the straight-to-build
decision) — its failure modes are audible, not crashes, and the
per-feature triage lives in **`BUILD_206_DEBUG.md`** (written for a
remote agent with adb, per the owner's request: expected reg states,
the stuck-muted recovery recipe, the inotify-fallback note, the
crash-loop/S95-SD-mirror path, and the ordered triage).

### 29.9 Device round 5 (2026-12-18): the stuck mute root-caused to the cave setters' register set — build 206r2

The owner flashed `update_11_206` (md5 `f7c63eac…`) and reported from
the field: (1) the settings menu itself works (16 rows render, rows
and toggles fine), (2) **a FIR character pick during playback mutes
the audio until the track is fully stopped and a different track
starts**, (3) **the scrobbler produces no log even when toggled On
and rebooted**, (4) sometimes the FIR character only becomes audible
**a couple of seconds into the first track** (a small volume dip,
then the character), and (5) the pre-206 `dpsmod` folder still sits
on the SD card. Findings, in causality order:

**1. The stuck mute (the round's kernel decode — CORRECTED in
place, §29.13).** The 206 script raw-muted regs 16/17 and relied
on the closing IIR-cave cset to restore the volumes — on the
§26.3 decode as it then read ("save regs 16/17 from the driver
cache"). That round's re-disassembly of the cave's volume
setters **stopped after the first two chip-write calls and
concluded the setters reach only regs 0x14/0x16 and 0x15/0x17
(20–23)** — so "the cave's restore never reaches chip regs
16/17" — and the stuck silence was attributed to the raw
`0xFF` mutes surviving every cset, with the track-change
recovery credited to the driver's
`resume_es9038_pro_status` (`0x8034c4cc`, which rewrites
cache regs 1..23 at the stream-start edge; it indeed does not
rewrite reg 37 — the FIR engagement survives track changes).
**The round-7 device probe overturned the decode half of
this**: the cset's cave mutes and restores **all eight**
volume registers (reg 16 read `0x16 → 0xFF → 0x16` across the
cset window while reg 20 sat at our raw `0xFF` and playback
continued at normal level — regs 20–23 are not even in the
audible path mid-playback), and the *completed* setter
disassembly (§29.13) shows `0x8034b96c` chip-writing regs
0x14/0x16/**0x10/0x12** (20, 22, 16, 18) with `0x8034b8d8`
mirroring (21, 23, 17, 19). The silence itself is now
attributed to the *flashed* 206 build carrying the §29.10
scrambled emit — the garbage filter was the mute, and the
"recovery at track change" was the stream-start filter
re-assert (stub 3, reg 37 ← 0), not volume registers.
**The fix as shipped then** (`.so` VER 48): the script muted
exactly what the decode said the cave restores — raw regs
20/21/22/23 ← `0xFF` — and the Standard pick moved onto the
same script route (its 206 raw `reg37←0x00` disengage was the
only unmuted chip-mode switch; it then happened inside the
mute window). **Superseded by VER 51** (§29.13): the fallback
script now mutes **all eight** volume regs 16–23, exactly
inverted by the closing cset's cave restore. The
same-value-cset hypothesis from the 206 probe question was
**disproven** on the way and stands: the Digital Filter put
(`0x8034bc14`) dispatches values 9–12 into the IIR cave
**unconditionally** — no old/new comparison anywhere in the
put or cave (the one comparison, `value == 5`, is the stock
shape-5 skip).

**2. The "applies seconds into the track" report — the boot-reapply
lottery.** The FIR reapply was a t+6 s one-shot on the reapply
thread, but the codec rails only power up at the first stream —
so when playback had already started (auto-resume/quick play), the
upload landed audibly mid-track (the ~1 s mute + the character's
passband droop = the owner's "volume a bit quieter, sound changes"),
and when playback started later the writes all NACKed silently and
**the character never engaged at all** — "sometimes". **The fix**:
the reapply now watches `/proc/interrupts` for the first audio DMA
activity (the same `pdma_desc`/`jz-asoc-aic` signal scrobbled's
playback detector rides, 1 s proc reads, ≤ 24 h budget), lets the
stream-start re-sync land, applies, and **verifies** through the
single-field reg-37 readback (the dmesg line parsed via a state
file), retrying at the next activity edge if the chip was not
reachable yet. ➠ **Corrected in place (§29.12)**: this build's
verify required the literal substring `data:0x05`, but the kernel
prints `%x` without zero padding - the chip answers `index:37,
data:0x5`, the literal never matched, and the loop re-applied the
boot-time character at every audio edge for its full 24 h budget
(the "~10 s hiby_ref stomping" of the first 206r2 flash). 206r3
value-parses the hex after `data:0x` instead. The engagement is now
audible *on the first track of every boot* — inherent to a
RAM-volatile FIR with a userspace-only apply route (the kernel-NOS
reapply at t+6 always had the same property) — but reliable.

**3. The scrobbler.** The shipped MIPS `scrobbled` 1.4 binary passes
the **entire pipeline under qemu-mipsel** (inotify → busy-retry →
playback counting → the 30 s rule → SD delivery), so the binary and
its semantics are sound in emulation; the arch of the installed
binary was verified (MIPS, matching the build output). The remaining
device-only surfaces: the `/data` filesystem's inotify *delivery*
being silently dead while armed (1.3 polled; 1.4 is event-driven —
this failure shape produces exactly "daemon runs, nothing ever
happens"), or the daemon dying on device startup. **The fix**
(scrobbled **1.5**): a **watchdog** — `newest()` is polled at the
housekeeping cadence (5 s active / 30 s idle) *even with inotify
armed*, piggybacking the existing ticks (wakeups unchanged, worst
case detection lag one tick); a `watchdog caught a DB change the
watch missed` status line is the on-device diagnostic that settles
the inotify question; the start slog moved before the watch setup
(proof the daemon got past `daemon()`); S93 gained a `pidof`
liveness line (`scrobbled alive after start` / `NOT running 1 s
after start` in `boot.log` — the branch evidence readable off the SD
mirror without adb). The owner's pre-r2 logs (`<SD>/.dpsmod/boot.log`
+ `scrobbled.log` from the flashed 206) remain the requested
confirmation of which branch round 5 actually hit.

**4. The SD-card `dpsmod` folder** — a leftover, not a writer:
verified against the *flashed* 206 rootfs that nothing writes
`/mnt/sd_0/dpsmod` anymore (the `.so`'s only SD literal is
`/mnt/sd_0/.dpsmod/keymap.txt`; scrobbled mirrors to `%s/.dpsmod`;
S95/tosd/S92 all write `.dpsmod`; S92 only *reads* the old keymap to
migrate it). The folder is the pre-206 pair's mirror with its old
logs. **The owner's call: it is deliberately left in place** — no
SD-content deletion from an init script; delete by hand if it
bothers. S92 gained a boot.log line when the SD keymap migrates out
of it.

**Build 206r2** (one delta from the flashed 206: the `.so`, S92,
`scrobbled` 1.5; kernels byte-identical to the
device-proven v2 pair as always). ⚠ **Corrected in place (§29.10)**:
the first staged candidate carried `.so` VER 48 / S92 VER 49 and
md5s `34d970f7…`/`338cbd9e…`; the §29.10 byte-register catch
rebuilt the same 206r2 delta **before the first flash**, and the
§29.10 scrobbler edge fixes (the mounted write-failure retry +
the change-counter cookie fold) rebuilt it once more, and the
§29.11 shellcheck round touched up four init scripts — all still
pre-flash. The shipped pair is `.so` VER 49 / S92 VER 50 /
`scrobbled` 1.5 (md5 `feca0105…`) /
`update_13_206r2.upt` md5 `d47f0f5b…` /
`update_11_206r2.upt` md5 `c5ab853d…` (below). The rootfs delta
vs the flashed
206 = exactly the `.so` (both hardlink copies), `scrobbled`,
`S92_00_dpsmod`, `S93_scrobbled`, plus the §29.11 shellcheck
touch-ups to `S89adb` and `S95_dpsmark` (they shipped in 206
identical to it, so they joined the delta). Gates: the harness grew the v48
scenarios (the 20–23 mute audit *and* the absence of the 16/17
mutes, the Standard-pick script, the row-1 NOS-marker label), and
`checks.scrobbler-host` grew the watchdog scenario
(`SCROBBLED_WATCHDOG_ONLY` starves inotify on purpose; only the
watchdog can catch the insert) plus the v1.5 start-line checks.
Audits: `-k` extraction round-trip identical; ISO member diff vs
the flashed 206 pair = SYSTEM.UBI + its UPDATE.TXT md5 line only.
The built MIPS 1.5 binary was smoke-tested under qemu in
watchdog-only mode (detection through the watchdog, playback
counting). Also new in the UI per the owner's request: **the
Digital Filter row shows "NOS" while a character is engaged** (the
reg-37 route marker, re-pulled live on every settings-list repaint
via the proven `my_get(33)`/`my_tv` label path, so the FIR picker's
close rebuild refreshes the other rows' displayed state too).

- **`update_13_206r2.upt`** (md5 `d47f0f5b893e24821db85c0c0cc1aef1`):
  the 1.3-clock kernel + the 206r2 rootfs.
- **`update_11_206r2.upt`** (md5 `c5ab853dd44e03e6c4949400fdd40708`):
  the C1 1.1-clock kernel + the same rootfs.

Both installed in `dps-l2/firmware/custom/` (LFS-staged),
superseding the 206 pair (§29.8) whose flash produced this round's
findings. `BUILD_206_DEBUG.md` is updated to the r2 reg conventions
and triage.

### 29.10 The test wall (2026-12-19): the fake ES9038PRO catches the byte-register bug — 206r2 rebuilt before the first flash

Round 5's lesson was that content greps on the generated `fir.sh`
prove the *script's text*, not its *effect*. This round built the
missing half: a **register-level fake of the ES9038PRO plus the
decoded driver semantics**, so the mod's `sh()` commands execute
END TO END under the harness and their chip-level outcome is
asserted (`tests/scale_harness.c`, `nix flake check`'s
`checks.scale-harness`).

**The model** encodes exactly what the disassembly rounds decoded:
`es9038_test "R V"` writes are raw I2C (only reg 7 passes through
the MERGE cave, folding just the iir bits); the volume setters
chip-write only regs 20–23 while caching all eight per-channel
slots; the Digital Filter put dispatches 9–12 into the IIR cave
unconditionally, 8 into the NOS cave (`Audio_FIR_Init` + engage),
0–7 through the stock shape path; regs 16/17 reach the chip only
through the stream-boundary re-sync. A ~30-line mini-shell
interpreter executes the mod's real command vocabulary
(`echo "R V" > $T`, the loader protocol, `amixer cset`, the
`dmesg | grep` readback pipeline) against the model;
`reg13_apply`/`iir_apply` write the node directly via `fopen`, so a
drain helper replays the scratch file like the sysfs store handler.

**It caught a real bug on its first run.** The personality-loop
assertion (the 128+16 coefficient words must land in RAM, in order)
failed for every personality — and the debug trace showed the
emitted data-byte lines were `echo "31 …" … "34 …"`, not
`echo "33 …" … "36 …"`. `fir_emit_word` formatted the data
registers as `"3%d"` with `j+1` — an off-by-two transcription
against the spec, the generator's own docstring, the §26.4 kernel
decode and the datasheet (Register 33-36: Programmable FIR RAM
Data), all of which say regs 33–36 LSB-first. The generator's
`--sh` emitter carried the same `"3{j+1}"`. On the shipped 206
(and the first staged 206r2) the upload therefore landed scrambled:
byte0 spammed **reg 31** — THD Compensation C3's high byte, i.e. a
garbage THD coefficient whenever THD compensation is on — and
byte1 **overwrote the RAM address** before each `prog_we` pulse,
committing {byte2, byte3, stale, stale} at address = byte1. Every
personality engaged (reg 37 = 5, audible) but as a scrambled
filter, not the designed character; nothing in the field rounds
could tell, because every auditioning route (the probe scripts, the
menu picks) carried the same bug — and the round-5 mute bug masked
the character entirely. The earlier harness checks missed it for
the same reason: they counted `prog_we` pulses and idx lines, never
the data-byte register numbers. **The fix**: `33 + j` in
`fir_emit_word` and the generator (both stage loops), verified
against the kernel's own sequence
(`0x8034c00c`: `reg32←s1`, `reg33←w&0xFF`, `reg34←w>>8`,
`reg35←w>>16`, `reg36←w>>24`, `reg37←prog_we`) — after which the
harness's end-state assertions pass for all six personalities, the
Standard disengage, and the boot-reapply upload.

**The rebuilt pair** (the owner had NOT flashed the first
candidate, so no field exposure beyond the 206 characters
themselves): `.so` **VER 49** / S92 **VER 50** / `scrobbled`
1.5; kernels byte-identical to the device-proven pair; rootfs
rebuilt, re-audited (the delta vs the flashed 206 is exactly the
four files — grown to six by the §29.11 shellcheck round; `-k`
round-trip identical; ISO diff = SYSTEM.UBI +
UPDATE.TXT only). The pre-flash catch is the test wall working as
designed: a firmware bug that would have needed a device round
to notice ("the characters all sound wrong") was found, fixed
and gated in one session.

**The scrobbler edge fixes — rebuilt again, still pre-flash.**
The owner's expanded scrobbler battery (below) surfaced two
latent 1.5 edge cases, both fixed while 206r2 remained unflashed:
**(a) the mounted write-failure retry gap** — a transient SD
write failure while the card stays mounted left the entry queued
until the next scrobble, a card cycle or a restart:
`write_entry()` set `pending_dirty` but never armed `t_retry`
(only the card-insertion edge did). It now arms the same
`RETRY_MS` deadline the insertion edge uses — but only on
`d < 0` (a mounted failure); the no-card path (`d == 0`) stays
edge-driven, preserving the 1.4 no-polling-wakeup fix. **(b) the
change-counter collision** — `ms_newest_row()` short-circuited on
the raw SQLite change counter, so a cp-style replacement (or a
factory-reset DB recreation) landing on an identical counter was
read as "unchanged"; the owner's scenario I3 fixture hit exactly
this before its counter-bump workaround. The cookie now folds
the page count in (`change ^ npages`, top bit forced set so the
cookie can never be 0 — the "no baseline yet" value; the fold's
own zero collision was itself caught by the pre-existing
"missing table" unit fixture, whose DB happens to carry
change == npages == 3). Any replacement differing in size or
counter is now detected; a same-counter *and* same-page-count
replacement remains invisible without a full re-read — recorded
in the spec as a known limit, since real replacements differ in
size. The fixes keep `scrobbled` "1.5" (an unshipped delta):
production md5 `feca0105d238bd0e9b6b9f989985ad2f`, pair
re-packed and re-audited as `update_13_206r2.upt` md5
`d47f0f5b893e24821db85c0c0cc1aef1` / `update_11_206r2.upt` md5
`c5ab853dd44e03e6c4949400fdd40708` (§29.9's bullets). Scenario H
now proves the **automatic `RETRY_MS` redelivery** after
writability returns *without* a card edge (then the card-cycle
recovery on a second entry), and scenario I3 was converted from
the bumped-counter workaround into a **genuine same-counter
collision** — the replacement carries the original's exact header
counter and differs only in page count, and the watch (not the
watchdog) catches it. The owner's test seams themselves carry no
production weight: with the seams in place the pre-fix production
build reproduced md5 `799e4a7d…` byte-for-byte, and the qemu gate
passed three consecutive standalone runs on the fixed binary.

**The rest of the wall** (all `nix flake check` unless noted):

- *harness scenarios* (`tests/scale_harness.c`, the fake chip):
  the full personality loop with end-state register assertions;
  the negative proof (raw-muted 16/17 survive the cave cset —
  the round-5 class); the Standard muted disengage; the reg-13
  pattern and the reg-7 merge cave; the NACK window (rails down =
  nothing lands); the **boot-reapply state machine** driven tick by
  tick through `fir_reapply_tick()`/`fir_verify_engaged()` (no
  activity → no apply; first edge → apply + the readback confirm;
  rails-down edge → no false confirm, a stale `fir37` never
  confirms; success → no re-apply; malformed `firchar`/`dpll`/
  `iir` state files clamp); **picker edges** (wrap both ways,
  RETURN cancel, the opening-release swallow, double-ENTER pick,
  repeat-dispatch-while-open ignored, repeated open/close cycles,
  the adapter slots restored); **graceful failure paths**
  (image-load failure refuses the scale open, out-of-range data 33
  passes the stock label through, a read-only state dir aborts the
  apply *before* any chip write while the state file keeps the
  pending pick, `hd_step` forward/rewind/PL_IDX quantization, the
  fps file's accept/reject values, `km_parse`); and **dispatch
  routing** (rows 0–8 inert, the scale-dialog guard, rows 11–13
  verified at the chip through the reg-13 drain, row 9's
  image-failure fallback to the IIR cycle, row 10's DPLL sub-list,
  row 14's picker, row 15's toggle with the 300 ms debounce under a
  rapid double tap, out-of-range rows ignored, NEXT wrap 15→0 with
  the window rescrolled); and **negative patch-anchor controls**
  (`verify()` refuses non-stock/already-patched words and writes
  nothing, `apply()` only writes after a match, identity patches are
  no-ops, the zeroed fake image makes both stock patch tables refuse)
  plus the full 8-shape + FIR-NOS row-1 label matrix and all row-14/
  row-15 label states.
- *scrobbler host/unit semantics* (`dps-l2/mod/scrobbler/host_test.sh`
  + `host_unit.c` via `unit_fixtures.py`, `checks.scrobbler-host`):
  the expanded 1.5 battery — inotify → 30 s rule, early abandon/no-S,
  pause + resume accounting, polling fallback, watchdog-only detection
  with single-entry counting, boot legacy-timed + timeless pending
  delivery into existing logs with header-once append, SD card
  insertion/removal/reinsertion with pending retention and mirror,
  SD write-failure retention with **automatic `RETRY_MS` redelivery
  after writability returns (no card edge)** plus card-cycle
  recovery, journal-busy retry, DB
  missing→created, DB replacement watch re-arm against a **genuine
  same-change-counter collision** (identical header counter,
  different page count; watchdog disabled),
  internal-log trim >512 KB, status-log rotation/mirror, `settime.txt`
  untouched, `-c`/`-n` rejected, SIGTERM clean stop, and direct
  fixtures for tags/length/minisql (FLAC/Ogg Opus/Vorbis/MP3 ID3v2.2-
  2.4+v1/WAV/M4A/DSF/DFF/APEv2, corrupt/truncated, UTF-16 encodings,
  overflow records, multi-page b-trees, journals, same-counter
  collision pairs (identical change counter, different page count)).
- *scrobbler MIPS/qemu gate* (`tests/scrobbler_qemu.sh`,
  `checks.scrobbler-mips`): the real sources cross-built static with
  zig run under `qemu-mipsel` — inotify → 30 s rule → timeless SD log,
  watchdog-only single-entry, removed clock strings absent, `-c`/`-n`
  rejected, SIGTERM clean exit.
- *init-script semantics* (`tests/init_scripts.sh`,
  `checks.init-scripts`): S92/S93/S89adb/S95 and
  `usr/bin/hiby_player.sh` run **unmodified** under dash inside a
  sandbox root — the scripts' absolute device paths are rebased
  to the root (a guard fails if any device path survives the
  rebase, so a new device path is a conscious test update), the
  device binaries are stubs at the rebased paths, and
  `pidof`/`killall`/`reboot`/`sleep` are fake. Asserted: the
  scrobble gate variants (absent/0/garbage/` 1` all refuse, exact
  `1` starts), the self-test stage skip, both liveness lines via
  the fake `pidof`, a dying daemon's rc, S92's version reset
  (user settings preserved, diagnostics cleaned, `ver` 50, mode 7,
  stage done), the `/data/mod` migration, adbon/adboff, the SD
  keymap migration logged once with the old `dpsmod/` left in
  place, S89adb's gate and full arm recipe, S95's marker/trim/
  mirror, and hiby_player.sh's stage/disable/crashcount branches
  — plus `dash -n` everywhere.
- *generator golden* (`tests/fir_gen_check.py`,
  `checks.fir-gen-golden`): the `.so`'s embedded tables vs
  `gen_fir_personalities.py` word-for-word, the Q31 invariants
  (sum == 2³² ± 2 ulp signed, |coef| < 1, idx 24 = 0), and the
  upload-protocol golden compare (the `--sh` emitter vs the
  `.so`'s `fir_write_script` core, byte-identical) with an
  explicit regression branch for the `j+1` byte-register bug.
- *firmware audit* (`tests/firmware_audit.sh` — **local, not a
  nix check**: the images are LFS content, invisible to the flake;
  run `nix develop -c bash tests/firmware_audit.sh`): ISO
  integrity (every UPDATE.TXT md5 matches its member), the kernel
  pair byte-identical to the flashed 206 pair, the rootfs delta =
  exactly the four files (six since §29.11's shellcheck round)
  with modes/hardlinks intact, the shipped
  binaries' content (no 1.3-era clock strings, VER 50, the fixed
  `%d 0x%02X` byte-emit and no `3%d` anywhere), the patcher —
  **`patch_kernel_v13.py` on the stock V1.3 UIMAGE reproduces the
  shipped 13-kernel byte-for-byte** (vmlinux md5
  `cad79cc5e84ca0d12dc98be94322c3b5`; the 11-kernel's C1 build
  lives in the untracked analysis tree, so it is pinned by pair
  byte-identity instead), the anchor-refusal guard, and the kernel
  FIR tables cross-checked against the `.so` source (the stock
  table == `fir_hiby_ref`, stage-2 == `fir_stage2`, the patched
  table == `fir_nos_pulse`). The expected md5s live at the top of
  the script as the ledger — a rebuild updates them consciously.

### 29.11 The wall grows again (2026-12-19, second session): real shells, image surgery, the keymap runtime, the C1 builder promoted, the rootfs rebuild gate

The §29.10 session ended with a ranked list of host-side gaps.
Six of them are now closed. The follow-up hardening round (items
7–9 below) touched no compiled binary — `.so` md5 `79c53ec3…`
and `scrobbled` `feca0105…` are unchanged — but its shellcheck
pass fixed four init scripts, so the pair was repacked once more,
still pre-flash: `update_13_206r2.upt` md5 `d47f0f5b…` /
`update_11_206r2.upt` md5 `c5ab853d…`.

**1. The real-shell fir.sh gate** (`tests/fir_shell_check.py` +
`tests/fir_script_dump.c`, `checks.fir-shell`): a tiny TU links
the REAL `fir_write_script` out of the mod (mipsel static via
zig, exactly the harness recipe — the mod is MIPS-only by design,
so the dump runs under qemu and only *writes* the scripts), and
**dash then executes the emitted scripts natively** against a
FIFO node with stub `usleep`/`amixer`. Gated: the full node-write
stream per personality (871 writes: the regs 20–23 mutes, reg-32
address + regs 33–36 LSB-first data + reg-37 prog_we pulses, the
0x04/0x04/0x05 endings) and Standard's 5-write disengage; the
production `T=` line (a second dump built without the TESTNODE
seam must differ ONLY in that line); and the closing cset's
word-splitting — dash consumes the `name='…'` quotes as shell
syntax and delivers the name as ONE argv word, exactly what the
real `amixer cset` parses. The expected stream is computed from
the embedded C tables (the golden check's regex), not from the
emitter, so the shell layer and the byte layer are gated
independently. A FIFO is required because every `echo … > $T`
opens-truncates: a regular file would only ever show the last
write.

**2. The repack_upt.py battery** (`tests/repack_upt_test.py`,
`checks.repack-upt`): the ISO image-surgery tool — previously with
zero automated coverage despite being able to brick images — is
now unit-tested against a hand-built minimal ISO 9660 fixture:
member replacement inside the original sector allocation
(both-endian size fields, zero-padded tail), exact-fit accepted,
oversized / unknown-member / non-ISO refusals (with NO output
written on refusal), UPDATE.TXT `md5=` regeneration for exactly
the replaced members, case-folded member names, byte-identical
determinism, and UPDATE.TXT itself replaceable.

**3. The keymap runtime path** (a new `km_scenario()` in
`tests/scale_harness.c`, two `KM_TEST` seams in `keymap.inc`):
the interposed `read()` translation now runs for real —
input_event batches through a pre-seeded gpio-keys fd (no char
device exists under qemu; the seam trusts a pre-seeded `km_fd`
entry), asserting `enter = power`, `prev = none` neutralized to
EV_SYN/SYN_REPORT (the event is not dropped), raw-code targets,
the `menu = enter` app-facing ENTER flag set on the press and
cleared on the release, the fd-cache invalidation in the
interposed `close()`, and the known-non-input fast path passing
through untouched. The SD recheck state machine is driven end to
end through a marker-file mount seam (the scrobbler's
`SCROBBLED_TEST_SD_FILE` pattern): card in + keymap.txt → the SD
map loads and the internal copy is written for card-less boots;
the mtime+size dedup holds against a same-stats content change; a
bumped mtime reloads the whole map; a mounted card WITHOUT
keymap.txt → the stock layout is restored AND the internal copy
unlinked; card out does NOT revert (the SD map persists); the
card-less boot branch loads the internal copy exactly once; and
the 2 s throttle swallows an immediate recheck but picks the file
up after the window. Both seams are `#ifdef KM_TEST`-compiled —
production defines none, and the shipped `.so` reproduced md5
`79c53ec3…` byte-for-byte through both.

**4. The C1 builder promoted to the tracked build tree** (the
§29.10 gap list's blocker item, unblocked): `build_exp_upt.py`,
`build_c1_upt.py`, `build_c1s_upt.py` and
`gen_settings_v1_words.py` moved from the gitignored
`dps-l2/analysis/tools/` to `dps-l2/mod/` (they are build tools,
not analysis — `patch_kernel_v13.py` and `repack_upt.py` already
lived there), the hardcoded absolute repo path replaced by a
`__file__`-relative root, and the V1.3 kallsyms file (the
`runtime_patch_reserves` guard input) moved along as
`dps-l2/mod/V1.3_kallsyms.txt`. A one-time verification run
PROVED the chain reproduces the shipping 11-kernel byte-for-byte
(`032fdad1…` — the kernel inside the current
`update_11_206r2.upt`), with `update_c1.upt` reproducing
byte-identically as well and the flashed `update_11_205.upt`
restored byte-for-byte afterwards. The audit gained section
**E2**: `build_c1s_upt.py --kernel-only` — a new kernel-only
entry point (build C1 → the 45 settings words → the uImage wrap,
no ISO writes, no rootfs input; a whole-ISO byte-compare is
meaningless anyway, see item 5) must equal `EXPECT_UIMAGE_11`,
and the builder's verify-then-write words double as the anchor
guard. The 11-kernel is now held to the same standard as the
13-kernel (section E): reconstructible from stock inputs rather
than "this md5 once worked on the device". The analysis
consumers (`deadspace_scan.py`, `upt_audit.py`) were repointed.

**5. The rootfs rebuild gate** (`tests/firmware_audit.sh
--rebuild`, section G, run under `nix develop .#fwbuild`): rebuilds
the `.so` and `scrobbled` from the tracked sources with the
production zig commands (byte-compare vs the md5 ledger — both
reproduce exactly), then the full rootfs from the audit's own
flashed-206 extraction + the rebuilt binaries, gated as a **tree
comparison** (content, modes, owners — the fakeroot trap included)
against the shipped 206r2 extraction. The finding that shapes
this gate: **mkfs.ubifs output is not byte-reproducible** — two
builds from identical trees and fakeroot states drift by ~7.7 KB
in the superblock/LPT area (the superblock's common header
carries a build-time-derived sequence number; measured:
`d94dc3b6…` vs `6193a9c0…` for identical inputs, 7,714 differing
bytes). This retroactively explains the earlier 205b rootfs md5
observation (`383a9ec0…` shipped vs `3076222b…` rebuilt): that
`/tmp` artifact was not a stale input but the same
nondeterminism. SYSTEM.UBI bytes are therefore NOT a
reproducibility gate — the tree compare plus the binary md5
ledger are.

**6. The dB response model** (`tests/fir_gen_check.py`, still
`checks.fir-gen-golden`): an INDEPENDENT DFT over the embedded C
tables (`|H(f)| = |Σ c[d]·e^{-j2πf·d/(8fs)}|`, computed straight
from the Q31 words — not the generator's own analysis) gates every
personality's droop (dB re DC at 10k/15k/20k/22.05k) and
first-image rejection (5k/10k/15k) against the spec's §2 table —
the report §26.2 device-validated numbers. Coefficients and spec
can no longer drift apart silently.

**7. The sanitizer battery** (`checks.scrobbler-asan`): the
SAME full host run — all 12 scenarios plus the unit fixtures
— compiled and executed under
`-fsanitize=address,undefined` (a `SCROBBLED_EXTRA_CFLAGS` seam
in `host_test.sh`). `minisql.c` and `tags.c` parse untrusted
bytes; this is the gate that would catch a memory bug before it
becomes a silent on-device daemon death. **Result: fully clean**
— zero sanitizer reports across the whole battery.

**8. The warning/static-analyzer gate** (`checks.warn-clean`):
the production TUs must be warning-clean on their REAL target.
The mod compiles for mipsel under `-Wall -Wextra -Werror`,
minus the by-design noise categories (`t0`/`st`/`cst` locals
exist only to feed `L()` logging that `DPSMOD_FINAL` compiles
out; the function-pointer casts are the deliberate
vmethod-trampoline pattern) — format-string,
uninitialized-use and sign bugs still fail, and none are
present. The scrobbler TUs additionally run gcc's `-fanalyzer`
(clean), and the mod's python build tools are `py_compile`d.

**9. ShellCheck on our overlay scripts** (`checks.shellcheck`):
S89adb/S92/S93/S95 as POSIX `sh` — they run in busybox ash on
the device. The first run found six real items, all fixed:
S93's `killall scrobbled &>/dev/null` **bashism** (under plain
`sh` it parses as backgrounding + a null redirect — it only
worked because busybox's bash-compat flag was on), unquoted
`$(wc -c …)` and `$M/*.log` expansions, the bare `echo done`
that shellcheck reads as the loop keyword, an unchecked `cd -`,
and an unused loop counter. Because S89adb and S95 shipped in
206 identical to it, they joined the rootfs delta (six files
now) and the pair was rebuilt and re-audited through the §29.10
pipeline (`build_206r2.sh` now installs all four scripts; the
audit's delta check expects 7 members). The wall re-validated
the edits: `checks.init-scripts`, `checks.shellcheck`,
`dash -n`, and the full audit incl. `--rebuild` all green.

**What the wall still cannot cover** (unchanged from §29.10's
assessment): the true thread races (click vs reapply) stay
device-only, and on-chip/audio behavior needs the device.
Everything else on that gap list is now gated host-side.

### 29.12 The 206r2 flash session catches the wall's own blind spot — 206r3 (2026-12-19, third session)

The first 206r2 flash (with `adbon` on the card, both clocks listened
to) validated the round-5 fixes — scrobbler (row 15 → the alive line,
the 30 s rule), row 1's NOS marker while a character is engaged, the
PREV wrap — and delivered the first *correctly-uploaded* character
auditions ever (206's uploads were the §29.10 scramble). It also
caught two defects no host gate could have caught, plus confirmed the
factory-reset behavior:

**A. The ~10 s reapply loop.** Every ~10 s of playback the sound went
silent for a moment and returned with a slight on-ramp, and whatever
character was picked in the row-14 menu was reverted to the boot-time
one (hiby_ref). Root cause, three layers deep in the 206r2 boot
reapply:

1. **The verify literal.** The kernel's one-field read prints the
   value `%x`-style with no zero padding: `es9038_i2c_read
   index:37,data:0x5`. The 206r2 verify required the literal
   substring `data:0x05` — never matchable, so the loop retried at
   every audio edge for its full 24 h budget. The §16.6-documented
   format (`0xNN`, two digits) was the shared assumption, and the
   harness's fake chip **modeled the same wrong string**, which is
   exactly why the wall stayed green: the fake and the verify agreed
   with each other and not with the silicon. On-device diagnosis was
   one `cat /data/.dpsmod/fir37` (the verify's readback scratch) plus
   a live `echo 37 > $T; dmesg | tail` — and a `/dev/kmsg` injection
   (a fake `index:37,data:0x05` line winning the verify's
   `tail -n 1` race) proved the mechanism by stopping the loop cold.
2. **The boot-time snapshot.** The loop read `firchar_state()` once
   at boot and applied that value forever — menu picks (and the
   Digital Filter pick's firchar reset, `filt_apply`) were stomped at
   the next audio edge. The owner's stress scenario — pick a
   character, reboot, change the Digital Filter before the first
   track — is the sharpest form: the loop applies the stale value
   at the first stream, leaving chip and both rows disagreeing for
   the whole session.
3. **The state rewrite.** Worse, the loop's `fir_apply(fv)` call
   re-wrote the boot-time value *into the state file* on every
   cycle, actively reverting the user's pick in the file too.

**B. Factory reset does not reset the homebrew settings** — and the
reason is a shell quirk. HiBy's reset is flag-driven (app menu →
`/data/recovery_all` → next boot's `S39_recovery` →
`/usr/bin/recovery_all.sh` → wipe → reboot), but both of the vendor
wipe's removal passes skip dotfiles (`rm -rf /data/*` and the
`ls /data/` loop), and the 206 rename `/data/mod` → `/data/.dpsmod`
made the state dir reset-proof *by accident* — the pre-206 plain
`/data/mod` **would** have been wiped. Confirmed on-device: the
recovery boot's reapply thread was still applying the pre-reset
character (`grep -c "mod version 50 installed" boot.log` = 1 — the
S92 fresh-install branch never re-ran across the reset).

**C. Volume observations were the characters themselves.** "Standard
sounds a bit louder than hiby_ref" and "Deep Soft is considerably
quieter" match the modeled responses (hiby_ref −0.57 dB @ 20 kHz,
Deep Soft −0.69/−1.60/−3.00 dB @ 10/15/20 kHz) — and the
volume registers read back clean and uniform (`20..23 =
data:0x16`, no mute residue). The mute-plus-onramp of an apply is
the script's own discipline; the 2–3 s pre-mute pause is UI
close/rebuild + shell spawn latency (`usleep` exists on-device).

**Build 206r3** (one delta from 206r2; kernels byte-identical to
the device-proven pair as always):

- `.so` VER 50 (md5 `629645f65ee0fec46ec4bb6b7308bf1c`): the verify
  value-parses the hex after `data:0x` (== 5, padding-independent);
  the loop's per-second decision is extracted as
  `fir_reapply_step()` — re-reads the state every call (adopts
  mid-wait picks, cancels on Standard), bounds failed-verify applies
  at `FIR_REAPPLY_MAX` = 5 (was 24 h); the tick applies through the
  new `fir_apply_only()` and never touches the state file.
- Absent-state defaults align to the **stock image** (the owner's
  call): the IIR row shows and boot-applies **50 kHz**
  (`iir_state()` absent-default 0 → 1; the kernel patch-0 cache
  default stays 0x40 and the boot reg-7 merge moves it to 0x42),
  the DPLL row displays **15** (the A2l-era "1" default retired),
  the JET row displays **Off** (stock reg 13 = 0xC0), and every
  Digital Filter pick re-asserts the saved IIR through the merge
  (the kernel's NOS-exit path writes reg 7 with the patch-0 ori 0x40
  regardless of the row state — a latent 206-era inconsistency now
  closed .so-side). **[Corrected in place, §29.13: the DISPLAY
  defaults were right, but the shipped kernels' driver-cache
  defaults are the A2l set (patch hunk 9: reg12 `0x1A` = DPLL 1,
  reg13 `0xE0` = jitter ON) and the boot reapply skipped DPLL/
  reg-13 whenever no state file existed — so a fresh boot ran the
  chip at the A2l values with the rows claiming stock. VER 52
  asserts the displayed defaults at boot on every path.]**
- **New `S38_00_dpsmod_reset`**: runs before S39, watches the same
  `recovery_all` flag, and wipes the state dir — factory reset now
  resets the homebrew settings on every reset path, with zero vendor
  files touched (the SD mirrors keep the logs and scrobble history).
- S92 VER 51 (`dpsmod 2.0.6`), `scrobbled` 1.5 **unchanged**
  (`feca0105…`).

Images: `update_13_206r3.upt` md5 `7ad4267176b6d49bf0b90fc2461ce311`,
`update_11_206r3.upt` md5 `915e9a63fff55340a06bf88ea58ec40a`,
rootfs `a94fbcfe4de1eb92bda44ed4d7871311`. The rootfs delta vs the
flashed 206 = the 6 changed files of 206r2 (the `.so` hardlink pair,
`scrobbled`, S92, S93, S89adb, S95) **plus the new S38** (7 members
changed + 1 new, audited).

The wall grew with it: the fake chip's readback now emits the
device-captured no-padding strings (the shared-assumption fix), and
the harness drives `fir_reapply_step` through four new scenarios —
adopt-a-mid-wait-pick (and never rewrite the state), Standard
cancels at the edge (the owner's DF-pick race, no stale apply),
the never-verifying session bounded at exactly `FIR_REAPPLY_MAX`
applies, and the absent/out-of-range default clamps re-anchored to
the stock values. The init battery gained the S38 section (flag
wipe, flag preserved for S39, fresh no-op, stop no-op, rcS
ordering) and became version-agnostic (`S92VER` derived from the
script). All 14 flake checks + both audit modes green.

Postponed with the owner's blessing: the `zoh8`/`apod_long` silicon
probes (the ready-made scripts sit ready; a 208-or-later candidate),
the scrobbler work, and the BT stack (the 207 round per the
agreed plan).

**Image cleanup (the owner's call, same session)**: the superseded
custom images — the early experiments (`update_1`/`update_2`, the
§24 pairs, reproducible from the tracked `build_exp_upt.py`) and the
206/206r2 pairs — were untracked from git; the repo now carries the
205 pair (the campaign lineage base + the C1 chain's output), the
vendor 204 base (the C1 builder's input), and the 206r3 pair only.
The audit re-anchored with it: the rootfs delta is now measured
against the shipped 205 pair (the cumulative 206-campaign delta =
exactly the 9 campaign files, every one reproducible from tracked
overlay/build sources, plus the new S38), and the `--rebuild` gate
rebuilds the WHOLE campaign delta from source onto the 205 base
(the overlay's `keymap-example.txt` was restored to its shipped
CRLF form so the rebuild is byte-faithful).

### 29.13 The 206r3 flash session: the 9-second apply, the mute that wasn't, and the round-5 decode corrected — 206r4 (2026-12-19/20, fourth session)

The owner flashed 206r3 and reported three observations. The
round-7 probe session (a kmsg-marked readback script plus boot
dmesg capture, the logs committed as `boot7_dmesg.log` /
`round7_dmesg.log`) decoded all three, and one of them overturned
a round-5 "root cause" that had been load-bearing for two builds.

**1. The apply takes 6.5–9 s — the route, not the silicon.** One
personality apply = ~870 individual `es9038_test` writes (128
stage-1 words × 6 writes + 16 stage-2 words × 6 + the
mute/engage lines), each paying a shell `echo` → sysfs
open/write/close → kernel handler → I²C transaction toll, plus
the `es9038_write` printk per write: measured **7.4 ms/write**
mid-track, **10.3 ms/write** at boot (printk congestion). The
boot log showed the whole story in one line series: codec NACKs
at 45.8 s (rails down — the boot IIR/reg-13 raw writes at 47 s
fold into the cache by design, resume applies them at stream
start), play at **58.1 s**, the script running **61→70 s**, and
ONE verify at **70.379 (`data:0x5`)** — the loop exited clean,
zero failed retries. The r3 state machine is perfect; the
"first 10 s at the wrong volume then the character" is just the
upload running inside the loop's single clean round.

**2. The mute that wasn't.** The probe read reg 20 back as
**0xFF for the entire upload while playback continued at normal
level** — the script's v48 mute set (regs 20–23) is not in the
audible path mid-playback. The audible pair is regs 16/17, and
the closing cset's cave demonstrably mutes and restores **all
eight** volume registers (reg 16 read `0x16 → 0xFF → 0x16`
across the cset window) — which is the audible ~1 s mute the
owner reported at the apply's end. Re-disassembling the
setters settled it: `es9038pro_set_lrch_volume` `0x8034b96c`
(ch1) calls the chip-write helper `0x8034b78c(reg ←
cache[reg].val)` **four** times — regs `0x14/0x16/0x10/0x12`
= 20, 22, **16, 18** — and `0x8034b8d8` (ch2) mirrors with
21, 23, **17, 19**. The round-5 decode (§29.9) had stopped
after the first two calls and missed the post-epilogue pair.
**Corrected in place below**: the round-5 "stuck mute" was
never the volume registers — the *flashed* 206 build carried
the §29.10 scrambled emit, the garbage filter was the
silence, and the "recovery at track change" was the
stream-start filter re-assert (stub 3, reg 37 ← 0), not a
volume rewrite. The shared-assumption trap fired in the
opposite direction this time: the fake chip modeled the
truncated decode, the wall stayed green, and only the device
readbacks flipped it.

**3. The "characters are quieter" is the designed response.**
Every kernel is DC-normalized (Q31 tap sums ≈ 2.0: Pulse
2×`0x7fffffff`, ZOH 7×`0x24924925`, Deep Soft
2×(0.680+0.280+0.040), the leaky holds likewise, HiBy Ref
≈1.98), and the owner's A/B confirmed the path is gain-matched:
Digital Filter → kernel-NOS → NOS Pulse = **no loudness
change**. The perceived drop is each kernel's in-band HF droop
versus the built-in brickwall (Deep Soft's symmetric soft kernel
especially) — the spec's own dB tables, audible. One real
asymmetry did show: after our r3 script the chip held reg 7 =
**0x22** (the DF row's cached shape bits, re-asserted by the
closing IIR cave) versus kernel-NOS's **0x02** (shape 000, the
programmable-FIR position) — inaudible per the A/B, and
unfixable from userspace anyway (the hunk-1 merge stub folds
*only the iir bits* into the cache, so the cache's shape bits
always ride along). The r4 route below clears them properly,
because the kernel's own FIR-put does it.

**The 206r4 route: let the kernel do it.** The probe round also
established: `/dev/mem` present and **writable** (a same-bytes
round-trip write verified; no STRICT_DEVMEM), the player runs
as **root**, and no i2c-dev exists (no `/dev/i2c-*`, the char
driver is not in the kernel) — so the fastest route is the
kernel's own NOS cave. The `.so` now writes the picked
personality's 128-word stage-1 table into the kernel's rodata
table (phys `0x41d5a4`, the address arithmetically confirmed by
hunk 9's patch site and read back with the unity pulse at taps
26/27), fires `amixer cset 'ES9038_PRO Digital Filter' 8` —
the cave does the all-eight-reg setter mute, `Audio_FIR_Init`
at kernel speed (~0.3–0.5 s for the same 870 I²C writes that
cost us 9 s from userspace), `FIR_EN(1)` engaging with reg 37 = 5
**and the cache's shape bits cleared**, the volume restore —
then writes the unity pulse back so the stock DF→NOS entry
stays honest. One deliberate design choice: plain
`lseek`+`write()`, never `mmap` — the kernel's copy lands
through its own cached direct-map alias, the *same* alias
`Audio_FIR_Init` reads, so the X1000's aliasing caches never
see a second virtual color (an mmap route — cached or `O_SYNC` —
would create a user alias and either a coherence or a
stale-kernel-line hazard). The test-node script remains as the
automatic fallback (whenever `/dev/mem` cannot be opened) and
as the Standard disengage route, now with the corrected mute
set: **all eight** volume regs 16–23 ← `0xFF`, exactly
inverted by the closing cset's cave restore.

**The wall caught one more thing on the way**: zig cc's mipsel
codegen calls libc's `close()` — a cancellation point whose
cpic wrapper chain computes its GOT pointer from `t9` — via a
plain `jal`, which never sets `t9` on MIPS; the wrapper jumped
through garbage (a harness SEGV at the first direct `close()`
ever made by the mod; `open`/`lseek`/`write` are not
cancellable and take the plain-syscall path). The fix mirrors
keymap.inc's own interposer precedent: `syscall(SYS_close, fd)`.

The wall grew with the round: the fake-chip model now encodes
the *completed* setter decode (all eight regs per cave, rails-
gated `Audio_FIR_Init` reading the kmem seam file, the
vendor stage-2 verbatim), the round-5 negative proof flipped
into the round-7 correction (raw-muted 16/17 **are** restored
by the cave cset — with the in-place note about why the wall
had stayed green), a kmem-route scenario asserts the whole
chain end to end (the seam file written at offset `0x41d5a4`,
the cave uploading *our* table, the unity pulse restored for
the DF→NOS honesty, the volumes restored on all eight regs),
a fallback scenario forces the script route by deleting the
seam file, and the read-only-state-dir abort now requires
*both* routes dead (an existing file stays writable inside a
0555 dir — only creation is blocked). The golden and
real-shell gates re-anchored to the all-eight mute and the
r4 script header. `.so` VER 51, S92 v52.

**The pre-flash review round — r4 re-rolled as VER 52 before
any flash (2026-12-20).** An external review of the never-
flashed r4 build (verified claim-by-claim against the source;
all load-bearing findings TRUE, two with corrected mechanisms)
produced a six-issue FIR cluster plus a whole-mod sweep whose
sharpest catches were: **the scrobbler scheduler busy-spun at
~100% CPU for the entire pending period of every track and
indefinitely after a pause** (the poll timeout's
`now + want >= t_sample` is a tautology whenever
`want == SAMPLE_MS` — reproduced on host at 302/300 ticks per
3 s wall, masked in the battery by `-DSAMPLE_MS=500`); the
**settings rows are detected by the English row-0 label**
(`tr_count` matches `"Up"` — every non-English language pack
loses rows 9–15 silently; the fix needs a device-verified
structural signature, deferred with the owner's blessing); the
**fresh-boot defaults contract** (the shipped kernels' cache
defaults are the A2l set — reg12 `0x1A` = DPLL 1, reg13 `0xE0`
= jitter ON, patch hunk 9 — while the 206r3 UI displays
DPLL 15 / JET Off and the boot reapply skipped both whenever
no state file existed: a fresh flash or factory reset ran the
chip at A2l values with the rows claiming stock; the owner
chose *assert the displayed defaults at boot*, so both are
now applied through the driver cache at t+6 and ride the
first stream's resume burst); the **broken tracked builder**
(`build_v13.sh` compiles the old v9 `libdpsmod.c`, which no
longer compiles — `tr_enter_down` undeclared — and omits
S38/S89adb/adbserver/the scale PNGs; deferred to its own work
item); the S92 migration hazards (`cp` errors ignored then
`rm -rf`, and the migration log lines deleted by the same
boot's version reset — deferred to the init-hardening round);
and the S92→S89adb `adbon` ordering + `adbserver` singleton
gaps (deferred likewise).

The VER 52 fix set (all in the pre-flash re-roll): **(1)
serialization** — a process-wide `fir_mx` covers the whole
table-swap → cave-cset → unity-restore transaction, the
Digital Filter pick's cset, and the boot reapply's saved-filter
cset; the boot tick re-reads the state after its 500 ms resume
wait and abandons the apply when a pick moved (return 2); the
DF pick resets `firchar` *before* its cset. **(2) the table
transaction** — an identity preflight reads the kernel table
and refuses to write unless it matches the unity pulse or one
of our own personalities (a wrong address / stock kernel /
crashed-apply leftover = refuse, never blind-write; a
mid-swap crash is self-healing because our own tables are
allow-listed — **[corrected in place, §29.13 round 2:
`fir_hiby_ref` IS the stock V1.3 table verbatim, so VER 52's
allow-list still admitted an unpatched stock kernel; VER 53
excludes it and a crashed HiBy-Ref swap self-heals via the
script route]**); a partial write always attempts the unity
repair; a failed repair latches `fir_kmem_dead` (script-only
for the session). **(3) real statuses** — `sh()` loops on
`waitpid` only for EINTR (the old `while (waitpid() < 0);`
hung forever on ECHILD) and returns the decoded exit code; a
failed cave cset or script is a failed apply; a menu pick
VERIFIES via the two-pass dmesg **line-count** readback (a
NACKed read that printks nothing can never be confirmed by a
stale ring line) and, on failure, re-asserts the saved DF
shape — the cave clears the cache's reg-7 shape bits even on
NACK, and a failed pick must not leave the chip at Fast
Linear. **(4) the Standard reconciliation** — Standard's
script closes with the saved shape's own cset
(`mixer_of[data33]`, or 8 = kernel NOS when the saved filter
*is* NOS; the IIR-cave fallback when unknown) before the
volume-restore cave, closing the issue-5 regression the
kernel-table route introduced. **(5) the fresh-boot contract**
above, plus: an out-of-range saved filter now skips only the
filter cset (the whole boot reapply no longer aborts) and the
boot DPLL parse rides `dpll_state()` (a corrupt file used to
boot as DPLL 1 while the row displayed 15). **(6) small** —
`filt_apply` bounds-guards its index (the harness itself
called it with 8 = real OOB UB), `scale_open` loads only the
row's own bar image and unloads on every failure path, and
`scrobbled` **1.6** fixes the busy-spin with absolute poll
deadlines plus a STALL state (a pending-but-silent track
stops being sampled after 15 s and resumes from the resume
moment — the pause is not counted).

The wall grew again: the fake chip gained the reg-13 MERGE13
cache fold and — via `fopen`/`fclose` interposers around the
mod include — **per-write sysfs semantics** (the real
`es9038_test` node processes every write at close; the old
scratch-file model silently dropped the first of two
back-to-back writes, which is exactly what `boot_audio_apply`
does); a `KM_TEST` write seam injects partial-write failures
(the production `.so` unchanged); the new `ver52_fixes_scenario`
gates the identity refusal (nothing written into an unexpected
table), the partial-write repair, the dead-route latch, the
mid-tick pick, the Standard reconciliation end to end (saved
shape 4 and saved-NOS both), and the fresh-boot contract
against the seeded A2l cache; the `filt_apply(8)` OOB test
became `filt_apply(7)` with real assertions; the scrobbler
host battery's dead `! grep` assertions (errexit never fires
for `!`-inverted commands — the "removed machinery" greps could
never fail) became live `if grep; then fail` forms and gained
the **CPU-budget scenario M** (production sample cadence:
0 CPU ticks over 3 s pending-paused and pending-playing; the
1.5 code burned ~300); the real-shell gate asserts Standard's
reconciliation close (`cset … 4` then `cset … 10` via the
dump stub's saved shape); the golden check pins the
reconciliation tokens. All 14 flake checks + both audit
modes green (the rootfs rebuild reproduces the re-rolled tree
exactly). `.so` VER 52 (`d67a82cf…`), S92 VER 53,
`scrobbled` 1.6 (`cec83fa9…`); the pair
`update_13_206r4.upt` `6031b3ca…` / `update_11_206r4.upt`
`29e3fafa…`, rootfs `f0f75777…`, kernels byte-identical to
the 205 pair.

**The second review round — re-rolled as VER 53 before any
flash (2026-12-20).** A second external review of the still-
unflashed VER 52 tree confirmed the round-1 fixes (the
Standard reconciliation, the fresh-boot contract, the scale
leak, `sh()`, the core busy-spin — all "fixed correctly")
and found ten new issues, every load-bearing one verified
against the source before this re-roll. The sharpest:
**(1) the identity preflight admitted the exact STOCK V1.3
kernel table** — `fir_hiby_ref` reproduces HiBy's own
designed pulse VERBATIM (that is its point), so the content
allow-list that admitted it also admitted an unpatched
stock kernel, whose rodata the route would then corrupt;
**(2) the locking was still not transactional** — the state
was read before the mutex was taken, the reconcile released
and re-acquired it (a newer pick could be stomped by a stale
reconcile), the tick discarded the apply's return, and
`filt_apply` committed its state around an unchecked cset;
**(3) the new failure-path tests were vacuous** — the
`KM_TEST` seam compared only the first 16 bytes (every
stage-1 table begins with 24 zero words, so every
personality write was classified as "unity": the
partial-write and dead-route scenarios tested clean applies),
and the fake `waitpid` hard-coded status 0, so no failure
branch in the mod could ever run under test; **(4) the
scrobbler's new STALL state introduced a near-threshold
1 ms poll storm** (a paused track one sample short of the
rule re-armed at `now+remaining`), blocked the 60 s
wall-clock probe fallback while stalled, and kept a stalled
track on the 5 s active cadence forever.

The VER 53 fix set (all pre-flash, none shipped): **(1)**
`fir_hiby_ref` is excluded from the allow-list — the stock
table is now refused (a crashed HiBy-Ref swap self-heals via
the script route instead). **[Corrected in place, §29.13 round
3: "self-heals" was true only of the APPLY — the kernel table
itself stays non-unity (stock content) until reboot; VER 54's
untrusted gate latches exactly this case and never writes it,
and the first apply's read-only re-check clears the gate only
after the table resets.]** **(2) Transactional locking**:
`fir_apply` holds `fir_mx` across the state read + write +
apply + verify + the failure reconcile; the tick locks
before its post-wait state re-check and honors the apply
return; `filt_apply` commits `data33`/`firchar` only after a
successful cset. **(3) Failed picks roll back** — the state
file returns to the previous (still-true) character when a
pick does not land, so the row claims what plays; Standard
failures are handled too, and the disengage is verified
(`reg37==0`; `reg37==5` for saved-NOS Standard, which
re-engages kernel NOS with a `|| cset 9+iir` volume-restore
fallback). **[Corrected in place, §29.13 round 3: "the row
claims what plays" was FALSE in the engaged-prev case — the
unconditional stock-shape reconcile that followed the rollback
DISENGAGED the still-engaged previous character (reg37 ← 0),
leaving the row claiming it; the VER 53 Standard-failure test
asserted `firchar` but never `chip[37]` and so masked it (the
review's own words). VER 54's state-aware reconcile re-reads
reg 37 under the lock: still-engaged (5) is KEPT, a verified
disengage (0) commits Standard, and the existing review-53
test was re-anchored to the coherent end state.]** **(4) The
dirty table is a persistent,
self-healing state**: the unity restore is retried (3×) and
read-verified; the dead latch re-attempts one verified repair
before every refusal; and while gated, every `cset 8` path
(the DF picker's NOS, the reconciles, Standard's saved-NOS
close, the boot saved-7 cset) is redirected to the raw
script NOS engage (or skipped with a log at the rails-down
boot — the audio-edge retry stays the 207 work item).
**[Corrected in place, §29.13 round 3: "read-verified" was
true only of `fir_kmem_repair()` itself — the post-cset
restore and the partial-write repair loops checked only the
`write()` return, so a write that reported success while the
bytes stayed stale latched nothing. VER 54 routes both loops
through the read-verified repair (write + read + memcmp), and
the round also armed the gate on identity refusal/read
failure and persisted it — see the round-3 subsection.]** One
deliberate deviation from the review's fix direction: a
successful-apply-with-failed-restore still reports the APPLY
as successful (the chip IS engaged with the right
personality — a "failure" would trigger a reconcile that
disengages it); the dirty table is instead carried by the
now-gating, self-healing latch. **(5) The boot give-up
reconciles** — the retry budget's end re-asserts the saved
DF shape and drops the row back to Standard instead of
leaving it claiming a character that never engaged; the t+6
saved-filter cset re-checks the firchar state under the
mutex (an early FIR pick wins — F8 closed). **(6) `fir.sh`
is fail-fast** (`set -e` — a failed raw write or cset can no
longer be masked by the closing amixer status; dash-portable,
no ERR trap). **(7) Scrobbler 1.7**: only a COUNTING sample
fires at the threshold crossing (a not-counting one re-arms
at the full `SAMPLE_MS` — the storm is dead), the 60 s probe
window is refreshed in the housekeeping path too (a stalled
candidate-mode track now falls back to wall-clock at the
deadline), a stalled track rides the 30 s idle tick, and
resume accounting stays deliberately conservative (the
resume instant is unknowable at tick granularity — never
over-counted, documented). **[Corrected in place, §29.13
round 3: the conservative undercount is real but not free —
the resume branch discards the entire resume→tick interval
(up to ~30 s), which can drop a near-threshold track and
misses the ±5 s window at the wide end. This is the third
review's issue 3, ACCEPTED AS-IS by the owner as a known
cadence tradeoff; see the round-3 subsection and the
spec's corrected 1.7 note.]**

The wall grew with the round — and the round's own meta-
finding (that the VER 52 gates were vacuous) drove the seam
work: the `KM_TEST` seam now classifies the write by the
SOURCE TABLE OBJECT (a content compare of the chunk
misclassifies retry tails — the personality tables differ
from the unity pulse only in the first taps, so a partial
write's retry chunk is byte-identical to unity's tail); the
fake `waitpid` is a real status seam (per-command, pattern-
matched); the fake mini-shell learned `set -e` and the
`A || B` fallback form; the dmesg ring is 1 MB with proper
drop-oldest-half (the 16 KB wholesale-reset model could land
inside a verify's two-grep window and fabricate "no fresh
line"); and the default `orig_get` is the guarded NULL (the
raw player address "worked" by executing a NOP-slide through
the mapped region). New gates: the **stock-table refusal**
(the real `fir_hiby_ref` fixture: nothing written, the
script route engages), the **failure paths** (a forced
cave-cset failure → rc −2 → rollback + reconcile; a forced
script failure → rollback; a Standard failure → rollback to
the still-engaged character), the **give-up reconcile**
(5 failing steps → the shape re-asserted, the state at
Standard), the **gated-table NOS routing** (the DF picker's
NOS, Standard-with-saved-NOS, and the boot saved-7 cset all
prove the kernel cave never ran — the chip RAM holds the
unity pulse, not the seeded personality), the **self-heal**
(the first healthy repair un-latches the route, the next
apply rides it with no script written), the **F8
early-pick guard**, the lock-window tick variant (the
changer holds `fir_mx` across its state write), the
**saved-NOS volume-restore fallback** in the golden tokens,
and — at the model level — handle-counted image loads (the
dialog-create leak gate: 3 loads, 3 unloads) and the
scrobbler battery's scenario M rebuilt at
**production-consistent ratios** (scrobble/sample 6:1,
stall/sample 3:1) with a sustained-stall window, a
resume-to-scrobble confirmation, sanitizer flags in the
budget build, and greps that run on a comment-stripped
preprocess. All 14 flake checks + both audit modes green.
`.so` VER 53, S92 VER 54, `scrobbled` 1.7; the pair and the
ledger below.

**Deferred with the owner's blessing** (the review's tier-2/3,
each with a work item): the scrobbler hardening cluster
(watchdog cadence, the DB-watch re-arm, the I/O atomicity/
`minisql` bounds/cookie findings), the init-script hardening
round (S92 migration atomicity + log retention, the adb-gate
ordering, the `S93 restart` gate, the S95/tosd mount
predicate, the keymap card-absent unlink, the S38 scope,
`noscrobble`'s dead flag, the self-test's mode-3 ceiling),
the **tracked end-to-end 206 builder** (deprecating the broken
`build_v13.sh`/`adb_install.sh` and the stale on-disk
`libdpsmod.so` artifact), the non-English row detection (the
one user-visible deferral — the structural signature needs a
device probe), the DSD-DPLL reapply, and the `filt_cur`
picker-highlight design decision. The second round's own
residuals, all documented rather than fixed: the **boot
saved-NOS audio-edge retry** (the t+6 rails-down cave cset
lands in the driver cache and rides the first resume — if
that ever proves insufficient on device, the 207 watchdog
adds the retry; while the kernel table is gated the boot
cset is skipped with a log), the **verify ring-wrap
false-negative** (a dmesg wrap between the two count greps
costs one retry at the next audio edge — the count check
exists to prevent the stale-line false POSITIVE, the safe
asymmetry), the **wall-clock fallback counting paused time
while a candidate-mode track is stalled past the 60 s
deadline** (the pre-existing det_mode=2 tradeoff: refusing
it would make a genuinely-resumed track uncountable), and
the **resume-interval undercount** (conservative by design
at tick granularity).

**The third review round — re-rolled as VER 54 before any
flash (2026-12-20).** A third external review of the still-
unflashed VER 53 tree found the remaining issues concentrated
in failure-state coherence. All were verified against the
source before this re-roll; the owner's call on scope: **fix
issues 1, 2, 4, 5; issue 3 (the scrobbler STALL resume
discard) is ACCEPTED AS-IS** — a known 30 s cadence tradeoff,
documented below and in the spec — and the fake-executor
semantics cluster plus the first-round deferred items stay
out of scope. The fixes:

**(1) The state-aware failed-pick reconcile** (the round's
HIGH): a failed pick from an ENGAGED previous character rolled
the state back to it and then ran the unconditional
stock-shape reconcile — which DISENGAGES the programmable FIR
(`reg37 ← 0`) — leaving the row claiming a character the chip
had just stopped playing; the VER 53 Standard-failure test
asserted `firchar` but never `chip[37]` and so masked it (the
review called the mask out by name). `fir_failed_reconcile()`
now re-reads reg 37 (the two-pass freshness-verified readback)
under the lock: **still engaged (5) is KEPT** — the state
returns to the previous character and the disengaging
stock-shape cset is skipped (only the volume/iir restore cset
runs: the cave/script mutes all eight regs before it can die,
and the IIRAPPLY cave never touches reg 37 or the shape
bits); **a verified disengage (0) commits Standard** — the
chip is on the built-in shape and claiming the character
would lie — plus the saved-shape/volume reconcile; **an
unreadable reg 37** (rails down, NACK — no fresh line) keeps
the VER 53 behavior (rollback + reconcile: the shape bits may
have moved, and the budget logic owns the row). The masked
VER 53 test was re-anchored to the coherent end state
(state 0, `chip[37]==0`, the saved shape). **Residual,
documented**: reg 37 cannot say WHICH table is engaged — a
cave cset that uploaded the failed pick's table before
failing at status level leaves the RAM holding the new
personality while the row claims the old one; the harness
asserts this honestly (`fake_ram_is(4)` after a kept
character 3). The alternative (the disengaging reconcile) was
strictly worse, and the next successful pick rewrites the RAM
either way.

**(2) The failed boot tick reconciles per edge, not only at
give-up** (HIGH): a rails-down or short session whose ONE
failed edge was followed by a pause left the volumes
raw-muted (a script that died mid-mute) or the cache shape
bits cleared (a cave cset that NACKed) for the full 24 h poll
window. `fir_reapply_tick` now runs the same state-aware
reconcile under the SAME lock hold on every `rc == -2` apply
(`rc == -1` = nothing reached the chip, nothing to
reconcile) — the chip is coherent on the very first failed
edge; the row keeps the character until the retry budget's
give-up, as before.

**(4) The kernel-table gate is a persistent, TWO-CAUSE
state** (HIGH/MEDIUM — the round's trust finding): an
identity refusal or a `/dev/mem` read failure previously
returned `-1` quietly, leaving `fir_kmem_dead` unset — a
stock/junk/crashed table was still one Digital-Filter NOS
pick away from being uploaded by the kernel cave as "NOS",
and the latch died with the player process (a crashed
mid-swap process left its personality in kernel rodata with
the restarted process none the wiser). VER 54 splits the
gate's CAUSE: **dirty** (our own swap broke the table — the
kernel is known-patched, so the read-verified unity repair is
legitimate and self-heals) vs **untrusted** (the identity
check refused, or `/dev/mem` would not read — the table may
be a STOCK kernel's rodata and is NEVER written: a blind
unity "repair" is exactly the VER 53 catastrophe). The gate
now **arms on refusal/read failure too** and **persists to
`/data/.dpsmod/kmemgate`** (written on latch, read at init,
unlinked only on a read-verified pass) so it survives player
crashes and reboots-with-state; the untrusted arm re-checks
the table READ-ONLY on every apply and clears when it reads
as ours again — which it does after a reboot/reflash resets
the kernel table from the flashed image (the persisted file
must not outlive the table's actual state). And the
**post-cset restore and the partial-write repair loops are
read-verified now** (`fir_kmem_repair()`: write + read +
memcmp, retried 3×) — VER 53's loops checked only the
`write()` return, so a write that reported success while the
bytes stayed stale latched nothing and left a personality
table in kernel memory for a later `cset 8`. **Tradeoff,
documented**: a mixed (partially-written) table is
unrepairable in the untrusted arm — content alone cannot tell
our crashed swap's mess from a foreign kernel, so the route
stays script-only until the next reboot resets the table;
the dirty arm (where we know we wrote) repairs freely.

**(5) The remaining TOCTOU/coherence windows**: the boot
give-up re-reads the firchar state UNDER the lock and hands
the chip to a newer pick instead of reconciling-and-resetting
it (and the retry budget now RESETS on adopt — a newly picked
character no longer inherits the four failures of the one it
replaced); the t+6 saved-filter guard re-reads `data33` under
the lock (a Digital Filter pick at t+5.9 was previously
overwritten by the stale saved cset — VER 53's F8 guard
checked only `firchar` and missed a pure DF pick); a gated
Digital-Filter NOS pick whose raw script fails runs the
volume/iir restore cset before returning (the script mutes
all eight regs before it can die under `set -e`); and the
IIR / DPLL / reg-13 / scale workers **commit their state
files only after a successful apply** (a failed/NACKing cset
previously left the row claiming a value the chip never got —
the reg-13 worker composes its NEW value into the pattern
byte so apply-first/commit-after still lands the new
pattern, not the previous one). **Scrobbler issue 3, accepted
as-is**: the STALL resume-discard (a stalled track riding the
30 s idle tick discards up to ~30 s of resumed playback at
the resume branch's `last_sample_ms = now`, and can drop a
near-threshold track) — the owner accepted the cadence
tradeoff; `scrobbled` stays 1.7 and the spec's round-2
"costs nothing but detection latency" note is corrected in
place there.

The wall grew with the round: the **stale-bytes seam**
(`km_test_stale_repair`: unity writes report success but
write nothing — only the read-back compare catches it), the
**mid-window pick seam** (`h_pick_during_sub`: a pick commits
from inside the fake shell at the reconcile's own cset, the
synchronous stand-in for the real between-ticks window), the
**test-node failure seam** (`h_fail_testnode`: the reg-13
apply-failure gate), an IIR-cave cset counter (the gated
raw-NOS volume-restore proof), and the new `ver54_fixes_scenario`
gates: the kept engaged character (state == prev AND
`chip[37] == 5`, the shape bits left at 000 — the disengaging
reconcile's fingerprint), the verified-disengage Standard
commit, the per-edge reconcile (the shape re-asserted on the
FIRST failed edge, the row kept), the give-up handoff (the
mid-window pick survives, the budget resets on adopt), the
gate's persistence (re-armed from the file after a simulated
restart, the junk table never written, cleared by the
read-only re-check after the table resets), the dirty arm's
crash/restart self-heal, the stale-restore latch, the F8b
`data33` re-read, the gated raw-NOS failure restore, and the
four workers' commit-on-success gates. All 14 flake checks +
both audit modes green. `.so` VER 54
(`c8b81b19…`), S92 VER 55, `scrobbled` unchanged 1.7
(`b359f8d9…`); the pair `update_13_206r4.upt`
`2e4eabca…` / `update_11_206r4.upt` `b06850bd…`, rootfs
`a9c76cbe…`, kernels byte-identical to the 205 pair
(audit-verified). Out of scope, carried with the review: the
**fake-executor semantics cluster** (the mini-shell executes
failed scripts in full — it cannot model a half-executed
script, so "the script failed" end states are the
ran-to-completion states; the real-shell dash gate covers
the emitted scripts' own semantics), the scrobbler scheduler
residuals (the stalled DB poll cadence, the probe-deadline
scheduling, the near-threshold zero-delta), the verify
ring-wrap false negative (the safe asymmetry, documented),
the reg37-unverified gated-NOS commit, and the first-round
deferred tiers as listed.

## 30. Verification ledger

### 30.1 Carried from revision 3 (the 2026-12-13 merge)

Every load-bearing claim merged from the first sota campaign and from
`mmsota_report.md` was re-checked against the binaries before being
written into this file. The verification classes, condensed:

- **Container/digest level — all verified**: the three ISO
  sha256/md5 values and member sizes; uImage entries; the three
  vmlinux md5s; the V1.1-vs-V1.2 first-differing byte (32,943); the
  rootfs file counts and hiby_player sizes.
- **Byte level — all verified**: kallsyms table offsets and symbol
  counts (17,538/17,544/17,541); the ES9038 init cache — reg 7 the
  only value that differs (0x40/0x42/0x42), reg 12 = 0xFA,
  reg 13 = 0xC0, gate flag = 1; the GW1N blobs (vaddrs, md5s, tags
  `0x1c8e/0x1c8e/0xa66c`); the frame-aligned V1.1↔V1.3 bitstream
  diff; the V1.1 rate tables and all seven V1.3 tables; `codec_type`
  = 3 static; the sa2k IDCODE + silicon-ID constants; the hbc-version
  defaults.
- **Disassembly level — all verified**: the `andi/ori` sites and the
  reg-37 pairing; the write helper's cache/gate/client logic; the
  real `set_es9038_pcm_dsd_fmt` (reg 54 only);
  `hw_version_detect`'s constant 3000; the 9-bit vs 12-bit SPI
  writers; the V1.3 sender's stride-8 loop, count-13 delay slot and
  in-range mode override; `resume_es9038_pro_status`; V1.1's
  `Thbc3000_*` machinery in its own kallsyms.
- **Tool-rerun level — all verified**: `upt_audit.py all`;
  `litegui_map.py` (60/28/634); `hbc_run.py` (the V1.1 law) and
  `hbc_run13.py` (the V1.3 protocol model); apicula's rPLL formulas
  checked against its own source.
- **Conflicts between the two source reports — resolved**: the rPLL
  ratio (sota's `CLKOUT = 2×FCLKIN, VCO = 16×FCLKIN` is right — the
  alternative put the VCO below the device band); the V1.2→V1.3
  rootfs delta (17 changed + 8 removed, not "0 removed"); the active
  V1.3 rate table (**A @`0x8041e204`**, not D — mmsota right, sota
  adopted; e7/MCLK columns identical, so no MCLK conclusion changed);
  the V1.2 blob (byte-identical to V1.1's — sota's first-pass
  "9,189-byte delta" was an extraction bug); the blob-diff measures
  (naive 10,220 B vs the frame-aligned 5,378 B / 10,282 bits — both
  true, frame-aligned used); the rate-table physical record counts
  (all tables A–F carry 13 records, G carries 11 + 2 string bytes).
- **Corrections applied then to the 2026-12-09 text** (each verified
  before applying): CSR8811 BT (not Broadcom); the GW1N generates
  MCLK (the SoC's `set_dai_sysclk` is a logging no-op); the
  one-GW1N-1 model replacing "HBC2500 vs HBC3000 silicon"; the
  PEQ/pregain surface landed at V1.2 and is dormant; the EQ `blues`
  row and the V1.1/V1.3 table vaddrs; the second reg-7 anchor is the
  `ES9038_PRO FIR Filter` put (dead wiring in stock); the two-step
  verdict; the kallsyms parse traps; the proof-experiment root cause;
  the three §18 adapter/refresh/key-handler unknowns closed by §23.5.

### 30.2 This revision (2026-12-16): merges and in-place rewrites

Merged: sota §V20–§V21 → §24.7–24.10 (device-test rounds, the
M-256/M-IF resolution, round-2/3 images + fingerprints); sota §V22 →
§25 (C1, with the v1–v4 failure history); sota §V23 → §16.8–16.9,
§22.5, §26; sota §V24 → §27 (plus the brief's traps and reserve
list); sota §V25 + `docs/kernel_research.md` +
`docs/kernel_research_results.md`
→ §28 (the host results were locally verified on arrival: banners ✓,
rate-table decode 13/13 ✓, kallsyms all-text ✓, cluster addresses ✓);
sota §V26 + its nine addenda → §29. No new binary claims were
introduced by the merge itself — the content is as recorded and
verified in the source reports at the time each was written.

After the merge, this revision's own device round: the VER-44
scale dialogs crashed on open (§29.6) — root-caused to the
missing-deref slot-call idiom by disassembling the shipped `.so`
and decompiling the stock dialog machinery (`lg_adjust_dialog_create`,
the `+0x5c` open at `0x478e20`, `lg_create_object`, `lg_image_load`),
fixed (VER 45), validated by disassembly + a QEMU-mipsel harness
with a negative control (§29.6), and the v2 firmware pair rebuilt
with the full audit chain (fakeroot `-k` extraction round-trip,
ISO member diff, kernels byte-identical to the shipped pair).

A design round followed (2026-12-17, §26.4): the FIR personality
feature — the vendor's coefficient-upload loaders and the cave's
mute discipline decoded verbatim from the 205p1 kernel, the
response model validated against both device-proven tables, eight
kernels designed and quantized (`mod/gen_fir_personalities.py`),
the userspace-push route chosen, and the spec written
(`specs/fir_personality_spec.md`). Design only — nothing built;
it launches after the v2 pair's validation plus the adb-only probe.

A second device-round root-cause landed the same day (§29.7): the
owner-reported PREV-wrap losing the custom rows was decoded to the
two-class count contract and the rebuilt-adapter identity skip,
caught by a new harness scenario (RED → GREEN, preserved in the
check), and fixed by slot-verification re-poking (`.so` VER 46 /
S92 47, riding the next firmware pair).

**Revision 2026-12-17/18 — build 206** (§29.8): the FIR personality
row 14 (tables programmatically re-verified against the generator
after a hand-typed first attempt was caught wrong), the scrobbler
row 15 + the 1.4 event-driven rework (host-tested: the blocking-
read inotify-drain hang and the empty-table baseline swallow were
both caught by the new host test and fixed — `minisql.c`'s
"unchanged" note in the spec notwithstanding), the `.dpsmod`
rename with S92 migration, the adb gate, the third flake check
(`checks.scrobbler-host`), the 16-row harness re-target (which
surfaced the stock select's `row == first+visible` rescroll branch),
and the audited 206 pair (`de9fe7a1…` / `f7c63eac…`). The
`BUILD_206_DEBUG.md` field guide was written for remote debugging
sessions (the owner's request). The pre-fix RED runs of this round
exist only in the session record; no negative-control recipe was
added to the repo (the convention stands).

**Revision 2026-12-18 — device round 5 / build 206r2** (§29.9): the
first 206 flash's field findings root-caused and fixed in one delta
(`.so` VER 48 / S92 49 / `scrobbled` 1.5, pair
`34d970f7…` / `338cbd9e…`). The stuck mute: the cave's volume
setters decoded to chip-writes of regs 20–23 only (the §26.3
"save regs 16/17 from the driver cache" passage corrected in place —
`+0x84`/`+0x8c` are cache *value slots*, not the registers the
setters write), so the 206 script's raw regs-16/17 mutes were never
restored; the script now mutes the setters' own set. The
same-value-cset probe question was disproven in the put/cave
disassembly (no old/new compare for values 9–12). The boot reapply
became rails-gated + readback-verified (the t+6 one-shot was a
silent-failure lottery). The scrobbler gained the 1.5 watchdog
(+ the `SCROBBLED_WATCHDOG_ONLY` host-test scenario) after the
shipped MIPS binary passed the full pipeline under qemu — the
device-only failure surfaces (inotify-dead fs vs daemon-dead) are
covered by the watchdog and the S93 liveness/boot.log lines. The
row-1 "NOS" route marker added per the owner's request. The
pre-206 SD `dpsmod` folder verified a harmless leftover (no writer
remains in the flashed build) and is deliberately left in place
(owner's call). All claims from §29.8 that this round superseded
were rewritten in place there per the convention.

**In-place rewrites per the new correction convention** (the old ⚠
pointer chains are gone; these paragraphs now state the corrected
fact directly):

- §TL;DR and §13.5: the "leading suspect" ranking replaced by the
  device-confirmed model (phase noise confirmed, IIR = details knob,
  M-IF, C1, the two-firmware answer).
- §20.9/§20.10: gate-level corrections folded in (all-tile CE/LSR
  inversion, all-15 V1.3 hadder ALUs, bitstream clock routing, restored
  V1.1 DSD clocks, corrected V1.3 divider law and pad map); old
  recovery-wall / uniform 128→256·fs / rPLL-in-MCLK claims replaced by
  the PCLKB1-relative law + chain-pacing fact, with board endpoint and
  jitter left explicitly unknown (§20.10.5).
- §15.3/§15.5: the NOS stage-1/stage-2 table claims replaced by the
  §26.2 FIR-table truth (the mod's 2-tap unity pulse over stock's
  designed 8-phase pulse; stage-2 = the +0.9359 pair).
- §16 extended (§16.8–16.10: full control inventory, `Set Dpll`
  decode, driver function map); §22.5 added (the crossed labels);
  §24 re-titled and extended with the executed rounds; §12 and the
  contents table updated; the V1.2 banner completed (§13.1).
- §24.10: the "keeper selection" plan superseded by the shipped
  two-firmware settings layer, stated as the outcome.

**Revision 2026-12-19 — the test wall / 206r2 rebuilt pre-flash**(§29.10): the fake-ES9038PRO harness (register-level model of the
decoded driver + a mini-shell that executes the mod's real `sh()`
commands) caught the **FIR data-byte register bug** on its first
run — the shipped 206/206r2-v48 emit wrote the coefficient bytes to
regs 31–34 instead of 33–36 (`"3%d"` with `j+1`, an off-by-two
against the spec, the §26.4 kernel decode and the datasheet), so
byte0 spammed THD-C3 and byte1 overwrote the RAM address: every
personality landed as a scrambled filter. Fixed in
`fir_emit_word` + the generator's `--sh` emitter (verified against
the kernel's own `Audio_Filter_stage1` sequence); `.so` VER 49 /
S92 VER 50, kernels byte-identical; the
pair rebuilt, re-audited and re-staged (§29.9's bullets corrected
in place — the first
candidate, `34d970f7…`/`338cbd9e…`, was never flashed). The
owner's expanded scrobbler battery then surfaced two latent 1.5
edges, both fixed in the same pre-flash rebuild: a mounted SD
write failure never armed `t_retry` (now armed on `d < 0` only —
the no-card path stays edge-driven), and `ms_newest_row()`'s
change-counter short-circuit missed a same-counter DB replacement
(the cookie now folds the page count, top-bit-set so it can never
collide with the "no baseline" 0); `scrobbled` stays "1.5"
(md5 `feca0105…`) and the pair re-packed as
`update_13_206r2.upt` md5 `d47f0f5b…` / `update_11_206r2.upt`
md5 `c5ab853d…`. The rest of
the wall shipped with it: the harness's reapply-state-machine,
picker-edge, failure-path and dispatch-routing scenarios
(`checks.scale-harness`); the init-script semantic battery
(`tests/init_scripts.sh`, `checks.init-scripts` — S92/S93/S89adb/
S95/hiby_player.sh unmodified under dash in a rebased sandbox
root); the generator golden compare (`tests/fir_gen_check.py`,
`checks.fir-gen-golden`, with the `j+1` regression branch); the
scrobbler host/unit battery extended for both edges (scenario H's
automatic `RETRY_MS` redelivery without a card edge; scenario I3
as a genuine same-counter collision; counter-collision unit
fixtures) plus the MIPS/qemu gate
(`tests/scrobbler_qemu.sh`, `checks.scrobbler-mips`); and
the local firmware audit (`tests/firmware_audit.sh` — ISO/rootfs/
binary/patcher checks on the LFS content, incl. the discovery that
`patch_kernel_v13.py` on stock V1.3 reproduces the shipped
13-kernel **byte-for-byte**). §29.8's loader-protocol passage and
§29.9's build ledger corrected in place per the convention.

**Revision 2026-12-19 (second session) — the wall grows: six more
gates** (§29.11): the real-shell fir.sh execution under dash
(`checks.fir-shell` — the emitted scripts run against a FIFO
node, the production `T=` line and the cset word-splitting gated);
the `repack_upt.py` unit battery (`checks.repack-upt`, a
hand-built ISO 9660 fixture); the keymap runtime scenario in the
harness (the interposed `read()` translation + the SD recheck
state machine, through two `KM_TEST` seams that leave the shipped
`.so` byte-identical at `79c53ec3…`); the C1 builder chain
promoted from the gitignored `analysis/tools/` to the tracked
`dps-l2/mod/` (with the V1.3 kallsyms input), verified to
reproduce the shipping 11-kernel `032fdad1…` byte-for-byte and
gated as audit section E2; the audit `--rebuild` from-source mode
(the binaries byte-reproduce; the rootfs is gated as a tree
compare because **mkfs.ubifs is not byte-reproducible** — the
~7.7 KB superblock/LPT build-time drift measured and documented);
and the independent dB response model in the golden check (the
embedded tables' droop/image numbers vs the spec table). A
follow-up hardening round added three more gates — the
sanitizer battery (`checks.scrobbler-asan`: the full host run
under ASan+UBSan, clean), the warning/static gate
(`checks.warn-clean`: the mod strict-compiled for mipsel, the
scrobbler under `-fanalyzer`, the python tools `py_compile`d) and
`checks.shellcheck` on the overlay scripts, whose six findings
were fixed — the S93 `&>` bashism being the one that mattered
(busybox bash-compat dependent). The shellcheck fixes touched
four init scripts, so the pair repacked once more (still
pre-flash): `update_13_206r2.upt` `d47f0f5b…` /
`update_11_206r2.upt` `c5ab853d…`, rootfs `5adff5b5…`; the
`.so` (`79c53ec3…`) and `scrobbled` (`feca0105…`) are
byte-unchanged, and the full audit incl. `--rebuild` and all 14
flake checks are green. §5's tool inventory rows and the §24/
§25/§29.5 tool paths corrected in place per the convention.

**Third session (2026-12-19, §29.12)**: the 206r2 flash validated
round 5 and caught the wall's own blind spot — the fake chip and
the verify shared the same wrong readback format (`data:0x05`,
two digits; the kernel prints `data:0x5`), so the boot reapply
looped for its 24 h budget stomping picks, and the factory reset
turned out not to touch dotfile state dirs at all. 206r3 shipped
the same day: the verify value-parses, the loop re-reads/adopts/
cancels with a 5-apply budget and never rewrites the state file,
the absent-state defaults align to the stock image, and the new
S38 wipes mod state on the vendor reset flag. `.so` VER 50
(`629645f6…`), S92 VER 51, `scrobbled` unchanged; the pair
`7ad42671…`/`915e9a63…`, rootfs `a94fbcfe…`. §16.6/§25
readback-format claims and the §29.9 verify description corrected
in place per the convention.

**Fourth session (2026-12-19/20 — §29.13)**: the 206r3 flash
session. The round-7 probe decoded the three field
observations (the ~9 s apply = the test-node route's
per-write toll, not the silicon; the v48 mute set inaudible
mid-playback with the closing cave doing all the real muting;
the "quieter characters" = the designed in-band droop, the
path gain-matched per the owner's A/B), overturned the round-5
setter decode (the setters DO write all eight volume regs —
the decode had missed the post-epilogue call pair — so the
stuck silence was §29.10's scrambled emit, not volume
registers; §29.9 and §26.3 corrected in place per the
convention), and green-lit the kernel-table route. 206r4
shipped the same day: the personality apply swaps its table
into the kernel's rodata stage-1 via `/dev/mem` and fires the
stock NOS cave (`amixer cset … 8`) — kernel-speed upload
(~0.5–1 s), the kernel's own all-eight-reg mute, shape-000
engagement — then restores the unity pulse; the test-node
script (now muting all eight regs) stays as the fallback and
the Standard disengage. The harness gained the kmem-seam
scenario (the route end to end, the unity-restore honesty) and
the flipped negative proof; the golden and real-shell gates
re-anchored; the fake-chip model corrected to the completed
decode. On the way the wall caught zig-cc-mipsel calling
libc's cpic `close()` wrapper via a plain `jal` (no `t9`) —
the first direct `close()` in the mod, now a `syscall` like
keymap.inc's precedent. **Before the flash, an external review
of the unshipped r4 build was verified claim-by-claim and the
pair was re-rolled as VER 52** (§29.13's pre-flash-review
subsection): FIR serialization + the checked table transaction
+ real statuses with pick verification + the Standard
shape reconciliation + the fresh-boot contract (the A2l
cache defaults vs the displayed rows), the scrobbler 1.6
busy-spin fix (reproduced at ~100% CPU, now gated by a
CPU-budget scenario), the live-form source greps, the
`filt_apply` bounds guard, the `scale_open` bitmap leak, and
per-write sysfs semantics in the harness model. Deferred with
work items: the scrobbler hardening cluster, the init-script
hardening round, the tracked end-to-end builder, and the
non-English row detection. **A second review round of the
VER 52 tree was then verified and re-rolled as VER 53**
(§29.13's second-round subsection): the stock kernel table
refused (the `fir_hiby_ref` allow-list hole — the round-1
claim that stock kernels were refused was FALSE, corrected
in place), fully transactional locking, failed-pick state
rollback with Standard disengage verification, the dirty
kernel table as a persistent self-healing state gating every
NOS-cave path, the boot give-up reconcile + the F8
early-pick guard, fail-fast `fir.sh` (`set -e` + the
saved-NOS volume-restore fallback), scrobbler 1.7 (the
near-threshold 1 ms poll storm, the probe refresh while
stalled, the idle cadence for stalled tracks), and — the
round's meta-finding — REAL test seams (the `KM_TEST`
source-object classification, the per-command `waitpid`
status seam, a 1 MB drop-oldest-half dmesg ring), since the
VER 52 failure-path gates had been vacuous. Final: `.so`
VER 53 (`32ffe0f0…`), S92 VER 54, `scrobbled` 1.7
(`b359f8d9…`); the pair `update_13_206r4.upt` `553eb5de…` /
`update_11_206r4.upt` `783f3eb8…`, rootfs `8a81407d…`,
kernels byte-identical to the 205 pair (audit-verified). The
r3 images untracked per the policy (kept on disk); all 14
flake checks + both audit modes green (the rootfs rebuild
reproduces the tree exactly). **A third review round of the
VER 53 tree was then verified and re-rolled as VER 54**
(§29.13's third-round subsection): the state-aware
failed-pick reconcile (an engaged previous character is kept,
the disengaging reconcile retired; the masked VER 53
Standard-failure test re-anchored), the failed boot tick
reconciling per edge, the kernel-table gate armed on
identity refusal/read failure, persisted to
`/data/.dpsmod/kmemgate` and never blind-repaired in its
untrusted arm (with the post-cset restore and partial repair
now read-verified against stale bytes), the give-up handoff
to a mid-window pick with the adopt-time budget reset, the
t+6 `data33` re-read, the gated raw-NOS volume-restore
fallback, and the IIR/DPLL/reg-13/scale commit-on-success.
The scrobbler STALL issue was ACCEPTED AS-IS (the owner's
call, documented in §29.13 and the spec). Final: `.so`
VER 54 (`c8b81b19…`), S92 VER 55, `scrobbled` 1.7
unchanged (`b359f8d9…`); the pair `update_13_206r4.upt`
`2e4eabca…` / `update_11_206r4.upt` `b06850bd…`, rootfs
`a9c76cbe…`, kernels byte-identical to the 205 pair; all 14
flake checks + both audit modes green (the rootfs rebuild
reproduces the re-rolled tree exactly).

### 30.3 Repository layout and state at this revision

The campaign is committed as a **single commit on top of `master`**
(the interim branch history was deliberately collapsed — the report
is the record, not the commit log). Layout of the tree:

- `dps_l2_report.md` (repo root) — this file, the single
  comprehensive report.
- `docs/` — the preserved evidence records: `sota_report.md` (the
  2026-12-12…16 campaign, `§V…` numbering intact),
  `kernel_research.md` (the host-agent research brief) and
  `kernel_research_results.md` (its results); plus
  `mmsota_report.md`, the parallel-session record merged at
  revision 3.
- `specs/settings_v1_spec.md` — the settings-layer build spec both
  firmwares are built from; `specs/fir_personality_spec.md` and
  `specs/scrobbler_spec.md` — the two 206 feature specs (shipped).
- `BUILD_206_DEBUG.md` (repo root) — the build-206 field debug
  guide for remote sessions with adb (§29.8).
- `dps-l2/firmware/custom/` — the tracked firmware set (the
  §29.12/§29.13 image-cleanup policy): the **205 pair** (the
  206-campaign lineage base the audit's rootfs delta is measured
  against + the C1 chain's output), the **vendor 204 base** (the
  C1 builder's input), `update_c1`, and **`update_11_206r4` /
  `update_13_206r4`** (the current pair). The superseded customs
  (`update_1`/`update_2`, the 206/206r2/206r3 pairs) are
  untracked once their round ships — the report is the record;
  every image is reproducible from its spec and its fingerprints
  are recorded in §24.5/§24.8/§24.10, §25.5, §29.3–29.5,
  §29.8–29.9, §29.12–29.13).
- `dps-l2/mod/` — the dpsmod sources and build flow (§15, §19.7);
  since §29.11 also the C1 builder chain (`build_exp_upt.py`,
  `build_c1_upt.py`, `build_c1s_upt.py`, `gen_settings_v1_words.py`)
  and its `V1.3_kallsyms.txt` input, promoted out of the untracked
  analysis tree. Build outputs (`out/`, `scrobbler/out/`, compiled
  `.so`s, `__pycache__/`) are untracked by design.
- `dps-l2/analysis/` — gitignored working artifacts (§11).

Nothing is committed without the owner's explicit approval.

## 31. Open items / next steps

Completed milestones (evidence in the sections given):
baseline extraction + container inventory (§1); codec driver map +
control surface (§16); companion campaign — silicon, blobs,
protocols, tables, choreography (§20); gateware decode + clock laws
(§20.10); SoC-side sweep — no deltas (§13.3, §21); V1.2 bisect
(§13); sa2k lane identified and unreachable (§20.12); litegui map
(§23); experiment images built + rounds 1–2 executed, mechanisms
confirmed (§24); C1 transplant device-verified (§25); settings
surface + 204 audit (§26); kernel space survey ≈6.3 KB proven (§27;
the total is corrected in place by §33.2's rate-table-region
fix — ≈6.4 KB on the 13 kernel, ≈6.0 KB on the 11);
source hunt round 1 (§28); settings layer v1/v1.1 + both firmwares
built (§29); the scale-dialog crash root-caused, fixed and emulated
(§29.6) with the v2 pair rebuilt and audited.

Open:

- [X] ~~**User: flash + validate the v2 `update_13_205.upt`** (md5
      `ecc70421…`, `.so` VER 45 / S92 46 — the v1 pair's scale
      dialogs crashed, §29.6; its kernel is device-proven and
      unchanged): the scale dialogs (open; PREV/NEXT steps apply
      live — IIR ~200 ms mute per step, DPLL instant; the "notch"
      pointer look vs the stock DSD Gain dialog — flip `scale_vis()`
      to show-only-current is a one-liner if the device look
      disagrees); then the v2 **`update_11_205.upt`** (md5
      `edf036ad…`) for the 1.1-clock listening comparison (adb reg
      checks per §29.3 unchanged). The §29.7 wrap fix is NOT in the
      v2 pair — it rides build 206; any PREV-wrap misbehavior seen
      on v2 is §29.7's known bug, not a new finding. If the 206
      flash happens before v2's dialog validation, that item
      collapses into the 206 checklist (206 contains v2's entire
      rootfs plus everything else).~~
- [X] **User: flash + validate build 206r2** (§29.9/§29.10) — done
      2026-12-19: round 5 validated (scrobbler, NOS marker, PREV
      wrap; the first correct character auditions) and the session
      caught the §29.12 defects (the ~10 s reapply loop, the
      factory-reset non-wipe). Superseded by 206r3 below.
- [X] **User: flash + validate build 206r3** (§29.12 — `.so`
      VER 50 (`629645f6…`), S92 VER 51, `scrobbled` 1.5
      (`feca0105…`, unchanged), `update_13_206r3.upt` md5
      `7ad4267176b6d49bf0b90fc2461ce311` / `update_11_206r3.upt`
      md5 `915e9a63fff55340a06bf88ea58ec40a`; kernels identical
      to the device-proven pair): step 0 `adbon` on the card; then
      the round-6 fixes specifically — **a FIR pick during
      playback must stick** (no ~10 s revert, the loop is bounded
      and state-following), **the first-track engagement** with the
      verify now confirming (reg 37 readback `data:0x5` — the
      loop should apply ONCE and exit; no repeat mutes), **the
      DF-pick race** (pick a character, reboot, change the Digital
      Filter before the first track → nothing applies at the first
      stream, row 14 shows Standard), **factory reset resets the
      homebrew settings** (rows land on stock: DF Fast Min-Phase,
      IIR 50, DPLL 15, JET/Dither/THD Off, FIR Standard, Scrobbler
      Off, stock keymap — and the SD mirrors keep the logs), and
      the **absent-state displays** on a fresh boot (IIR 50, DPLL
      15, JET Off). The `zoh8`/`apod_long` probes and the §32.5 BT
      captures ride along whenever convenient (postponed to 208+
      and 207 respectively).
      Done 2026-12-19/20: round 6 passed — picks stick, the loop
      applies once and exits (`data:0x5` verified once at
      t+70 s of the boot log, zero failed retries), factory
      reset and the absent-state rows behaved; the session's
      three field observations (the ~9 s apply latency, the
      partial mute, the characters' loudness) are §29.13's
      round-7 decode and are fixed/annotated in 206r4 below.
      Superseded by 206r4.
- [ ] **User: flash + validate build 206r4** (§29.13, all three
      pre-flash re-rolls — `.so` VER 54 (`c8b81b19…`), S92
      VER 55, `scrobbled` 1.7 (`b359f8d9…`),
      `update_13_206r4.upt` md5 `2e4eabcaf59f9e658ec47003340d2dbd`
      / `update_11_206r4.upt` md5
      `b06850bda0bf6e4a86d3373e117b24b8`; kernels identical
      to the 205 pair): step 0 `adbon` on the card; then the
      round-7 checks — **a character pick mid-track applies in
      ~0.5–1 s** (one short kernel-cave mute, no 9 s of the old
      filter playing, no level wobble), **the boot engagement is
      equally fast** (~1–2 s into the first track, one mute,
      then silence from the loop), **the stock DF→NOS entry
      still sounds like NOS Pulse** after any character apply
      (the unity-restore honesty), **a character survives track
      changes** (shape 000 in the cache rides every resume), and
      the fallback never fires on the device (`/dev/mem` present,
      root) but is exercised by the harness — plus the review
      rounds' checks: **character → Standard plays the SAVED
      Digital Filter shape again** (not Fast Linear; if the DF
      row was NOS, Standard lands on kernel-NOS), **a pick taken
      while stopped does not pretend** (the row rolls back to
      what actually plays — re-pick during playback to land the
      character; a failed pick never leaves the chip at Fast
      Linear), **a paused track scrobbles after resuming**
      (scrobbler 1.7's stall state, even from right before the
      30 s rule — note the ACCEPTED tradeoff: a resume inside
      the 30 s idle-tick window loses that resumed interval),
      **a very early FIR pick survives the boot reapply** (the
      t+6 cset no longer stomps it — nor does it stomp an
      early DIGITAL FILTER pick), and on a
      **factory reset the DPLL row shows 15 / the JET row Off
      and the chip matches** (`echo 12 > $T` → `data:0xFA`-family,
      `echo 13 > $T` → `data:0xC0`). Optional adb confirmations:
      `dmesg | grep -a index:37` after a boot (one apply line),
      and reg 7 after a character apply reads shape 000
      (`data:0x2`-family). The round-3 failure-path behavior
      (a failed pick keeping the engaged character, the
      per-edge reconcile, the persistent kmemgate) needs a
      FORCED failure to observe on device — normally invisible;
      if `/data/.dpsmod/kmemgate` ever appears in the logs,
      the kernel-table route went untrusted/dirty and the
      script fallback carried the session (safe by design;
      it clears itself after the next verified repair or
      reboot-with-clean-table).

- [ ] **Suspend/resume + rate-change coherence** with settings
      applied (44.1 ↔ 48 ↔ DSD) — expected to pass (the resume burst
      re-writes the cache); the zero-build NOS-suspend/resume
      volatility test rides along.
- [ ] **The pre-flash review's deferred tiers** (§29.13, each
      verified TRUE against the source before deferral):
      the **scrobbler hardening round** (the 30 s idle-watchdog
      latency vs short tracks, the missing-at-start DB watch
      re-arm, the I/O atomicity cluster — pending append
      failure still flushes, `append_lines` partial writes,
      `unlink`/fsync failure duplicates — the `minisql` ncell
      bounds hole, the same-rowid/XOR cookie adoption gaps);
      the **init-script hardening round** (S92 migration
      atomicity + the migration-log deletion on first boot, the
      S89adb/S92 `adbon`/`adboff` ordering + the surviving USB
      watchdog, the `adbserver.sh` singleton + POSIXisms + its
      shellcheck gap, the `S93 restart` gate bypass, the
      S95/`tosd` `-d`-only mount predicate, the keymap
      card-absent internal-copy unlink, the S38 reset scope (the
      SD keymap survives; undelivered scrobbles are lost),
      `noscrobble`'s dead flag, the self-test's mode-3 ceiling
      killing the HD reel); the **tracked end-to-end 206
      builder** (`build_v13.sh` compiles the old v9 source and
      fails outright; `adb_install.sh` pushes a stale on-disk
      `.so` — build one self-contained script, deprecate the
      old ones, gate it in the audit); the **non-English row
      detection** (the `tr_count` `"Up"` label gate loses rows
      9–15 in all 11 non-English packs — needs a device-verified
      structural signature; the review's `0x4a5c00` marker is
      unverified); the **DSD-DPLL reapply** (a DPLL pick during
      DSD updates state/UI but not reg 12, and nothing
      re-applies it on the PCM return); the `filt_cur`
      picker-highlight design decision; and the `hann_sinc`
      symmetry bug in the probe-gated `apod_long` generator.
- [ ] **The A/B listening rounds** — 13_205 vs 11_205 vs stock V1.1
      (transplant fidelity) on the treble-heavy reference tracks;
      the DPLL/IIR/reg-13 rows answer the old "keeper" question
      per-listener now (§24.10).
- [X] ~~**Send the GPL request(s)** — HiBy (letter drafted, §28.2),
      optionally Cayin as the second manufacturer.~~
- [ ] **Host-agent round 2** (cheap, high value): HiBy R2 `r2.upt`
      kallsyms diff vs the X30; the full `idriver` OEM dump + hunt
      for `hbc2500`/`hbc3000` sources; hiby-modding's
      `sa_sound_switch` re-implementation to identify
      `sa2k_program`/`switch_report`; the X1000 software manual's
      audio chapters; gitee + non-GitHub code search; a trial SDK
      build with the official toolchain (§28.6).
- [ ] **Board**: settle whether any SA2000/MAX V CPLD is populated
      (re-check around the DAC / under shields, or probe the
      `JTAG_*` pins with a logging firmware) — §20.12.
- [ ] **Board/scope confirmations** (gateware divider/pad behavior
      is now validated after the CE/LSR/all-ALU/routing corrections,
      §20.10): physical board endpoint of the audio MCLK among
      `R10C1_IOB`/`R1C10_IOB`/`R2C20_OA`; physical source/frequency
      and DLLDLY phase config of `R11C11_IA`; a scope capture of the
      SPI words + MCLK **and BCLK/LRCK** pins on V1.1 vs V1.3 (the
      definitive M-256/M-IF and rPLL-in-path discriminator); rPLL
      jitter/scope behavior; board use of DSD/aux pads and reset
      mapping; crystal pair confirmation (§20.10.5).
- [X] ~~**Future features, in rough order**: custom-FIR personalities
      — **designed** (§26.4): eight kernels in
      `mod/gen_fir_personalities.py`, the userspace-push route
      chosen, spec `specs/fir_personality_spec.md`; blocked only on
      the v2 pair's validation + one adb-only probe round on it
      (which also answers the NOS-suspend/resume question); THD
      C2/C3 advanced rows (persistence caveat
      §16.9); an optional readback get for the Digital Filter (the
      reg-7 cache, same 3-instruction pattern as the DPLL get);
      cleanup of the dead cycler patches / an optional "step mode"
      (§26.1); the About rebrand (parked by owner decision).~~

## 32. Bluetooth and HiBy Connect (HiBy Link) — stack map and DAP-side failure chains

Static analysis of the V1.3 Bluetooth stack (the Bluetooth userspace
files are byte-identical in V1.1 and V1.3; V1.2 rootfs was not
extracted): `usr/sbin/bluetoothd` (BlueZ 4.101 + HiBy plugins,
md5 `2fedc68cef3bec9c4935af28310069c0`), `usr/lib/libbt-tools.so`
(bluez-tools, md5 `908fe20a9d5f0aa1f778b74bd33f2ac6`),
`usr/bin/sys_server` (BT command service, md5
`4299e08bd445233965fa7a14b6676bcf`), `usr/bin/hiby_player` (HiBy Link
server/transport and BT UI, md5 `da4e9940694f4c0c699df9455f4cc7ed`),
and the lifecycle scripts `bt_init`/`bt_enable`/`bt_disable`/
`bt_deamon`/`bt_aptx_init`. Analysis used synthetic-`.MIPS.abiflags`
copies under `/tmp/opencode/btana` (originals untouched); no DAP was
reachable from this host, so runtime consequences below are static
inferences unless marked host-tested.

### 32.1 The stack and its two HiBy Link transports

**Boot / lifecycle.** `S40bt_init` runs `bt_aptx_init` and backgrounds
`bt_init`; `bt_init` starts `dbus-daemon`, powers the CSR8811 radio
via `rfkill`, patches the CSR8811 PS key file, runs `hciattach
-s 115200 ttyS0 any 3000000`, brings `hci0` up, starts
`bluetoothd`, resets `hci0`, starts `bt-agent & bt-monitor & bt-media &`,
then executes `bt-adapter --set Powered Off` and creates
`/tmp/bt_init_ok`. `S50sys_server` starts `sys_server`; `S92_03`
starts `hiby_player`. The Bluetooth radio is therefore **powered off**
when the player initialises and remains off until `sys_server` handles
`BT:ON`.

**BlueZ configuration.** `etc/bluetooth/main.conf` enables GATT
(`EnableGatt=true`), keeps the device discoverable/pairable forever,
uses class `0x2C043C`, and disables the network/thermometer/alert/
time/proximity/storage/service/hciops/etc. plugins.
`audio.conf` enables A2DP/AVRCP/HFP/HSP (`Disable=Gateway`), SBC
source only (`MPEG12Sources=0`), and `bt_aptx_init` toggles
`APTXSources` from `/data/aptx.conf` (`aptx=off` default).

**Two custom `bluetoothd` plugins.** `plugins/hibylink_le.c`
(`hibylink_init` at `0x4ac08`) registers a GATT primary service
`0xC501` with characteristic `0x1001` (properties `0x18` =
write + notify, no read; CCCD `0x2902`). Its read callback
`0x4abd0` returns empty; its write callback `0x4aea4` forwards the
written bytes to abstract Unix socket `\0/org/bluez/hl_le`; a GIO
watch `0x4b1b0` reads from that socket (up to 20 bytes) and packs
ATT notifications `0x1b` + handle + value via `0x5eff8` and
`0x61454`. The serial proxy (`serial/proxy.c`, configuration
`/etc/bluetooth/serial.conf`) registers two RFCOMM/SDP proxies:
`[Proxy HL] UUID=00002902-0000-1000-8000-00805f9b34fb
Address=x00/org/bluez/hl_br_edr` and `[Proxy UAT]
UUID=00000000-deca-fade-deca-deafdecacaee
Address=x00/org/bluez/uat`. Incoming RFCOMM connections are
authorized through `btd_request_authorization`, then connected to the
target Unix socket and forwarded bidirectionally.

**Player side.** `bluetooth_hiby_init` (`0x465020`, called from
`lg_system_main`) always calls `hl_server_init(6)` and opens **both**
listeners regardless of the `hiby_link` setting: BR/EDR
`\0/org/bluez/hl_br_edr` (raw stream, backlog 1) and BLE
`\0/org/bluez/hl_le` (2-byte chunk header, 20-byte chunks, backlog 1).
The link layer (`link_send_msg`/`link_receive_data_slot`) checks magic
`0x5aa5aa55`, version `0x0100`, and CRC16, and fragments messages
larger than the transport payload with fragment sequence/message
id/remaining-length fields; there is **no application-level ACK or
retransmission** — the transports are expected to be reliable streams.
Service/action dispatch (`hls_service_action_call_dispatch`,
`0x6695f4`) uses packed `service<<16 | action`: `0xC500` SDP actions
include 3 = app connect handshake, 4 = app disconnect, 5/6 =
service/action enumeration; `0xC501`–`0xC506` cover device info,
media info/control/list, device config, and scan control.

**Settings defaults.** `/data/user.ini` is a `0x3dc`-byte structure:
field `0x2f` at `0x3bc` is `hiby_link` (default **0**), field `0x23`
at `0x39c` is Bluetooth on/off (default **0**), and field `0x2e` at
`0x3b8` is aptX (default 0). `lg_system_data_set(0x2f, v)` stores the
field, calls `set_hibylink_cfg(v)`, then unconditionally calls
`system_if_bluetooth_set_ble_cfg(v ? 1 : 0)` (`system("hciconfig hci0
leadv")` / `noleadv`). `set_hibylink_cfg` only changes the source
configuration (via `/dev/sa-config` ioctl) and, when disabling an
active link, sends an app disconnect notification; it does not itself
open advertising. `set_system_attribute` at boot calls
`set_hibylink_cfg(field_0x2f)` but does **not** call
`system_if_bluetooth_set_ble_cfg`.

### 32.2 Confirmed failure chains and DAP-side defects

#### A. HiBy Link is default-off and rejects the application handshake

This is the most direct cause of "HiBy Connect will not connect" after
a factory reset or out-of-box start. `hiby_link` defaults to 0, and
`hl_set_connect_stat` (`0x45f640`) checks
`lg_system_data_get(0x2f) == 1`; otherwise it returns `-1`. The
connect action runs in `hls_service_action_call_dispatch` case
`0xC500`/action 3: it locates the HLS slot, calls
`hl_svr_connected(slot+0xb, token)`, and accepts the connection only
when the callback return is `>= 0`. `hl_svr_connected` sets the active
slot `DAT_00769fc0` **before** invoking the callback, so when the
setting is off the active-slot global is updated while the dispatch
still emits a method-return error (`local_e4 = -1`). The app sees a
HiBy Link connect rejection (and may retry or disconnect the link
immediately). This is a configuration/state-machine gate, not an HCI
failure: enabling the DAP's HiBy Link switch makes connection action 3
succeed (and also performs the BLE `leadv` call described in B).

Factory reset does not repair the default: `recovery_all.sh` deletes
`/var/lib/bluetooth` (the wrong path for this BlueZ build; actual
adapter storage is `/data/lib/bluetooth`), but its `/data/*` loop also
removes the real adapter storage, `/data/user.ini`, and
`/data/bt_list.txt`, returning `hiby_link` and BT to 0.

#### B. BLE advertising enable race leaves the LE transport invisible and the accept thread stuck

The BLE server thread calls the BLE accept operation `0x66b7a0`
whenever its state is 2 (server/listening). That operation
unconditionally runs `system_if_bluetooth_set_ble_cfg(1)` — i.e.
`system("hciconfig hci0 leadv")` — *before* `accept()`, and ignores
its return value. At player startup the adapter has just been powered
off by `bt_init`, so this first `leadv` fails; the accept op then
returns to `accept()` and the BLE server thread blocks there.

The later `BT:ON` path does not reliably fix it. `system_if_bluetooth_turn_on`
(`0x487aa0`) sets event-status bit `0xb`, then calls
`bt_mgr_turn_on()` which sends `BT:ON` and blocks in
`client_send_msg_reply` waiting for `sys_server`'s reply. Meanwhile the
player message worker `0x495be0` polls on a 10 ms timer and handles
`BLUETOOTH_ON_MSG` (`0x49561c`); it reads `hiby_link` and calls
`system_if_bluetooth_set_ble_cfg(1/0)` followed by UI updates. Because
`sys_server`'s `BT:ON` handler waits for `/tmp/bt_init_ok` and then
runs `/usr/bin/bt_enable` (`bt-adapter --set Powered On`, then
`Discoverable On`) before replying, the worker's `leadv` almost always
runs **before** the adapter is powered on and fails; the result is
ignored. The boot-time `set_system_attribute` path calls only
`set_hibylink_cfg`, not `set_ble_cfg`, so a stored `hiby_link=1` does
not repair it either. When `hiby_link=0`, the worker actually issues
`noleadv`.

There is no retry: the accept thread remains blocked in `accept()` and
only invokes `leadv` again after returning from accept (or on a later
transport cycle that returns state to 2). Toggling HiBy Link off/on
while Bluetooth is already on goes through `lg_system_data_set(0x2f)`,
which calls `set_ble_cfg(1)` directly and therefore can recover
advertising; a successful connection/disconnect cycle also causes the
accept thread to re-enter state 2 and issue `leadv`. A `BT:ON` with
`hiby_link` already 1 can repeat the same race. Runtime confirmation
on the device is `hciconfig hci0` advertising flags plus a BLE scan
after each sequence, but the code ordering makes the race explicit.

#### C. The BLE GATT shim is single-client with global state and reconnect/cleanup defects

`hibylink_le` stores one global Unix fd (`DAT_000c1110`), one GIO
channel (`DAT_000c561c`), one device/attrib pair (`DAT_000c5610/14`),
and one notification-request handle (`DAT_000c5620`). This creates
several concrete failure modes:

- **First write silently dropped on connect failure.** In write
  callback `0x4aea4`, when `DAT_c1110 < 0` it creates a Unix socket and
  calls `connect("\0/org/bluez/hl_le")`. If `socket()` or `connect()`
  fails, it stores a **negative** value in `DAT_c1110` and falls
  through; the `if (DAT_c1110 >= 0)` forwarding block is then skipped
  and the callback returns 0 (success). The GATT write is acknowledged
  but never reaches the player. The next write sees the negative fd
  and attempts to reconnect.
- **Global state shared across connections.** `connect` callback
  `0x4b404` overwrites `DAT_c5610/14` whenever BlueZ reports a
  connection, without clearing an existing fd/channel. `removed`
  callback `0x4b474` clears the device/attrib pair and only calls
  `shutdown(DAT_c1110, 2)`; it does not close the fd, unref the
  channel, cancel the watch, or set the global fd to -1. The GIO watch
  `0x4b1b0` normally cleans up later on HUP/ERR, but a fast reconnect
  before that cleanup can write to the old shut-down fd (returning
  `0x80` / dropping that write), and an old watch HUP cleanup using
  the globals can close/unref the newly replaced connection's fd,
  channel, and notification state. This is a credible rapid-reconnect
  / first-write-fails-after-reconnect loop.
- **EOF is treated as a successful read.** `0x4b1b0` checks
  `read(...) >= 0` (not `> 0`) and for a 0-byte read calls
  `0x5eff8(handle, buf, 0, ...)`, producing a 3-byte empty ATT
  notification (`0x1b` + handle), then returns `TRUE` and keeps the
  watch. A peer half-close/EOF without HUP therefore creates a busy
  loop that continuously sends empty notifications. A normal full
  close/shutdown is less likely to hit this: a host Linux test of
  `poll` after `shutdown(SHUT_RDWR)` or peer `close()` reported
  `revents = 0x11` (`POLLIN|POLLHUP`), which takes the watch's
  HUP/ERR cleanup branch. The bug remains reachable on a half-close or
  unusual socket state.
- **Blocking write retries in the daemon's main loop.** The write
  callback loops on `EAGAIN`/`EINTR` with `usleep(1000)` inside
  `bluetoothd`; a slow/stuck player Unix socket can stall all BlueZ
  main-loop processing (including other link cleanup and HCI work).
  `0x4002c` has the analogous `usleep(10000)` loop in the serial
  proxy.
- **Notification gating/limits.** `0x4b1b0` caps reads at 20 bytes and
  `0x5eff8` only packs when it can fit within the 23-byte buffer, so
  packets are correctly bounded. However the notification path does
  not consult the CCCD subscription state, and `0x61454` drops a
  notification when the attrib teardown flag at `+0x34` is set or on
  allocation failure. The `+0x34` test is the attrib dead/destroyed
  flag, not a pending-request state; notifications normally queue while
  connected.

#### D. The classic RFCOMM serial proxy is single-session and cleanup-fragile

The `Proxy HL` serial proxy is the classic HiBy Link path. Its
incoming callback `0x3f4f4` refuses a new connection immediately when
`proxy+0x9c` is already non-zero (`Refusing connect ... Proxy already
in use`) and shuts down the new RFCOMM channel. Otherwise it stores
the accepted channel in `0x9c` and requests authorization; on denial,
error/timeout, or Unix/TTY/TCP connect failure, the authorization or
connect callback (`0x3f6a8` / `0x3fba0`) shuts down and unrefs the
RFCOMM channel and clears `0x9c`. `bt-agent` normally auto-approves
(the `agent_authorize`/`agent_request_confirmation` callbacks return
`"yes"`, PIN is `"0000"`, passkey is 0), so a missing/dead agent or
failed authorization makes classic HiBy Link drop immediately rather
than fall back.

Once connected, `0x3fba0` stores the target Unix channel at `0xa0` and
installs GIO watches on both channels using `0x4030c`/`0x401a0`. On
HUP/ERR the forwarder drains the source, shuts down/unrefs **both**
channels, and clears `0x9c`/`0xa0`. Edge paths are incomplete:

- read returning 0 without HUP writes 0 bytes and returns `TRUE` — the
  same EOF busy-loop hazard as the GATT path;
- a read error without HUP, or a write error (`0x4002c` returns
  negative), makes `0x401a0` return `FALSE`, which removes only the
  source GIO watch **without clearing `0x9c`/`0xa0`**. Unless the other
  watch later receives HUP/ERR and performs full cleanup, the proxy
  remains marked busy and every subsequent RFCOMM connection is
  refused (`Proxy already in use`);
- write `EAGAIN`/`EINTR` retries sleep 10 ms in the main loop.

A stale proxy channel therefore produces the classic symptom "first
RFCOMM connection works, then reconnects are immediately rejected"
until the other watch happens to clean up or `bluetoothd` is
restarted.

#### E. Auto-connect on every BT:ON can block `sys_server` and compete with HiBy Link

`sys_server`'s `BT:ON` handler (`0x405540`) waits up to 10 s for
`/tmp/bt_init_ok`; if the file is missing it replies `BT:ON:WAITINIT`
without changing state. Otherwise, when its state `DAT_00423250 == 2`,
it runs `/usr/bin/bt_deamon` and `/usr/bin/bt_enable`, sets state 1 on
success, then **always** runs `bt-device -l -p /data/bt_list.txt` and
`bt-adapter -i > /data/bt_adapter_info.txt`. It parses the adapter
address, reads `/data/lib/bluetooth/<adapter>/lastused`, finds a
matching device in `/data/bt_list.txt`, and queues an internal
`BT:CONNECT:<mac>` asynchronously via `0x4053e0` before replying
`BT:ON:OK`. The wake handler `0x44fb00` calls
`system_if_bluetooth_turn_on()` when event type is 2/subtype `0x4000`,
the backlight is open, and BT setting `0x23 == 1`; thus every wake
repeats the last-used auto-connect queueing.

The queued `BT:CONNECT` invokes `/usr/bin/bt-connect -c <mac>` through
`system()`. `bt-connect` connects profiles sequentially — A2DP
(AudioSink or AudioSource), then Headset/Gateway, then Input — and for
each profile creates a `GMainLoop` and blocks in `g_main_loop_run`
until a `PropertyChanged` callback sees `State != "connecting"`. There
is **no timeout**. If a profile never emits the expected property
change (or stays `connecting`), `bt-connect` hangs; because
`sys_server` is blocked in `system()`, all later BT commands
(`BT:LIST`, `BT:OFF`, etc.) queue up indefinitely. If the last-used
device is the phone used for HiBy Connect, the automatic A2DP/HFP/HID
connection attempt can also race with the HiBy Link session; if it is
another device, the blocked server still makes the player's BT UI and
pair-list updates appear frozen and can cause repeated wake-driven
reconnect attempts. `bt-connect` does not itself handle SPP/RFCOMM;
classic HiBy Link reaches the player only through the BlueZ serial
proxy.

The scripts also mask errors: `bt_enable` has no explicit `exit` and
its status is only the last command (`bt-adapter --set Discoverable
On`); `bt_disable`'s status is only `Discoverable Off`/`Powered Off`,
so a failure of `Powered On` or `Powered Off` can be hidden or
misreported depending on the other command's result.

#### F. Player discards `BT:ON`/`BT:OFF` replies, so UI state can diverge from the adapter

`system_if_bluetooth_turn_on`/`_off` call `bt_mgr_turn_on`/`_off`,
which use `client_send_msg_reply`. That function sends the command and
blocks in `recv()` for a reply, but discards the reply contents and
always returns 0; on a client-open failure it even calls `close(-2)`.
Consequently the player treats `BT:ON:WAITINIT`, `BT:ON:FAIL`, and
`BT:ON:OK` identically. The caller still triggers the
`BLUETOOTH_ON_MSG` side effects (including `set_ble_cfg`, as above)
and the UI can show Bluetooth/HiBy Link as active while the adapter
never came up. A later user toggle is then the only retry. The
`BLUETOOTH_ON_MSG` worker runs concurrently with the blocked
`client_send_msg_reply` call, so it can also observe an event before
`sys_server`'s `bt_enable` has finished.

### 32.3 Secondary observations and corrected non-findings

- **`BT:OFF` has no state bug (corrected).** The write at
  `0x4050b4` (`sw v0,0x3250(s1)`) is in the branch delay slot of
  `beqz s0,0x405054` at `0x4050b0`; MIPS executes delay slots
  unconditionally, so state 2 is stored on both success and failure.
  Only the reply/return value differs (`BT:OFF:OK` vs `BT:OFF:FAIL`).
- **`FUN_00061454`'s `+0x34` check is the attrib dead/destroyed flag**
  (set during teardown/timeout), not a pending-request state.
  Notifications are queued normally while an attrib is alive and only
  silently dropped if the attrib is dead or allocation fails.
- **Malformed-link-frame UAF path.** `link_receive_data_slot` frees the
  data slot and returns `-1` when magic/version/CRC fails, but the
  transport receive thread at `0x66e0e8` ignores the return value and
  continues using the slot pointer (`0x6c(s0)` etc.). A corrupted or
  crafted HiBy Link frame is therefore a potential dangling-pointer /
  crash path (not confirmed on device; normal BLE/RFCOMM links make
  corruption unlikely unless the app itself sends a bad frame).
- **`bt-media` is not a disconnect trigger.** It registers a BlueZ
  MediaPlayer and accepts media-control/track-update commands on
  `/var/run/bt_media_server`; it does not initiate RFCOMM/BLE link
  teardown. Its accept loop exits on an `accept()` error and leaks an
  accepted fd when `recv()` returns `<= 0`, but this is a stub/UI
  wiring issue rather than a cause of HiBy Connect disconnects.
- **`bt-monitor` / `bluetooth_change_msg_deal` feedback.** The player
  handles `BT:CHANGE %s HID/AudioSource/AudioSink %s` events in
  `bluetooth_change_msg_deal` (`0x494200`), refreshes lists, and can
  synchronously call `system_if_bluetooth_pair_status_imm` /
  `system_if_bluetooth_pair_status` (`BT:LIST`). When `sys_server` is
  blocked in auto-connect or `bt_enable`, this worker can block too,
  freezing subsequent BT UI messages; it does not itself close HiBy
  Link transports.
- **Factory reset storage path.** The actual BlueZ storage is
  `/data/lib/bluetooth`; `recovery_all.sh` deletes `/var/lib/bluetooth`
  (wrong path) and relies on its `/data/*` wipe to clear the real
  storage. A reset therefore clears pairing and resets `hiby_link` to
  off, which makes the default-off handshake rejection (A) reappear.

### 32.4 Operator diagnostics and workaround matrix (static recommendations)

| Symptom | Most likely chain | What to check / workaround |
|---|---|---|
| HiBy Connect cannot connect / app reports connect rejected | A (default-off gate) | Enable **HiBy Link** in the DAP settings; with the setting off, action 3 is rejected by `hl_set_connect_stat` even though the listening servers exist. |
| HiBy Connect cannot discover the DAP over BLE, or only classic connects | B (advertising race) | Power Bluetooth on, wait for `BT:ON` completion, then toggle HiBy Link off/on (or reconnect once) to issue a valid `hciconfig hci0 leadv`. Check the advertising flags with `hciconfig hci0` on the device. |
| BLE connects but first write disappears / notifications fail after a fast reconnect | C (single global GATT state, first-write drop, removed/HUP cleanup race) | Avoid rapid disconnect/reconnect; retry after a short pause; if state is stuck, restart `bluetoothd` (or reboot). Check the `222--hl_write_cb`, `unix socket inited`, `forward_data` logs. |
| Classic RFCOMM connects then drops immediately, or second connection is refused with "Proxy already in use" | D (single-session proxy, auth or cleanup failure) | Verify `bt-agent` is alive and BlueZ authorization succeeds; verify the player's `\0/org/bluez/hl_br_edr` listener is alive; restart `bluetoothd` to clear a stale `0x9c` proxy channel. Avoid rapid retries. |
| DAP UI says Bluetooth on but commands hang, pair list stale, repeated reconnects on every wake | E/F (auto-connect blocking and discarded replies) | If a paired last-used device is off/unresponsive, `bt-connect -c` may hang in `g_main_loop_run`; clear/retire that last-used entry or unpair it as a test, avoid repeated wake/BT:ON cycles, and treat `BT:ON:WAITINIT`/`FAIL` as a failure (the player does not). |
| Intermittent drops during a HiBy Link session with no obvious phone-side cause | A–D together; check whether HiBy Link is toggled off, whether BLE advertising was lost, or whether the phone is also being auto-connected for A2DP/HFP | Record which transport (BLE vs classic RFCOMM) the phone uses, whether the app reconnects immediately, and whether `hciconfig hci0` shows advertising; toggle HiBy Link after BT is up and compare with/without auto-connect (last-used device). |

### 32.5 What is not yet proven

Everything above is static code analysis plus one host `poll()` test
for Linux `POLLIN|POLLHUP` semantics. On-device confirmation still
needs (a) an HCI/log capture of `hciconfig hci0` advertising state across
`BT:ON`/HiBy Link toggle/reconnect sequences, (b) a BlueZ/player debug
trace for `unix socket connect failed` / `write: client disconnect` /
`Proxy already in use`, and (c) a paired-phone capture distinguishing
BLE from classic RFCOMM and tying each disconnect to the matching
process log. No files other than this report were modified.

---

## 33. WS2 pre-work gate — the kernel-FIR-ABI decode notes (loader addressing + driver lock audit)

The refactor's §5 pre-work gate for build 207's
kernel-ABI workstream ("FIR_KTXN") demanded two reverse-engineering
notes before that workstream commits to a design: whether the FIR
table pointer in the loader can be repointed cheaply, and what
locking (if any) serializes the kernel-side I2C register path.
Both questions are now answered at instruction level — on the
**shipped 205 pair** (`UIMAGE_13_205.BIN`/`UIMAGE_11_205.BIN`,
byte-identical to the flashed 206r4 kernels per the audit ledger),
with every address below verified by rizin AND the REA/Ghidra MIPS
decompiler lane.

### 33.1 Method — REA on the raw kernel images

The raw uImage payload loads at `0x80010000` and is not an ELF, so
it cannot enter REA's Ghidra lane directly. Minimal wrapper
(`/tmp/opencode/wrap_vmlinux_elf.py`, untracked — promote to
`scripts/` if this flow recurs): a one-`PT_LOAD` ELF32 LE ET_EXEC
mapping the image at file offset `0x1000` → `0x80010000`, then the
existing `scripts/add-mips-abiflags.py` (`--fp-abi 3 --cpr1-size 0`;
the kernel has no FP code). **One trap worth recording: REA's Ghidra
MIPS lane requires an explicit o32 declaration when an abiflags
record is present** — `e_flags` must carry `EF_MIPS_ABI_O32`
(`0x1000`); with only `EF_MIPS_ARCH_32R2` it rejects the target as
a "mixed declaration". Final `e_flags = 0x70001000`. With that, REA
decompiles the kernel freely; rizin (`-m 0x80010000`) remains the
cross-check for raw instruction words.

### 33.2 Note 1 — the FIR table pointers are in-body literals: repointing is a four-word patch

`Audio_Filter_stage1` (`0x8034bfa4`, §16.10) composes the stage-1
table base `0x8041d5a4` **inside its own body** — no register
indirection, no pointer table, no way for the address to vary at
runtime:

```
0x8034bfe8: lui   s4, 0x8042          ; \
0x8034bfa4 body                        ;  s4 = 0x8041D5A4 (stage-1 table)
0x8034bff4: addiu s4, s4, -0x2a5c      ; /
```

and `Audio_Filter_stage2` (`0x8034c0f8`) does the same for the
stage-2 table `0x8041d7b8`:

```
0x8034c13c: lui   s4, 0x8042          ; \
0x8034c148: addiu s4, s4, -0x2848     ; / s4 = 0x8041D7B8
```

The load loop then walks `s4[i]` directly (per word: reg 32 ← i,
regs 33–36 ← LSB-first bytes, reg 37 ← `0x02` pulse; stage-1 ends
with reg 37 ← `0x04` = the `FIR_EN` engage; stage-2 indices are
offset by `−0x80`), calling `i2c_smbus_write_i2c_block_data`
(`0x802e50cc`) with the codec i2c client from the driver global at
`0x8058b564`. The `Audio_FIR_Init` trampoline (`0x8034c250`) is
`{ stage1(); tail-jump stage2(); }`, called only by the mod's cave
(`0x803d5c04` in the 13 kernel).

**Consequence: repointing either stage at a kernel-owned staging
buffer is rewriting two immediate fields — four instruction words
total for both stages, each anchored by a verify-every-word patcher
descriptor. No code cave is needed for the preferred staging-buffer
design.** If the loaders are repointed, the stock rodata tables are
never written at all, which deletes — at the design level, not by
compensation — the `/dev/mem` identity preflight, the dirty-table
gate (`kmemgate`), the unity-pulse restore, and the userspace
"which table is live" blindness that motivated the kernel ABI's
`table_crc` status field in the first place.

**The structural bonus: both shipped kernels share ONE codec-driver
layout.** A full binary diff of the two 205 kernels shows the
entire codec-driver code region is byte-identical except a single
instruction — the MERGE-cave jump at `0x8034b704` (13 → cave at
`0x803d5c74`; 11 → `0x803d5e80`, displaced by C1's relocated
`set_samplerate`, which ends at exactly `0x803d5e80`). The stage-1/
stage-2 tables, loaders, trampoline, `es9038_test`, and every
function in §16.10 sit at the same addresses in both kernels. The
remaining 13↔11 deltas are all C1 clock-chain artifacts: the
transplanted `spi_write`/`set_samplerate` cluster
(`0x803530e8`+`0x80353xxx`, `0x803d5d34..0x803d5e80`), the four
`hbc3000_program_ram` expected-tag immediates (`0x80353270/78`,
`0x803533d4/e0`: `0xa6,0x6c` → `0x1c,0x8e`, §25.3), the redirected
`set_samplerate` call site (the `jal` at `0x80356088` inside
`sa_spdif_snd_hw_params`: `0x80353a28` → `0x803d5d34`, §25.3), the
FPGA image + program_ram tag (`0x804eee90`+44 KB), the hosted-C1
data in the dead rate-table region (`0x8041e271`+), and one cave
pointer at `0x8041d994` (`0x803d5d50` vs `0x803d5ee8`). The §16.10
"V1.1 heads shift ~−0x640" column applies only to the vendor V1.1
kernel — no shipped pair has ever contained that driver.
**FIR_KTXN is a single-layout patch group; the "both kernel
variants" validation burden is the known per-variant cave
addresses only.**

**Staging-buffer homes (stage-1 512 B + stage-2 64 B + status
word = 580 B):** NOT the zero gap `0x803d5b9c..0x803d6000` — it is
fully subscribed in both kernels (the mod's own cave/delay/scratch,
the §29.3 settings fragments, and in the 11 kernel C1's
`set_samplerate` plus the displaced MERGE cave). And NOT the dead
rate-table region, despite §27.3's earlier arithmetic: the region
`0x8041e26c..0x8041e4e4` is 632 B gross, but it is **not wholly
dead** — the live string `hbc2500_set_spdif_mode` starts at
`0x8041e4cc` (24 aligned bytes through `0x8041e4e3`), trimming the
dead tables-B..G span to `0x8041e26c..0x8041e4cc` = 608 B; and in
the 11 kernel C1 hosts 398 B there (`T16` 192 B + `T9` 108 B +
three strings 98 B, `0x8041e26c..0x8041e3fa` per `build_c1_upt.py`),
leaving only 210 B. The 580 B block therefore **does not fit on the
11 kernel, and only barely fits on the 13 kernel** (608 B, live
string excluded). The recommended homes are §27.3's four
proven-clean gaps — `0x80410274` (664 B, fits the whole block) or
`0x803e0430`/`0x803ff934` (1,020 B each) / `0x803e0dc8` (872 B),
or splitting stage-1/stage-2/status across two gaps; all four gaps
are verified byte-identical and zero-filled in both kernels.
**Footprint caveat: the block is 580 B only for the raw words — the
final object also carries the synthesized `struct mutex`, alignment
padding, and the ABI status fields; against the 664 B gap that still
leaves ~84 B of slack on this 32-bit kernel, but the prototype must
assert the complete object footprint and alignment fits the chosen
gap rather than assuming it.** The
C1 builder's `HOST`-range guard is the per-variant reservation
precedent to extend to the chosen gap. §27.3's caveat applies: each
region is proven to the static standard only — device-confirm at
first use, and **confirm in the prototype that the chosen
rodata-class region is writable under the kernel's own mapping**
(the `/dev/mem` route proves physical-page writes work, but a
kernel-side store through the KSEG0 mapping has never been
exercised on device — these builds appear not to write-protect
rodata, which is exactly what needs confirming before the mutex
and staging state live there).

### 33.3 Note 2 — the driver lock audit: no driver locks on the register paths; serialization lives in the ALSA core and per-message in the i2c core

Sweep + per-path decompile of the whole codec-driver cluster:

1. **The codec driver takes no locks on its register paths.** An
   instruction sweep of the codec-driver cluster
   `0x8034b000..0x8034d100` (the §16.10 functions plus the `jz_pcm`
   DAI ops from `0x8034d080`), verified clean out to `0x80356ad0`
   through the machine/FPGA audio code, finds **zero direct calls to
   any lock primitive** (`mutex_lock 0x803cf4ec`, `mutex_unlock
   0x803cf300`, `down 0x8005cc60`, spinlocks) on the ES9038 register
   paths. (The wider `0x8034b000..0x8035d000` span does contain
   12 `mutex_lock`/`mutex_unlock` calls — at
   `0x803576a8..0x80359e9c` — but every one sits inside the
   unrelated socket/net cluster: `tsock_ioctl 0x80357548`,
   `Tbrioctl_set 0x8035830c`, `tproto_seq_* 0x80359e88`.) The
   cluster's full call set is broader than the register paths, of
   course — `snd_soc_register_codec`, `snd_soc_cache_read/write/
   sync`, `snd_soc_info_volsw`, `sysfs_create_file`,
   `platform_driver_register`, `memset`/`kmalloc`/`__udelay` all
   appear — and one of those subsystems **does** hold a lock
   transitively: `snd_soc_cache_read` (`0x803461f0`) and
   `snd_soc_cache_write` (`0x80346354`) each take a codec cache
   mutex (`codec+0x98`) around their cache-callback dispatch. That
   path is **verified inert for this codec, so FIR_KTXN does not
   need to fence it** — but it must be recorded, not implied:
   - `snd_soc_cache_init` (`0x80346164`) unconditionally installs
     the **flat** cache ops (table `0x8041d440`), so `cache_ops`
     is non-NULL for every codec in this kernel.
   - The es9038 `snd_soc_codec_driver` (at `0x804ee568`, located
     via `es9038_pro_i2c_probe`'s `snd_soc_register_codec` call at
     `0x8034b488`) has **`reg_cache_size = 0`** (offset `+0x48`,
     zero in the image) — so `flat_cache_sync`'s loop
     (`for i < driver->reg_cache_size`) never executes, and
     `es9038_pro_resume` (`0x8034bbb4`), whose entire body is
     `{ snd_soc_cache_sync(); return 0; }`, **never writes the
     chip through it**.
   - The one route that could still reach the chip via the cache
     subsystem — `snd_soc_write` → `codec->hw_write` (the driver's
     `hw_write` @`0x8034b130`: cache bookkeeping, then
     `regmap_write(codec->control_data, …)`) — has **zero
     callers** in the cluster, and the kcontrol array
     (`0x8041d824`, stride 0x38) uses **hand-rolled put/get
     callbacks exclusively** (`left_vol_put`, `right_vol_put`,
     `es9038_pro_digital_filter_put`, …; the shared core callback
     present is only `snd_soc_info_volsw`, which never touches
     the chip). No generic `snd_soc_put_volsw` exists for this
     codec. (One control's `get` lives in the dpsmod cave —
     `0x803d5d50` in 13 / `0x803d5ee8` in 11, the NOS marker.)
   Every direct write path — `es9038_pro_i2c_write`
   (`0x8034b78c`: cache byte at `0x804ee434[reg*2]` → smbus write,
   gated by the `0x804ee4f0` flag), `set_es9038_test` (`0x8034b51c`),
   the resume burst, the loaders — is unserialized at driver level.

2. **The i2c core serializes per message only.** Every path funnels
   through `i2c_smbus_*` → `i2c_transfer`, which takes the adapter
   bus lock (an rt_mutex) for one message and releases it. A single
   register write is atomic; every multi-write sequence — a loader
   loop, the resume burst, the cave's mute→settle→write→restore — can
   be interleaved by any other thread between messages.

3. **The ALSA control path serializes mixer puts with each other —
   including the cave.** `snd_ctl_elem_write` (static,
   `0x80313f70`, reached from `snd_ctl_ioctl 0x80314a24` on
   `SNDRV_CTL_IOCTL_ELEM_WRITE`) does:
   `mutex_lock(card+0x214)` → `down_read(card+0x17c)` →
   `snd_ctl_find_id` → **`kctl->put()` — called while both are
   held** → `up_read` → `mutex_unlock`. So every `amixer cset` is
   mutually serialized, and the Digital Filter `.put` (which the
   mod's filter-put detour routes into the NOS cave, and the cave's
   `FIR_LOAD` into the loaders) runs under the card control mutex
   **including its ~400 ms mute/settle windows** — stock precedent
   for sleeping under that mutex; a concurrent amixer simply blocks
   for the duration (observed on device as the pick latency).

4. **The unlocked interleavers** — the ones a new sysfs FIR node
   must fence, since it will sit outside every lock above:
   - `set_es9038_test` raw writes/reads: no lock, no gate; they
     interleave anywhere (the read path is deliberately unlocked —
     that is why the userspace dmesg verify works during playback).
     The mod already owns a one-instruction seam here
     (`0x8034b704`, the MERGE-cave jump) — the precedent for
     bounded interception.
   - The machine-driver cache choreography: `resume_es9038_pro_status`
     (`0x8034c4cc`) has exactly one direct caller —
     `es9038pro_initial+0x10` (`0x80355b54`), machine-driver init
     (boot-time) — but the `0x804ee4f0` cache-gate flag is toggled
     at four machine-driver sites, including runtime output re-puts
     (§16.1): while the flag is clear, `es9038_pro_i2c_write` is a
     silent no-op, and the re-enable re-flushes cache regs 1..23 —
     including the volume regs 16..23 and reg 7 — to the chip. A
     gate, not a lock: it never blocks, and it does not fence raw
     writers.
   - The reg-7/reg-13 cache RMWs (`es9038_pro_set_mute` body
     `0x8034c2f8`: load → and/or → store on the cached byte, then
     `es9038_pro_i2c_write(7)`) — an unlocked read-modify-write on
     driver state; on this non-SMP kernel the race window is only
     preemption, but it exists, and two overlapping RMWs lose an
     update.

**Design constraints this imposes on FIR_KTXN** (the workstream
step-0 deliverable; details belong to the §5 design):

- A sysfs `fir_apply` handler is outside every lock. It must
  **create** serialization. Candidate: a driver mutex synthesized in
  proven-dead data space (§33.2 homes; a mutex needs non-zero
  initial content — the patcher writes the initialized image), taken
  by `fir_apply`, by the existing `.put` choke points (they are
  already serialized with each other by the card mutex, but not with
  a sysfs apply), by `set_es9038_test`'s write path (extend the
  existing seam), and by the four machine-driver gate sites. Each is
  a bounded, anchored hunk — the same class the mod already ships.
- The elegant-looking alternative — hold the i2c adapter bus lock
  for the whole apply transaction — **deadlocks** if the apply reuses
  the loaders: they call `i2c_smbus_write_i2c_block_data` →
  `i2c_transfer`, which re-takes the same rt_mutex (non-recursive).
  It is only usable if the apply drives `__i2c_transfer`-level
  internals directly — a bigger rewrite than the mutex route.
- Sleeping under the new mutex for the mute/settle delays is
  consistent with stock behavior (the cave already sleeps ~400 ms
  under the card control mutex). The hazard to avoid is holding it
  across the runtime output re-put gate windows without fencing
  them: a cache re-flush mid-apply would stomp the mute and the
  reg-7 shape bits — the exact interleaving the userspace route's
  discipline currently prevents by doing everything inside one put.
- **Lock ordering must be fixed up front: card control mutex → new
  driver mutex, never the reverse.** The `.put` choke points take
  the card mutex first (by the ALSA core) and then the driver
  mutex; the sysfs apply takes only the driver mutex. Deadlock is
  impossible as long as nothing acquires the card control mutex
  while holding the driver mutex — a rule the FIR_KTXN hunks must
  state and the harness's ABI backend model must encode.
- **The mutex and staging state live in rodata-class dead regions**
  (§33.2 homes). The `/dev/mem` route proves the physical pages are
  writable, but a kernel-side store through the KSEG0 mapping is
  unproven on device — the patch prototype's first milestone must
  confirm it (these builds appear not to write-protect rodata, but
  "appear" is not a shipping basis).

### 33.4 What this changes in the 207 plan

The §5 pre-work gate is answered and the workstream is
design-ready: the loader repoint is a bounded 4-word patch on a
single driver layout shared by both shipped kernels, the staging
buffer has identified homes (the §27.3 proven-clean gaps — the dead
rate-table region is too small on the 11 kernel, §33.2's corrected
arithmetic), and the lock analysis yields a concrete, bounded hunk
set for transaction serialization plus a fixed lock-ordering rule
(card mutex → driver mutex). The remaining kernel risk is no
longer "unknown RE feasibility" — it is ordinary patch engineering
plus the already-acknowledged cost of surrendering the
byte-identical-to-205 kernel guarantee (one dedicated on-device
validation session on both clock variants). The `fir_status`
readback replaces `dmesg` verification exactly as §5 specifies; the
`table_crc`/identity field becomes cheap kernel state rather than a
userspace inference. The refactor's §5/§15 working notes are updated
accordingly (open decision 1 — sysfs vs ioctl — is unblocked: the
audit found nothing favoring ioctl; sysfs remains the proposal).


### 33.5 Step-3 driver RE (2026-12-22): the fence sites, the gate
semantics, and the assembled kernel ABI

The §5 step-3 disassembly pass over the stock V1.3 kernel
(`/tmp/opencode/kp/stock.vmlinux`, rizin) — every address below is
verified stock evidence; the emitted hunks live in
`patch_kernel_v13.py` (`fir_ktxn_declare_step3`, group `FIR_KTXN`,
default_off — the full/shipped build stays byte-identical, proven).

**1. The probe's sysfs call sites and the attribute layout.**
`es9038_pro_i2c_probe` (`0x8034b43c`) calls `sysfs_create_file`
(`0x801231d0`) TWICE — `0x8034b4d4` (attrs[0] = `debug`) and
`0x8034b4f0` (attrs[1] = `es9038_test`), both on the same kobject
(a0 = client-derived, the same for both calls). The stock
`device_attribute` table at `0x804ee670` proves the struct layout:
16-B entries `{char *name; u16 mode; pad; show; store}` with the
HANDLER at +0xc (the stock entries carry `debug_put 0x8034c628` /
`set_es9038_test 0x8034b51c` as store, no show; mode `0x80`). The
FIR_KTXN probe hook retargets the FIRST call: it runs
`__mutex_init(0x8005a120)` on the synthesized driver mutex, creates
`fir_apply` (mode `0x80`, store → the cave handler) and `fir_status`
(mode `0x124`, show → the cave handler) on the same kobject, then
performs the stock call unchanged and returns its result. The nodes
therefore land in the same sysfs directory as `es9038_test`
(`/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/`).

**2. The two fence-able register funnels are single-exit.**
`es9038_pro_i2c_write` (`0x8034b78c`) — the cached-write helper
every `.put` funnels through (16 call sites verified:
set_volume_right/left, digital_filter_put, set_mute, input_sel,
resume, pcm_dsd_fmt, the bandwidth/c2/c3 puts, Audio_FIR_Filter_Switch,
i2c_remove) — and `set_es9038_test` (`0x8034b51c`) each have exactly
ONE `jr ra` (at `0x8034b828` / `0x8034b784`), and no external branch
targets any of the four patched words (all external control into
i2c_write is calls to its entry; the two branch hits INSIDE
snd_output_put are ordinary jumps onto the gate-setter jal words).
Entry/exit fences are therefore two words per function: the entry
word → `j wrapper` (the wrapper re-locks, replays the stock instr0 —
and instr1 where mutex_lock clobbers the register it defined, the
`move v1,zero` case — and resumes at +8; the delay slot running the
stock instr1 early is safe in both cases: a sp-alloc for i2c_write, a
register move for set_es9038_test), the exit `jr ra` → the shared
unlock stub (the delay-slot sp-restore runs first, ra still the
caller's).

**3. The cache-gate flag: never a lock — a checked precondition.**
The flag (`0x804ee4f0`, reached as `lw/sw -0x1b10(0x804f0000)` —
never composed by lui+addiu, which is why absolute-composition scans
miss it) means: 1 = writes/reads flow, 0 = `es9038_pro_i2c_write`
silently no-ops (and `es9038_pro_i2c_read 0x8034bd84` returns 0).
It is written ONLY by `set_es9038_pro_operateable` (`0x8034c26c`, a
3-instruction tail-stub) whose ONLY callers are FOUR `jal` sites:
`snd_probe`'s error path (`0x8035531c`, locks and never returns),
`es9038pro_initial` (`0x80355b4c`, unlocks + resume), and TWO
`snd_output_put` sites (`0x80355c48`, `0x80355ebc`). The
output-switch choreography clears the gate, switches outputs
(hbc2500 calls, mutes, msleeps incl. a 1500 ms window), and the
output-0 path RETURNS with the gate still CLEAR — the
`set(0)`/`set(1)` pairing is NOT lexical, so holding the driver mutex
from clear to set would deadlock on the first spdif switch. The
shipped design instead: `fir_store` reads the gate ONCE under the
driver mutex and returns `-EBUSY` while an output-switch
choreography owns it (userspace retries per the §5 budget), and the
four setter calls retarget to a stub that takes the mutex around the
flag write — a clear can never land mid-transaction. The gate reads
in `i2c_write`/`i2c_read` stay stock.

**4. The loaders and the vendor FIR switch.**
`Audio_FIR_Init` (`0x8034c250`) = stage1 + stage2 tail chain; the
loaders call the RAW helper `i2c_smbus_write_i2c_block_data`
(`0x802e50cc`, signature `(client, reg, len=1, buf)` — the client
pointer word is `0x8058b564`) directly, NOT the gated i2c_write: the
FIR_KTXN store handler can call them under the driver mutex with
zero recursion. `Audio_FIR_Filter_Switch` (`0x8034bee8`, the only
runtime caller surface = `es9038_pro_fir_filter_put 0x8034bf84`
`jal` + the function-pointer table at `0x8042f5c8..0x8042f5d8`):
arg≠0 = ENGAGE (`cache[7].val &= 0x1f`, reg 37 ← `0x05`), arg==0 =
DISENGAGE (`cache[7].val = (v & 0x1d) | 0x42`, reg 37 ← `0x00`); its
stock body writes reg 7 through the GATED i2c_write and reg 37 raw.
The fir-put fence therefore INLINES the switch semantics with the
raw helper (the stock debug print dropped) — one lock, zero
recursion. The FIR_KTXN store handler mirrors the same arm.

**5. The volume layout (the mute/restore source).** The cache
entries are 8 B with the value at +4 (`0x804ee430 + reg*8 + 4`;
confirmed against set_volume_right writing regs 17/19/21/23 at
offsets 0x8c/0x9c/0xac/0xbc and set_volume_left 16/18/20/22 at
0x84/0x94/0xa4/0xb4). The store handler mutes regs 16–23 RAW with
`0xFF` (the stock mute constant, from digital_filter_put's
`set_volume_right(0xff)`), saving every cache value first, and
restores from the save area — the driver cache is never muted, so
`resume_es9038_pro_status`'s re-flush stays coherent.

**6. The assembled ABI (the emitted footprint, battery- and
audit-gated).** State block `0x803e0430` (1020 B): the mutex image
(owner/wait_lock zero, wait_list self-linked — valid even before the
probe hook's `__mutex_init`, so no boot-order dependency), the nine
status words (`abi=1` at rest, the rest zero), the volume save area,
the two attr structs, the names + the eight show format strings, and
the kernel's OWN copies of the stock tables (the REVERT source —
REVERT re-uploads stock + disengages; no userspace payload needed).
Code: the store handler `0x803ff934` (255 instrs, exactly the 1020-B
budget), the show + probe hook + wrappers `0x803e0dc8` (872 B), the
shared unlock stub + the gated setter at the state blob's tail
(`+0x350`, 172 B free). The store validates the WHOLE 600-B record
(magic `lui 0x4446`+`addiu 0x4952` — the 16-bit-li truncation class
caught in review, battery-pinned — abi|flags compared as the two
exact legal words `0x00010001`/`0x00020001`, word counts,
personality_id 1..6/0, the running bitwise crc32 over
stage1||stage2): refusal fails the WRITE (nothing ran); the
transaction's verdict is `fir_status` only — including a LIVE reg-37
read-back (`es9038_pro_i2c_read`) so `reg37=` reports the chip, not
the intent: a contradicting read-back zeroes the active claim and
records `-EIO`, an unreadable one degrades `last_error` while
reporting the commanded value. The show handler emits the eight
documented keys under the mutex. The record carries
`personality_id` (userspace names the table; the kernel cannot
identify a table by image) — `sizeof` pinned at 600 by a
`_Static_assert` in the shared `dpsmod_fir_abi.h`.

**7. Residuals (documented, the stock/legacy class).** The reg-7/13
cache RMW preemption windows and `es9038_test`'s raw reads remain
unfenced — the same exposure the shipped userspace route carries
(the kernel-ABI path removes the mod's own debug-node applies and
dmesg parsing); the non-SMP kernel's race window is preemption only.
Device milestones (§5): the §27.3-gap writability under the kernel's
own KSEG0 mapping (the one shared open question for the state, code
and staging homes), boot/audio/revert, and the concurrency matrix.
The 11-kernel/C1 variant needs its own V1.1 address table (the
driver cluster moves, e.g. i2c_write `0x8034b714`) before its audit
leg.  Everything above is host-proven: the wall's synthetic step-3
battery decodes the emitted fence/attr/constant evidence, and the
firmware audit's E3 runs the same proofs against the real stock
kernel (both red-proven: the li-truncation, the attr-shift and the
fence-target sabotages each fail exactly their checks).

### 33.6 WS6 keymap probe (2026-12-22): uinput IS present — the keymapd route is open

The plan's §9.4 decision note required a target probe before the
keymap workstream. The preliminary host read ("no uinput in
kallsyms") was WRONG — a case-insensitive grep count was misread as
a match count. Re-proven with the actual symbol list:

**1. The kernel has uinput built in.** `dps-l2/mod/V1.3_kallsyms.txt`
carries **18 `uinput_*` symbols** (`uinput_poll 0x802dd9c0` …
`uinput_write 0x802dea68`, and `uinput_init 0x805167dc` — an
initcall, i.e. `CONFIG_UINPUT=y` in the built-in image). The
rootfs has **zero `.ko` files** — everything is built in, so
`uinput_init` runs at every boot and `/dev/uinput` is created by
`mdev -s` (`S10mdev`; no `mdev.conf` rule matches uinput, so the
node gets mdev's default `root:root 660` — fine for the
root-run daemon; `/dev/input/event*` shows the same mechanism at
work through the `32:event[0-9]+` rule).

**2. The player's input-device scan is RE-recovered and is
daemon-friendly** (REA/Ghidra on the V1.3 `hiby_player` analysis
copy, function `FUN_004852e0` @ `0x4852e0`; the string "gpio-keys"
is at `0x687a9c`, referenced at `0x4855e0`/`0x485688` inside it):

- `opendir("/dev/input")`, then for every `readdir64` entry with
  `strncmp(name, "event", 5) == 0`: `openat64(dirfd, name, O_RDONLY)`.
- A capability filter: `ioctl(fd, 0x40044520, buf)` —
  `EVIOCGBIT(0, 4)`, the event-type bitmap — and `bitmap & 6 == 0`
  → `close` + skip. Mask 6 = bits 1|2, i.e. the device must emit
  `EV_KEY` **or** `EV_REL` (either one); pure-`EV_SYN`/other
  devices are dropped.
- `ioctl(fd, 0x41004506, buf)` — `EVIOCGNAME(256)` — then a
  per-name dispatch:
  - `gpio-keys`, `ft5x0x_ts`, `adc_key` → the shared handler
    `FUN_004851a0` (the button path);
  - `sa-ring-keys` → `LAB_00485f60`;
  - anything else → the `LAB_00485240` stub.
- **Every** qualifying device is registered (loop bound: 10
  devices): fd into a table at `ctx + (count+0xc)*8`, a 0x4c-byte
  per-device record with the handler pointer at `+0xb0`, the
  context backpointer at `+0xb4`, and the path string at `+0xb8`.

The scan does **not** stop at the first `gpio-keys`. A uinput
virtual device **named `gpio-keys`** is therefore a first-class
registrant: the player opens both, dispatches both to the same
button handler, and with the real device held under `EVIOCGRAB`
exactly one of the two delivers events. No player patching, no
name games.

**3. The boot order is already right.** `rcS` runs `/etc/init.d/S??*`
lexically; `S92_00_dpsmod` sorts **before**
`S92_03_start_music_player` (which launches `hiby_player.sh` in
the background). A daemon started from our existing script slot
therefore holds the grab before the player's scan runs.

**4. Crash semantics are the fallback, for free.** `EVIOCGRAB`
silences all *other* open fds while held and is released
automatically when the grabbing fd closes. The player opens the
real `gpio-keys` at startup even while grabbed (the open succeeds;
reads just deliver nothing). If the daemon dies, the grab
auto-releases and the player's already-open fd resumes delivering
**stock** codes — buttons keep working (in the stock layout)
without any recovery code. Losing remapping is the failure
surface, not losing input.

**Design consequences** (the §9.4 decision note in the plan is
written on this evidence): the daemon must name its virtual device
`gpio-keys`, set the `EV_KEY` evbit (that alone passes the filter),
register the six key codes it may emit, use the legacy
`uinput_user_dev` + `UI_DEV_CREATE` API (the kernel is old enough
that the new `UI_DEV_SETUP` route is not assumed), and create the
virtual device BEFORE grabbing the real one, so a failure anywhere
up to the grab leaves the stock pipeline untouched. The shipped
read() hook (`keymap.inc`) must not double-translate the virtual
device's already-translated events when both paths are live — the
daemon/fallback interplay is a flock-marker seam, landing behind a
207 seam with the daemon (below).

### 33.7 WS6 player RE (2026-12-23): on_create's listview wiring — the structural play-settings identity + the profile fingerprint

**1. `on_create` recovered** (REA/Ghidra on the V1.3 `hiby_player`
analysis copy, `UndefinedFunction_004a7020` @ `0x4a7020`): the
play-settings screen builds three `lg_list_create(count, 0x208)`
objects (counts 9, 12, 10 → screen+0x124/+0x128/+0x12c), then a
class-5 listview (screen+0x120) and wires it:

```c
*(lv + 0x94)(lv, *(screen + 0x124));   /* set_data_list: adapter lands at lv+0x68 */
*(lv + 0x98) = *(GOT slot @in_t9+0x2c422c) + 0x5c00;   /* = 0x4a5c00 */
```

The word stored into the listview's **`+0x98` slot is `0x4a5c00`** —
the row-create dispatcher (`0x4a5c00`, `lui gp,0x2d` prologue; the GOT
slot holds `0x4a0000`). This install happens in the SAME on_create
that wires the 9-row adapter, and no other screen's listview carries
it — the structural identity the 207 keymap/UI workstream needed:

**2. The play-settings identification is now structural** (plan
§9.2, behind the `DPSMOD_UI_V2` seam): `tr_count` identifies the
list by `n == 9 && lv->+0x98 == 0x4a5c00` instead of the English
`"Up"` row-0 label (the label follows the UI language via
`play_set.ini`, so localized builds defeated the old check — the
original "non-English row loss" problem). The `n == 9` gate keeps the
v13 re-poke guard exactly (while the picker is open, its swapped
slots make the count read 8). The shipped arm keeps the label match
token-for-token — the `.so` reproduced md5 `c8b81b19…` through the
change; the full scale-harness suite runs green under the seam arm
(`checks.scale-harness-ui-v2`) with `fw_build_screen` modeling the
`+0x98` install.

**3. The versioned profile** (plan §9.1): `player_profile.h` now
carries every player fact (gp/GOT, the widget record, the TR_*/LG_*
framework map, `PP_LV_ROW_CREATE`) plus the **fingerprint** — the
exact ELF size 3914474 and an 8-word sentinel table, one per load
bearing fact: the widget-record fn word `0x4a6600@0x701318`, the
filter-toggle / filter-SLT / timer / frame-step / row-bound patch
anchors, the `"gpio"` rodata head `0x6f697067@0x687a9c`, and the
row-create dispatcher's prologue `0x3c1c002d@0x4a5c00`. The
constructor (seam-armed) refuses to patch ANYTHING on mismatch —
`player_profile_mismatch=` + a status file, stock player untouched.
The audit's **H section** proves the whole contract against the
player extracted from the shipped rootfs: size, all 8 sentinels, and
**all 30 `{addr, orig}` anchor words of the three patch tables**,
word-for-word (the fixture check caught a live arithmetic error in my
own `gpio` LE word during development — the gate has teeth).

## 34. The 207 pair flip (2026-12-23): the refactor ships

Build **207** — the refactor's workstreams leave the
seam world and become the production firmware. The pair:
`update_13_207.upt` (md5 `e7b67fa0ad2d853819e6228729e13765`) /
`update_11_207.upt` (md5 `08d739f4436c0564ecdf0092527881b5`),
kernels byte-identical to the device-proven pair (FIR_KTXN stays
default-off pending device validation). The §34.6 pre-flash review
round re-rolled the pair once more (its fixes + the §8.1 script set
the first roll had left unstaged). The **206r4 pair stays
tracked** as the pre-refactor record (the owner's call): 207's
builder derives from it and the audit's flip-delta gate measures
against it.

### 34.1 What the flip did

**The seams are default-ON** (one `#ifndef` default-define pair at
the TU top): `DPSMOD_RECONCILER` and `DPSMOD_UI_V2` are the
production build now, and the retired stock arms are
dead-code-swept (plan §10.2): the shipped boot machine
(`fir_reapply_tick`/`fir_reapply_step`/`boot_audio_apply`, 208
lines — the reconciler's `dpsmod_boot_body` owns the t+6 thread),
the `reapply()` legacy body, the one-shot `hd_load`, the label-match
`tr_count` arm, the 400 ms scale swallow, the in-place `fir_apply`
transaction (`fir_failed_reconcile` is dead: audio_reconcile.c's
`failed_apply_reconcile` is the §5 policy now), and every converted
caller's raw-cset `#else`. Proof of the sweep: the TU compiles
byte-identical objects with and without `-DDPSMOD_UI_V2`, and both
wall harness arms (which differ only in that flag) run the same
armed code — ALL CHECKS PASSED. The reconciler core went under
`-Werror` for the first time (the strict checks never compiled the
seam block before) — one real fix: `AUDIO_FAILED` named in
`audio_code_name`.

**The version bump** (`dps-l2/mod/VERSION`, the one source of
truth): `.so` VER 54→**55**, About 2.0.3→**2.1.0**, S92 VER
55→**56** (`gen_version.py --emit`; `checks.version` gates drift;
the init-scripts battery derives S92's VER from the script itself).
The emitted `fir.sh` scripts carry a "libdpsmod build 207" header
(`checks.fir-shell` re-pinned and red-proven).

**S92_00_dpsmod** gains the keymapd start (after the reset block,
before the player — `S92_03` sorts after `S92_00` so the daemon
holds the EVIOCGRAB before the player's input scan, §33.6):
`[ -x /usr/bin/keymapd ] && [ ! -f "$M/nomapd" ]` → start +
`note "keymapd started (pid $!)"`; the `nomapd` file opts out.
The init-scripts battery gained the `usr/bin/keymapd` stub and the
start/suppress assertions (red-proven both ways: removing the guard
fails the nomapd scenario, removing the start fails the reset
scenario's boot-line/once checks).

**The rootfs delta vs 206r4 is exactly 13 members after the §34.6
review round** (the audit's C gate, red-proven end-to-end with a
sabotaged image — 206r4's S92 smuggled back fails 6 checks incl. the
delta count, the VER gate and the start-block check; the first flip
roll was 7 members, the review round added the §8.1 script set —
§34.6's boot-critical finding):

| member | md5 | what |
|---|---|---|
| `usr/lib/libdpsmod.so` (+ the `usr/lib32` symlink view) | `ba3cab8e24b31be81138e9a44d7b4b3e` | VER 56, the armed seams + the keymap passivity seam (§34.4) + the sweep (§34.5) + the §34.6 fixes + the rails-down pick park (§35.2) |
| `usr/bin/scrobbled` | `f292754a17dc59f293dd3c3c4f10653e` | 1.7 + the §7.2/§7.4 sanitizers + the §34.6 probe/flush fixes (the STALL issue stays accepted-as-is) |
| `usr/bin/keymapd` | `a3730c4d693370863983d24ffeabe9d7` | NEW, 1.0 (plan §9.4, the live-held marker flock + the §34.6 ownership guard) |
| `etc/init.d/S92_00_dpsmod` | — | VER 56 + the daemon start + the §34.6 changelog trim |
| `etc/init.d/S93_scrobbled` | — | §7.5 lifecycle + the shared library (§34.6 staging) |
| `etc/init.d/S95_dpsmark` | — | the §8 SD-mirror mount-predicate FIX (§34.6 staging) |
| `etc/init.d/S89adb` | — | §8.1 wiring (§34.6 staging) |
| `sbin/adbserver.sh` | — | §8.1 wiring (§34.6 staging) |
| `usr/bin/hiby_player.sh` | — | §8.1 wiring (§34.6 staging) |
| `usr/lib/dpsmod.sh` | — | NEW, §8.1 — the shared shell library (BOOT-CRITICAL: S92 sources it unguarded, §34.6) |
| `usr/resource/.../iir_scale.png` | `28914efef47f654e4b54b43a54e56849` | §9.5/§33.6 fixed-font bar |
| `usr/resource/.../dpll_scale.png` | `94f77446565411d301d50f0412819298` | §9.5/§33.6 fixed-font bar |

(The design note had said "scrobbled unchanged" — stale: the
phase-2 §7.2/§7.4 sources postdate the 206r4 roll, so the flip ships
them; the empirical 207-vs-206r4 diff caught the omission — the
first builder roll left the OLD scrobbled in the image.)

### 34.2 The audit re-pin (the §30.2 ledger column)

`tests/firmware_audit.sh` now gates: the **207-vs-206r4 flip delta**
(section C, 11 changed + 3 "Only in" lines — the .so and dpsmod.sh
pairs extract twice through the `usr/lib32 -> lib` symlink — every
md5 above), the kept
**206r4-vs-205 campaign delta** unchanged (C2), the kernels
byte-identical through the flip (B, plus the 206r4 record still
matching the flashed 206 kernels), the content markers (D: S92
VER 56, the keymapd start line, the .so's "libdpsmod build 207"
script header + the 2.1.0 About string + the §29.10/§29.13 format
proofs, keymapd's uinput strings), and `--rebuild` consumes the
tracked `build_207.sh` (G: the .so/scrobbled/keymapd rebuilt
byte-for-byte vs the ledger, the full rootfs tree-identical to the
shipped 207 image). The retired 206r4 pins (`.so`
`c8b81b19fbfc112c1ca9efffed3a6ffb`, scrobbled
`b359f8d98d063b254d90b2b4b9edba3c`, SYSTEM.UBI
`a9c76cbe2f294cc456ffa7bbe60de514`) stay in the ledger as the
kept-record column. Plain audit + `--rebuild` both green
(2026-12-23).

### 34.3 What ships disabled / deferred to the device round

- **FIR_KTXN** stays default-off (the §27.3-gap writability + the
  default-ABI flip are device-proven material, E3 unchanged).
- The reader/label conversion is Phase 7's retirement step (the
  transitional `commit_notify` mirrors keep the legacy state files
  coherent — by design, per the §4 policy).
- The device round owns: uinput/grab behavior, boot/audio/revert
  concurrency, the HD reel's RAM/CPU on hardware, and the keymap
  daemon's live behavior (the harness proves the semantics against
  the uinput seam; the real evdev pipeline is device-test
  material).

### 34.4 The keymap passivity seam (the last flip item, added pre-commit)

The plan's §9.4 contract had one item still open when the flip
shipped its first roll: the hook's `EVIOCGID` passivity seam. Without
it, a LIVE keymapd means the player reads the daemon's virtual
"gpio-keys" device and the read() hook would translate its
ALREADY-translated stream a second time. It landed before the commit
(with the pair re-rolled + re-pinned):

- **The shared constants** (`dps-l2/mod/keymapd/keymap_ids.h`): the
  magic `input_id` (vendor `0x4B4D` 'KM', product 1) and the marker
  name live in ONE header included by both halves (`keymapd.c` and
  `keymap.inc`) — the values can never fork between daemon and hook.
- **The daemon** (`kd_mark`): the marker `/data/.dpsmod/keymapd.on` is
  no longer a presence flag — keymapd HOLDS an exclusive flock on it
  for its lifetime, taken after the grab, unlinked on every clean
  exit path. A crashed daemon releases the lock with its last fd; a
  stale file can never claim liveness.
- **The hook** (`keymap.inc`): two passive guards. Per-fd: a
  gpio-keys-named fd carrying the magic `input_id` classifies as the
  daemon's virtual device (`km_fd == 2`) — never translated, but the
  ENTER-state tracking (`tr_enter_down`, the LV +0x8c gate) stays
  live on it, because the virtual stream IS the app-facing one.
  Global: `km_daemon_check()` probes the marker flock non-blocking on
  the km_refresh 2 s cadence — EWOULDBLOCK = the daemon owns the
  pipeline, and even a real-classified fd stays untranslated (the
  belt to the id's braces: the grab makes the case unreachable, the
  probe makes it harmless anyway).
- **The gates**: the keymapd battery's scenario 14 (a forked live
  daemon: the marker exists, the flock is HELD, SIGTERM → clean exit
  → unlink, and the lock is free again — the test driver's kd_poll
  gained a real idle-sleep knob for the live window, 0 everywhere
  else) and the scale harness's `km_daemon_seam_scenario` (the
  virtual fd stays untranslated with ENTER tracking live; a held
  flock makes the hook passive even on a real-classified fd; the
  daemon's death frees the lock and translation resumes; the stale
  unheld marker reads as dead; no marker = active — both batteries
  host AND mipsel/qemu green). **Red-proven**: translating the
  virtual stream (3 checks), suppressing the probe (2 checks), a
  presence-only daemon marker (1 check) — each restored, zero
  sabotage residue.

The audit's ledger pins keymapd `b9446dd1c0409211598482ea3a29b06b`
(unchanged by the §34.5 sweep). The rootfs delta vs 206r4 stays
exactly the 7 members of §34.1.

### 34.5 The §10.2 dead-code sweep (the bounded pass, pre-commit)

The plan's deferred §10.2 item ran in its bounded, provable form
before the commit (the pair re-rolled once more — the §34 header md5s
are the release pair):

- **Deleted** (compiler-proven unreferenced in the armed TU AND
  grep-proven unreferenced by the harness/fir-dump/audit): the v11.8
  interceptor detour instrumentation — `tr_stub_dispatch` /
  `tr_stub_reject` (two asm stubs no patch table ever installed; the
  ENTER story was finished by the LV +0x8c pass-through and the case
  dispatch) and their loggers `tr_dispatch_log` / `tr_reject_log` —
  plus `row9_touch`, the v9-era row-9 activation adapter superseded by
  the settings-screen key router case + the scale dialog. After the
  sweep the TU compiles with **zero** `-Wunused-function` findings.
- **Kept, with reasons on record**: the debug-only label tables
  (`iir_khz`/`filt8_name`/`firchar_name` — L()-live in debug builds,
  dropped by the optimizer in FINAL) and `reg13_apply` (not trace
  machinery: the harness drives it as the absent-state-defaults
  semantics helper; the reconciler path uses `reg13_apply_pattern`).
  The load-bearing `tr_create`/`tr_count`/`tr_lbl` row infrastructure
  is untouched, as the plan required.
- **FIX1 verified as out of scope for the GOT-slot method**: it is a
  KERNEL patch group (the DPLL serial bandwidth fix,
  patch_kernel_v13.py), device-proven and pinned by the audit's E
  manifest — not a player hook, so the player-binary GOT-slot liveness
  pass has nothing to verify against it. The .so's player patch tables
  are all anchored word-for-word by the audit's H section against the
  real player, which is the stronger claim a fresh GOT-slot pass could
  make; a deeper liveness re-analysis stays post-flash material.
- Gates: both harness arms ALL CHECKS PASSED, strict compile clean,
  the compiler's unused report empty, both audits green on the re-pinned
  ledger (`.so` `0ea93bea08405cc9c336cb76435f1c7b`).

### 34.6 The third review round (2026-12-24, pre-flash): the external review's findings

A strict structural review of the staged 207 delta (the untracked
working notes) produced ten concrete failure
claims plus a broad maintainability indictment ("reject as staged").
The claims were verified one by one against the tree before acting;
the verdict itself was **not accepted** (see the tail), but the
verified defects were fixed in one pre-flash re-roll — the pair above
is that roll. What was confirmed and fixed:

- **The manifest drift — the round's most serious finding, upgraded
  to BOOT-CRITICAL during verification.** The first flip roll staged
  exactly its 7 ratified members while the tree carried the §8.1
  shared-library wiring (`usr/lib/dpsmod.sh` NEW; S93/S95/S89adb/
  adbserver.sh/hiby_player.sh rewired to source it) — and the SHIPPED
  S92 sources `/usr/lib/dpsmod.sh` **unguarded**, which dash treats
  as fatal: a `.` that cannot open **exits the script** (verified:
  `dash -c '. /x; echo y'` → rc 2, no output). The rolled image
  therefore carried an S92 that would have aborted at boot before
  the reset/migration/keymapd blocks. The wall never saw it because
  the init battery's sandbox root is built FROM the overlay (it
  contains dpsmod.sh) while the image was not. **Fix:** the builder
  now stages the §8.1 set (13 members), and the audit's C gate grew
  the pairing check — S92's unguarded source line must have its
  target in the image — plus per-member greps and `dash -n` over the
  whole shipped script set. (Note for the record: the extraction
  flattens the `usr/lib32 -> lib` symlink into a copy, so the .so
  and dpsmod.sh each count as two diff members — 11 Files + 3
  "Only in".)
- **`probe_until` reintroduced the busy-spin** (scrobbled): armed at
  adoption, cleared only at the scrobble — after `det_mode` resolved
  mid-window, the expired deadline forced `poll(…, 0)` for the rest
  of the track. Fixed by clearing it once `det_mode` latches (its
  remaining consumers are candidate-mode-only). **Scenario P**
  (host battery) reproduces the spin: with the fix removed the
  window measures **302 CPU ticks over 3 s; with it, 0**.
- **`commit_cfg` could skip a failed write forever**
  (audio_reconcile.c): `disk.cfg` was assigned BEFORE the save, so a
  failed save made the later identical commit a no-op. Fixed with
  the rollback (the harness's reconciler scenario drives a forced
  read-only save failure and the retry — red-proven: 3 checks fail
  without it).
- **The keymap fallback lockout hole**: the hook's `km_parse` mutated
  the live map in place with no lockout refusal, while keymapd
  refuses a map that disables BOTH enter and return — a daemon death
  would have handed the player the very file the daemon rejected.
  The hook now parses into a staging map and refuses whole
  (commit-on-acceptance, keymapd parity); refused text never reaches
  `km_map` nor the internal copy. Red-proven: 5 harness checks fail
  without it.
- **Marker ownership** (keymapd): `kd_unmark` unlinked
  unconditionally — a flock-race loser's clean exit would delete the
  LIVE winner's marker and the hook would double-translate the
  virtual stream. Now only the owner unlinks. Battery scenario 16
  forks a winner and a loser; red-proven (2 checks).
- **The refused-file re-read** (both keymap halves): the dedup
  required `src == 1`, which a refused map never latches — every
  refresh re-slurped and re-refused it. The dedup is mtime+size only
  now (the latch precedes the parse). Battery scenario 15 counts
  REFUSED log lines == 1; red-proven.
- **`flush_one`'s oversized-line accounting** (scrobbled): oversized
  chunks were delivered but never counted in `durable`, so
  `st_size != durable` and the tail rewrite ran at a wrong offset
  (duplicate re-delivery). `durable` is now the exact last-newline
  offset, and the success-path rewrite is GONE — a fully-delivered
  queue is unlinked, and a queue with a torn tail is unlinked too
  (the old code kept the torn bytes queued, where a later append
  would concatenate onto them; the startup trim's own "an
  undeliverable half-line is garbage" rule, applied inline).
  Red-proven both ways (the bogus torn-discard log line; the kept
  tail).
- **`gen_version.py --check` grepped the OLD builder**
  (`build_206r4.sh`), so release-builder drift passed the gate. It
  now checks `build_207.sh` (and the kept record builder while it
  exists); `build_206r4.sh`'s header now states it is a RECORD, not
  a rebuild path (it stages the live tree).
- **`fir_gen_check.py`'s per-word Q31 range check was vacuous** — it
  tested values already wrapped into range by construction. Deleted
  with an explanatory comment; the real invariants (the word-for-word
  generator equality + the unity-pulse sum of the shipped words)
  remain.
- **Contract honesty**: `AUDIO_RECOVER` (declared, never handled) is
  deleted; the verify `INCONCLUSIVE` arm and `shape_bits` are marked
  as the reserved kernel-ABI-v2 contract with both shipped backends
  returning 0/-1 and -1; the false/stale comments were fixed
  (`audio_hw.h` "no other code calls amixer…" — the TU's own row
  machinery owns those routes; `audio_state.h` "NOTHING SHIPPED USES
  THIS YET"; `libdpsmod_trace.c`'s stale 54/2.0.3 values;
  `build_207.sh`'s "6 members" echo). S92's ~131-line per-round
  changelog moved out of the boot-critical script (the report and
  git history are the record); its CURRENT contract block stays.

**What was NOT accepted from the review:** the "reject as staged"
verdict and its P0 remediation order. The single-truth work it
demands (delete `legacy_sync`, convert the UI readers, retire the
mirror, one-time archive) IS Phase 7 — deliberately sequenced after
one validated release, because stacking that reader conversion on
the unvalidated reconciler would put two unvalidated architectural
deltas in one flash; the transitional mirror is the ratified §5
coherence layer, not an accident. Its "legacy_sync can resurrect a
pending boot FIR character" path was traced and does not hold
(boot seeds `committed == requested == disk`, and the mirror writes
`committed` — the import is a no-op in that window); the
transitional cost (committed can absorb attempted-but-unverified
state from unconverted callers) is the documented tradeoff that
dies at the Phase 7 archive. The `>1,000-line` standard is the
reviewer's, not this project's; the patcher/harness/keymap-core
decomposition items are real P1/P2 hygiene and are recorded as the
post-flash backlog (plan §11.2), not flash blockers. The three
deliberate keymap behavioral differences (daemon hardening, the
plain `none` drop) are specified differences, plan §9.4.

Gates on the re-roll: wall 28 green (below), both audits green
(plain + `--rebuild`), the scrobbler host battery green (new
scenario P + the oversized/torn unit legs), both keymapd batteries
green (new scenarios 15/16), both harness arms ALL CHECKS PASSED.
Every new check red-proven: the hook lockout (5), the daemon dedup
(1), the marker ownership (2), the persist-retry (3), the probe
clear (302 ticks vs 0), the flush accounting (1), the torn-tail
discard (1) — zero sabotage residue after restore. The audit's new
pairing gate is red-proven by the round itself (the pre-fix image
fails it — the §8.1 set was missing while S92's source line
shipped).

## 35. The 207 device round 1 (2026-12-25): the first-flash validation + the three findings

The committed 207 pair (the first roll: `9421031b…`/`3bb63072…`) flashed clean — no update-loop, no
`player_profile_mismatch`, the player booted and played on every
reboot of the session (10 boots in the harvested `boot.log`).  The
round plan was delivered to the owner step-by-step in chat (the
planned §34.7 report section was lost in the pre-commit transfer —
it appears in no commit; the checklist is retro-recorded in §35.5).
The harvest lives at `dps-l2/dpsmod/harvest-207r1/` (committed
verbatim by the owner as `dpsmod-harvest/`).

### 35.1 What passed (the evidence)

- **S92 / the §8.1 script set**: every marker line present on every
  boot — `mod version 56 installed (dpsmod 2.1.0; adb default-off;
  keymapd)`, `keymapd started (pid N)`, the scrobble-state honored,
  `up=…s init reached S95`, `player start (preload, mode 7)`.  The
  library source line passed each time (the boot-critical §34.6 fix
  holds live).
- **keymapd**: `pipeline owned (real fd 5, virtual fd created,
  grabbed)` — the daemon owns the input pipeline and logs clean.
  (The map tests never ran: no `keymap.txt` was placed, so the
  daemon ran the stock layout all round — §35.5.)
- **scrobbled 1.7, the full chain live**: start/stop cycles from row
  15 (multiple `scrobbled started rc=0` / `scrobbled stopped` lines),
  `now playing` rows from the media DB, **the detector settled mode 1
  — `playback detection: audio DMA interrupt 'pdma_desc' (no ALSA
  status files)`** (§34.7.6's open detector question: this device has
  no ALSA status files, the IRQ detector owns it, 72 irq/s while
  playing), a full scrobble delivered to the SD
  (`SCROBBLED Bonobo - Shadows … -> .scrobbler-timeless.log`), the
  stall state machine (`track stalled (no playback for 15000 ms, 0 s
  counted) - idle until it resumes`), and the card-removal path
  (`SD card removed`).  Cosmetic residuals: two stale-lock removals
  (`pid 303/203 not running`) after UI-toggle killalls, and one
  `stopped (pid )` with the lock already gone — the daemon's own
  exit beat S93's pid read; both harmless.
- **Idle CPU**: `top` at 83.3% idle with adbd at 0% — no spinner.
- **State coherence**: `state/audio.conf` (generation 34), the
  mirror files, and `runtime/status` agree field-for-field; the
  expected `audio_table_unverified=1` present; `keymapd.on` present.

### 35.2 Finding 1: a FIR pick with playback STOPPED burns the sequence and kills the intent

**Symptom**: ENTER on a FIR character with no track playing → a
couple of seconds pass → back in the Playback menu, no character
applied; with a track playing everything works.

**Evidence**: `runtime/status` = `audio_code=pending,
audio_pending=1, audio_desired_fir=6, audio_effective_fir=0,
audio_reg37=-1, audio_seq=0` — exactly the boot seed (the saved
character parked pending; seq 0 = no user request in the final
session).  The harvested `fir37` is EMPTY (zero `index:37` dmesg
lines this boot), and dmesg shows the I2C bus ABORTing every codec
transfer with `ADDR_NOACK` at t+12 (the t+6 row assert window) —
**the ES9038PRO does not ACK when no track is playing; its rails
are down at idle**.  The 206-era logs prove the same device
property (`boot7_dmesg.log`: the t+6 assert NOACKs at 47 s, the
rails come up at play, `set_dac_pwr, 1` at 59 s) — and the 206-era
r7 working apply happened mid-playback (t=180 s).

**Mechanism** (all verified in the 207 source): `picker_tail` →
`fir_apply` → `dpsmod_request_fir` → `audio_request` →
`fir_apply_target` → `lhw_fir_apply_seq` (the mute script + cave
cset — every write NOACKs, but the es9038_test sysfs path still
returns success to the shell, so the script runs to completion) →
`fir_verify_engaged` → `fir_verify_reg37`: the reg-37 read NACKs,
no fresh `index:37` line, the two-pass count check fails → the §5
failure reconcile: `obs_refresh` (two more NACKing reads),
`kept_prev_gate` fails (prev = 0), reg37 is `-1` → **the blind arm
("rails down / NACK / blind")**: the prev claim (Standard), the
saved-shape close + volume restore attempted against dead rails,
`code=unverified` → back in `audio_request`: `requested =
committed` — **the user's pick is dead** ("a completed user request
defines the new desired state - success OR reconciled failure").
The slow close is the failing path's extra work: ~15–20 ABORTed
transfers (10–90 ms each) + the script's usleeps + two `sh()` dmesg
greps + the reconcile's own csets, vs the fast successful path
while playing.

**Verdict**: NOT a 207 regression — the shipped 206r4 pick had the
same kill-on-failed-verify semantics (VER 52's own comment names
"a pick taken while the codec rails are down"; VER 53's rollback:
"the row must claim what actually plays"), and the owner never
picked-while-stopped in the earlier rounds.  But it IS a real defect
to fix now: the reconciler already OWNS the right primitive — the
pending intent + the audio-edge loop that applies it at the first
DMA edge (exactly how the saved character is re-engaged after
boot).

**The ratified fix (the owner's call, 2026-12-25; `.so` VER 56)**:
a FIR user pick whose rails probe fails (the value-bearing two-pass
reg-37 readback count — `index:37,data:` — one `echo 37` + grep
pair, ~150 ms) PARKS as the pending intent instead of running the
sequence: `requested.fir = pick; pending = 1; code = pending`,
persisted like a successful pick (the boot seed re-parks it after a
reboot), the row claims the pick through the transitional mirror
(the saved-view rule), NO script/cset fired (the 2–3 s stall
disappears).  A re-ARMABLE edge watcher (the boot body's loop
extracted into `dpsmod_edge_loop`; a parked USER pick after the
boot thread's wait ends re-arms the same 1 s loop — one watcher at
a time, the flag + the exit re-check mx-guarded so a park can never
strand) applies it at the first playback edge; `AUDIO_RETRY_MAX` (5)
at one edge/second covers the rails' ~1.5 s settle after stream
start.  The mid-apply blind arm (rails dying between a passing probe
and the verify) keeps the current §5 semantics.

Three implementation findings from the harness work (all part of the
fix, all red-proven):
- **The probe's pattern must be value-bearing** (`index:37,data:`):
  the REAL device's failed read prints `es9038_i2c_read
  set_es9038_test err` (no register named), but the harness's fake
  NACK line does name the register — a plain `index:37` count would
  count the fake's NACK line as "the chip answered".  The verify's
  own `index:37` count stays correct on both (its value parse
  guards).
- **The pending-intent `legacy_sync` guard**: at request entry the
  transitional sync adopts the mirror's `firchar` into `committed` —
  while an intent is pending, the mirror holds the intent's CLAIM
  (the saved-view rule), not the verified playing state, and adopting
  it would collapse the pending diff into an unverified claim (the
  boot seed already had this hole; the park made it reachable from
  the picker).  `committed.fir` is now held across the sync while
  `pending`.
- **The mirror reconcile on resolution**: a request that entered over
  a pending intent and resolved WITHOUT moving `committed.fir` (a
  Standard close over a parked character commits `0 == 0`; a
  reconciled failure keeps prev) never reached `commit_notify`'s
  moved guard, leaving the row claiming the dead intent — the request
  now reconciles the mirror to the final committed FIR whenever it
  entered with a pending intent (a no-op otherwise; the VER-54
  commit-on-failure legs keep their never-create-files guarantee).

The harness gate: `ver56_fixes_scenario` (the TU's own
`dpsmod_request_fir` — the picker's real path) asserts the park (no
chip writes, the row claim, the persisted pick, the runtime/status
pending snapshot, the armed watcher), the re-park over a parked pick,
the edge apply at the first audio DMA edge (volumes restored, no
duplicate committed write), the watcher's exit, the reboot re-park
via the boot seed, and the idempotent Standard resolution; the
206-era rails-down block in the fake-chip scenario was re-anchored
from the VER-53 rollback to the park.  Four sabotages red-prove the
gates: the park disabled (19 fails), the mirror-reconcile disabled
(2), the watcher arm disabled (1), the pending-guard disabled (2) —
zero residue after restore, ALL CHECKS PASSED on the final state.

### 35.3 Finding 2: adb — the device side is healthy; the host never attached

**Evidence**: `adbon` consumed at boot (S92's note fired, twice);
the singleton service up (`adb.lock/pid` = 92 = the running
`adbserver.sh`, adbd pid 122 alive in `top`); and dmesg shows the
gadget fully armed at plug time: `adb_bind_config` at t=14.5 s, then
at the owner's plug (t=94 s) `DWC USB connect` → `android_usb
gadget: high-speed config #1: android` → `USB_STATE=CONFIGURED` —
**the host DID enumerate the composite**.  But there is NO
`adb_open` after CONFIGURED in the visible window (the dmesg
snapshot ends 8 s post-plug): the host's adb server never opened
the adb interface.

**No mechanism found for the scrobbler correlation**: nothing in
`scrobbled`/`S93` touches the gadget, the armer recipe is
byte-identical to 206r4's (`18d1`/`d002`, `mass_storage,adb`), and
the 207 service refactor (the singleton lock, the owned watchdog)
is proven live by the harvest itself.  The plausible causes: the
player's USB-mode dialog rewriting `functions` to plain
mass_storage at plug (the watchdog re-adds adb within 5 s — a
possible flap the host may lose), or the host side (adb server,
udev permissions, cable).  The round-2 probe settles it:

1. **Baseline with the scrobbler OFF** (the current device state):
   plug USB, wait 10 s, then `cat
   /sys/class/android_usb/android0/{functions,state,enable,
   idVendor,idProduct}` and `dmesg | grep -E 'adb|USB' | tail -20`.
2. On the host: `lsusb` (the device must list; note the interfaces),
   `adb kill-server && adb devices -l`.
3. A/B: enable the scrobbler again and repeat — if the failure
   follows the scrobbler, the correlation is real and the hunt
   narrows to the SD/MSC interplay; if not, it is gadget/host-side.

### 35.4 Finding 3: the FIR_KTXN nodes are ABSENT BY DESIGN — the plan's expectation was wrong

`fir_apply`/`fir_status` not present in
`/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/` — **correct
behavior of the shipped kernels**: the FIR_KTXN group is
`default_off` (`patch_kernel_v13.py`, "the full/shipped build is
byte-identical"), and BOTH its arms — the step-2 staging prototype
AND the step-3 sysfs ABI (`fir_ktxn_declare_step3`, the probe-hook
retarget of §33.5) — are emitted only under `--fir-ktxn`.  The
shipped 207 kernels are byte-identical to 206r4's by the flip's own
guarantee, so no shipped kernel ever carried the nodes; the
in-chat §34.7.9 expectation ("fir_status and fir_apply present")
was wrong.  The correct next-round check is the INVERSE: the
directory shows ONLY the stock nodes (`debug`, `es9038_test`) —
their presence re-confirms the shipped-kernel guarantee.

**The milestone order stands** (unblocked, not blocked on a defect):
roll a `--fir-ktxn` kernel pair (the step-2 staging + step-3 sysfs
ABI) → the dedicated on-device validation session on both clock
variants (§33.4's acknowledged cost — the byte-identical-to-205
kernel guarantee is surrendered there, deliberately) → the
default-ABI flip (the userspace kernel backend activates when
`fir_status` reports ABI 1).

### 35.5 The evidence gaps + the round-2 checklist

- **The keymap battery never ran**: no `keymap.txt` was placed —
  keymapd ran the stock layout all round.  Round 2 needs the §34.7.3
  sequence (the chained `enter = back` + `back = menu`
  double-translation probe, the lockout refusal, the fallback
  takeover, `nomapd`).
- **`/proc/bus/input/devices` was never captured** — the harvest
  script's typo (`/proc/bust/input/devices`) produced the empty
  `input-devices.txt`; the virtual gpio-keys (Vendor=4b4d
  Product=0001) stay unverified on device.
- **No top snapshot during pending-pause** (the captured `top.txt`
  is from a scrobble-Off session; scrobbled absent) — the stall
  lines prove the state machine idles, the CPU proof stays
  host-side (scenarios P/M).
- **The reconciler's L()/AS_LOG lines are ring-only** — not in
  dmesg or boot.log — so the pick-at-failure diagnostics were not
  harvestable; round 2's harness must cover the gap (the F1
  scenario asserts the same states the logs would show).
- **A playing-state reg-37 readback was never captured** (the
  harvested `fir37` is the last — failed — verify's empty file);
  round 2 should `dmesg | grep index:37` right after a successful
  playing pick.
- **Round 2 additions**: the F1 probe after the fix (a stopped pick
  parks instantly and applies at the first play), the F2 probe
  battery (§35.3), the keymap battery, the corrected F3 node check,
  and the §34.7.5 boot-reapply confirmation (the playing-path
  applies worked all round; the boot intent's edge apply is
  presumed good — confirm the character re-engages after a cold
  boot + play).

### 35.6 The round's re-roll (VER 56) + the FIR_KTXN kernel state

**The re-roll (the owner's calls, 2026-12-25): the finding-1 park fix
ships as `.so` VER 56** (`DPSMOD_SO_VER=56`; S92 stays 56, the build
stays 207, the kernels stay byte-identical — zero kernel risk in this
flash).  The full gate cycle: the harness ALL CHECKS PASSED (the new
`ver56_fixes_scenario` + the re-anchored 206-era rails-down block),
FOUR red-proofs (the park disabled → 19 fails; the mirror-reconcile
disabled → 2; the watcher arm disabled → 1; the pending-guard
disabled → 2 — zero residue after restore), the wall 28 ✅ (exit 0),
both firmware audits PASSED (plain + `--rebuild`).  The re-pinned
ledger: `libdpsmod.so` `ba3cab8e24b31be81138e9a44d7b4b3e` (VER 56),
`SYSTEM.UBI` `805b2e6c…`, `update_13_207.upt`
`e7b67fa0ad2d853819e6228729e13765` / `update_11_207.upt`
`08d739f4436c0564ecdf0092527881b5` (scrobbled / keymapd / the PNGs
byte-identical to the first roll — only the `.so` and the rootfs
moved).  The retired pins (`cf7b4759…` / `88e92a08…` /
`9421031b…` / `3bb63072…`) are the first-roll record.

**The FIR_KTXN kernels (finding 3's milestone, the owner's go)**:
the 13-clock kernel is BUILT and validated — `--fir-ktxn` on the
stock V1.3 base (the same composition the audit's E3 gate proves on
every run): `ktxn13_UIMAGE.BIN` md5 `1829735f5f1553b8ad464f783d60bf7d`,
all default groups + `FIR_KTXN` (the step-2 staging + the step-3
sysfs ABI: `fir_apply`/`fir_status` on the codec's i2c kobject).
Artifacts preserved under `/tmp/opencode/ktxn/` pending the roll
decision (**the roll shipped as build 208, §36**).  **The 11-clock
kernel needed a patcher port first**: the
C1 line is a DIFFERENT lineage (the 204-custom base — its own
dpsmod reg-6/7 patches — plus the V1.1 clock transplant), and the
patcher's first unconditional anchor refuses it (0x8034bc58:
`0x080f56eb` vs the stock `0x10400024` — the 204 custom's patched
word).  **Done in the 208 roll as `--fir-ktxn-c1` (§36.2): the port
was tooling only — every FIR_KTXN anchor site proved IDENTICAL in
both lineages, so the application is a fresh patch set (no stock
sanity anchors) + an md5 pin on the C1S base.**

**The sequencing (ratified discipline: one unvalidated
architectural delta per flash)**: the VER-56 re-roll (kernels
unchanged) is the NEXT flash — it validates the park on the legacy
route with clean attribution.  The FIR_KTXN roll follows as its own
session: shipping those kernels is the DEFAULT-ABI FLIP (the
userspace `audio_hw_detect` auto-selects the kernel backend when
`fir_status` reports ABI 1 — §35.4's milestone order), so that
session validates BOTH the new kernel binaries (the probe-hook
retarget is boot-critical: a bad hook = no codec probe = no audio;
the rollback is the 206r4 pair) AND the kernel apply route.  The
13-clock ktxn image can go first (the owner's device runs the 1.3
clock), the 11-clock after the patcher port.  What that session
checks: `ls /sys/devices/platform/jz-i2c.1/i2c-1/1-0048/` gains
`fir_apply` + `fir_status`; `cat fir_status` → `abi=1, active=,
personality_id=, reg37=, table_crc=, last_error=`; a FIR pick applies
through the kernel route (`fir_transport=kernel-abi1` in the support
line); the stopped-pick park works identically there (the probe is
route-agnostic).

## 36. The 208 FIR_KTXN roll (2026-12-26): the kernel FIR ABI ships

Build **208** — the default-ABI flip (§35.6's sequencing, the
owner's go after the VER-56 park validated on the legacy route).
The pair (re-rolled after the round-1 flash failure, §36.5):
`update_13_208.upt` (md5
`09223c39b763a7cbb10bf6839a925114`, 1.3 clock — the primary flash
target) / `update_11_208.upt` (md5
`6eebfed95bf66f295c07483aef5a71c3`).  The first roll's pair
(`7b69c279…` / `913fb493…`) never booted past the codec probe
(§36.5) — the retired md5s are the round-1 record.  **S92 VER 57**
is the on-device marker of the kernel-changing pair and fires the
one-time state reset — a clean slate for the validation session.
The userspace is **byte-identical to the 207 pair's** (`.so` VER 56
`ba3cab8e…`, `scrobbled` 1.7 `f292754a…`, `keymapd` 1.0
`a3730c4d…`, UI 2.1.0, the two PNGs): `audio_hw_detect`
auto-selects the kernel backend when `fir_status` reports ABI 1, so
nothing userspace needed to move. `DPSMOD_BUILD=208` /
`DPSMOD_S92_VER=57` / `DPSMOD_SO_VER=56` (`gen_version --check`
green). The rootfs is the 207 record + S92 ALONE (`SYSTEM.UBI`
`88a9f3f827d0ce142f1856f637249901` — the bytes differ per build by
the mkfs sequence number only; the audit's roll-delta gate proves
the 208-vs-207 tree delta is exactly that one member, VER 56 → 57).

### 36.1 The kernels

**ktxn13** (`UIMAGE.BIN` md5 `a921c515da935c5a4f5d8fb517f63016`,
2,451,362 B against the base member's 2,451,456 B sectorized
allocation — a 94 B fit): `patch_kernel_v13.py --fir-ktxn` on the
stock V1.3 base, 672 words + the FIR_KTXN data, the full shipped
group set (`IIR_47K SETTINGS_V1 VOL_RAMP DSD_FMT FIX1 MERGE13
IIRAPPLY DPLL_GET NOS` + `FIR_KTXN`), ABI 1. The step-2 staging
carries the **pristine STOCK table** (the revert source — NOT the
live rodata, which the NOS group holds at `fir_nos_pulse`; the
audit's section F now pins both facts separately), and the step-3
cave provides `fir_apply`/`fir_status` on the codec's i2c kobject.

**ktxn11** (`UIMAGE.BIN` md5 `cbc32bdb66956f66a7c7e498dbee1557`,
2,446,423 B against 2,447,360 B): the C1-lineage port, §36.2 below.

**Reproducibility** (the uImage header `ts` is per-build, so the
file md5s are NOT the gate): the DECOMPRESSED payloads are
deterministic — ktxn13 `.vmlinux` sha256
`2737df04636ffb2e55c142983e0145929ac562d382f1e30176e4e03a7190a602`,
ktxn11 `d2c0a0398e3e0278708d77e55bb05e14dd5bbb23f30a817093cd9b718e6c770b`,
byte-equal across the standalone builds, the `build_208.sh` flow and
the audit's E3/E4 rebuilds. The shipped FILE md5s are pinned as
inventory pins; the payload compares are the gates.

### 36.2 The 11-clock patcher port (`--fir-ktxn-c1`)

The C1 line is a different lineage: the C1S kernel (the 204-custom
base + the V1.1 clock transplant + the C1S settings table,
`build_c1s_upt.py`'s byte-reproducible output, md5
`032fdad108d622ffe736e6cd4323324d`) — and the main patcher's
UNCONDITIONAL stock sanity anchors pin words the 204 custom
deliberately patched (e.g. `0x8034bc58`: `0x080f56eb` vs the stock
`0x10400024`), so the full patcher refuses that kernel **by
design**. Before porting, every FIR_KTXN-relevant site was verified
IDENTICAL in both lineages against the pinned builds: the four
loader repoint words (`0x8034bfe8/bff4`, `0x8034c13c/c148` — the
same `lui 0x8042` + `addiu` pairs), the test/write wrapper
entries/exits (`0x8034b51c/784/78c/828`), the probe jal
(`0x8034b4d4`), the `fir_filter_switch` jal (`0x8034bf8c`), the
four cache-gate jal sites (`0x8035531c/55b4c/55c48/55ebc`), and the
four §27.3 gaps (staging `0x80410274`, state `0x803e0430`, code
`0x803e0dc8`/`0x803ff934`) all-zero — **the port is tooling, not
new RE**.

The mode: `main_fir_ktxn_c1` — an md5 pin on the INPUT
(`C1S_UIMAGE_MD5`; any other base dies before a word moves) + a
FRESH `PatchSet` (no stock sanity anchors; the group's own anchored
words + zero-gap requirements ride on top) + ONLY the `FIR_KTXN`
group (both declare steps). 504 words + the staging data on the
pinned base. Composition decoded against the shipped bytes: the
staged tables are the C1 kernel's OWN tables (not the stock ones),
both loaders compose `0x80410274`/`0x80410474`, the state block
advertises ABI 1, every one of the 14 anchored sites was rewritten
(incl. the two `lui` words — the whole home moves `0x8042` →
`0x8041`), and the word-diff footprint outside the declared spans +
anchored words is **empty**.

### 36.3 The builder + the gates

`dps-l2/mod/build_208.sh` (the tracked, from-sources-only builder,
cloned from `build_207.sh`): the two ktxn kernels (the stock-V1.3
`--fir-ktxn` patch + `build_c1s_upt.py --kernel-only` then
`--fir-ktxn-c1`), the three binaries with the same production zig
commands (byte-identical to the 207 ledger), the 206r4-base rootfs
+ the 13-member flip delta + S92 VER 57, mkfs.ubifs under the shared
fakeroot state, and `repack_upt.py` replacing BOTH members
(`UIMAGE.BIN` + `SYSTEM.UBI`) in each base image. `build_207.sh`
stays tracked as its pair's builder.

The audit rework (`tests/firmware_audit.sh`, the ledger column
re-pinned for 208 — the 207 pins stay as the kept-record column):
section A gains the 208 pair (ISO integrity + the
`EXPECT_SYSTEM_208` ledger); **B** gains the ktxn md5 pins, the
defining INVERSE gate (the 208 kernels MUST differ from the 206r4
record's — the byte-identical guarantee is surrendered by design,
§33.4) and the sector-allocation fit gates; **C** switches to the
208 rootfs (the same 13-member flip delta vs 206r4) + the new
S92-only roll-delta gate vs the kept 207 record; **E3** extends to
the shipped-payload compare; the new **E4** gates the C1 port
(payload + composition + the refusal); **F** adds the shipped-ktxn
live/staged table legs; **G** switches to `build_208.sh` + the two
kernel payload compares. Red-proofs: the wall's new C1 leg (a
dropped step-3 + a neutered pin → 2 fails, restored → green) and
the audit's single-substitution proof (the 207 pair standing in as
the 208 pair → **14 gates** trip: the rootfs ledger, both kernel
pins, both inverse gates, the S92-only gate ×3, the E3/E4 payload
compares, the E4 pin gate, the F staged-table gates — restored →
green, zero residue). Full cycle green: the wall 28 ✅
(exit 0; the C1 leg rides the existing `checks.kernel-patch`), the
plain audit PASSED, the `--rebuild` audit PASSED (binaries ==
ledger, both ktxn payloads == shipped, the rootfs tree == shipped).

### 36.3a The round-2 gate additions (the §36.5 fixes)

The round-1 failure exposed that every FIR_KTXN gate decoded
structure and encodings but **executed nothing** — and that the two
"valid unlocked mutex" assertions encoded 4.x-era semantics. The
fix's gate additions: the wall's step-3 leg + the audit's E3/E4 now
assert the state block's mutex **count == 1** (the 3.10.14
decrement-fastpath semantics, with the disassembly provenance in
the check message), and both now decode the emitted wrappers'
**spill/reload sequences straddling the `mutex_lock` jal** — `a0`
only for `wrap_i2cw` (proven single-arg body), all four args for
`wrap_test` (the sysfs store contract). The patcher's code-B
budget assert was also corrected to count emitted words exactly
(`len(prog)` overcounted by the label tuples and would false-fail
an honest fit). Red-proofs: the wall (count→0 → the mutex gate; a
dropped a0-spill → the spill gate; restored → green) and the audit
(count→0 → **4 gates** trip: both mutex-count checks + both E3/E4
payload compares, since the emitted bytes change; restored →
green, zero residue).

### 36.4 What the validation session checks (the next flash)

The rollback is the committed 207 pair (`e7b67fa0…` /
`08d739f44…`) — a same-image reflash, kernels and userspace both
device-proven. The 208 session validates TWO things the 207 pair
never exercised: the new kernel binaries (the probe-hook retarget
is boot-critical: a bad hook = no codec probe = no audio — watch
for the codec node in dmesg first) and the kernel apply route.
Checklist (from §35.6, unchanged): `ls
/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/` gains `fir_apply` +
`fir_status`; `cat fir_status` → `abi=1, active=…,
personality_id=…, reg37=…, table_crc=…, last_error=`; a FIR pick
applies through the kernel route (`fir_transport=kernel-abi1` in
the support line); the stopped-pick park works identically there
(the probe is route-agnostic). Boot markers: boot.log says
"mod version 57" and the S92 one-time state reset fired (a clean
`/data/.dpsmod` — the picked character/rows reset to defaults,
by design for this session).

### 36.5 Round 1 on the bench (2026-12-26): the boot loop + the postmortem

The first 208 flash **never booted**: the updater flashed OK, the
device rebooted, and the SPL re-entered recovery, which re-flashed
the same package — the infinite loop of §29.3's v205p1 incident
(any boot that fails to reach `S99__99__end`'s
`echo clear > /proc/jz/reset/reset` leaves the reset cause armed).
The owner's visual: DPS-L2 logo ~1 s → black → logo again →
updater — U-Boot splash, the kernel starting and dying at the
codec probe, the watchdog reset, recovery. No adb in the recovery
environment; the SD mirror received nothing new (no boot ever
reached S95). Recovery: reflash the committed 207 pair (§36.4's
rollback, exercised for real); `/data` survives reflashes, so the
recovered device's `/data/.dpsmod/boot.log` still holds the
evidence — **no `mod version 57` line anywhere**: no 208 boot ever
reached S92, i.e. death was in the kernel or early init (owner
confirmation pending for the record).

**The triage.** Ruled out first: the kernel partition (4 MiB at
`0x300000`, §3 — the ktxn13 is *smaller* than the stock kernel the
partition was sized for), the ISO/repack mechanics (the updater's
own md5 verification passed; the audit re-extracts and decompresses
every member), the uImage header (load `0x80010000` / entry
`0x803ca220`, byte-identical to every device-proven kernel), and
the rootfs (the device-proven 207 tree + one S92 line). That left
the only thing this flash changed that had **never executed
anywhere**: the FIR_KTXN cave code — and its boot-time hooks (the
probe hook, the i2c-write wrapper, the gate stubs) fire during the
codec probe, before init.

**Defect 1 — the boot-killer: the static mutex image was
pre-locked.** The kernel is **3.10.14** (`Linux version 3.10.14
(fkp@HiBy-Linux)`), where `struct mutex.count` is
"1: unlocked, 0: locked, negative: locked, possible waiters": the
lock fastpath is an atomic DECREMENT (disassembled at
`0x803cf4ec`: `ll v0,(a0) / addiu v1,v0,-1 / sc v1,(a0) / … /
addiu v0,v0,-1 / bgez v0,<acquired> / j <slowpath>`) and
`__mutex_init` writes **1** (disassembled at `0x8005a124`:
`addiu v0,zero,1 … sw v0,(a0)`). The state block shipped
`count = 0` — built to 4.x-era semantics where 0 means unlocked.
So the FIRST boot-time codec write (the probe's register-cache
sync — the `es9038_pro_i2c_write` callers at `0x8034cb6c`+ — which
runs BEFORE the probe hook's `__mutex_init` at the end of probe)
detoured into `wrap_i2cw`, took `mutex_lock` on a "locked" mutex,
went to the slowpath, and slept forever with no owner ever
releasing: boot died in `do_basic_setup`, before init, before S99.
**The fix**: the state block's count is 1 (the patcher carries the
disassembly provenance in the comment).

**Defect 2 — latent, same class: the entry wrappers rode the
fastpath's register accident.** `wrap_i2cw`/`wrap_test` did not
spill their live args across the `mutex_lock` call. The
uncontended fastpath happens to preserve `a0`–`a3` (it touches
only `v0`/`v1`, per the disassembly) — but the contended slowpath
is a full kernel function that clobbers everything caller-saved,
and the fenced bodies consume args immediately
(`es9038_pro_i2c_write`'s instr2 is `sll v1,a0,3`;
`set_es9038_test`'s `move s0,a3`). A slowpath loser would have
resumed into the body with garbage args → a wild cache deref →
an oops. Rare (it needs lock contention) but the same defect
class, so it rode the same fix. **Right-sized per the disassembled
bodies**: `es9038_pro_i2c_write` is a SINGLE-ARGUMENT function
(verified across its whole 40-word body — `a1`/`a2`/`a3` are each
written before any read), so `wrap_i2cw` spills `a0` only;
`set_es9038_test` is a 4-arg sysfs store handler keeping `a0`
(the reloaded buf cursor), `a2` (the buf base) and `a3` (count)
live, so `wrap_test` spills all four (`a1` not proven dead on
every path). Both wrappers were hand-verified instruction by
instruction from the emitted build: the spill frames balance, the
replayed stock words land, the resumes are `entry+8`, and the
code-B fit (868 of 872 B) is asserted with exact word counts.

Everything else in the cave re-audited clean during the triage:
the exit-stub delay slots (both fenced epilogues restore `sp` in
the original `jr ra` delay slot, which still executes), the four
gate-call sites (none uses `set_es9038_pro_operateable`'s return
value — all four rewrite `a0` immediately — so the gatestub's
`v0` clobber is safe; the original is a 3-instruction leaf that
only writes the flag), `wrap_switch`'s caller (does not read
`v0`), no lock recursion anywhere (nested paths use the unfenced
raw helper), `probe_hook` sound (saves what it clobbers, preserves
`s0`/`s1`, returns the stock call's result).

**Why no gate caught it**: every FIR_KTXN gate decodes structure
and encodings — none *executes* the cave — and the two mutex-image
assertions themselves encoded the wrong semantics. The lesson
(recorded in the round-2 gates, §36.3a): a synthesized data
structure must be decoded against the SHIPPED kernel's own
implementation of its operations, not against the upstream
convention of a different era — the disassembly of `mutex_lock`
and `__mutex_init` in the target kernel is now the cited
provenance of the check.

**The re-roll**: the same build 208 (S92 stays VER 57 — no 208 boot
ever reached S92, so the marker/reset logic is untouched), the
userspace still byte-identical, both kernels rebuilt with the two
fixes. Re-pinned: ktxn13 `a921c515…`, ktxn11 `cbc32bdb…`,
`SYSTEM.UBI` `88a9f3f8…`, `update_13_208.upt`
`09223c39b763a7cbb10bf6839a925114` / `update_11_208.upt`
`6eebfed95bf66f295c07483aef5a71c3` — the first roll's pins are
the retired round-1 record. Gate cycle: the wall 28 ✅, the plain
audit PASSED, the `--rebuild` audit PASSED, both red-proofs
re-run. The 207 pair remains the rollback; the §36.4 validation
checklist is unchanged.

### 36.6 Round 2 on the bench: the second boot loop, the diagnostic ladder, and the composition class (2026-12-26)

The round-2 flash (`update_13_208.upt` `09223c39…`) **still
boot-looped** — the mutex fix was real but not the whole story.
Two new evidence bits arrived with it: the owner had cleaned
`/data/.dpsmod` before the flash and it stayed **empty**, which
means **no 208 boot ever reached S92's first log write** (its first
action is `dpsmod_log "mod version 57"`) — the death is still
kernel-side, in the same pre-init window. And the owner has no
USB-UART adapter, so there is no oops channel: with the
bit-identical-kernel guarantee already deliberately surrendered
(§33.4), the only instrument left was **empirical bisection on the
device itself** — the diagnostic ladder. Each rung = one
unvalidated architectural delta per flash, built in a throwaway
`/tmp` tree (never tracked, not gated by the release wall), always
with the proven 207 rootfs (`805b2e6c…`) so userspace stays
exonerated by construction and every successful boot lands the
device in the known-good state.

**The ladder** (each image verified as an exact intended-word diff
against the shipped round-2 payload before flashing):

- **D1** (`4e1e3b87…`) = the proven 207 kernel + FIR_KTXN
  **step-2 only** (the 4 loader repoints + 9 staged words —
  verified zero stray diffs). **BOOTS.** Step-2 exonerated; the
  `/data/.dpsmod` evidence channel confirmed working (boot.log
  repopulates, VER 56 marker present).
- **D2** (`b07ffd47…`) = the shipped round-2 ktxn13 **minus only
  the four gate-jal retargets**. **LOOPS.** The gatestub exonerated
  (its may-sleep-from-atomic-context worry was the standing
  suspect; the four `set_es9038_pro_operateable` sites back at
  their stock leaf changes nothing).
- **D3** (`c2edb29a…`) = D1 + the full cave data + **only the
  `wrap_i2cw` fences** (the other 8 fences restored to stock).
  **BOOTS.** The highest-exposure hook — every boot-time codec
  write — plus `stub_unlock` and the static mutex image all run
  under real traffic: the round-1/2 locking machinery is *proven on
  hardware*.
- That pinned the killer inside **{probe hook, `wrap_test`,
  `wrap_switch`}** — the exact D2-minus-D3 word set.

**The reachability census**: `set_es9038_test` has **no jal
callers** (its only reference is the `es9038_test` sysfs attr's
store pointer, `0x804ee680`), `es9038_pro_fir_filter_put` is
referenced only by the `ES9038_PRO FIR Filter` ALSA kcontrol
(`0x8041d91c`), and **no string in the whole V1.3 rootfs references
either** (`hiby_player` names only `ES9038_PRO Digital Filter`) —
so both wrapper fences are boot-dead, and the probe hook (the only
step-3 code the boot runs unconditionally, at codec probe via
`es9038_pro_i2c_probe`) was guilty by elimination. But it decoded
perfectly, seven ways: the fence is a proper `jal`, the hook saves
`ra`/`s0`/`s1`, it replays the stock call and returns its `v0`,
the callee addresses are verified kernel functions, and the attr
structs are well-formed at their state-block homes.

**The audit that found it**: compose — don't just decode — every
`lui`+`addiu`/`ori`/offset pair in the emitted cave. The hook loads
its attr pointers as `lui a1, 0x803E; addiu a1, a1, 0x60` —
**`0x803E0060`**, but the attrs live at `FIR_K_STATE + 0x60` =
**`0x803E0490`**. The `+0x430` state-block base was never added:
the patcher's step-3 programs used STATE-RELATIVE offsets as if
they were `0x803E0000`-relative. The bytes at `0x803E0060` are
zero — so the hook handed `sysfs_create_file` an "attr" whose
`name` pointer is NULL, and the sysfs dirent creation hashes the
name: **NULL deref at codec-probe time → the boot loop**. **D4**
(`54d24384…`) = D2 + only the two-immediate fix — **BOOTS** —
root cause proven on hardware in one flash.

**The class, all of it**: the same composition audit found six
more wrong pairs, all *post-boot* (feature-level, not boot-fatal):
the show handler's 8 format strings (`0x803E0098…` instead of
`0x803E04C8…`), the store handler's volume-save area
(`0x803E0040` → `0x803E0470`) and REVERT source (`0x803E0110` →
`0x803E0540` — the round-2 REVERT path would have replayed
zeros), and the register cache addressed at **`0x804DE430`**
instead of `0x804EE430` in *both* `fir_store` and `wrap_switch`
(`lui 0x804E` where `0x804F` was needed — a wild **write** into
live kernel data at `0x804DE46C` on every FIR transaction).

**Why no gate caught it** (round 2's version of the round-1
lesson): every FIR_KTXN gate decodes instructions and structures —
each word was exactly as the source intended, and the attr structs
themselves were verified *as bytes at their homes*. The defect was
in the pair's *arithmetic* — an argument register pointing 0x430
below the data it names — which only composing addresses exposes.
**The fix**: every absolute address load in the cave code now goes
through `_fir_addr(rt, addr)` (a correct split, carry handled),
`_fir_compose_audit` asserts every composed pair at emit time
against the state block + the known set (staging, cache, gate,
codec pointer, the store's constants), and the shared
`kernel_patch.compose_pairs` decoder drives independent decoded
gates in `tests/kernel_patch_check.py` (36 pairs, both specific
boot-killer compositions pinned) and in the audit's E3/E4 legs
against the *shipped* payloads. Red-proved both layers: a
sabotaged probe-hook site trips the emit-time assertion (the exact
`0x803E0060` message), and with the internal audit neutered the
battery's decoded gate fails with 2 FAILs; restored, all green
(`grep -c SABOTAGE` = 0).

**The round-3 re-roll**: same build 208 (S92 stays VER 57 — no 208
boot ever reached S92; this flash is the first that ever will, so
the VER-57 one-time reset block gets its first device validation
along with the fixed kernels), userspace unchanged. New pins:
ktxn13 `1006a5ab…` (payload sha256 `34898675…`), ktxn11
`4ceadd36…` (payload `b3a36354…`), `SYSTEM.UBI` `5b6fc7ef…` (same
tree as round 2 — mkfs.ubifs embeds a per-build superblock seq, so
the bytes moved while the content did not; the round-2 `88a9f3f8…`
and round-1 `642c486b…` are the retired records),
`update_13_208.upt` `d032f45e3e85cef20f9ea390addb4132` /
`update_11_208.upt` `6ad27f43d8d47c8c5afe3533ba4aa45c`. Gate
cycle: the wall ✅, the plain audit PASSED, the `--rebuild` audit
PASSED (the rebuilt kernel payloads byte-equal the shipped ones;
the rootfs tree compares clean), both red-proofs re-run. The 207
pair remains the rollback; the §36.4 validation checklist applies,
plus one round-3 addition: on a successful boot, `cat
/sys/.../fir_status` now actually exercises the *fixed* show path
(the format-string compositions) — the first live read of the node
is itself a gate.

### 36.7 Round 4 — 208r1 (2026-12-30): the two device regressions, root-caused byte-level on the owner's dmesg, and the contract gates

The round-3 pair booted and its `fir_status` read back clean
(`abi=1`, the show path round 3 fixed was live), but the owner's
validation session surfaced two functional regressions — and the
second one was only solvable because the owner captured the
verbatim `dmesg` window around a single THD toggle.

**Finding 1 — every FIR apply dead at write time (the CRC span).**
The store's validation CRCs `li t3, 592` bytes from `record+24`;
the payload is `(128+16)*4 = 576`. 592 was `600-8`, computed
against an 8-byte header that never existed — the record prologue
is 24 bytes, so the CRC region overran the 600-byte record by 16
bytes into the zero-padded sysfs page and could never match the
userspace's 576-byte CRC. Every APPLY returned `-EBADMSG` at
`write()` — validation bails before the status commit, which is
why `fir_status` showed `last_error=0` and `generation=0` while
applies silently did nothing. REVERT (CRC skipped) worked, which
is why the path looked alive. Byte-proven in the shipped round-3
payload (`li t3, 592` present, 576 absent; magic, flag encodings,
128/16, copy-144 and personality@+20 all correct — one slipped
constant).

**Finding 2 — THD/jitter toggles change one channel (the exit-stub
v0 clobber).** The owner's 207 A/B killed the chip-behavior theory:
207 clean, 208 drastic. The owner's toggle log was the confession —
every test-node command ran **once per byte, with the buffer pointer
advancing by one**: `"13 0xC0"` (7 bytes) produced *write reg 13 ✓,
write reg 3 ← the composed byte, four usage banners, read reg 0* —
and a deliberate `echo 13` (3 bytes) produced *read 13, read 3,
banner*. The reg-3 read-back returned **0xC0**: the composed byte
was sitting in the ES9038PRO's *reserved* register 3 (all-zero
default, nobody may write it) — undefined chip behavior, audible as
exactly the owner's "one channel plays differently". The mechanism:
the shared exit stub (`:stub_unlock`, reached from both fenced
epilogues) calls `mutex_unlock` without spilling **v0** — the
function's *return value*. The 3.10.14 unlock fastpath returns with
`v0 = old_count+1 = 1`, so `set_es9038_test` reported **one byte
consumed** instead of `count`; every userspace writer (dash's
`xwrite`, busybox, the mod's musl stdio) retried the remainder, and
each retry parsed `buf+1` as a fresh command. On 207 (no fences)
the store returns `count` and one write is one command — the
`harvest-207r1` boot log agrees (single `index:13` lines, no
banners). The same lesson as round 2 — the contended slowpath
clobbers everything caller-saved — applied to the *way out*: the
entry fences spill their args around the lock, the exit must spill
the return value around the unlock.

The stock-side decode that pinned it (all instruction-level, this
session): the test-node parse is one command per sysfs write (the
dispatch at `0x8034b6ac` has no loop-back); `wrap_test`/`wrap_i2cw`
replay their delay-slot prologues correctly; the MERGE13 fold lands
in cache[13] (`0x6c`), not cache[3]; the probe hook is memory-only;
all emitted regions sit in the `_etext`..`__init_begin` padding;
`fir_store`/`fir_show`/`wrap_switch` all set `v0` *after* their
unlock (which is why `cat fir_status` was clean); the `gatestub`'s
v0 clobber is harmless (stock `set_es9038_pro_operateable` returns
garbage `v0` anyway); and the volume setters fire `es9038_pro_i2c_write`
unchecked (fire-and-forget) — so the test-node store was the only
short-return cascade. Only the shared stub was defective.

**The 208r1 fixes (both one-liners, kernel-side only; userspace
byte-identical, S92 stays VER 57 — no state reset):**

1. The CRC span is no longer a constant at all: the patcher now
   **parses `dps-l2mod/libdpsmod/dpsmod_fir_abi.h` at import**
   (`_fir_abi_parse`) and derives every ABI constant the store
   decodes — req_size, the stage word counts, the 24-byte prologue,
   the `(s1+s2)*4` payload span, the copy count, the success return,
   the magic and flag-word lui/addiu halves (with a sign-extension
   guard). `FIR_KTXN_ABI` and the flag encodings ride the same parse.
2. The stub spills and restores `v0` around the unlock (`sw v0, 0(sp)`
   / `lw v0, 0(sp)` in its own 8-byte frame) — repairing both fenced
   functions' return values (`es9038_pro_i2c_write`'s callers get
   real 0/errno again too).

**The new gates (each red-proved):**

- **The contract gate** — `tests/kernel_patch_check.py` parses the
  header *itself* (independent of the patcher's parse) and asserts
  the decoded store carries the header's req_size/stage counts/payload
  span/prologue offset/copy count, pins `li t3, 576` present and
  592/575/577 absent. Red-proof: reverting the emit to 592 fails
  exactly this gate.
- **The return-preservation gate** — the stub is asserted
  **word-exact** (12 words) against the engine's own `ins()`
  encodings, `sw v0`/`lw v0` straddling the unlock `jal`. Red-proof:
  removing the spill fails exactly this gate.
- The **`FIR_K_COMPOSE_N`** single-source (the 208_review §1.3
  finding): the emit-time audit now counts its own pairs and asserts
  `npairs == FIR_K_COMPOSE_N`; the battery and the audit's E3/E4
  compare against the same constant instead of three hand-copied
  `== 36` literals, and the known-set hand-copies are gone (all
  three sites use `_v13._FIR_COMPOSE_KNOWN`).
- The **builder gate** (§2.6): `gen_version.py` now guards
  `build_208.sh` — the ungated *active* release builder (red-proof:
  a builder without `gen_version.py` trips the DRIFT error), and
  `build_207.sh` pins its own staging back to its pair's true
  `VER=56` at build time (`sed` on the staged copy, the shared
  overlay stays current at 57), so the kept-record builder is
  reproducible again.
- The **spec refresh**: `specs/fir_kernel_abi_spec.md` §2 now
  mirrors the header exactly — `F_APPLY 0x0001`/`F_REVERT 0x0002`
  (the doc's `FLAG_REVERT 0x0001` was wrong on both axes), the
  `personality_id` field (its absence made the doc's own `+24`
  stage1 offset internally impossible), and REVERT is a 600-byte
  write like APPLY (payload/crc ignored, `personality_id=0`) —
  the doc's "24 for REVERT" never matched any code side.

**Gate cycle:** the wall ✅ (28 checks; `kernel-patch` and `version`
rebuilt with the new gates, green), the plain audit PASSED, the
`--rebuild` audit PASSED (the rebuilt kernel payloads byte-equal the
shipped ones; the rootfs tree compares clean). Payload delta vs
round-3 verified byte-level on both clocks: exactly 32 words — the
CRC-span word, the stub's two new words + the shifted gatestub
tail, and the four retargeted gate-call `jal`s — nothing else.

New pins: ktxn13 `538298dba0e8e03e4f23810a5025fa84` (payload
sha256 `ce2a98ab…`), ktxn11 `9d12c1ee44a84b89ba31e676baed1c5e`
(payload `ff1665bd…`), `SYSTEM.UBI` `d4880df49ba8bd1b13d500115e343d9c`
(same tree as every 208 round; the mkfs.ubifs build-time superblock
seq again), `update_13_208r1.upt`
`58312a04f6e2d54c51cc482842603bbf` / `update_11_208r1.upt`
`05f513a197407e9e36816093c3927138`. Userspace unchanged: `.so`
`ba3cab8e…`, `scrobbled` `f292754a…`, `keymapd` `a3730c4d…` —
byte-identical to the 207 record, as designed.

**The device checklist for this flash** (beyond §36.4's): the
owner's on-device confirmation of finding 2 is now trivially
observable — a THD/jitter/dither toggle should produce exactly
ONE `es9038_write write index:13,data:XX` line per toggle, no
`index:3` companion, no banners; `echo 13 > …/es9038_test` one
`es9038_i2c_read  index:13` line; and a FIR character apply should
leave `fir_status` reporting `active=1`, `personality_id=<1..6>`,
`generation` incremented and `last_error=0` — the first live
kernel FIR transaction.

**Disposition of the 208 code review** (verified this session): the
two urgent items (the builder-gate gap, the stale 207 builder) and
the §1.3 lockstep count landed in this round as gate-side changes;
the structural decomposition (§1.1/§1.2/§1.4/§2.1/§2.5/§2.6-spec-
builder/§5/§6) is **208r2** — the owner's split: every code fix
that does not affect user experience rides the 208 series; 209 is
reserved for the BT stack work.
