# kernel_research_results.md — Mission A results (host agent, 2026-12-15)

Companion to `kernel_research.md`. This round covers **Mission A only**
(kernel sources). Mission B was not started.

Ground rules kept: every download lives under `/tmp/opencode/kernel_research/`
(outside the repo), nothing downloaded was executed, nothing was committed,
and nothing was written to GitHub (no issues, comments or stars).

## 0. Bottom line

| Tier | Result |
|---|---|
| 1 — HiBy's own GPL source | **Not public.** No release exists for any HiBy model, and a HiBy R2 owner documents the same conclusion. The request email is the only route. |
| 2 — ESS reference codec driver, sibling dumps | **Not found** by its unique strings. Two open re-implementations of HiBy's HBC3000 companion driver exist, and both agree with the word layout and register map your reports decoded for V1.3. |
| 3 — Ingenic X1000 SDK and toolchain | **Found, from the official server.** Ingenic's Git server is alive. It has every X1000 SDK version and the official Linux gcc 4.7.2 toolchain with the exact `Ingenic 2015.02` stamp. |

The most useful new facts for the analysis session:

- **Ingenic's Git server still works** (`git.ingenic.com.cn:8082`, no login).
  The official kernel repository, the SDK manifests and the toolchains are
  all there (§4).
- **The exact compiler HiBy used is available for Linux**, in 32-bit and
  64-bit builds (§4.3).
- The Ingenic SDK tree explains **88.5% of the V1.3 kernel's function names**
  (15,390 of 17,394). The names it does not explain mark where HiBy's own code
  sits (§5).
- HiBy's SDK base is **not one public version**: it is from the v3.0 to v6.0
  range with a few later pieces merged in (§4.2).
- The kernel has **no module support**. Everything is built in (§5.2).
- The kernel banner of **V1.1 is now known** (§8).

## 1. Artifacts and provenance

All files are in `/tmp/opencode/kernel_research/`. `SHA256SUMS` there lists
the checksums of the downloaded files.

| What | Source | Size | Commit or sha256 | License |
|---|---|---|---|---|
| Ingenic X1000 kernel 3.10.14, SDK v6.0 (`src/`) | GitHub mirror `hx1056211238/ingenic-linux-kernel3.10.14-x1000-v6.0-20170428` | tarball 124,854,184 B | commit `4f1a99e1a644dbc2b8d5cfa47e844decc5b690f0`; tarball sha256 `5827da9ff9db9ef2696b4901359c67cd89f8c4194617f884f88485c1e89457aa` | GPLv2 (`COPYING` present) |
| Same kernel, official copy (`versions/v6.0-official/`) | Ingenic Git, tag `ingenic-linux-kernel3.10.14-x1000-v6.0-20170428` in `AOSP/kernel/mips` | 814 MB | commit `552c0a8f5e3a512b4ea57c421f01e3be1778c4c0` | GPLv2 |
| Kernel 3.10.14, April 2016 (`versions/v3.0-era_halley2-v2.0-20160411/`) | Ingenic Git, tag `ingenic-linux-kernel3.10.14-halley2-v2.0-20160411` in `AOSP/kernel/mips` | 802 MB | commit `6cb86f14573f52ca0db26eaeabcf82d913daf362` | GPLv2 |
| Kernel 3.10.14, SDK v9.0 (`versions/v9.0-20191212/`) | Ingenic Git, tag `ingenic-linux-kernel3.10.14-x1000-v9.0-20191212` in `kernel/kernel-3.10` | 869 MB | commit `7eb1f76c32aa130ac3765de31f7185ea0b862b64` | GPLv2 |
| SDK manifests (`ingenic-manifest/`) | Ingenic Git, `Manhattan/platform/manifest`, 312 branches | small | see `ingenic_manifest_refs.txt` | n/a |
| gcc 4.7.2 toolchain, official, 32-bit Linux (`tc_official_r2.1-32bit/`) | Ingenic Git, `toolchains/install/mips-gnus/mips-gcc472-glibc216`, branch `linux_r2.1-32bit` | 619 MB | commit `206cfb1c4b307503f00b2bb3a332956a33682089` (2016-11-23) | not stated |
| gcc 4.7.2 toolchain, official, 64-bit Linux (`tc_official_r2.1/`) | same repository, branch `linux_r2.1` | 546 MB | commit `a41d33441bb17dc06d1693c72ebe92b734ed4d10` (2016-11-23) | not stated |
| gcc 4.7.2 toolchain, Windows-hosted | Ingenic FTP | 267,967,408 B | sha256 `4ff17a6da8d8b93e8f2f25c741e7378ee3254889d4dd0d143e4aa21104510936` | not stated |
| gcc 4.7.2 toolchain, Linux, community copy | GitHub `Dafang-Hacks/mips-gcc472-glibc216-64bit` | 91,963,029 B | sha256 `eb27524c5c3a142ab068f4e7174b969e781469a240002c60d77bef1582f09351` | none declared |
| Ingenic OEM SDK dump, X1000/X1500 (`ms800/`, sparse) | GitHub `YuanhuanLiang/X1000` | 71 MB checked out | commit `d0001592ba8555c8e24736eccf354108a056c4d7` | none declared; not a GPL release |
| X1000 software manual, Chinese (`X1000软件开发手册V1.0.pdf`) | inside the dump above, `docs/` | 3,068,915 B | sha256 `680120a778d77f4afcd2f6f580e7e9551813d328eded432a898518884ed0ebb1` | Ingenic document |
| Open HBC3000 driver (`hiby_custom_kernel_hbc3000/`) | GitHub `hiby-modding/hiby-custom-kernel`, `boards/r3proii/modules/sa_sound_hbc3000/` | 31,264 B | commit `80db6993a3db48b0b56dc019ffc6446d74fdeacc`; file sha256 `aa9cac3e3932fafec46757e2765436dea891d3aa4a82869678c8b230f8d69efd` | GPL-2.0 |
| Open HBC3000 FPGA model (`funeos_hbc3000/`) | GitHub `seilent/funeos`, `kernel/hbc3000/` | 25,429 B (Verilog) | `hbc3000.v` sha256 `e8eca7c8f930872b0ef70228749f406e9dc2ccefdeae1fc06a27436d0b659ed4` | GPL-3.0 |
| Ingenic FTP release notes | `ftp://ftp.ingenic.com.cn/ReleaseNote.txt` | 16,597 B | sha256 `a5ba9378432956875f337f29bfe5429e7e13ea966fb4b4f3e6429d56f3cc84f4` | Ingenic document |

## 2. Tier 1 — HiBy's own GPL source: nothing public

Findings:

- The `github.com/hiby-music` address that a community document points to for
  GPL sources **does not exist** (HTTP 404).
- The HiBy modding group `github.com/hiby-modding` has no HiBy source for any
  model. It rebuilds kernels from Ingenic's SDK and re-implements HiBy's closed
  modules from their observed behaviour. It covers only the newer X1600E
  players (R1, R3 II 2025, R3 Pro II, Tempotec V1).
- An owner of a **HiBy R2** (also an Ingenic X1000 player) publishes his
  findings at `https://lp0.ink/hiby-r2-doom.html`. He writes that HiBy does not
  publish its open-source archives and that the kernel has everything built in
  with no modules, "so this part of the BSP should have been published".
- The R2 kernel banner is
  `Linux version 3.10.14 (fkp@Android-Server) (gcc version 4.7.2 (Ingenic 2015.02) ) #1 PREEMPT Thu Nov 24 15:38:05 CST 2022`.
  The builder `fkp` is the same person who built the X30's V1.2 and V1.3, on
  the same toolchain. So HiBy's X1000 kernels form one family.
- A Rockbox developer's article from 2020 on Ingenic-based players reports
  the same: of the device makers he knew, only FiiO publishes its Linux
  sources.

**Conclusion:** the written request to HiBy is the only route to the real X30
source. Suggested text, with all three banners:

> To whom it may concern: I own an Oriolus DPS-L2 (HiBy X30). The device ships
> Linux kernel 3.10.14 under GPLv2. I request the complete corresponding source
> code of the Linux kernel for firmware versions V1.1, V1.2 and V1.3, including
> the build configuration and build scripts. The kernels identify themselves as:
> "Linux version 3.10.14 (xjh@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02))
> #2 PREEMPT Fri Jan 22 15:34:24 CST 2021" (V1.1), "… (fkp@HiBy-Linux) … #1
> PREEMPT Wed May 12 16:45:45 CST 2021" (V1.2), and "… (fkp@HiBy-Linux) … #1
> PREEMPT Fri Jun 4 16:10:02 CST 2021" (V1.3). Thank you.

**A second company to ask:** the Cayin N3Pro runs HiByOS on the same Ingenic
X1000 with kernel 3.10.14 (per the Rockbox port `github.com/ctzjj/Rockbox-N3Pro`).
Cayin has the same GPL obligation, and its kernel would share most of the X30's
driver code. This has not been contacted.

## 3. Tier 2 — ESS reference driver and sibling devices

### 3.1 Unique strings: nothing found

GitHub code search returned no kernel source for any of these:

| Search string | Result |
|---|---|
| `"ES9038_PRO Set Dpll"` | no matches |
| `"es9038_test"` | no matches |
| `"fkp@HiBy-Linux"`, `"Ingenic 2015.02"` | no matches |
| `hbc2500` | only the OEM dump in §3.3, the HiBy R5 config in §3.4 and the Rockbox N3Pro notes; other matches are unrelated files |
| `hbc3000` | only the open re-implementations in §3.2 and copies of them |
| `es9038pro.c` | two unrelated test scripts |

So HiBy's ES9038PRO codec driver has no public source.

### 3.2 Two open re-implementations of the HBC3000 driver

Neither is HiBy's source. Both are written for the **HiBy R3 Pro II**
(Ingenic X1600, kernel 4.4.94), so they are semantic references for the
V1.3-era `hbc3000_*` driver family only. Neither covers the older `hbc2500`
9-bit path that V1.1 uses.

**`sa_sound_hbc3000.c`** (`hiby-modding/hiby-custom-kernel`). The module powers
the FPGA, loads HiBy's configuration over JTAG into the FPGA's SRAM (lost
whenever the FPGA loses power), then drives it with 12-bit words, most
significant bit first, over three of the JTAG pins.

**`hbc3000.v`** (`seilent/funeos`). A Verilog model of the companion written
with Gowin GW1N primitives, the same family as the X30's chip. The repository
also has a Gowin constraint file, a pin table, and scripts that use the
`apycula` tools your reports used. This is an open replacement design for the
R3 Pro II's companion.

**Register map.** The three sources agree:

| Bits 11:10 | Register | Contents | `hbc3000.v` decode |
|---|---|---|---|
| 0 | clock word | bit 9 crystal select, bits 8:7 clock mode, bits 6:3 bit-clock divider, bits 2:0 format | bit 9 selects one of two oscillator inputs; divider nibble `dw`; format 0 = PCM, 1 or 3 = DoP, 4 = DSD |
| 1 (`0x400`) | GPO group 0 | ten output bits | `gpo0 <= s[9:0]` |
| 2 (`0x800`) | GPO group 1 | ten output bits | `gpo1 <= s[9:0]` |
| 3 (`0xC00`) | misc | bit 9 module power-down, bits 8:7 crystal power-downs, bit 6 set after loading, bit 5 clock output off | bit 9 is active low, bits 8 and 7 power-downs |

This matches the `0x400` and `0xC00` words in `mmsota_report.md` §3.5.

**Word layout versus your §V16.1.** Your reports derived this from the V1.3
kernel's sender:
`lane[2:0] | (e7 & 0xF) << 3 | (e6 & 3) << 7 | (e5) << 9 | (e4 & 3) << 10`.
The open driver builds the same word (line 707):

```c
word = (reg & 3) << 10 | xtal << 9 | (mode & 3) << 7 | (div & 15) << 3 | (low & 7);
```

Five fields, same positions, same masks. The layout of the V1.3 protocol is
confirmed by two independent open sources.

**The values are firmware-specific.** The R3 Pro II and the X30 use different
FPGA configurations and different crystals, so the divider and format codes
differ. The X30's active codec table (`0x8041e204`, 13 entries, extracted from
the V1.3 image) against the open driver's table for ESS converters:

| Rate | X30: crystal, mode, divider | R3 Pro II: crystal, mode, divider |
|---|---|---|
| 32 000 | 1, 1, 5 | 1, 1, 3 |
| 44 100 | 0, 1, 3 | 0, 1, 2 |
| 48 000 | 1, 1, 3 | 1, 1, 2 |
| 64 000 | 1, 0, 2 | 1, 1, 1 |
| 88 200 | 0, 0, 1 | 0, 1, 1 |
| 96 000 | 1, 0, 1 | 1, 1, 1 |
| 176 400 | 0, 3, 0 | 0, 1, 0 |
| 192 000 | 1, 3, 0 | 1, 1, 0 |
| 352 800 | 0, 3, 4 | 0, 3, 5 |
| 384 000 | 1, 3, 4 | 1, 3, 5 |
| DSD64 (2 822 400) | 0, 1, 1 | not in that table |
| DSD128 (5 644 800) | 0, 0, 0 | not in that table |
| DSD256 (11 289 600) | 0, 3, 4 | not in that table |

The crystal column is identical: the second crystal for the 48 kHz family and
its multiples, the first for the 44.1 kHz family. The divider columns both
decrease with rate, but the codes mean different things. The open driver
documents its own codes as "0 ÷1, 1 ÷2, 2 ÷4, 3 ÷6, 4 ÷8, 5 ×2, 6 ÷12, 7 ×4".
Your reports decoded the X30's codes as a 4-bit value with odd codes ÷(code+1),
plus code 4 as a bypass. This is consistent with HiBy's R5 kernel config,
which offers the HBC3000 driver with a firmware option named
`SA_HBC3000_FW_QCOM_45_49MHZ`: several FPGA configurations exist, selected by
crystal frequency.

**Fits device-test round 2.** In the Verilog model the FPGA generates the
BCLK and LRCK that go to the SoC, so the FPGA is the I2S master. That agrees
with your conclusion that V1.3's interface is paced by the FPGA. It is a model
for a different board, so treat this as supporting evidence.

**JTAG load sequence in the open driver:** reset, REPROGRAM twice,
CONFIG_ENABLE, ERASE_SRAM twice, CONFIG_DISABLE, CONFIG_ENABLE, WRITE_SRAM,
shift the configuration (most significant bit first), then CONFIG_DISABLE and
 NOOP, then read the USERCODE register. Its comment says the GW1N-1 reports a
user code that does not match and still works. The driver has pin tables for
two chips, GW1N-1 and GW1N-9, because the R3 Pro II ships with either. The X30
has the GW1N-1.

### 3.3 Ingenic's "smart audio" reference board

The OEM SDK dump (`YuanhuanLiang/X1000`) contains more X1000 boards than the
public SDK, including one named `idriver`
(`BOARD_X1000_IDRIVER_V10`). It has files with the same `sa_` prefix as the
HiBy drivers in your kernel: `sa_sound_switch`, `sa_sound_setting`,
`sa_earpods_wire.h`, `sa_keypad_ring.h`. One codec file in it
(`ak4490-i5-snd-soc.c`) calls `hbc2500_set_samplerate()` and includes
`plat/hbc2500.h`, but that header is not in the tree.

This suggests the `sa_*` naming and the HBC2500 interface come from Ingenic's
reference code for audio players, and that HiBy's board support was built on
it. The dump has no ES9038 or HBC driver source. It also contains
`sound/soc/ingenic/asoc-v13/`, Ingenic's I2S, PCM and S/PDIF drivers for the
X1000, which are the SoC side of your audio path. Ingenic's public SDK trees
do not contain the `idriver` board.

### 3.4 Sibling devices and corrections to the brief

| Device | What it is | Value to us |
|---|---|---|
| **HiBy R2** | Ingenic X1000, HiByOS-style, kernel 3.10.14 built 2022-11-24 by `fkp` with the same toolchain. Its firmware (`r2.upt`) is on HiBy's support page. | A later HiBy X1000 kernel from the same engineer. Its symbol table could be compared with the X30's to separate shared HiByOS code from X30-specific code. Not downloaded. |
| **Cayin N3Pro** | HiByOS, Ingenic X1000, kernel 3.10.14. The Rockbox port's notes list the same companion pin names as your kernel (`GPIO_HBC2500_PIN_{RES,SDO,CS,CLK}`, GPIO bank B, pins 39 to 42). | A sibling from a second manufacturer, who has the same GPL obligation. |
| **HiBy R5** | A Snapdragon arm64 device with kernel 3.18, **not** Ingenic. Its kernel config is in `github.com/snoopy112/hiby_r5_kernel_module`. | Shows HiBy's own kernel options: `SA_HBC2500`, `SA_HBC3000`, `SA_HBC3000_FW_QCOM_45_49MHZ`, `SND_SOC_ES9028Q2M_DUAL`, `SND_SOC_ES9028Q2MX2_R6PRO`, `SND_SOC_CS43198X2_R5`, `SND_SOC_ES9028PROX2_R8`. The HBC driver family is shared across HiBy's Snapdragon and Ingenic products. |
| **FiiO M3K** | Ingenic X1000 on the Halley2 reference design. FiiO publishes its kernel: `github.com/FiiOapp/FiiO_Kernel_M3K`. | A DAP vendor's GPL kernel for the same SDK. It contains no ESS codec driver. Useful as a second DAP configuration (`halley2_linux_sfcnand_mass_defconfig`). |
| iBasso DX200 | **Rockchip** Android device. | Not a sibling. The brief lists it as Ingenic X1000; that is wrong. |
| HiBy R3 Pro II, R1 | Ingenic X1600E. | Source of the open re-implementations in §3.2. |

Not searched: Opus #1/#2, gitee, Head-Fi, and code-search services other than
GitHub.

## 4. Tier 3 — Ingenic X1000 SDK and toolchain

### 4.1 Ingenic's Git server is alive

`http://git.ingenic.com.cn:8082/gerrit/` answers anonymous read access. (The
older address in Ingenic's 2016 release notes, `git1.ingenic.cn`, does not
resolve. The 2019 notes use the address that works.)

| Repository | Contents |
|---|---|
| `Manhattan/platform/manifest` | SDK manifests, 312 branches. The X1000 kernel 3.10.14 line: `halley2-v2.0-20160411`, `phoenix-v3.0-20160411`, `pansy-v1.0-20160801`, `x1000-v4.0-20160918`, `x1000-v5.0-20161213`, `x1000-v6.0-20170428`, `x1000-v7.0-20170919`, `x1000-v8.0-20180316`, `x1000-v8.2-20181116`, `x1000-v9.0-20191212`; also `Halley3-v1.0/v2.0/v3.0` and kernel 4.4.93 branches. |
| `AOSP/kernel/mips` | The kernel repository for SDK versions up to v6.0 (1,086 refs). It also has 2015 tags: `Halley-v2.0`, `v2.1`, `v2.2`, `Phoenix-v1.0`, `v2.0`. |
| `kernel/kernel-3.10` | The kernel repository from v7.0 on, on branch `ingenic-kernel-3.10.14`. |
| `bootloader/u-boot` | U-Boot, branch `ingenic-master`. |
| `toolchains/install/mips-gnus/mips-gcc472-glibc216` | gcc 4.7.2 toolchain. Branches: `linux_r1.0`, `r2.0`, `r2.0-32bit`, `r2.1`, `r2.1-32bit`, `r2.2`, `r2.2-32bit`. |
| `toolchains/install/mips-gnus/mips-gcc520-glibc222` | gcc 5.2 toolchain used by v7.0 and later. |
| `toolchains/install/mips-gnus/qemu-ingenic` | A QEMU build from Ingenic. |

Each SDK manifest lists every project of that SDK (build system, U-Boot,
kernel, buildroot, tools). For example, the v3.0 manifest names the kernel as
`AOSP/kernel/mips` and the toolchain as branch `linux_r2.1`.

### 4.2 Which SDK version HiBy's kernel comes from

I compared the V1.3 kernel's function names with three official versions:

| SDK version | Names explained | Explained only by this version or group |
|---|---|---|
| April 2016 (`halley2-v2.0-20160411`) | 15,385 of 17,394 (88.5%) | 7 names that exist only here: `x1000_pm_enter`, `x1000_pm_init`, `dwc2_jz_input_init`, `dwc2_clk_is_enabled`, `dwc2_get_detect_pin_status`, `dwc2_suspend_controller`, `dwc2_resume_controller` |
| v6.0 (2017-04-28) | 15,390 (88.5%) | 5 names (`ssi_underrun`, `ssi_overrun`, `rxfifo_rreq`, `txfifo_treq`, `sfc_end`) |
| v9.0 (2019-12-12) | 15,359 (88.3%) | none on its own |

Your kernel contains names that exist only in the April 2016 tree **and**
names that exist only from v6.0 on (`dmic_start`, `dmic_stop`, `softclk_enable`,
`ecm_cleanup`, `ecm_unbind_config`, `ecm_bind_config`, `jz_pcm_prepare`,
`init_softclk_clk`, `get_wifi_mac_addr_from_cmdline`). It also has 28 `sfc_*`
names in the pre-v9.0 form (`jz_sfc_irq`, `sfc_cmd_en`, `sfc_data_en` and so
on), which v9.0 renamed.

**Reading:** HiBy started from an SDK of the 2016 to early-2017 period and
merged a few later pieces. That fits the gcc 4.7.2 toolchain, which Ingenic
replaced at v7.0. For the power-management and USB controller code, the April
2016 tree is the closer reference. For everything else the versions are almost
identical. The official v6.0 and the GitHub mirror explain the same 15,390
names, so the mirror is faithful.

### 4.3 Toolchains

| Copy | Host | Version string in the compiler | Verdict |
|---|---|---|---|
| Ingenic Git, branch `linux_r2.1` | Linux x86-64 | `--with-pkgversion='Ingenic 2015.02'` | **Exact match to your kernel banner, and it runs on a 64-bit machine.** |
| Ingenic Git, branch `linux_r2.1-32bit` | Linux 32-bit (i386) | `--with-pkgversion='Ingenic 2015.02'` | Exact match. This is the branch Ingenic's 2016 release notes name for 32-bit build servers. |
| Ingenic FTP `mips-gcc472-glibc216-mingw32.tar.bz2` | Windows | `--with-pkgversion='Ingenic 2015.02'` | Exact match. |
| `Dafang-Hacks/mips-gcc472-glibc216-64bit` | Linux x86-64 | `--with-pkgversion='Ingenic r2.3.3 2016.12'` | Same gcc 4.7.2 and glibc 2.16, later Ingenic package. Not needed now. |

All are gcc 4.7.2 (CodeSourcery 2012.09) with glibc 2.16, targeting mips32r2
hard-float. Version strings were read with `strings`; nothing was run. The
Ingenic Git copies are full directory trees, 546 MB and 619 MB.

### 4.4 Ingenic FTP server

`ftp://ftp.ingenic.com.cn`, login `ingenic_public`, password `BFdg2f9B12`.
These guest credentials are published in the README of
`github.com/hiby-modding/hiby_os_crack`, section "Sources". Directories:

- `Ingenic-MIPS-Toolchain/releases/Toolchains/`: the Windows gcc 4.7.2 build,
  `mips-gcc520-glibc222`, `mips-gcc720-glibc226`, `mips-gcc720-glibc229`, and
  others.
- `SOC/X1000/`: datasheets only (`X1000_DS.pdf`, the XBurst ISA manual, Halley2
  board PDFs).
- `DevSupport/Tools/Toolchain/`: gcc 4.3 and 4.1 toolchains only.
- `ReleaseNote.txt`: covers the newer r5.x and r6.x toolchain releases only.

### 4.5 Other official channels

- **Ingenic release pages:** `ingenic.com.cn/news-detail/nid-240.html`
  (Phoenix v3.0, 2016), `en.ingenic.com.cn/news-detail/nid-310.html` (v9.0,
  2019, with a ZIP download of the whole SDK). Support address:
  `support@ingenic.com`.
- **Ingenic's GitHub org** (`ingenic-official`) has repositories only for the
  T-series, C-series, MCU and AI lines. There is no X1000 kernel there.
- **gitee `ingenic-dev/ingenic-linux-docs`:** named by the community README as
  Ingenic's documentation repository. Not searched.

## 5. How the SDK tree relates to your V1.3 kernel

### 5.1 Function names

Method: take every function name from
`dps-l2/analysis/V1.3/kernel/kallsyms_v13.txt` and look for a definition with
that name in the SDK tree. Script: `lineage_overlap.py`. Full output:
`lineage_vs_sdk_v6.0.txt`.

| Measure | Value |
|---|---|
| Text symbols in the V1.3 kernel | 17,394 (8,542 local, 8,852 global; 147 more are weak) |
| Names with a definition in the SDK tree | 15,390 (88.5%) |
| Names without one | 2,004, in 212 contiguous clusters |

This is approximate. Names generated by macros (system-call stubs such as
`SyS_*`, compiler-suffixed names like `.isra`, exception handlers, the
runtime-patched `__copy_page`) count as "not explained" although they are
ordinary kernel code.

The clusters that are genuinely HiBy's additions, largest first. Sizes run
from the first to the last unexplained symbol and include gaps.

| Address range | Size | Symbols | Content |
|---|---|---|---|
| `0x80518194..0x80523c34` | 47,776 B | 178 | `__init` functions of the HiBy drivers (`es9038_pro_i2c_driver_init` to `sa_sound_setting_init`); freed at boot |
| `0x80198324..0x801a0340` | 32,796 B | 132 | exFAT (53 symbols) plus FAT and buffer helpers |
| `0x80191860..0x8019779c` | 24,380 B | 105 | exFAT driver |
| `0x802e71f0..0x802eb310` | 16,672 B | 89 | AXP power-management chip driver |
| `0x80352e00..0x80356ad0` | 15,568 B | 96 | Companion and output-switch code: `hbc3000_*` (11), `hbc2500_*` (9), `jtag_*` (9), `switch_*` (16), `snd_*` (13), `sa_*` (8), `sa2k_*` (3) |
| `0x8034b2f0..0x8034d080` | 7,568 B | 56 | ES9038PRO codec driver |
| `0x8024d2e0..0x8024e7b0` | 5,328 B | 17 | `sa_config_*`, `sa_pwm_led_*` |
| `0x802dcaf0..0x802dd9c0` | 3,792 B | 14 | `earpods_adc_*`, `adc_key_*` |
| `0x802cd44c..0x802cdba8` | 1,884 B | 3 | `uac_sa_*` USB-audio gadget |
| `0x8030f5c0..0x8030fbd0` | 1,552 B | 8 | `sau_*` verification driver |

HiBy's audio drivers are built into the kernel. Several have the same names
as the modules that `hiby-modding` re-implemented for the X1600 players
(`uac_sa`, `sau`, `sa_config`, the earpods ADC), so those open sources are
semantic references for your kernel too.

### 5.2 Configuration inferred from the symbol table

HiBy's `.config` is not available and the kernel has no embedded copy. As a
substitute, `config_infer.py` reads every `obj-$(CONFIG_X) += file.o` line in
the SDK tree, collects the functions defined in those files, and checks which
of them appear in your symbol table. It examined 7,590 options. This is
approximate: an option counts as compiled in when at least 15% of its
function names are present, and options whose files are shared with other
options are left out.

**Compared with Ingenic's `halley2_linux_sfcnand_ubi_defconfig`:**

- **No module support.** `CONFIG_MODULES` is off. Everything is built in.
- **57 options that Ingenic's reference config enables are absent** from your
  kernel. They are mostly things a player does not have: camera and video
  (`VIDEO_V4L2`, `SOC_CAMERA`), Ethernet (`JZ_MAC`, `PHYLIB`, `MII`), IP
  filtering (`NETFILTER`, `IP_NF_*`), USB network adapters, `PERF_EVENTS`,
  `SECCOMP`, and the LED framework.
- **418 options are compiled in although the reference config lists them as
  not set.** Many are sub-options that follow from a parent being enabled, but
  some are real additions, for example the regulator framework
  (`CONFIG_REGULATOR`, about 25 KB) for the AXP chip.

**Largest compiled-in subsystems with a solid name match** (text bytes,
overlapping, from the symbol table):

| Subsystem | Options | About |
|---|---|---|
| USB | `CONFIG_USB` | 107 KB, including the Android gadget used for ADB, mass storage, and the ECM, RNDIS, ACM and functionFS gadget functions |
| Sound | `CONFIG_SND_SOC`, `CONFIG_SND_PCM`, `CONFIG_SND` | 80 KB in total |
| Terminal and console | `CONFIG_TTY`, `CONFIG_HW_CONSOLE`, `CONFIG_VT` | 66 KB in total |
| Control groups | `CONFIG_CGROUPS`, `CONFIG_BLK_CGROUP`, `CONFIG_CPUSETS` | 46 KB in total |
| Regulator and register map | `CONFIG_REGULATOR`, `CONFIG_REGMAP` | 48 KB in total |
| Crypto | `CONFIG_CRYPTO_BLKCIPHER2`, `_HASH2`, `_ALGAPI2`, `_DES`, `_SHA256`, `_SHA1`, `_MD5`, `_HMAC`, `_CBC` | about 60 KB |
| Serial | `CONFIG_SERIAL_CORE`, `CONFIG_SERIAL_JZ47XX_UART` | 36 KB |
| I2C | `CONFIG_I2C` | 16 KB |
| Raw MIDI | `CONFIG_SND_RAWMIDI` | 14 KB |
| Debug filesystem | `CONFIG_DEBUG_FS` | 13 KB |

Control groups, the terminal and console layer, Raw MIDI, RFKILL and several
USB gadget functions are plausibly unused on a music player. Removing them
would only be possible by rebuilding from source, not by binary patching.
Which of them the player actually uses has not been checked.

The full table is `config_infer_v6.0.tsv`.

## 6. Verification checklist from the brief, §4

For the Ingenic SDK kernel tree:

- [x] Kernel version 3.10.14 (`Makefile`).
- [ ] `es9038_pro_*` symbols: **absent**.
- [ ] ALSA control names: **absent**.
- [ ] Register cache, DPLL path, THD registers, FIR tables: not applicable;
  the codec driver is not in the tree.
- [ ] `hbc2500_*` / `hbc3000_*`: **absent**.
- [ ] HiBy's `.config`: **not available**. Inferred in §5.2.
- [x] Toolchain with "Ingenic 2015.02": **found** (§4.3).

No candidate source passes as HiBy's kernel. The SDK tree is a platform
baseline only.

## 7. Corrections to `kernel_research.md`

| Brief says | Actually |
|---|---|
| The DAC clock FPGA is a "Lattice GW1N-1" | It is a **Gowin** GW1N-1. |
| `dps-l2/analysis/V1.3/kernel/kallsyms.txt` | The file is `kallsyms_v13.txt`. 17,541 lines; all are text or weak symbols, with no data symbols. |
| `dps-l2/analysis/tools/deadspace_scan.py` and the C1 builder | Not present on this machine. Appendix A has the scanner's full listing. |
| iBasso DX200 is an X1000 device | Rockchip (§3.4). |
| HiBy's R-series of that era is a sibling | Only the X1000 models are (R2, and the N3Pro from Cayin). The R5 is Snapdragon (§3.4). |
| The V1.1 banner has not been extracted | See §8. |

Everything else in §1.4 that was checked matches this machine: `vmlinux.bin`
is 5,430,116 bytes and `hiby_player` is present, and every address in the
brief that was checked against `kallsyms_v13.txt` agrees.

## 8. Kernel banners of all three firmware versions

Read with `strings` from the local `dps-l2/analysis/V1.*/kernel/vmlinux.bin`:

```
V1.1  Linux version 3.10.14 (xjh@HiBy-Linux)  (gcc version 4.7.2 (Ingenic 2015.02) ) #2 PREEMPT Fri Jan 22 15:34:24 CST 2021
V1.2  Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02) ) #1 PREEMPT Wed May 12 16:45:45 CST 2021
V1.3  Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02) ) #1 PREEMPT Fri Jun  4 16:10:02 CST 2021
```

V1.1 was built by a different engineer (`xjh`) than V1.2 and V1.3 (`fkp`). All
three used the same toolchain.

## 9. Not done yet

- Mission B (free-space scan refinement, `set_es9038_test` decode).
- Comparing the HiBy R2 kernel's symbol table with the X30's.
- Searching gitee, Head-Fi, and code-search services other than GitHub.
- Checking which of the compiled-in subsystems in §5.2 the player uses.
- Contacting HiBy or Cayin.
- A trial build of the SDK kernel with the official toolchain, to see whether
  the toolchain runs on the host and how close the result comes to HiBy's
  binary. Nothing has been executed so far.

## 10. Files in `/tmp/opencode/kernel_research/`

| File | What it is |
|---|---|
| `src/` | SDK v6.0 kernel tree (GitHub mirror) |
| `versions/` | Three official kernel versions |
| `ingenic-manifest/`, `ingenic_manifest_refs.txt`, `ingenic_kernel-3.10_refs.txt`, `ingenic_AOSP_kernel_mips_refs.txt` | SDK manifests and the reference lists of Ingenic's kernel repositories |
| `tc_official_r2.1/`, `tc_official_r2.1-32bit/`, `tc_linux/`, `tc_mingw/` | Toolchains |
| `ms800/` | OEM SDK dump (sparse) with the X1000 manual |
| `hiby_custom_kernel_hbc3000/`, `funeos_hbc3000/` | Open HBC3000 driver and FPGA model |
| `lineage_overlap.py`, `lineage_vs_*.txt` | Function-name comparison per SDK version |
| `config_infer.py`, `config_infer_v6.0.tsv` | Configuration inference |
| `extract_rate_tables.py` | Extracts the HBC3000 rate tables from a kernel image |
| `version_diff.py` | Names explained exclusively by one SDK version |
| `SHA256SUMS` | Checksums |

## 11. Reproduction

```sh
cd /tmp/opencode/kernel_research
# official kernel versions (anonymous read access)
git clone --depth 1 --branch ingenic-linux-kernel3.10.14-x1000-v6.0-20170428 \
    http://git.ingenic.com.cn:8082/gerrit/AOSP/kernel/mips v6.0
git clone --depth 1 --branch ingenic-linux-kernel3.10.14-x1000-v9.0-20191212 \
    http://git.ingenic.com.cn:8082/gerrit/kernel/kernel-3.10 v9.0
# official toolchain, 64-bit Linux host
git clone --depth 1 --branch linux_r2.1 \
    http://git.ingenic.com.cn:8082/gerrit/toolchains/install/mips-gnus/mips-gcc472-glibc216
strings -n 6 mips-gcc472-glibc216/libexec/gcc/mips-linux-gnu/4.7.2/cc1 | grep -o "with-pkgversion='[^']*'"
# function-name comparison
python3 lineage_overlap.py <repo>/dps-l2/analysis/V1.3/kernel/kallsyms_v13.txt src out.txt
# configuration inference
python3 config_infer.py <repo>/dps-l2/analysis/V1.3/kernel/kallsyms_v13.txt src out.tsv \
    src/arch/mips/configs/halley2_linux_sfcnand_ubi_defconfig
# HBC3000 rate tables from the V1.3 image
python3 extract_rate_tables.py <repo>/dps-l2/analysis/V1.3/kernel/vmlinux.bin 0x8041e204
# Ingenic FTP
curl --user 'ingenic_public:BFdg2f9B12' ftp://ftp.ingenic.com.cn/Ingenic-MIPS-Toolchain/releases/Toolchains/
```
