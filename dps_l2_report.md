# Oriolus DPS-L2 firmware analysis

Scope: the three stock firmwares in `dps-l2/firmware/` —
`L2-V1.1/update.upt`, `L2-V1.2/update.upt`, `L2-V1.3/update.upt`
(V1.3 = the product baseline; V1.1 = the "good-sounding" reference) —
plus the `custom/` dpsmod and experiment images. The V1.1 → V1.3
sound-signature investigation is **resolved to two testable
mechanisms** (§13.5, §16.5); the current phase is the device
experiment round (§24) and the residual gateware open items (§26).

- **Revision 3 (2026-12-13).** This revision supersedes the 2026-12-09
  text. It merges `sota_report.md` (clock/gateware deep-dive + the
  built experiment images) and `mmsota_report.md` (codec/userspace/
  board re-derivation + the V1.2 bisect) into this file, correcting the
  earlier model where the two reports disproved it. Every load-bearing
  number was re-verified against the binaries during the merge
  (ledger + correction list: §25). The two source reports remain in
  the repo, unmodified, as primary evidence records; `§V…` cites refer
  to `sota_report.md`, bare `§…` to this file.
- Dates of analysis: 2026-12-09 (baseline, §1–§12), 2026-12-12/13
  (re-derivation, gateware decode, V1.2 bisect, experiment build),
  2026-12-13 (cross-verification and this merge).
- Analysis environment: this repo's flake devshell (REA 7.0.0 MCP +
  binwalk 3.1.0 + binutils + rizin 0.9.1 + vendored `ubi_reader`
  0.8.16, see `pkgs/ubi-reader.nix`), plus a local apicula clone at
  `../apicula` for the FPGA bitstream work (§20.8).
- Artifacts: `dps-l2/analysis/` (deliberately untracked, §11).
- All digests below were verified against REA's independent ISO
  inventory and the vendor's own MD5 manifest inside each package, and
  re-verified for this revision (§25).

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
| V1.2 → V1.3 | the companion's **gateware image + command protocol**: V1.1/V1.2's directly-divided MCLK (**128·fs**, gate-level validated, §20.10) becomes an **on-chip rPLL-synthesized, dynamically divided MCLK at 256·fs** driven by a new 12-bit word protocol (§20.11) | yes — the **DAC MCLK** |

Because the ES9038PRO runs with its **jitter eliminator/DPLL
disabled** (`reg 13 = 0xC0`, never rewritten) in *every* version,
MCLK phase noise reaches the modulator unfiltered — which is why the
clock change is audible at all. No level/gain register changed, so
"louder" is most likely perceptual. The owner's earlier custom builds
already carried `reg 7 = 0x40` (IIR reverted — verified in their
kernels, §24.2) and still sounded rough ⇒ the clock step (V1.3) is the
leading suspect for the residual, with the IIR bit a smaller,
separately testable candidate.

**Where the work stands:** four **built and audited experiment firmware
images** (§24) isolate the two clock sub-mechanisms on real hardware —
`expA` (jitter eliminator re-enable, reg 13 → 0xE0), `expB1` (codec
lane → 128·fs with firmware-sanctioned divisor codes), `expAB` (both),
`expA_v11` (the reg-13 patch on stock V1.1, as control) — plus a
**zero-flash stock V1.2 listen** that isolates the IIR bit with no
flashing at all. The listening protocol and decision matrix are §24.3.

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
| 22 | `hiby_player` internals: libsmartaudio pipeline, EQ/PEQ neutrality |
| 23 | The litegui framework map (object model, activities, `lg_list`) |
| 24 | Experiment images, listening protocol, decision matrix, verification |
| 25 | Verification ledger + corrections applied in this revision |
| 26 | Open items / next steps |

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
builder (`dps-l2/analysis/tools/build_exp_upt.py`) recomputes exactly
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
populated is a board question (§26). No CPLD was observed in the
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
the token index); maps at `dps-l2/analysis/V1.*/kernel/kallsyms.txt`.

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
| `build_exp_upt.py` | builds the four experiment images (§24) |
| `upt_audit.py` | re-runs the §25 static proofs; audits/decodes any `.upt` |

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
4. ~~What the MCLK actually is~~ → V1.1/V1.2: **crystal/(code+1) =
   128·fs**, gate-level validated; V1.3: rPLL-synthesized,
   **256·fs codec / 512·fs spdif / 8·fs DSD** (§20.10).
5. ~~Which kernel function carries the second reg-7 anchor~~ →
   `Audio_FIR_Filter_Switch` (the `ES9038_PRO FIR Filter` kcontrol
   put) — and in stock it is *dead wiring*; the cache anchor alone
   matters (§16.2).
6. ~~What V1.2 changed~~ → the codec step, isolated: reg-7 IIR +
   plumbing + dormant PEQ; FPGA image byte-identical to V1.1's
   (§13.5, §24.2).

Still open (details §26):

1. Whether a physical SA2000/MAX V CPLD exists on the board — the
   firmware can't answer (the lane is unreachable in both kernels,
   §20.12); needs a board re-check or a logging firmware on the
   `JTAG_*` pins.
2. Lane-7 (this device's actual DSD lane) pad behavior in the V1.3
   gateware sim; the ÷12 tap (EXP-B1's 32 kHz code) at gate level;
   full gate-level validation of the V1.3 divide law (blocked by
   characterized apycula netlist-recovery defects, §20.10.4).
3. Absolute confirmation of the crystal pair (45.1584/49.152 MHz) and
   the rPLL reference pad by scope (the law is already pinned by the
   rate tables + V1.1 gate-level precedent; a scope is now
   confirmation only).
4. SPL/U-Boot boundary inside `UBOOT.BIN` (strings/CRC-table evidence
   puts U-Boot proper ≈0x45000+); the LZO block at `0x47058` is either
   U-Boot's embedded lzo magic or a small compressed payload —
   undecided. Recovery kernel contents (on-device NAND `0x900000`
   only).
5. The ears-only experiment round (§24) — the decisive data still to
   be collected on the device.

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
| Kernel banner | `Linux 3.10.14 (xjh@HiBy-Linux) #2 PREEMPT Fri Jan 22 15:34:24 CST 2021` | `#1 PREEMPT …` (2021-05-12 build) | `Linux 3.10.14 (fkp@HiBy-Linux) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021` |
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
   (§20.9). Net effect: MCLK generation moved from **direct division
   of a doubled crystal (128·fs, gate-level validated)** to
   **on-chip rPLL synthesis at 256·fs** (§20.10).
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
| 2a | MCLK generation: pure division of a doubled crystal (gate-level validated law, §20.10) → on-chip rPLL synthesis, VCO = 16× crystal, feeding the fabric (§20.9) | **V1.3** | V1.1 side gate-validated; V1.3 rPLL from netlist defparams + apicula's formula; fabric routing partly unverifiable (§20.10.4) |
| 2b | MCLK/fs: **128·fs → 256·fs**, all ten PCM rates (§20.10) | **V1.3** | V1.1 side gate-validated; V1.3 side pinned 13/13 rates by its own tables + spdif cross-check + measured tap menu |
| 2c | protocol/choreography: 9-bit → 12-bit words, `0xC00`/`0x400` frames, 2 → 7 rate tables (§20.11) | **V1.3** | instruction-verified |
| — | shared, all versions: jitter eliminator/DPLL **off**, dither **off**, THD comp **off** (reg 13 = `0xC0` — three datasheet defaults disabled; §16.3) | — | cache-verified + datasheet-decoded — *not* a delta, but the reason the clock deltas reach the modulator unfiltered |

Not deltas (verified): everything else — SoC AIC/I²S/DMA/CGU (§21.4),
machine driver, board GPIO map, userspace DSP (graphic EQ
code-identical; V1.2+'s PEQ surface dormant and flat after factory
reset, §22.4), the companion chip itself (one GW1N-1 in all versions),
and **V1.2's FPGA image = V1.1's byte-for-byte**.

Ranked suspects for the audible change:

1. **The V1.3 clock step** (leading suspect for the residual
   "rough/loud/messy highs"): a synthesized MCLK (rPLL, VCO = 16×
   reference) replacing a cleanly divided one, plus a deterministic
   128→256·fs modulator-clocking change — with the chip's jitter
   eliminator disabled in every version (§16.3), so whatever the
   companion produces hits the modulator unattenuated. Not revertable
   in userspace and not touched by the IIR revert — matching the
   owner's report that the IIR-reverted customs still sounded off.
2. **The V1.2 IIR step**: datasheet reads as mostly a DSD-path effect
   (FIR bypassed there); subtle for PCM. The customs data
   weak-exonerates it as the sole cause (§24.2).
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

### 14.4 Refined sound-signature conclusion (superseded by §13.5/§16.5)

With the app layer's shipped tuning proven unchanged and the new DSP
machinery proven dormant-by-default, the audible V1.1 → V1.3 change
is attributed with high confidence to the **kernel-side audio path**:

1. **The companion-clock generation (V1.3)** — new gateware,
   protocol and clocking for DAC MCLK and SPDIF. *(Corrected in
   revision 3: not "HBC3000-equipped hardware vs V1.1's HBC2500
   path" — the same GW1N-1 chip in all versions, loaded with a
   different image; see §16.3, §20.7, §20.10.)*
2. **ES9038PRO input-source select + SPDIF-in (V1.2)**. *(Corrected:
   the `Set Dpll`/`THD` controls exist in all versions and are
   never driven — §16.4; the input-select path is likewise never
   driven in stock. The register-level verdict is §16.5: reg 7 IIR
   at V1.2, clock chain at V1.3.)*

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
| 4249097–4249124 | 28 | **NOS stage-1 FIR taps** in HiBy's unused custom table: taps 26/27 = `0x7FFFFFFF` (2× zero-order hold; stage 2's stock table is already a 4-tap boxcar → 8× NOS total) |
| 5104741 / 5104749 | 2 | driver register cache: **reg 6 `0x4a`→`0x4e`** (volume/soft-mute ramp rate 2→6: stock faded in ~0.37 s on every track start/resume; ~23 ms after) and **reg 7 `0x42`→`0x40`** (IIR bandwidth back to V1.1) |

The V1.1 build (`update_1`, from `patch_kernel.py`) carries the same
fixes 1–5 (driver code is instruction-identical between V1.1/V1.3;
only addresses move) but **not** the IIR revert or the ramp change —
V1.1 already initializes reg 7 to `0x40`, and its stock ramp was left
alone. Note the patcher's observation: *the stock ALSA control already
allows 0..15; only the kernel's put handler ignored ≥ 8* — so NOS
needed no control-range patch, just the put path and the FIR tables.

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
  - reg 37: `prog_en`[0] + `stage2_even`[2] (= 5) — cosine-symmetric
    28-coefficient stage 2, exactly as the patcher documents; reg37=0
    restores the built-in `filter_shape` filters; the datasheet's own
    `bypass_osf` path (external 8× oversampling) was deliberately not
    used — NOS is built from the programmable FIRs instead.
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

- V1.1/V1.2 image: fabric dividers only, **no PLL** — MCLK =
  crystal/(code+1) = **128·fs**, gate-level validated (§20.10);
- V1.3 image: an **rPLL** (VCO = 16× the reference) plus a re-timed,
  ~3.4× larger clock core — MCLK = **256·fs** codec lane / 512·fs
  spdif / 8×fs DSD, driven by a new 12-bit word protocol (§20.10,
  §20.11).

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
2. the DAC's MCLK generator (**V1.3**): same GW1N-1 chip, new
   gateware — from a cleanly divided 128·fs crystal chain to an
   rPLL-synthesized 256·fs chain behind a new command protocol —
   with the chip's jitter eliminator disabled in both, this is
   unfiltered clock-chain substitution.

Everything else — app, EQ, PEQ, kcontrols, 23 of 24 chip registers,
the SoC audio path, the machine driver, the board map — is identical
or inert. The two mechanisms are independently addressable on real
hardware: the IIR bit via the owner's existing customs (which carried
`reg 7 = 0x40` and still sounded rough ⇒ **not the sole culprit**) or
the zero-flash V1.2 listen; the clock mechanisms via the §24 images.
The listening protocol and decision matrix: §24.3.

### 16.6 On-device verification — the instruments are already in the kernel

The stock codec driver (all three versions) exposes two write-only
sysfs attributes on its i2c device (attr table at `0x804ee670`;
names `debug` and `es9038_test`, mode 0x80 — handlers disassembled):

- `echo N > <dir>/es9038_test` (N decimal) → **live chip register
  read-back**; prints `es9038_i2c_read  index:N,data:0xNN` to dmesg
  unconditionally (read path `0x8034b51c` → i2c read `0x802e5144`).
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
  live read, printks `es9038_i2c_read index:N,data:0xNN` to
  dmesg); harvest with `dmesg | tail >> /data/mod/dpsmod.log`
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

### 20.9 Gateware decode (apicula netlists)

Method: blob → `.fs` (`gowin_fs_diff.py`, header split validated
against the stored CRC-16/ARC) → `python3 -m apicula.gowin_unpack -d
GW1N-1`; netlists at `dps-l2/analysis/V1.*/kernel/hbc3000.v`
(17,885 vs 50,487 lines).

| | V1.1 (= V1.2) | V1.3 |
|---|---|---|
| DFFs (all variants) | 174 | 600 |
| LUT4 / LUT2 | 42 / 1 | 319 / 47 |
| ALU | 7 | 15 |
| MUX2 (routing) | 232 | 800 |
| rPLL | **0** | **1 (`PLL_0` @ R1C18)** |

V1.3 is a ~3.4× larger sequential design — a redesign, not a tweak.

**The rPLL — V1.3 only** (defparams in the netlist; verified against
apicula's own formulas — `gowin_pll.py:283-286`, enforced in
`gowin_pack.py:2477-2483`):

```
rPLL PLL_0:  IDIV_SEL=0 (÷1 in), FBDIV_SEL=1 (×2 fb), ODIV_SEL=8,
             DYN_SDIV_SEL=2, DUTYDA_SEL="1000", DEVICE="GW1N-1"
  CLKOUT = FCLKIN·(FBDIV_SEL+1)/(IDIV_SEL+1) = 2×FCLKIN
  VCO    = FCLKIN·(FBDIV_SEL+1)·ODIV_SEL/(IDIV_SEL+1) = 16×FCLKIN
  RESET tied to VSS (never reset); CLKOUT → R1C18_F4 → global spine
  R6C11_TRPLL0CLK0 → fabric; CLKOUTD dynamic (runtime divider)
```

With FCLKIN = the family crystal (§20.10), VCO = 722.5/786.4 MHz —
inside the GW1N rPLL band — and CLKOUT = 2× crystal is exactly the
doubled clock V1.1 had to receive from off-chip (§20.10.2): V1.3
synthesizes on-chip what V1.1 routed in. (An alternative formula
circulated in one working pass — `fCLKOUT = fCLKIN/4, fVCO =
2·fCLKIN` — is wrong; it put the VCO below the device band, its own
anomaly flag. apicula's source is the authority and was checked
directly.)

**Pin claims** (identical input sets, so the board wiring is fixed):
both images use the same six clock-capable inputs and the four
SSPI/JTAG-adjacent bidirectional pads — `R5C20_A` = IOR5A
(`RPLL_T_IN`/`GCLKT_2`, the dedicated PLL-input/global-clock pin:
plain clock input in V1.1, the rPLL's reference in V1.3), `R7C20_A`
(IOR7A, `GCLKT_3`), `R11C11_A/B` (IOB11A/B, `GCLKT_4/GCLKC_4`),
`R7C1_B` (IOL7B, `GCLKC_6`), plus the command slave interface
(`R6C1_C` = IOL6C `SCLK`, `R6C20_F/G/H` = IOR6F/G/H `SI`/`SO`/
`MCS_N`) and the JTAG upload pins. V1.3's I/O delta: `IOB16A
IOR4A IOL7A` added as outputs, `IOT10B`/`IOL10A/B` become
bidirectional — extra/return paths on exactly the pins the new clock
generation needs.

Caveat: apicula's GW1N-1 clock-spine decode is partial (some
GCLKT-pad→spine and LSR/enable pips are undecoded), so per-DFF
clock-domain attribution beyond the PLL/spine level is a tooling
limit, not a design fact.

### 20.10 The clock laws — V1.1 = crystal/(code+1) = 128·fs (gate-level validated); V1.3 = rPLL + 256·fs

Methods note (this subsection's credibility rests on it): all
primitive semantics are Yosys's Gowin `cells_sim.v`; everything was
evaluated **programmatically** with a purpose-built event simulator
over the netlists (`dps-l2/analysis/tools/hbc_{netlist,sim,run,run13,
decode}.py`) — hand-decoding LUT INIT hex produced three wrong
"decodes" before the simulator was trusted exclusively. Two simulator
bugs (mid-settle sampling; no power-on evaluation) were found and
fixed during validation — each had produced plausible wrong answers.
The scenario spine assignments below were validated against the
firmware rate tables, not assumed.

#### 20.10.1 The V1.1 word register and bit roles

The 9-bit SSPI word lands in an 8-stage shift register (bit 8 is
sacrificial — never set in any table). Word bits (b3 MSB of the low
nibble = divisor MSB):

| bit | role | evidence |
|---|---|---|
| 0–3 | divisor code (= divider−1, `divider = family_max/fs`) | feeds both half-comparators |
| 4 | SPDIF lane | gates `R2C20_OA`, reroutes `R7C1_B` out `R6C1_IOC` |
| 5 | 16×-rate lane (705.6/768k) | switches the output pad mux to 2× crystal |
| 6 | 48k-family flag | drives output pads only (`R11C11_OB`=b6 / `R7C20_OB`=~b6) — the **crystal mux is off-FPGA** |
| 7 | DSD | T-FF hold (`D=~Q4\|b7`), output-bank enable |

#### 20.10.2 The V1.1 divider — validated law

Core structure (pin-level truth from the netlist, confirmed in
simulation): an R5C11 counter bank negedge-clocked by the `GT00`
spine, with CE = a plain 4-bit equality comparator on the code bits
(`CE = count == code`), a T-FF `'a'` that toggles once per counter
wrap → **`'a' = GT00 / (2·(code+1))`**, and a resync epoch that
resets the bank (and SETs `'a'`) every 64 `'a`-periods, gated by the
external 2× clock sampled by a crystal-clocked DFF — the divider
re-phases deterministically to the incoming clock after every word
load. Simulator result across all 12 codes (crystal = 4 ticks):
output period = `4·(code+1)` ticks **exactly**, including code 0 →
`'a' = crystal`.

**V1.1 MCLK law: `MCLK = crystal / (code+1)` = 128·fs for every PCM
rate.** The crystal pair is forced by the law + the rate tables
alone (32 kHz's code 11 → crystal/12 = 4.096 MHz pins the 48-family
crystal at 49.152; 44.1 kHz's code 7 → crystal/8 = 5.6448 pins
45.1584):

| rate | word | code | crystal | MCLK | = |
|---|---|---|---|---|---|
| 44.1k | `0x07` | 7 | 45.1584 | 5.6448 | 128fs |
| 48k | `0x47` | 7 | 49.152 | 6.144 | 128fs |
| 88.2k | `0x03` | 3 | 45.1584 | 11.2896 | 128fs |
| 96k | `0x43` | 3 | 49.152 | 12.288 | 128fs |
| 176.4k | `0x01` | 1 | 45.1584 | 22.5792 | 128fs |
| 192k | `0x41` | 1 | 49.152 | 24.576 | 128fs |
| 352.8k | `0x00` | 0 | 45.1584 | 45.1584 | 128fs |
| 384k | `0x40` | 0 | 49.152 | 49.152 | 128fs |
| 32k | `0x4B` | 11 | 49.152 | 4.096 | 128fs |
| 64k | `0x45` | 5 | 49.152 | 8.192 | 128fs |
| 705.6k/768k | `0x20`/`0x60` | — | 2× crystal | 90.3168/98.304 | 128fs |

**GT00 = 2× family crystal (90.3168/98.304 MHz) is triangulated three
ways**: it is the only rate that makes the divide law 128fs at all
rates; the GCLKT_2 pad's fabric feeds crystal-clocked samplers
(meaningful only for a clock asynchronous to / faster than the
crystal); and V1.3's rPLL generates exactly ×2. In V1.1 that doubled
clock must come from **off-chip** (a board doubler or the older
companion generation); V1.3 brings it on-chip.

#### 20.10.3 V1.1 per-rate pad behavior, the DSD retraction, and the passthrough pad

Simulated pad table (validated scenario): MCLK pads `R10C1_OB`/
`R1C10_OB` = `'a'` in PCM (crystal/(code+1)); the b5 lane puts 2×
crystal on the pad (128fs at the 16× rates); code 0 leaves it at
crystal. `R10C1_OA`/`R1C10_OA` = `'a'`/64 (a slow auxiliary output);
`R2C20_OA` = the 2× clock. `R1C11_OA` is a pure **external-clock
router**: in PCM it passes the clock on input pad `R7C1_B` (gated
off in spdif mode, where the same clock reroutes out `R6C1_IOC`);
in DSD it passes a pad-`R7C20` clock. This is the pad that made the
2026-12-09 model read "the 3000 sits series in the MCLK path": an
externally generated clock *can* enter and exit — but the §20.10.2
law plus the device logs show the DAC's MCLK in V1.1 is the
divider's own output.

**DSD retraction:** the DSD/DCK machinery's enable nets are undriven
in the recovered netlist, and with the corrected simulator **no
polarity of those enables produces a toggling DCK**. The earlier
"DCK = crystal/16, /8, /4, /2 for DSD64/128/256/512 ⇒ 45.1584 MHz"
reading is **retracted** as a mid-settle artifact. Consequence: the
crystal inference rests on the PCM law alone (it holds), and in V1.1
the DSD clocks most plausibly come from outside this fabric (the
image's DSD bank is dormant — its enables are board-driven).

#### 20.10.4 V1.3: the rPLL and the new word — law pinned by the tables, gate path characterized

V1.3's 12-bit word (fields decoded from the sender at
`0x80353bc4..0x80353bf8`, verified): `[2:0]` lane/mode base, `[6:3]`
= **f7 divisor code**, `[7:8]` = f6/e6 output-config bits, `[9]` =
**f5 48k-family flag** (moved inside the word from V1.1's output
pads), `[11:10]` = f4. Every one of the 13 active-table rates fits
**`MCLK = crystal/(f7+1)`**, with **f7=4 selecting the raw 2× clock**
(90.3168/98.304 MHz) — zero exceptions (device-view table in
§20.11):

| rate | word | f5 | f7 | crystal/(f7+1) or 2× | = |
|---|---|---|---|---|---|
| 44.1k | `0x09D` | 0 | 3 | 11.2896 | **256fs** |
| 48k | `0x29D` | 1 | 3 | 12.288 | 256fs |
| 88.2k | `0x00D` | 0 | 1 | 22.5792 | 256fs |
| 96k | `0x20D` | 1 | 1 | 24.576 | 256fs |
| 176.4k | `0x185` | 0 | 0 | 45.1584 | 256fs |
| 192k | `0x385` | 1 | 0 | 49.152 | 256fs |
| 352.8k | `0x1A5` | 0 | 4 | 90.3168 (2×) | 256fs |
| 384k | `0x3A5` | 1 | 4 | 98.304 (2×) | 256fs |
| 32k | `0x2AD` | 1 | 5 | 8.192 | 256fs |
| 64k | `0x215` | 1 | 2 | 16.384 | 256fs |
| DSD64 | `0x08F` | 0 | 1 | 22.5792 | **8×fs** |
| DSD128 | `0x007` | 0 | 0 | 45.1584 | 8×fs |
| DSD256 | `0x1A7` | 0 | 4 | 90.3168 (2×) | 8×fs |

The spdif lane's f7 codes give 512fs for the standard rates; 705.6k
and 768k exist only there (f7=4 → still integer). V1.3's codec lane
drops 705.6/768k and DSD512 entirely.

Sim-validated layers (full-protocol model, all 13 words load
correctly): the 12-stage shift register and its chain order; the
capture architecture (f7 bits 1:1 into four DFFs, the **f7==4
bypass detector** `R3C17_LUT4_1` → `R3C17_Q1` gating the LB01-domain
registers — rises exactly for 352.8k/384k/DSD256); the lane decode
(`R4C15_LUT4_1` drives the `R10C1_IOA/IOB` output-enables; lane 5
drives the PCM pad, the simulated DSD lane tristates it); and the
output-pad census (`R10C1_IOA` = registered `R7C14_Q4`, the
PCM-lane MCLK output candidate — the positional counterpart of
V1.1's `'a'` pad, which retroactively confirms V1.1's MCLK-pad
identification; `R7C1_OA` = live word bit 0, a PCM/DSD mode flag to
the board).

**The recovery wall (characterized, not hand-waved):** a full
gate-level validation of the V1.3 law is **not achievable from the
current netlist** — 39 raw combinational SCCs reduce to 4 functional
cycles (3 repaired with evidence: the ALU I0 addend pins aliased to
same-tile SUMs — provably a decode artifact, since the system had two
fixpoints; and one P-LUT I3 aliasing, repaired by tracing the
dataflow), **370 DFFs with undecoded clocks** (including the
modulation feedback registers), **4 never-driven segment carry-ins**
(the machine is addend-paced, not carry-paced — driving them changes
nothing), and the **f7 influence cone provably dead-ends** in a
differential sim (the machine's active toggle set is bit-identical
for different f7 words; the word-independent pad period in sim is a
recovery artifact, not a design property). The CE-gated generator
banks are frozen under every strap assignment tried — the ÷3/÷6 taps
(64k/32k) are not in the live machine as recovered. What the law
rests on instead: the 13/13-rate table pin, the spdif cross-check,
the V1.1 gate-level precedent, and the measured tap menu
{÷1,2,4,8,16,32 of crystal} + the 2×-raw bypass on the top carry.
Closing it gate-level requires an apycula fix for the local-mux pip
table (systematic I0/I1 aliasing), the lost clock pips, and the four
lost carry drivers.

#### 20.10.5 What this means for the sound question

Three concrete, version-anchored deltas on the clock path, all
feeding an ES9038PRO running **clock-direct** (reg 13 = `0xC0`,
§16.3):

1. **MCLK synthesis**: V1.1's MCLK is a pure division of a doubled
   crystal — division cannot add phase noise. V1.3's MCLK path runs
   through the GW1N-1's rPLL with **VCO = 16×FCLKIN** — a
   synthesized MCLK whose spectral quality is that of the FPGA's
   analog PLL, not of the crystal. The rPLL's actual jitter is
   unmeasured here — a strong mechanism candidate for "rougher,
   messier highs", not a proof.
2. **MCLK/fs ratio**: V1.1 codec lane = 128·fs; V1.3 = 256·fs
   (uniformly). The ES9038PRO's modulator is clocked from MCLK —
   a deterministic operating-mode change, not a noise property.
   Notably, 256·fs is nominally the "better" OSR direction, which
   points more strongly at *which clock* (rPLL-synthesized) than
   *how fast*.
3. **Both are integer dividers** — no fractional spur content in
   either version; the difference is source quality and ratio, not
   fractional mess.

The pad-level routing also changed wholesale (V1.3: `R10C1_OA/OB`
and `R1C10_OB` became IOBUFs, the `R7C1_B` input path is gone,
`R1C11_OA` no longer a passthrough) — V1.3 *generates* where V1.1
*routed*.

#### 20.10.6 Reproduction

```sh
python3 dps-l2/analysis/tools/hbc_decode.py V1.1 /tmp/v11.txt   # semantic dump
python3 dps-l2/analysis/tools/hbc_run.py     # V1.1 scenario runner (validated law)
python3 dps-l2/analysis/tools/hbc_run13.py   # V1.3 protocol/capture model
# validated scenario: GB10 spines = crystal (4 ticks), GT00 = 2x crystal,
#   R5C20_F0 = const1, CIN0 = crystal
```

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
is the §26 open item).

Rate tables (verified from the image; bases are without the mode
bits — OR the mode in; every table A–F physically carries 13
records, G carries 11 + 2 string bytes):

| table (case) | base @ | 32k | 44.1k | 48k | 64k | 88.2k | 96k | 176.4k | 192k | 352.8k | 384k | DSD64 | DSD128 | DSD256 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| **A (ct3, active)** | `0x8041e204` | `2a8` | `098` | `298` | `210` | `008` | `208` | `180` | `380` | `1a0` | `3a0` | `088` | `000` | `1a0` |
| B (ct1) | `0x8041e26c` | `328` | `118` | `318` | `290` | `088` | `288` | `000` | `200` | `020` | `220` | `088` | `000` | `020` |
| C (ct2) | `0x8041e2d4` | byte-identical to B, all 13 records |  |  |  |  |  |  |  |  |  |  |  |  |
| D (ct4) | `0x8041e33c` | `228` | `018` | `218` | `210` | `008` | `208` | `000` | `200` | `020` | `220` | `008` | `000` | `020` |
| **E (ct5) — firmware-internal 128·fs variant** | `0x8041e3a4` | `258` | `038` | `238` | `228` | `018` | `218` | `008` | `208` | `180` | `380` | `018` | `188` | `180` |
| F (ct6) | `0x8041e40c` | `2d8` | `0b8` | `2b8` | `2a8` | `098` | `298` | `088` | `288` | `080` | `280` | `088` | `080` | `080` |
| G (spdif, 11 entries) | `0x8041e474` | `210` | `008` | `208` | — | `000` | `200` | `020` | `220` | `020` | `220` | (+705.6k `020`, 768k `220`) |  |  |

The **e7 (MCLK divisor) columns are IDENTICAL in A/B/C/D** for all
shared rates — PCM {5,3,3,2,1,1,0,0,4,4}, DSD {1,0,4} — the tables
differ only in the e6 output-config bits and which DSD entries
exist. **Table E is the 128·fs table** (e7 = {11,7,7,5,3,3,1,1,0,0}
for 32k→384k) — the source of experiment B1's values (§24.4). G's
705.6k/768k entries **alias** 352.8k/384k (identical data bytes) —
the command cannot distinguish them; latent, unreachable unless
something records 16×-rate spdif.

**Words actually transmitted, stock V1.3 (codec lane, in-range mode
5, DSD mode 7)** — and what the experiment images send (§24):

| rate | stock word | expB1 word (128·fs) |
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
or a logging firmware that probes the `JTAG_*` pins (§26).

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

## 24. The experiment round — built images, listening protocol, verification

Everything static analysis can do has been done (§13.5). What
remains is to *hear* which mechanism carries the signature. All
experiments are **reversible** (reflash the stock image) and need no
FPGA bitstream work.

### 24.1 The two testable mechanisms

- **A — re-enable the ES9038PRO jitter eliminator** (reg 13 →
  `0xE0`, i.e. `jitterelim_en=1` — dither/THD bits unchanged):
  restores the chip's own clock regeneration (DPLL), which by
  default tolerates async/jittery MCLK. If V1.3's roughness is rPLL
  phase noise reaching a clock-direct modulator, this filters it.
  Cheap and decisive either way: smoothing ⇒ phase-noise mechanism
  confirmed; no change ⇒ the MCLK/fs ratio is the suspect (→ B1).
- **B1 — move the codec lane to 128·fs** (the V1.1 ratio), keeping
  the rPLL: a 10-byte kernel-data patch of the active table's PCM
  `e7` bytes to the firmware's own sanctioned 128·fs divisor codes
  (from its internal table E, §20.11). MCLK = crystal/(e7+1) = 128·fs
  for all PCM rates; DSD and spdif untouched.
- (B2 — flipping the table-case load immediate to select table E —
  is **disqualified**: a full A→E swap also changes the DSD e7 codes
  (E's {3,1,0} vs A's {1,0,4} → DSD DCK 4·fs regression). C — the
  V1.1 image + driver-cluster transplant — stays deferred behind
  A/B; it is the only way to remove the rPLL itself.)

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

Fixed, familiar track set; one image at a time; note **character**
(rough/messy/sibilance, treble decay) and **loudness** separately —
no delta predicts a level change, and roughness easily reads as
loudness, so volume-match by ear (or RMS) before judging character.
44.1k–192k material carries the B1 verdicts (32k rides the
not-gate-verified ÷12 tap; DSD is untouched by design). Order:
**stock V1.3 (re-anchor) → expA → expB1 → expAB → expA_v11**,
ending on stock V1.1 as the reference sound — plus the zero-flash
V1.2 listen as the IIR isolate.

| result | conclusion | next |
|---|---|---|
| expA smooths the highs | rPLL phase-noise mechanism **confirmed** (the DPLL filters it) | refine with A2 (§24.4); expAB shows the ratio's residual share |
| expA: no change | phase noise not dominant *as filtered by this DPLL* (asymmetric — not an absolute exoneration) | weigh expB1 |
| expB1 moves the character toward V1.1 | MCLK/fs ratio mechanism **confirmed** | expAB decomposes; consider making B1 permanent |
| expB1: no change | ratio exonerated | if expA also flat → clock path exonerated (last row) |
| expAB | the two effects in combination | — |
| expA_v11: little/no change (expected) | V1.1's clock is clean → little for the DPLL to filter; expA's effect on V1.3 is attributable to V1.3's MCLK | — |
| expA_v11: audible change | the DPLL's re-timing itself has a signature | interpret expA-on-V1.3 *relative* to this control |
| everything flat | clock path + IIR exonerated as audible factors | the delta lives outside the analyzed set (board/analog/PSU, or perception) — go to the scope capture (§26) before believing any static claim |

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

Tool: `dps-l2/analysis/tools/build_exp_upt.py` — verify-then-patch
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
python3 dps-l2/analysis/tools/build_exp_upt.py
```

## 25. Verification ledger (this revision) and corrections applied

Every load-bearing claim merged from `sota_report.md` and
`mmsota_report.md` was re-checked against the binaries on
2026-12-13 before being written into this file. Results:

**Container/digest level — all verified:** the three ISO sha256/md5
values and member sizes; uImage entries
(`0x803C9BE0`/`0x803CA000`/`0x803CA220`); the three vmlinux md5s;
the V1.1-vs-V1.2 first-differing byte (32,943); V1.2 rootfs = 747
files with `hiby_player` = 3,914,506 B (extracted fresh from the LFS
image); V1.1/V1.3 hiby_player sizes.

**Byte level — all verified:** kallsyms table offsets and symbol
counts (17,538/17,544/17,541; addresses arrays first symbol
`0x80010400`); the ES9038 init cache at `0x804ee430` in all three
kernels — **reg 7 is the only value that differs** (0x40/0x42/0x42),
reg 12 = 0xFA, reg 13 = 0xC0, gate flag at `0x804ee4f0` = 1; the
GW1N blobs (vaddr, "GW1N" magic, md5s `3e1c…`/`3e1c…`/`9d73…`,
USERCODE `0x1c8e`/`0x1c8e`/`0xa66c`); the frame-aligned V1.1↔V1.3
diff (274 × 160-B frames, 235 differ, 5,378 data bytes, 10,282 bits,
0x12-byte header shift — and the naive 10,220-byte count); the V1.1
16/9-entry rate tables and the V1.3 jump table + all seven rate
tables (bases, e7 columns, the 128·fs table E, the spdif
705.6k/768k aliasing); `codec_type` = 3 static at file `0x4e9ae8`;
the sa2k IDCODE constant `dd 50 0a 02` and the 5M40Z silicon-ID
signature in both kernels; the hbc-version static defaults
(2500/3000).

**Disassembly level — all verified:** the `andi/ori` sites
(V1.1 `0x8034bb90..`: `andi 0x1f`/`ori 0x40` in the two `beqz`
branches + `jal 0x8034b714`; V1.3 `0x8034bf20..`: `andi 0x1d`/
`ori 0x42` + `jal 0x8034b78c`; the reg-37 pairing; the i2c client
global `0x8058b564`); the write helper's cache access + gate +
client check; the real `set_es9038_pcm_dsd_fmt` (four reg-54 sites,
zero reg-7 sites, zero 0x40/0x42 immediates); `hw_version_detect`
calling `set_hbc_version(0xbb8)` with a constant in both kernels;
the 9-bit (loop 9, `andi 0x100`) vs 12-bit (loop 12, `andi 0x800`)
SPI writers; the V1.3 sender's stride-8 loop and word composition at
`0x80353bc0+`; the count-13 delay slot and the in-range mode-5/0
override at `0x80353b6c+` (including the `signal_type` byte at
`0x8058b845`); `resume_es9038_pro_status`'s reg-54/39 writes; V1.1's
`Thbc3000_set_jtag_io`/`Thbc3000_program_ram` in its own kallsyms
and the `[HBC2500] … %02x End` / `hbc3000 id code:0x%x` strings.

**Tool-rerun level — all verified:** `upt_audit.py all` (jump
tables, tables, codec_type, ops-struct deadness — zero references
—, setter deadness, reg cache, customs reg-7 = 0x40 ×3, and the four
experiment images: patches in place, zero stray kernel diffs, uImage
hcrc, UPDATE.TXT md5 lines, all eight md5 fingerprints);
`litegui_map.py` (60 classes / 28 activities / 634 funcs, only
`lg_view_charge` resized); `hbc_run.py` (V1.1 law: output period
`4·(code+1)` ticks for every PCM rate; DSD bank quiescent);
`hbc_run13.py` (all 13 words load; capture/lane layers validate;
word-independent T128 pad = the characterized recovery artifact).

**Source level:** apicula's `gowin_pll.py`/`gowin_pack.py`
formulas checked directly — `CLKOUT = FCLKIN·(FBDIV_SEL+1)/(IDIV_SEL+1)`
= 2×FCLKIN, `VCO = FCLKIN·(FBDIV_SEL+1)·ODIV_SEL/(IDIV_SEL+1)` =
16×FCLKIN for this bitstream's defparams; netlist re-inspected
(rPLL defparams, `R6C11_TRPLL0CLK0 = R1C18_F4`, PLL RESET = VSS;
cell counts 174/600 DFF, 42/319 LUT4, 1/47 LUT2, 7/15 ALU, 232/800
MUX2).

**Rootfs level:** BT init chain (CSR8811 psload + hciattach;
`brcm_patchram_plus` unreferenced); the EQ preset tables (blues row
`−2 0 2 1 0 0 0 0 −2 −4`; V1.1 copy at vaddr `0x74d810`, V1.3 at
`0x74e610`, byte-identical); PEQ/pregain/cookie strings present in
V1.2, absent in V1.1; MQA UI flags (`mqa_enable`, `mqa_max_rate`,
`PCM Downmix Lib`, `m_meta_only`) present in V1.1, gone from
V1.2/V1.3; V1.2↔V1.3 `hiby_player` meaningful-string delta = build
date only; adb/adbd identical V1.2↔V1.3, changed V1.1→V1.2; X30 GPIO
names (`100m sel` etc.) and the `mod_*` registry present as
claimed.

**Conflicts between the two source reports — resolved as follows:**

1. **rPLL ratio**: `mmsota` §10.5's `fCLKOUT = fCLKIN/4, fVCO =
   2·fCLKIN` (which it itself flagged as below the VCO band) vs
   `sota` §V14.4/V18.2's `CLKOUT = 2×FCLKIN, VCO = 16×FCLKIN`.
   **sota is right** — apicula's source (checked directly) has the
   formulas sota quotes, and only sota's reading puts the VCO in
   band (722.5/786.4 MHz) and matches the fabric's 2×-crystal GB00
   domain. mmsota's own §7.1/§18.2 already defer to sota §V14.
2. **V1.2→V1.3 rootfs**: mmsota §18.4 said "17 changed, 0 new,
   0 removed"; the file counts (747 → 739) and a fresh extraction
   show **17 changed + 8 removed** (the V1.2-added turntable
   frames 17–24). Artwork-only; corrected in §13.2.
3. **Active V1.3 rate table**: sota's first pass had table D
   (`0x8041e33c`) as the ct=3 table; mmsota §3.3/§10.3 had A
   (`0x8041e204`) — **mmsota is right** (jump table verified:
   ct3 → case `0x80353ac4` → A), and sota §V18.3 adopted it. The
   e7/MCLK columns are identical in A and D, so no MCLK conclusion
   changed; only the word values (e6/lane bits) were corrected.
4. **V1.2 blob**: sota's first pass claimed a V1.2≠V1.1 blob
   (extraction bug); mmsota had byte-identical — **byte-identity
   verified** (md5 `3e1c…` for both).
5. **Blob diff size**: mmsota's "10,220 bytes differ" is the naive
   byte count; sota's frame-aligned 5,378 data bytes / 10,282 bits
   is the meaningful measure — both are true, both agree on the bit
   count, the frame-aligned figures are used in §20.8.
6. **Rate-table reachability marks**: mmsota §10.3's per-case "—"
   marks (rates "not present within that case's search count")
   contradict both the physical tables and mmsota's own §3.3
   count-13 correction — a fresh dump shows **all tables A–F
   physically carry 13 records** (G carries 11 + 2 string bytes).
   The physical dump wins; §20.11 presents it. (No effect on any
   conclusion: the active case reads table A, which carries all 13.)

**Corrections applied to the previous (2026-12-09) revision of this
file** (each verified before applying):

- §2/§16.7: Bluetooth is **CSR8811**, not Broadcom (brcm_patchram_plus
  ships but is invoked by nothing).
- §7: the audio-pipeline diagram no longer implies the SoC feeds
  DAC clocks — the **GW1N companion generates MCLK**
  (`es9038_pro_set_dai_sysclk` is a logging no-op).
- §13.3/§13.6/§16.3/§20.1/§20.2: the "HBC2500 vs HBC3000 two-silicon
  / runtime-probe" model is replaced by the one-GW1N-1 model; V1.1
  also uploads over JTAG; the version word is hard-set to 3000 in
  both kernels; there is no 2500 fallback on this board.
- §13.4: the PEQ/pregain surface **landed at V1.2** (not V1.3) and
  is dormant (full neutrality trace in §22.4); V1.3 is a rebuild.
- §14.5: EQ `blues` row last two bands corrected (−2.0, −4.0);
  `0x74e610` identified as the V1.3 copy (V1.1: `0x74d810`).
- §16.2: the second reg-7 anchor is in **`Audio_FIR_Filter_Switch`**
  (the `ES9038_PRO FIR Filter` kcontrol put), not
  `set_es9038_pcm_dsd_fmt` (which never touches reg 7); the
  `andi/ori` pair is one `beqz`'s two branches; both branches also
  write reg 37; "doubly anchored" corrected — the second anchor is
  dead wiring in stock; the cache-write gate choreography (§16.1)
  pins when reg 7 actually reaches the silicon.
- §16.5/§13.5: verdict restated as the **two-step decomposition**
  (IIR = V1.2 step; clock = V1.3 step), with the 128→256·fs and
  rPLL specifics and the §24 experiment plan.
- §20.0: kallsyms parse details completed (3 pad words;
  `skipped_first` type char).
- §20.6: the proof-experiment root cause restated (no second chip to
  fall back to; the transplant = experiment C).
- §18 (in the picker section): the three then-open adapter/refresh/
  key-handler unknowns marked closed (§23.5).

Claims from the two source reports that could **not** be re-verified
from this checkout (no `dps-l2/es9038log/` corpus, `dps-l2/mod/`,
or `dps-l2/dpsmod/` trees here — §11) are carried as recorded
results and marked as such where they appear: the live-chip
register table (§16.7), the device-log choreography quotes (§20.2),
and the dpsmod build/state details (§15). None of them is in
tension with anything verified; the customs' reg-7 state was
re-verified from the shipped kernels themselves (§24.2).

## 26. Open items / next steps

- [x] Baseline extraction and container/digest inventory (all three
      versions) — §1, §25.
- [x] Codec driver map: every function identified, dead code
      inventoried, cache/gate choreography decoded — §16, §20.1.
- [x] Companion campaign: silicon identity (GW1N-1), blobs, command
      protocols, rate tables, enable choreography, capability
      deltas — §20.7, §20.8, §20.11.
- [x] Gateware decode + clock laws: V1.1 divider law gate-validated
      (128·fs); V1.3 rPLL decoded (2× out, 16× VCO) and its law
      pinned 13/13 by the tables (256·fs codec / 512·fs spdif /
      8·fs DSD); the V1.3 "DCK = crystal/16" reading retracted;
      V1.3 full gate validation blocked by characterized netlist
      defects — §20.10.
- [x] SoC-side deltas: none that matter — §13.3 item 5, §21.
- [x] V1.2 bisect: codec step isolated, FPGA image byte-identical
      to V1.1's, PEQ surface dormant — §13, §22.
- [x] sa2k lane identified (Altera MAX V programmer, 5M40Z-class)
      and proven unreachable in both kernels — §20.12.
- [x] litegui framework mapped; §18's three open items closed —
      §23, §23.5.
- [x] Experiment images built + audited (expA/expB1/expAB/expA_v11)
      — §24.5.
- [ ] **User: the listening round** — stock V1.3 re-anchor → expA →
      expB1 → expAB → expA_v11, ending on stock V1.1; plus the
      zero-flash stock V1.2 listen as the IIR isolate (§24.3);
      revert = stock images. Report findings for interpretation
      against the §24.3 decision matrix.
- [ ] Board: settle whether any SA2000/MAX V is populated
      (re-check around the DAC / under shields, or probe the
      `JTAG_*` pins with a logging firmware) — §20.12.
- [ ] Optional confirmations (static work is done; these close the
      last inference chains):
      - scope the companion's SPI words (PB7–PB10) + MCLK pin on
        V1.1 vs V1.3 (§21.2) — the crystal pair and the rPLL
        reference pad, now confirmation-only;
      - lane-7 (this device's actual DSD lane) pad behavior in the
        V1.3 gateware sim;
      - the ÷12 tap (EXP-B1's 32 kHz code) at gate level (frozen
        banks);
      - an apycula fix for the local-mux pip table / lost clock
        pips / lost carry drivers — the single prerequisite for a
        V1.3 sim as strong as V1.1's (§20.10.4).
- [ ] If §24.3's last row fires (everything flat): the delta lives
      outside the analyzed set (board/analog/PSU, or perception) —
      scope before believing any static claim; do not re-run
      uncertain analysis.
