# Oriolus DPS-L2 firmware analysis

Scope: `dps-l2/firmware/L2-V1.3/update.upt` (baseline), with the V1.1 → V1.3
comparison as the active investigation (§13).

- Date of analysis: 2026-12-09
- Analysis environment: this repo's flake devshell (REA 7.0.0 MCP + binwalk 3.1.0 +
  binutils + vendored `ubi_reader` 0.8.16, see `pkgs/ubi-reader.nix`)
- Artifacts: `dps-l2/analysis/` (deliberately untracked, see §12)
- All digests below were verified against REA's independent ISO inventory and,
  where applicable, against the vendor's own MD5 manifest inside the package.

---

## TL;DR

`update.upt` is an **ISO 9660 image** (not a zip — 7-Zip opens it by content
sniffing) containing a complete Ingenic X1000 firmware set: bootloader,
Linux kernel, and a UBIFS root filesystem. The device is built on **HiBy's
Ingenic XBurst platform** (kernel compiled by `fkp@HiBy-Linux`, project
codename `X30`, board `AP60`; the same platform serves other OEMs —
`recovery_all.sh` references the SMSL DP5). The root filesystem is
Buildroot 2014.05 + one monolithic, **unstripped** application
(`hiby_player`) that contains the entire product: UI ("litegui"),
playback, audio routing, and settings. The ES9038PRO DAC is driven by a
kernel ASoC codec driver; the app controls it through tinyalsa.

---

## 1. Package container

`update.upt` — 46,360,576 bytes, ISO 9660 (volume `CDROM`, genisoimage),
**created 2021-06-04T16:10:31+08:00**, 6 members:

| Member        |     Offset |       Size | SHA-256                                                            |
| ------------- | ---------: | ---------: | ------------------------------------------------------------------ |
| `SYSTEM.UBI`  |     49,152 | 43,171,840 | `1d8d47a4cc9cb0653d09d93b940a0a0b4473a893b055e446124d7343215e9d01` |
| `UBOOT.BIN`   | 43,220,992 |    371,580 | `3195be887bebd29970367e843cc361c8fdfc51b3404cbd0c8b29024979b1988a` |
| `UIMAGE.BIN`  | 43,593,728 |  2,452,524 | `e489ba4724508b8a7e3ec0401f89f984699aa846f973465d5c696f93f1ff2b7c` |
| `UPDATE.TXT`  | 46,047,232 |        260 | `37aeff8ee41ef9a91999218ffce15a63609b1ad0a0562ba141e113b9aeaf07bc` |
| `VERSION.TXT` | 46,049,280 |         70 | `ebf04cb5d7308c3adef8153df37247f52cfdb02654e48ebae6d89b809f025c7e` |
| `_GITIGNO.`   | 46,051,328 |          4 | `45829324a2bd49aad033748ecac6467622a1b0317e284399abee4b68fc162c18` |

ISO itself: sha256 `e970a53064c2d75a474178c9fa277bb6e6fda7998e42cbfb0677cf4bea8e6524`.

`UPDATE.TXT` (the updater manifest) — kernel and rootfs MD5s match the
extracted payloads exactly:

```text
kernel={ name=kernel       file_path=autoupdate/uimage.bin  md5=68cf94aa25d7be26e053856eb64aebe7 }
rootfs={ name=rootfs       file_path=autoupdate/system.ubi md5=70c2ac138f178f7837f37f60bfb30300
        full_upgrade=yes }
version={ name=x30         ver=2021-06-04T16:10:30+08:00 }
```

(`VERSION.TXT` carries the `version={...}` block; `_GITIGNO.` is the vendor's
own `.gitignore`, accidentally shipped — content `*.*`.)

The `file_path=autoupdate/...` entries tell us the **on-device updater
expects the payloads in an `autoupdate/` directory** (SD card), and that the
flasher validates them by these MD5s.

## 2. Hardware identification

**CPU: Ingenic X1000 (XBurst, MIPS32 release 2) — confirmed, three independent
sources:**

1. U-Boot banner: `Board: AP60 (Ingenic XBurst X1000 SoC)`
2. Kernel source paths: `arch/mips/xburst/soc-x1000/common/gpio.c`,
   `arch/mips/xburst/soc-x1000/common/timer_sys_ost.c`
3. uImage header: architecture 5 (MIPS), load `0x80010000` (KSEG0), entry
   `0x803CA220`

Toolchain: `mips-linux-gnu-gcc (Ingenic 2015.02) 4.7.2`,
`GNU ld (Ingenic 2015.02) 2.24.51.20140512` (both U-Boot and kernel).

**RAM:** 32 MB (`bootargs mem=32M@0x0`).

**NAND flash: ATO25D1GA (1 Gbit / 128 MiB SPI NAND) — consistent.**
UBIFS geometry matches it precisely: min I/O 2,048 (page), erase block
128 KiB, LEB 126,976 (128 KiB minus EC+VID pages). Drivers: `sfcnand`
(Ingenic SFC), `env_sfcnand.c`, `NAND 128MiB` tables.

**Bluetooth:** Broadcom chip initialized via `brcm_patchram_plus`, BlueZ
stack, **aptX** support (`bt_aptx_init`, `libbt-aptx-bridge.so`); a
`csr8811.psr` (CSR BT config) also ships — the platform supports multiple
BT parts; which one the DPS-L2 populates is not yet established.

**WiFi:** `wpa_supplicant_default.conf`, `libwpa_client.so`,
`/firmware/wifimac.txt`.

**Provenance:** kernel compiled by `fkp@HiBy-Linux`; userland is
**Buildroot 2014.05** (`os-release: 2014.05-00012-gd40d476-dirty`); the
ES9038 driver greets `es9038_pro_i2c_probe X30.`; `recovery_all.sh`
carries a comment "factory_mode file is special for **SMSL_DP5** project".
Conclusion: HiBy's multi-OEM Ingenic X1000 DAP platform (Oriolus DPS-L2 =
project `X30`, board `AP60`).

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

The `mtdparts` string is absent from the environment — the partition table
is defined in kernel/board code (`cmdlinepart` support is compiled in).

## 4. Kernel (UIMAGE.BIN)

uImage header decode:

| Field                          | Value                                            |
| ------------------------------ | ------------------------------------------------ |
| Magic / header CRC             | `27 05 19 56` / `0x36E02971`                     |
| Created                        | `0x60B9DFDC` = Fri Jun 4 08:10:04 2021 UTC       |
| Data size / CRC                | 2,452,460 / `0xE131AC0B`                         |
| OS / arch / type / compression | 5 (Linux) / **5 (MIPS)** / 2 (kernel) / 1 (gzip) |
| Load / entry                   | `0x80010000` / `0x803CA220`                      |
| Image name                     | `Linux-3.10.14`                                  |

Banner: `Linux version 3.10.14 (fkp@HiBy-Linux) (gcc version 4.7.2 (Ingenic 2015.02)) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021`

**Everything is built into the kernel — zero `.ko` modules in the rootfs.**
Notable built-in drivers:

- **ES9038PRO ASoC codec driver** (`es9038_pro_*`): I2C read/write,
  `set_lrch_volume` (per-channel volume), `set_mute`, `input_sel` /
  `set_input_source`, `set_digital_filter`, PCM/DSD format
  (`set_es9038_pcm_dsd_fmt`), PCM/DSD bandwidth, `trigger`, `shutdown`,
  `resume_es9038_pro_status`, sysclock. Debug hook:
  `[ES9038pro-codec] es9038_pro_i2c_probe X30.` and
  `example1: echo 10 0x1A > es9038_test`.
- X1000 SoC: GPIO, OST timer, SFC NAND, dwc2 USB (`early_mount` probes
  `/sys/devices/platform/jz-dwc2/...`).
- **Recovery/update machinery**: `set RECOVERY_SIGNATURE`, `tst_recovery`,
  `RECOVERY_MODE`, `chk_fs`, `ro_error`, `MMC_BOOT_AREA_OPENED`,
  `check wdt.` — plus the `/proc/jz/reset/reset` interface used by the
  init scripts to clear the boot flag.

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

Extraction: `ubireader_extract_files` → 62 MB, 739 files.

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
| `S40bt_init`                | `bt_aptx_init` + `bt_init` (Broadcom patchram, aptX)                                                                                                      |
| `S50sys_server`             | `/usr/bin/sys_server &` (dbus system daemon)                                                                                                              |
| `S91_early_mount.sh`        | `/usr/bin/early_mount` → mounts `/mnt/sd_0`, `/mnt/sd_1`, `/mnt/udisk_0..3`                                                                               |
| `S92_03_start_music_player` | **`/ui_data/player` if present (override), else `/usr/bin/hiby_player.sh`**                                                                               |
| `S99__99__end`              | `/tmp/start.ok`; clears `/proc/jz/reset/reset`                                                                                                            |
| `N0101logging`              | syslogd/klogd — no `S` prefix, so **not auto-run**                                                                                                        |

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

| Binary        |      Size | ELF                                                     | Role                                                    |
| ------------- | --------: | ------------------------------------------------------- | ------------------------------------------------------- |
| `hiby_player` | 3,914,474 | MIPS32r2, dyn, **not stripped** (3,761 defined symbols) | the whole product: UI + playback + routing + settings   |
| `sys_server`  |    86,836 | stripped                                                | dbus system-service daemon                              |
| `early_mount` |    59,916 | not stripped                                            | SD/USB mounter (`/dev/sd*` → `/mnt/sd_0`, `udisk_0..3`) |
| `batd`        |         — | —                                                       | battery daemon, SD logging                              |

`hiby_player` NEEDED libraries: `librt, libdl, libasound.so.2, libdbus-1.so.3,
libm, libgcc_s, libpthread, libc` — **no SDL, no glib**: the UI renders
directly and hardware access goes through ALSA + dbus only.

**`hiby_player` internals (from symbols/strings):**

- **litegui** — the UI framework is in-app: `lg_activity_*`, `lg_dialog_*`,
  `lg_context_*`, `lg_music_*` families; resources in `/usr/resource/litegui`,
  `/usr/resource/fonts`, `/usr/resource/str`, `/usr/resource/unicode`,
  `/usr/resource/coordinate` (touch calibration), `version.ini`,
  `ot_devices.json`.
- **tinyalsa embedded**: `mixer_ctl_get_*`, `mixer_close`, … plus output
  topologies `construct_tiny_alsa`, **`construct_digital_alsa`** (internal
  ES9038PRO), **`construct_usb_alsa`** (the DPS-L2 doubles as a USB DAC),
  `construct_radio_alsa`, `bluetooth_set_alsa_name`.
- **Codecs**: built-in Fraunhofer **FDK-AAC** (`FDK_sbrDecoder_*`), plus
  `/usr/lib`: `libmad` (MP3), `libwma`, `libaac`, `libvorbis`, `libopus`,
  `libdsd2pcm` (DSD→PCM), `libmp3`.
- **DSD**: `system_if_dsd_output_type`, `system_if_set_dsd_gain`,
  `mod_pp_dsd_loader` (post-processing), `ot_set_dsd_volume`.
- **Equalizer**: `lg_write/read_equalizer_gain`, `sa_equalizer_set_gain`,
  `av_set_equalizer_gain`, `eqSetPreGain`, `eqSetBandGain`.
- **Update/recovery**: `echo recovery_all > /data/recovery_all` — the app
  plants the flag; `lg_get_update_name`, `lg_set_if_update`,
  `lg_recovery_sql_flag`.
- `libqrencode` — QR code rendering (BT pairing / app link).

`/usr/sbin` carries the full MTD service kit (`flash_erase`, `nandwrite`,
`flashcp`, `nanddump`, `mtd_debug`, `ubiformat`, `ubiattach`, `ubimkvol`,
`ubiupdatevol`, `ubinize`, `mkfs.jffs2`…) — useful for servicing and for
any future reflash work.

## 7. Audio pipeline (V1.3)

```text
hiby_player ── tinyalsa mixer controls ──► kernel ASoC
      │                                        ├─ es9038_pro codec (I2C → ES9038PRO)
      │                                        ├─ X1000 AIC (I2S) ── DAC clocks
      │                                        └─ SPDIF/TX (external output)   ← §13 focus
      ├─ decode: FDK-AAC / mad / wma / vorbis / opus
      ├─ DSD: libdsd2pcm, DoP/DSD gain paths
      ├─ outputs: internal DAC / USB DAC / Bluetooth (aptX) / radio
      └─ dbus ↔ sys_server (system services)
```

The exact ALSA mixer control names exposed by the kernel codec driver,
and anything SPDIF-related, are the subject of the V1.1 → V1.3 diff (§13).

## 8. Update & recovery — two distinct flows

1. **Firmware update (SD)**: package with `autoupdate/uimage.bin` +
   `autoupdate/system.ubi` (+ `UPDATE.TXT` MD5 manifest) → the app plants a
   recovery signature → U-Boot boots the **recovery kernel** at
   `0x900000`, which flashes kernel (`0x300000`) and rootfs (mtd4).
   The recovery kernel/flashing logic ships **only on the device**, never
   in the update packages.
2. **Factory reset (app menu)**: `hiby_player` writes
   `recovery_all > /data/recovery_all` → next boot `S39_recovery` runs
   `recovery_all.sh` (data wipe, BT reset) → flag cleared → reboot.

## 9. Security observations

- **Unauthenticated root shell** respawned on the serial console
  (`::respawn:-/bin/sh` in `inittab`) — with `bootdelay=0` and no
  console password, physical access owns the device. (For us: a
  convenient debug/patch entry point.)
- Ancient stack: Buildroot 2014.05, kernel 3.10.14 (Ingenic BSP, no
  upstream backports), **OpenSSL 1.0.0**, dbus 1.3.14, zlib 1.2.8.
- `hiby_player` is a 3.9 MB unstripped binary — full symbol map available;
  no hardening assessment performed yet (REA `inspect_binary_hardening`
  is available when wanted).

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
```

REA notes: `inspect_firmware_regions`/`extract_firmware` require
`REA_FIRMWARE_PRLIMIT_COMMAND` (wired in `modules/devshells.nix`);
deep MIPS pseudocode needs the Ghidra lane (`nix develop .#ghidra`) —
REA's Ghidra MIPS admission additionally wants a `.MIPS.abiflags`
record that this GCC-4.7 build lacks, so pseudocode extraction will
need an analysis override (future work).

## 11. Artifacts

`dps-l2/analysis/` — **untracked by design** (`.gitignore`):

```text
analysis/V1.3/carve/    SYSTEM.UBI UBOOT.BIN UIMAGE.BIN UPDATE.TXT VERSION.TXT _GITIGNORE
analysis/V1.3/kernel/   vmlinux.bin (decompressed), vmlinux.strings
analysis/V1.3/rootfs/   extracted UBIFS (739 files)
analysis/V1.3/app/      hiby_player.strings, hiby_player.syms
```

## 12. Open questions (V1.3 baseline)

1. Exact SPL/U-Boot boundary inside `UBOOT.BIN` (strings/CRC-table
   evidence puts U-Boot proper ≈0x45000+); the genuine **LZO block at
   0x47058** is either U-Boot's embedded lzo magic constant or a small
   compressed payload — undecided.
2. Recovery kernel contents (on-device NAND `0x900000` only) — the actual
   SD-update flasher; not present in any update package.
3. Kernel-side partition table definition (board code, `cmdlinepart`
   compiled in but no `mtdparts=` in cmdline).
4. Which BT part is populated (Broadcom patchram vs. `csr8811.psr`).
5. SPDIF output path details (see §13).

## 13. V1.1 → V1.3 diff — sound signature investigation (in progress)

Container-level deltas already established:

|              | V1.1                          | V1.3                          |
| ------------ | ----------------------------- | ----------------------------- |
| ISO created  | **2021-01-22T15:34:29+08:00** | **2021-06-04T16:10:31+08:00** |
| `UBOOT.BIN`  | 371,484                       | 371,580 (**+96 B**)           |
| `UIMAGE.BIN` | 2,447,606                     | 2,452,524 (**+4,918 B**)      |
| `SYSTEM.UBI` | 43,171,840                    | 43,171,840 (same size)        |

Working hypothesis (user's clue): **SPDIF work between these releases touched
clocking/AIC and possibly the ES9038PRO driver** — anything that changes
I2S/clock configuration can audibly shift the sound signature even for
the analog path. *Confirmed and detailed below.*

### 13.1 Container / build deltas

| | V1.1 | V1.3 |
|---|---|---|
| ISO created | 2021-01-22T15:34:29+08:00 | 2021-06-04T16:10:31+08:00 |
| Kernel build banner | `Linux version 3.10.14 (xjh@HiBy-Linux) #2 PREEMPT Fri Jan 22 15:34:24 CST 2021` | `Linux version 3.10.14 (fkp@HiBy-Linux) #1 PREEMPT Fri Jun 4 16:10:02 CST 2021` |
| Kernel entry point | `0x803C9BE0` | `0x803CA220` (code layout moved) |
| Kernel (decompressed) | 5,431,524 B | 5,430,116 B |
| `UBOOT.BIN` | 371,484 B | 371,580 B (+96 B, **rebuild only** — string diff shows nothing but `U-Boot 2013.07 (Jan 22 … 15:34:21)` → `(Jun 04 … 16:09:17)`; **U-Boot exonerated**) |

### 13.2 Root filesystem diff (`diff -qr`) — surgical

Only 27 differences, none in scripts/libs/services (sys_server,
early_mount, all init.d scripts, all shared libs: **byte-identical**):

- `usr/bin/hiby_player` (the audio/product app — §13.4)
- `sbin/adb`, `sbin/adbd` (rebuilds, not signal path)
- 16 × `usr/resource/litegui/theme1/playing/turntable/N.png` (artwork)
- 5 × `usr/resource/str/japanese/*.ini` (wording fixes; `eq.ini`
  decoded from UTF-16LE XML: `クローズ→無効`, `肉声→ボーカル` — cosmetic)

### 13.3 Kernel audio-path delta — the always-on changes

1. **HiBy companion-chip driver switched generation: HBC2500 → HBC3000.**
   - V1.1: `hbc2500_probe/_init/_resume/_suspend`, GPIO pins
     `GPIO_HBC2500_PIN_{CLK,CS,RESET,SDO}`, GPO config
     (`hbc2500_set_gpo*`), `hbc2500_set_spdif_mode`, sample-rate LUT
     logging `[HBC2500] %s samplerate:%d %02x`.
   - V1.3: `hbc3000_*` family with **RAM programming over GPIO-bit-banged
     JTAG** (`hbc3000_program_ram`, `JTAG_GPIO_PORT_{TCK,TDI,TDO,TMS}`)
     and rate-coupled SPDIF handling
     (`[HBC3K] %s samplerate = %d spdif:%s`).
   - The HBC is HiBy's clock/routing companion chip. A generation
     switch changes clock generation for the ES9038PRO (MCLK quality,
     jitter) and the SPDIF mux — **active on every boot, i.e. the
     strongest candidate for a "drastic" default sound change.**
2. **ES9038PRO codec driver gained input-source selection + SPDIF-in:**
   - New symbol `es9038_pro_set_input_source`, log format changed
     `input:%s` → `input_select:%s`, new
     `ES9038_PRO Enable Spdif In`.
   - Correction (exact-string scan of all three kernels): the
     `ES9038_PRO Set Dpll` and `ES9038_PRO THD C2/C3` kcontrols
     exist in **all** versions, V1.1 included — only
     `ES9038_PRO Enable Spdif In` is new (V1.2+). None of them is
     ever driven: `hiby_player` (both versions) references exactly
     one codec control, `ES9038_PRO Digital Filter`.
3. Unchanged: `jz-spdif`/`jz_spdif_*` and the `sa_spdif` ("SA SPDIF
   Dummy") bridge exist in **both**; the app-side SPDIF surface is
   identical (`ot_set_lo_remap_spdif` — the LO jack remapped to coax
   SPDIF (the 4.4 mm output), `SPDIF_MAX_192K`, `SPDIF_MAX_VOLUME`,
   `spdif_out*.png`). So the *feature* didn't change — the
   *implementation* under it did (HBC3K).

### 13.4 hiby_player delta — new DSP stages (V1.3 only)

- **Parametric EQ engine**: `peq_param_set_channel/_fvalue/_gvalue/
  _qvalue/_pregain` (per-band F/G/Q + pre-gain; zero `peq` matches in
  V1.1).
- **Codec-level pre-gain**: `aac_param_pregain`, `ape_param_pregain`
  (level normalization for AAC/APE decode — a direct loudness lever if
  active by default).
- MQA reworked: V1.1 UI flags (`mqa_enable`, `mqa_max_rate`) → V1.3
  `ui_notify_uac_mqa_state` (USB-Audio-Class MQA state) — metadata/USB
  handling, not the analog signal path.
- New symbols: `aac_param_get`, `sa_get_cookie_ex_value`,
  `sa_meta_start_cookie_ex` (the SA "sound architecture" meta layer).
- 3,758 → 3,761 defined symbols; FDK-AAC and SA source paths show only
  build-directory renames (`../3rd_party` → `../../3rd_party`).

### 13.5 Ranked conclusions for the sound-signature change

Full deep dive with the decoded register table in §16; summary:

1. **ES9038PRO IIR low-pass cutoff changed in V1.2** — the *only*
   codec-register default delta in the entire 24-register init cache
   (all other registers byte-identical across V1.1/V1.2/V1.3,
   §16.1): reg 7 = **0x40 in V1.1** → `iir_bw=0` → **1.0757 fs
   (47.44 kHz @ 44.1 kHz, the chip default)** vs **0x42 in
   V1.2/V1.3** → `iir_bw=1` → **1.1338 fs (50 kHz)**;
   `filter_shape` = 2 (fast roll-off, minimum phase) in all
   versions. Doubly anchored: the cache default *and* the PCM
   format-switch code re-force the constant at every PCM stream
   start (§16.2). The 47.44k setting is datasheet-marked PCM-only
   (50/60/70k recommended for DSD) — the change landed with V1.2's
   SPDIF-in/DSD work, i.e. DSD-motivated with PCM as collateral.
   dpsmod independently identifies and reverts both anchors
   ("IIR bandwidth back to 47.44k, V1.1 behaviour"). DSD-relevant,
   subtle for PCM (§16.2).
2. **HBC2500 → HBC3000 clock chain** (V1.3, kernel, **live on this
   unit**: dmesg `hbc3000 id code:0x900281b` +
   `hbc3000_program_ram` + `user code ok:a66c`): different
   clock-generation silicon, whose firmware the V1.3 kernel uploads
   over GPIO-JTAG and reprograms per sample rate. Promoted to
   first-order by the reg-13 finding (§16.3): every version runs the
   ES9038PRO with its jitter eliminator/DPLL **disabled**
   (reg 13 = 0xC0, never rewritten), so MCLK phase noise reaches
   the modulator unfiltered — the companion chip *is* the jitter
   performance.
3. **Everything else cleared or inert** (§16.4): input-select and
   `Enable Spdif In` are new but unused; `Set Dpll`/`THD C2/C3`
   exist in all versions and are never driven; the app drives only
   the Digital Filter; factory EQ curves byte-identical (§14.3);
   PEQ dormant (§14.3); reg 12 inert with the DPLL disabled.

### 13.6 On-device verification checklist

- Serial console (115200, ttyS2 — root shell available via inittab):
  compare `[HBC3K]`/`[HBC2500]` and `[ES9038pro-codec]` init logs.
- `amixer cget name='ES9038_PRO Digital Filter'` plus the codec's
  other controls (`Gain`, `dpll` — expected on V1.3 only). Note: the
  stock Digital Filter control already allows 0..15 — the kernel's put
  handler silently ignores values >= 8 (this is exactly how dpsmod's
  NOS entry works, §15.3).
- Settings menu: check for a parametric-EQ entry on V1.3.
- Bisect step available: **V1.2 is present in the repo
  (`dps-l2/firmware/L2-V1.2/update.upt`)** — extracting it shows
  the HBC3K/PEQ changes landed as follows: ES9038 input-select +
  SPDIF-in + PEQ/pregain keys landed in **V1.2 (2021-05-12)**; the
  full HBC3000 driver + `dpll`/`Gain` controls landed in **V1.3
  (2021-06-04)**. V1.3's kernel carries both HBC drivers
  (18 × hbc2500, 23 × hbc3000 strings) and selects at runtime via
  the `hbc3000 id code` probe — it supports both hardware
  revisions.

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
   (confirmed in assembly: GOT anchor `0x750000` minus `0x19f0`) →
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

### 14.4 Refined sound-signature conclusion

With the app layer's shipped tuning proven unchanged and the new DSP
machinery proven dormant-by-default, the audible V1.1 → V1.3 change
is attributed with high confidence to the **kernel-side audio path**:

1. **HBC3000 companion-clock-chip support (V1.3)** — new clocking for
   DAC and SPDIF; on HBC3000-equipped hardware a fundamentally
   different clock chain than V1.1's HBC2500 path.
2. **ES9038PRO input-source select + SPDIF-in (V1.2)** and the new
   `Gain`/`dpll` controls (V1.3) — DAC PLL/jitter-rejection behavior.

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
blues      -2.0    0.0    2.0    1.0    0.0    0.0    0.0    0.0    0.0    0.0
metal      -6.0    0.0    0.0    0.0    0.0    0.0    2.0    0.0    2.0    0.0
custom      0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0    0.0
```

(The band↔frequency mapping follows the UI's eq.ini ordering;
the data itself is what the DSP consumes, and it is identical in
V1.1 and V1.3.)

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
| 3391301 | 1 | **fix 0 (IIR)**: FIR-disable path `ori v0,v0,0x42` → `0x40` (V1.1 behaviour, 47.44 kHz) |
| 3394016–3394076 | 61 | **fixes 2/3/4**: PCM branch of `set_es9038_pcm_dsd_fmt` rewritten (reg 54 bit-7-only RMW; i2c success test `== 0`) |
| 3394136–3394188 | 53 | same, DSD branch (uninitialized-byte compare that could **skip the DoP bypass write** removed) |
| 3394353–3394360 | 8 | **fix 1 (DPLL)**: `set_es9038_dsd_bandwidth` — `reg12 = (reg12 & 0x0F) | 0x50` instead of a sticky `|= 0x50` |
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
an earlier iteration than update_2's v9.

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

## 16. The sound change, precisely — deep dive with the mod as differential diagnosis

Three evidence channels, combined: (1) the dpsmod sources — their
author audited the entire stock driver for bugs and chose exactly
one register to revert; (2) the complete register-cache diff of all
three stock kernels, decoded against the ES9038PRO datasheet v3.6;
(3) the live device dmesg (`dps-l2/mod/out/v13_mod/logs/diag.log`,
mirrored 2026-12-03) plus disassembly of the driver's debug
interfaces (§16.6).

### 16.1 The complete register-cache diff — one register changed

The codec driver initialises the chip from a 24-entry `{u32 reg,
u32 val}` table at vaddr `0x804ee430` (file `0x4de430` — same file
offset in all three kernels; the init loop writes regs 1..23, the
reg-0 entry is never written). Full dump, decoded:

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
| 10 | `00` | slave mode, lock_speed 16384 FSL edges |
| 11 | `80` | SPDIF decode from DATA8, GPIOs non-inverted |
| 12 | `FA` | dpll_bw_serial=**15 (maximum)**, dpll_bw_dsd=10 — constant in all stock |
| 13 | `C0` | **dither OFF, THD compensation OFF, jitter eliminator/DPLL OFF** (all three non-default) |
| 14 | `8A` | soft-start ramp to AVCC/2, time=10 (default) |
| 15 | `0D` | stereo_mode=1: ch1→DACs 1,3,5,7 / ch2→2,4,6,8; volume latch on |
| 16–21 | `16` | volume1–6 init −11 dB (overwritten by the ALSA volume at runtime) |
| 22–23 | `FF` | volume7–8 init muted |

**23 of 24 registers are byte-identical across V1.1 → V1.3.** The
single register that changed is the mod's target. This is as clean
as a firmware sound-diff gets: the one intended DSP change between
the auditioned versions is the IIR low-pass.

### 16.2 The IIR delta — doubly anchored, and what it actually does

The constant lives in two places, and V1.2 changed both:

- the init cache (reg 7 = 0x42), and
- the PCM branch of `set_es9038_pcm_dsd_fmt()` at `0x8034bf40`:
  V1.1: `andi v0,v0,0x1f ; ori v0,v0,0x40` (keep all low bits, force
  shape=2 + iir_bw=0) → V1.2/V1.3: `andi v0,v0,0x1d` (deliberately
  clear the iir_bw bit) `; ori v0,v0,0x42` (force iir_bw=1). This
  path runs **on every PCM stream start**, so the 50 kHz setting is
  re-imposed continuously, not just at boot. (The DSD branch keeps
  the cache value: stock V1.3 = 50 kHz there too.)
- dpsmod reverts both (patch 0), restoring the V1.1 behaviour.

Acoustic effect, from the datasheet's own numbers: the IIR is the
8× interpolation low-pass — passband −3 dB at 1.0757 fs (47.44 kHz
@ 44.1 kHz) vs 1.1338 fs (50 kHz), 18 dB/oct stopband. In **PCM**
mode it works behind the interpolation FIR, whose stopbands are
already −67…−120 dB from ~0.5 fs — the widening slightly relaxes
cleanup of FIR leakage/interpolation images between 47.44 and
50 kHz: subtle, out-of-band. In **DSD** mode "the FIR filter is
bypassed, and the frequency response is defined entirely by the 8x
IIR filter" — there the cutoff *is* the response, and DSD-shaped
noise above ~50 kHz passes in proportion. The datasheet marks the
47.44 k setting "PCM-only; recommended settings for DSD are 50k,
60k or 70k" — HiBy's change is exactly the DSD-safe choice, and its
landing in V1.2 alongside the SPDIF-in/DSD driver work reads as
DSD-compatibility tuning with PCM as collateral. The datasheet's
IIR section also says the default profile "has been designed to
work with the FIR filter" — chip-level intent, matching V1.1.

Under dpsmod's NOS (8× zero-order hold), the FIR crushing is absent
by construction and the IIR position colors the ZOH image skirt
directly — so the mod's revert also defines NOS's ultrasonic
behaviour as "V1.1-style".

### 16.3 The clock chain — promoted to first-order by reg 13

Reg 13 = `0xC0` in every stock version and in the mod: bit 5
`jitterelim_en` = 0 — **the jitter eliminator and DPLL circuitry
are disabled** (datasheet default: enabled), alongside dither off
(bit 7) and THD compensation off (bit 6). A masked instruction scan
of all three kernels (every `li a0/a1,13` site in the driver region
0x8034a000–0x8036a000) finds **no register-13 write other than the
cache-init loop** — the two apparent candidates decode to a
sample-rate LUT walk and a non-I2C core call. So on every DPS-L2
firmware the ES9038PRO runs **clock-direct**: whatever MCLK the
companion chip delivers hits the modulator unattenuated.

That makes the V1.1→V1.3 companion-chip generation swap the other
first-order delta — and the device logs prove it happened on this
unit: the V1.1 kernel drives only the HBC2500; the V1.3 kernel
carries both drivers and probes at first stream start —
`hbc3000 id code:0x900281b` → `hbc3000_program_ram 0` →
`user code ok:a66c` (the kernel uploads its own firmware into the
HBC3000 over GPIO-bit-banged JTAG, then reprograms it per rate
change: `[HBC3K] ... samplerate = 44100 spdif:disable`). Different
clock silicon + different firmware + no chip-side jitter defence =
a genuine, unfilterable sound variable. dpsmod cannot revert this
(different chip, firmware owned by the kernel) — if modded V1.3
sounds fully "right" vs. V1.1 memory, the IIR revert carried it; if
any residual difference remains, the clock chain is the prime
suspect, and only a measurement (not firmware) can weigh it.

### 16.4 Cleared, corrected, and constant-background

- **Corrected (§13.3)**: `ES9038_PRO Set Dpll` and `THD C2/C3`
  kcontrols exist in all three kernels; only `Enable Spdif In` is
  new (V1.2+). `hiby_player` never drives any of them — its only
  codec control is `ES9038_PRO Digital Filter`.
- **reg 12 corrected (§15.5)**: stock cache is 0xFA — serial DPLL
  bandwidth already at the maximum 15 in every stock version, which
  also masks the mod's "accumulation" bug (the OR is a no-op on an
  all-ones field). The mod's masked write *lowers* it to 5. With the
  DPLL disabled (reg 13), all of this is inert for playback.
- **Constant background** (present in both auditioned versions, so
  not deltas, but part of the absolute character): the ~0.37 s
  fade-in at every stream start (reg 6 ramp 2); the reg-54
  reserved-bit wipes + DoP uninitialized-compare (DSD-affecting);
  the inverted i2c success test; the DPLL OR. All fixed by dpsmod,
  none different between V1.1 and V1.3.

### 16.5 Verdict

Between the auditioned firmwares, on this unit, exactly two things
changed that reach the analog output:

1. the ES9038PRO's IIR low-pass, widened 47.44 → 50 kHz (V1.2,
   DSD-motivated) — subtle for PCM, direct for DSD;
2. the DAC's MCLK generator, HBC2500 → HBC3000 (V1.3) — with the
   chip's jitter eliminator disabled in both, this is unfiltered
   clock-chain substitution.

Everything else — app, EQ, PEQ, kcontrols, 23 of 24 chip registers —
is identical or inert.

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

Expected on the current mod v7 firmware: reg 7 = **0x40** (IIR
reverted — silicon confirmation), reg 37 = **5** (NOS active),
reg 13 = **0xC0** (the DPLL-off state, empirically confirmed),
reg 12 = 0x5A or 0xFA (whether the mod's masked-write path has run
this boot), reg 54 = the bit-7-RMW state. The stream-start trace
should show the format-switch register writes including the reg-7
force and the `Automatic Set DPLL` lines.

Optional second round: the same procedure on **stock V1.3**
(temporary reflash) gives the empirical stock↔mod silicon diff —
expected reg 7 = 0x42, reg 13 = 0xC0 (proving the DPLL-off is not
a mod artifact), reg 12 = 0xFA, and the stock write trace — and
the same on stock V1.1 would anchor the other end of the audition.

No manual shell is needed for any round: ready-made "+logger"
packages (stock kernel + stock rootfs + one read-only probe
script; the shipped dpsmod build + the same script) are built by
`dps-l2/logging/build.sh` into `dps-l2/logging/out/`. The logger
polls the chip every ~20 s — the DAC's I²C only answers once
playback has begun — snapshots the registers plus the full dmesg
whenever the chip ACKs, and mirrors everything to the SD card at
`/es9038log/` (per-boot files, cumulative in `/data/es9038log`,
which survives reflashes). Flash each via the normal SD update
flow, play a 44.1 kHz FLAC and a DSD file, power off, pull the
SD. **Results: §16.7.**

### 16.7 Live-chip verification — results

Read back from the ES9038PRO via the stock driver's own
`es9038_test` interface, on this unit, under real playback
(44.1 kHz/24-bit FLAC, then DSD64 DSF). Raw captures in
`dps-l2/es9038log/` (boots 9/12/14 = dpsmod v7 / stock V1.3 /
stock V1.1; boots 0–8, 15 = the earlier unpowered-idle sessions
and USB reconnects).

| register | dpsmod v7 | stock V1.3 | stock V1.1 | decode |
|---|---|---|---|---|
| 7 | `0x40` → `0x41` | **`0x42`** → `0x43` | `0x40` → `0x41` | shape 2 + `iir_bw` 0/1/0 = **47.44 / 50 / 47.44 kHz** — the V1.2 sound delta, live on silicon; the stop-mute RMWs bit 0 only, so the IIR state persists through it |
| 13 | `0xC0` | `0xC0` | `0xC0` | **dither off, THD comp off, jitter eliminator/DPLL off — version-constant, now empirically confirmed** |
| 12 | `0xFA` | `0xFA` | `0xFA` | serial DPLL bandwidth 15 (max) everywhere; never moves during PCM *or* DSD playback — the bandwidth-setting paths do not fire in practice, and the DPLL is off anyway |
| 37 | `0x0` | `0x0` | `0x0` | built-in filters active (the saved filter setting was 0 in this session, so NOS was not engaged) |
| 54 | `0x0` → `0x80` | `0x0` → `0x80` | `0x0` → `0x80` | PCM path wipes reg 54 to 0x00, DSD path writes 0x80 — **reserved bits [6:0] wiped on both paths, on every firmware** (datasheet default 0xF0); the 0x80 persists after the DSD track ends |
| 10 / 64 | `0x0` / `0xa9→0xab` | same | same | slave mode; identical lock/automute bits across versions |

Additional outcomes from the same captures:

- **The clock-chain delta is confirmed live on this unit**: the
  V1.1 boots log `hbc2500_probe → HBC2500 power on →
  samplerate:44100 → power off` (reprogramming to 2822400 for the
  DSD track), while the V1.3/mod boots log the `[HBC3K]
  hbc3000_*` family with `hbc3000_program_ram` — two different
  MCLK generators on the same hardware, with the chip's jitter
  eliminator disabled (reg 13) under both.
- **Three stock driver defects are visible in the kernel traces,
  and their absence on the mod build is visible too**:
  1. the DoP-bypass uninitialized compare — the driver's own
     debug line prints the garbage byte (`val128` on the
     V1.3-family boots, `val0` on V1.1 — nondeterministic
     leftover stack; disassembly confirms `lbu a2,0x10(sp)` reads
     the slot before the I²C read fills it);
  2. the inverted I²C success test — `es9038_pro_i2c_write2
     set_es9038_pcm_dsd_fmt err` printed after a *successful*
     reg-54 write on both stock kernels, absent on the mod
     (patch 4);
  3. the reg-54 reserved-bit wipes — 0x00/0x80 in every live
     read on all three firmwares.
- **The kcontrol matrix is confirmed empirically**: the amixer
  dumps show `ES9038_PRO Digital Filter` (value 0, range 0..15),
  `Set Dpll` (value 0, range 0..15) and `THD C2` present on
  **all three** firmwares, V1.1 included — never driven by
  anything, in line with §13.3's correction.
- Device facts established on the way: the codec sits at
  **i2c-1, address 0x48**; its I²C only ACKs once playback has
  begun (rails power up at the first stream — boot-time register
  reads NACK); this kernel has **no `/proc/asound` playback-status
  entries** (the mod's scrobbler had already worked around the
  same quirk); the older card mirror of the mod's own logs is
  archived at `dps-l2/sdcard-dpsmod/`.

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

## 20. The HBC companion-clock chips — kernel map and the clock-lane proof (v13)

The other first-order V1.1→V1.3 sound delta (§13.3/§16.3/§16.5)
was the MCLK generator swap, HBC2500 → HBC3000 — unrevertable
by userspace because the choice is made inside the kernel. This
section maps that machinery end to end and lands the first
switchable step: a proof kernel that forces the HBC2500 lane.

### 20.0 Kallsyms extraction — the kernel's own symbol table, cracked

The raw V1.3 vmlinux (5,430,116 B, load `0x80010000`) carries
a compressed-kallsyms table; the layout, all file offsets:

| piece | file off | notes |
|---|---|---|
| `kallsyms_addresses` | `0x4115d0` | 17,541 × u32, ascending, first `0x80010400`, last `0x8052f898` |
| `kallsyms_num_syms` | `0x4227f0` | `0x4485` = 17,541 (16-byte aligned after the array, 3 pad words) |
| `kallsyms_names` | `0x422800`–`0x450e39` | 17,541 × `[len][len token indices]`, 190,009 B |
| `kallsyms_token_table` | `0x450f60` | 256 NUL-separated fragments (after the markers array) |
| `kallsyms_token_index` | `0x4512b0` | 256 × u16 cumulative offsets — validates the parse exactly |

Tools (kept in `dps-l2/analysis/V1.3/kernel/`):
`kallsyms_extract.py` (self-locating: finds the addresses
array by its length-vs-`num_syms` match, walks the names,
discovers the token table by index validation),
`xref.py` (GCC `lui+addiu/ori` string-reference scanner,
window 3 words, any destination register), `callers.py`
(`jal`-site finder labeled with the kallsyms map), and the
full 17,541-symbol map `kallsyms_v13.txt`. Two traps worth
recording: the marker-scan first failed to an operator-
precedence slip (`~3 + 0x400` binds as `(-4)+1024` — an
empty `range()`), and every hand-counted `od -c` column offset
cost a wrong xref target before being re-derived from a known
reference — the AGENTS.md "validate a new mask on a known
reference" rule applies to plain offsets too.

### 20.1 The HBC driver map (V1.3 kernel, all kallsyms-verified)

The HBC is HiBy's clock/routing companion silicon: the DAC's
MCLK generator and SPDIF handling, reprogrammed per sample
rate. V1.3 carries BOTH generations compiled in — 18 ×
`hbc2500_*`, 23 × `hbc3000_*` strings — and picks at runtime.
Core map (t = text-local, T = global):

| function | addr | role |
|---|---|---|
| `thbc2500_port_done` | `0x80011cf0` | 2500 port teardown |
| `thbc2500_hw_enable` | `0x80011d18` | **the pdata power callback**: GPIO 53 + GPIO 64 together; on: `gpio(53,1)`,`gpio(64,1)`, prints `HBC2500 power on.`; off: both 0 |
| `thbc2500_port_init` | `0x80011da4` | 2500 port setup |
| `Thbc3000_set_jtag_io` | `0x803531c0` | JTAG pin config |
| `Thbc3000_program_ram` | `0x803531f0` | **the firmware uploader**: GPIO-JTAG (TCK/TDI/TDO/TMS) RAM programming; JTAG op `0x11` reads the ID, compared against **`0x900281b`** at `0x8035324c`; uploads the kernel-resident blob; JTAG op `0x13` reads back the user code, verified as bytes `0xa6,0x6c` (the dmesg `user code ok:a66c`); returns **-1** on any mismatch, 0 on success |
| `thbc3000_remove` | `0x80353470` | driver remove |
| `thbc3000_driver_init` | `0x803534a8` | boot registration (`[HBC3K] hbc3000_driver_init`, ~1.85 s — before rootfs mount) |
| `thbc3000_probe` | `0x803534f4` | GPIO acquisition only (no JTAG read at boot); stores pdata into the global at `0x8058B840`; fails if pdata==NULL |
| `thbc3000_spi_write` | `0x8035375c` | 12-bit GPIO bit-bang writer (pdata pins), **no state check** — harmless on 2500-only hardware |
| `Thbc2500_dpuser_delay` | `0x80353874` | delay helper |
| `Thbc2500_start/stop` | `0x803538dc/0x80353904` | gpio(pdata+0x34, 1/0) — the clock enable sandwich |
| `Thbc2500_disable` | `0x8035392c` | pins low + `callback(0)` power-down + **state=0**; prints `[HBC3K] hbc3000 disable` |
| `thbc3000_poweroff` | `0x803539b0` | prints + `hbc2500_disable` |
| `thbc3000_suspend` | `0x803539e4` | if state≠0 → `hbc2500_disable` |
| `Thbc2500_set_samplerate` | `0x80353a28` | **the unified rate entry** (V1.3 kept the V1.1 name): prints `[HBC3K] %s samplerate = %d spdif:%s`, stores the rate global (`0x804FB2EC`-area), mode jump table + 8-byte rate-table walk, then `hbc2500_stop` → `hbc3000_spi_write(word)` → `hbc2500_start` |
| `Thbc2500_enable` | `0x80353c2c` | **the bring-up**: prints `[HBC3K] hbc3000_enabled`; if state≠0 → `spi_write(0xc00)` refresh; else: JTAG GPIOs up, `callback(1)` power, 51 ms, then **≤3 × program_ram** (power-cycling between attempts); success → `spi_write(0xc00)`, `spi_write(rate|0x400)`, **re-run `hbc2500_set_samplerate(last rate)`**, state=1; all-3-fail → `callback(0)` power-down, clean return |
| `thbc3000_resume` | `0x80353e1c` | if state≠0 → `hbc2500_enable` (full re-upload) |
| `Thbc2500_set_spdif_mode` | `0x80353edc` | SPDIF routing |
| `Thbc2500_done/set_gpo_v2` | `0x80353f34/0x80353e60` | misc 2500 port ops |

State flag: **`hbc3k_enabled` byte at `0x8058B844`** — set
only on full program success; the PM handlers gate on it, so
2500-only hardware naturally no-ops the 3000 PM paths.

Audio chain (callers, kallsyms-labeled): `snd_hw_params`
(`0x80354ff8`) → `hbc2500_set_samplerate`; `snd_output_put`
(`0x80355b88`) → `hbc2500_enable` on **every** output branch
(4 sites, no state guard) and `hbc2500_disable` on the
un-route path; `sa_spdif_snd_hw_params` (`0x80356054`) →
`set_samplerate`; `x30_shutdown` → `disable`.

### 20.2 The first-stream choreography (device log ↔ disasm)

From `sdcard-dpsmod/diag.log`, every step now mapped:

```
34.8 [HBC3K] hbc2500_set_samplerate 44100   ← snd_hw_params
35.1 HBC2500 power on.                      ← hbc2500_enable: callback(1) = GPIO 53+64
35.3 [HBC3K] hbc3000_program_ram 0          ← attempt 1 of ≤3
35.3 hbc3000 id code:0x900281b              ← JTAG 0x11 read; the chip answers
35.5 user code ok:a66c                      ← firmware verified (a6/6c)
36.0 [HBC3K] hbc2500_set_samplerate 44100   ← enable's success re-apply
```

On HBC2500-only hardware the same code runs, the ID never
matches, the 3 attempts fail with power cycles, the state
stays 0, and audio runs on the 2500 lane — the designed
fallback, and the strongest candidate for "what a 2500-unit
logs" (nobody has one to check).

### 20.3 The proof patch (v13, `--hbc2500-proof`)

Design: force the 2500 lane **by the driver's own error path**
— the ID comparison never passes — plus one insurance patch,
because the stock all-failed exit tail-calls `callback(0)`
(GPIO 53+64 low) and nothing in the audio path re-powers it;
a real 2500-unit may have a different board callback, but on
THIS board that would leave the rail dark. So:

```
0x8035324c: 0x12020005 (beq s0,v0,+5) -> 0x00000000 (nop)
0x80353db8: 0x8c990008 (lw t9,8(a0))  -> 0x00004421 (move v0,zero)
0x80353dbc: 0x00002821 (move a1,zero)-> 0x00000000 (nop)
0x80353dc0: 0x03200008 (jr t9)        -> 0x03e00008 (jr ra; sp delay kept)
```

i.e. `program_ram` always fails at the ID check (the chip
still answers and the log still shows `id code:0x900281b` —
the patch's own signature), and the failed enable keeps the
companion rail up instead of dropping it. Build verified
surgically: the patched vmlinux differs from the previous
mod kernel by **exactly these 4 words** (word-level diff);
the patcher's ANCHORS gained two layout checks
(`0x80353d94: 0x1622000c`, `0x80353dc4: 0x27bd0030`).

### 20.4 The proof build (v13, VER=43)

- Kernel: stock V1.3 + IIRAPPLY/MERGE + NOS + the 4 HBC words,
  uImage md5 `2fd0f85c…` (prev `86a60706…`).
- Rootfs: the debug instrument back on (`DPSMOD_FINAL 0`),
  VER=43; the boot `reapply` thread gains a dmesg harvester
  (+56/+106/+156 s, greps `hbc|id code|user code|samplerate`
  into `/data/mod/dpsmod.log` and mirrors to the card every
  round — no second boot needed to read the evidence).
- Package `update.upt` md5 **`f74629ff…`**, staged on the card
  as `update.upt` (base: `update_2.upt` = stock V1.3 +
  cave-patched kernel, all other ISO members untouched).
- Expected on flash: `HBC2500 power on.` → `id code:0x900281b`
  + `id code error` ×3 (with power cycles) → NO `user code ok`
  → then either **audio on the 2500 lane** (the A/B experiment
  is real; every rate change logs `[HBC3K]
  hbc2500_set_samplerate` and DSD reprograms like V1.1) or
  **silence** — which would mean this board cannot clock the
  DAC from the 2500 alone (the 3000 sits series in the MCLK
  path) and the switch degrades to an Auto/3000 robustness
  toggle. Both outcomes are decisive.
- The settings UI is untouched this round (no mode file, no
  row) — the force is kernel-hardwired for the proof only.

### 20.5 What phase 2 (the "HBC Mode" row) was designed to need

If the proof had yielded audio: the 4 words become a cave
consult — a mode global (cave space, `0x803D5F10`-area is
free), pushed from the existing `es9038_test` sysfs channel
(extended value codes), read at the `0x8035324c` branch:
0 = replay the stock `beq`, 1 = force-fail (this proof),
2 = force-pass (branch always). The UI row (row 10, IIR
recipe) cycles Auto → HBC 2500 → HBC 3000 and persists to
`/data/mod/hbc_mode`; the boot pthread pushes it before the
first stream (the probe fires ~33 s in, long after the
constructor). The user-code checks at
`0x803533d8/0x803533e4` must be bypassed for a hard
force-3000 (2 more words) — mapped and waiting. (§20.6 is
what actually happened.)

### 20.6 The proof on device — negative, and why (Dec 11)

Flashed as `update.upt` (md5 `f74629ff…`, VER=43) and tested:

- **The patch behaved exactly as designed.** The captured dmesg:
  `id code:0x900281b` answered **all 3 attempts** (the chip is
  alive and never flakes), `id code error` ×3 with the stock
  power cycles between retries, `NO user code ok` — and the
  final `HBC2500 power on.` at 34.30 s is the last line: the
  insurance patch held the companion rail up, as intended.
- **No audio.** The player UI entered play mode but the
  progress stayed 00:00 (the decode thread blocked on an ALSA
  buffer nothing drains — no system audio clock); a DSD attempt
  wedged the player (frozen position polls, no kernel
  signature; forced power-off). The in-kernel harvest rounds
  confirmed no further HBC activity after the failed dance.
- **Root cause, from the disasm already in hand:** V1.3's rate
  path programs **only the HBC3000's SPI** —
  `hbc2500_set_samplerate` ends `hbc2500_stop →
  hbc3000_spi_write(rate_word) → hbc2500_start`, and the
  success path of `hbc2500_enable` re-applies the rate through
  that same call. The 2500 receives only power (the callback)
  and the start/stop toggle — **never a rate word**. In V1.3's
  low text, `hbc2500_port_init` is merely
  `gpio_request(53/64)` (pin ownership, no protocol), and
  `port_done`, `set_gpo_v2`, `hbc2500_done` have zero `jal`
  callers. The "2500 fallback" is old-PCB code: on a 2500-only
  board the pdata pins wire to the 2500's own interface and
  the same flow programs it; on this board those pins belong
  to the 3000, so rejecting the 3000 detection leaves a
  powered-but-unprogrammed clock chain — silence by design,
  not a fixable branch.
- **The door that stays open:** the V1.1 firmware ran on this
  very unit with working audio (§16.6's boot corpus) — so the
  2500's clock output reaches this board's DAC, and an idle,
  unprogrammed HBC3000 does not interfere with it. A genuine
  "HBC 2500 mode" on V1.3 therefore means **porting the V1.1
  driver's own register protocol** (its `GPIO_HBC2500_PIN_
  {CLK,CS,RESET,SDO}` bit-bang + sample-rate LUT, all
  extractable from `dps-l2/analysis/V1.1/kernel/vmlinux.bin`
  with the §20.0 tooling) into V1.3 cave code, invoked at
  stream start and per rate change. Scope: a multi-round
  kernel campaign (protocol extraction, cave port, the
  mode-switch machinery of §20.5 on top), anchored by the
  V1.1-on-this-unit existence proof — viable, but a project,
  not a patch.
- **Revert staged:** the card's `update.upt` was restored to
  the 2.0.4 production image (md5 `ac37892d…`); the next
  power-cycle re-flashes it. The mod source currently carries
  the proof state (`DPSMOD_FINAL 0`, VER=43, the harvester
  thread — all `#if`-guarded) pending the close/port
  decision.
