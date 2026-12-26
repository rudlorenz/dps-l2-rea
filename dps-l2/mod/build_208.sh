#!/bin/bash
# dps-l2/mod/build_208.sh — the tracked 208-pair builder (THE FIR_KTXN ROLL,
# report §36: the kernel FIR ABI ships - the default-ABI flip).
#
# Reproduces the shipped 208 pair FROM TRACKED SOURCES ONLY.  The pair is
# the 207 release + the FIR_KTXN kernel group:
#   1. the KERNELS (the roll's delta - both clocks carry the group):
#        ktxn13 = patch_kernel_v13.py --fir-ktxn on the stock V1.3 base
#                 (all shipped groups + the step-2 staging + the step-3
#                 sysfs ABI: fir_apply/fir_status)
#        ktxn11 = build_c1s_upt.py --kernel-only (the pinned C1S 11-clock
#                 kernel, byte-gated by the audit's E2) then
#                 patch_kernel_v13.py --fir-ktxn-c1 (the md5-pinned
#                 C1S base + ONLY the FIR_KTXN group - the C1 lineage's
#                 own anchors, report §36.2)
#   2. the binaries: libdpsmod.so VER 56 / scrobbled 1.7 / keymapd 1.0 -
#      the SAME production commands as build_207.sh, BYTE-IDENTICAL (the
#      userspace already carries the kernel-ABI backend; audio_hw_detect
#      auto-selects it when fir_status reports ABI 1 - nothing to rebuild)
#   3. the rootfs: the 206r4 extraction + the 207 flip delta + S92 VER 57
#      (the on-device marker of the pair; the bump fires the one-time
#      state reset - a clean slate for the kernel-ABI validation session)
#   4. the pair: repack BOTH members (UIMAGE.BIN + SYSTEM.UBI) from the
#      kept 206r4 base images
#
# The byte-identical-to-206r4 KERNEL guarantee of the 205/206/207 pairs is
# surrendered HERE BY DESIGN (report §33.4's acknowledged cost): the audit's
# kernel gates move from "byte-identical to the record" to "the ktxn pins +
# the E3/E4 composition reproducibility".
#
# usage (in the build env):   nix develop --accept-flake-config .#fwbuild \
#                               -c bash dps-l2/mod/build_208.sh [OUTDIR]
#   OUTDIR  default: dps-l2/mod/out/208/ (gitignored)
#   TAG     env, default 208 — the pair's version tag (update_13_$TAG.upt)
#
# outputs in OUTDIR: ktxn13_UIMAGE.BIN, ktxn11_UIMAGE.BIN, libdpsmod.so,
#                    scrobbled, keymapd, SYSTEM.UBI, rootfs/ (the built tree),
#                    update_13_$TAG.upt, update_11_$TAG.upt
set -e

M="$(cd "$(dirname "$0")" && pwd)"           # dps-l2/mod
ROOT="$(cd "$M/../.." && pwd)"               # the repo
FW="$ROOT/dps-l2/firmware"
ISO="$ROOT/tests/upt_iso.py"
OUT="${1:-$M/out/208}"
TAG="${TAG:-208}"
BASE13="$FW/custom/update_13_206r4.upt"      # the pre-refactor pair (kept tracked)
BASE11="$FW/custom/update_11_206r4.upt"
STOCK13="$FW/L2-V1.3/update.upt"             # the kernel lineage base

for f in "$BASE13" "$BASE11" "$STOCK13" "$ISO" "$M/build_ubifs.sh" \
         "$M/repack_upt.py" "$M/gen_scale_pngs.py" "$M/build_c1s_upt.py"; do
    [ -f "$f" ] || { echo "missing input: $f" >&2; exit 2; }
done
for t in zig mkfs.ubifs fakeroot ubireader_extract_files python3 dash md5sum; do
    command -v "$t" >/dev/null || { echo "missing tool: $t (run under: nix develop .#fwbuild)" >&2; exit 2; }
done

mkdir -p "$OUT"
W="$OUT"

echo "== 1/7 the kernels (the FIR_KTXN group - the roll's delta)"
# the 13-clock kernel: the stock V1.3 base + every shipped group + FIR_KTXN
# (the same composition the audit's E3 gate proves; the uImage payload is
# reproducible, the header ts is not - the audit pins the shipped md5 and
# compares the DECOMPRESSED payloads for reproducibility)
python3 "$ISO" "$STOCK13" "$W/stock13_UIMAGE.BIN" UIMAGE.BIN
python3 "$M/patch_kernel_v13.py" "$W/stock13_UIMAGE.BIN" "$W/ktxn13_UIMAGE.BIN" \
        --fir-ktxn --manifest "$W/ktxn13.json"
# the 11-clock kernel: the pinned C1S build (byte-gated: the md5 assert in
# the C1 application refuses any other base) + ONLY the FIR_KTXN group
python3 "$M/build_c1s_upt.py" --kernel-only "$W/c1s11_UIMAGE.BIN"
python3 "$M/patch_kernel_v13.py" --fir-ktxn-c1 "$W/c1s11_UIMAGE.BIN" \
        "$W/ktxn11_UIMAGE.BIN" --manifest "$W/ktxn11.json"
md5sum "$W/ktxn13_UIMAGE.BIN" "$W/ktxn11_UIMAGE.BIN"

echo "== 2/7 the binaries (production zig commands - byte-identical to 207)"
export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d) ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
# regenerate the version headers from the ONE truth file
# before compiling - the artifacts #include them (checks.version gates drift).
python3 "$M/gen_version.py" --quiet
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -shared -fPIC -s \
    -I "$M/keymapd" \
    "$M/libdpsmod/libdpsmod_trace.c" -o "$W/libdpsmod.so"
( cd "$M/scrobbler" && zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s \
    scrobbled.c minisql.c tags.c -o "$W/scrobbled" )
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s \
    "$M/keymapd/keymapd.c" -o "$W/keymapd"
md5sum "$W/libdpsmod.so" "$W/scrobbled" "$W/keymapd"    # compare vs the audit ledger (tests/firmware_audit.sh)

echo "== 3/7 the 206r4 rootfs base (the pre-refactor record; fakeroot state keeps modes/owners)"
cd "$W"
python3 "$ISO" "$BASE13" sys_206r4.UBI SYSTEM.UBI
rm -rf base_206r4 rootfs
fakeroot -s fk_base.state -- ubireader_extract_files -k sys_206r4.UBI -o base_206r4 >/dev/null 2>&1
[ -f "base_206r4/usr/bin/hiby_player" ] || { echo "206r4 extraction failed (no hiby_player)" >&2; exit 2; }

echo "== 4/7 the 208 rootfs (the 207 flip delta + S92 VER 57; the audit's C gate enforces the list)"
cp -a base_206r4 rootfs
fakeroot -i fk_base.state -s fk_rootfs.state -- bash -e -c "
    cat '$W/libdpsmod.so' > '$W/rootfs/usr/lib/libdpsmod.so'
    cat '$W/libdpsmod.so' > '$W/rootfs/usr/lib32/libdpsmod.so'    # the image's hardlink pair
    install -m 0755 -o root -g root '$W/scrobbled' '$W/rootfs/usr/bin/scrobbled'
    install -m 0755 -o root -g root '$W/keymapd' '$W/rootfs/usr/bin/keymapd'
    tr -d '\r' < '$M/overlay/etc/init.d/S92_00_dpsmod' > '$W/rootfs/etc/init.d/S92_00_dpsmod'
    chmod 0755 '$W/rootfs/etc/init.d/S92_00_dpsmod'
    tr -d '\r' < '$M/overlay/etc/init.d/S93_scrobbled' > '$W/rootfs/etc/init.d/S93_scrobbled'
    tr -d '\r' < '$M/overlay/etc/init.d/S95_dpsmark' > '$W/rootfs/etc/init.d/S95_dpsmark'
    tr -d '\r' < '$M/overlay/etc/init.d/S89adb' > '$W/rootfs/etc/init.d/S89adb'
    tr -d '\r' < '$M/overlay/sbin/adbserver.sh' > '$W/rootfs/sbin/adbserver.sh'
    tr -d '\r' < '$M/overlay/usr/bin/hiby_player.sh' > '$W/rootfs/usr/bin/hiby_player.sh'
    tr -d '\r' < '$M/overlay/usr/lib/dpsmod.sh' > '$W/rootfs/usr/lib/dpsmod.sh'
    chmod 0755 '$W/rootfs/etc/init.d/S93_scrobbled' '$W/rootfs/etc/init.d/S95_dpsmark' \
               '$W/rootfs/etc/init.d/S89adb' '$W/rootfs/sbin/adbserver.sh' \
               '$W/rootfs/usr/bin/hiby_player.sh'
    chmod 0644 '$W/rootfs/usr/lib/dpsmod.sh'
    echo 'fakeroot session ok'
"

echo "== 5/7 the scale bars + syntax checks"
python3 "$M/gen_scale_pngs.py" "$W/rootfs/usr/resource/litegui/theme1" || {
    echo "gen_scale_pngs failed - the extracted rootfs lacks the font?" >&2; exit 2; }
md5sum "$W/rootfs/usr/resource/litegui/theme1/adjust/iir_scale.png" \
       "$W/rootfs/usr/resource/litegui/theme1/adjust/dpll_scale.png"
dash -n "$W/rootfs/etc/init.d/S92_00_dpsmod" && echo "S92_00_dpsmod dash -n ok"
grep -q "^VER=57$" "$W/rootfs/etc/init.d/S92_00_dpsmod" && echo "S92 VER=57 ok"

echo "== 6/7 SYSTEM.UBI (mkfs.ubifs under the same fakeroot state)"
MAXLEB=1024 fakeroot -i fk_rootfs.state -- bash "$M/build_ubifs.sh" "$W/rootfs" "$W/SYSTEM.UBI"
md5sum "$W/SYSTEM.UBI"    # bytes are NOT reproducible (build-time superblock seq
                          # number) — the audit's TREE compare is the gate

echo "== 7/7 the pair (BOTH members replaced: the ktxn kernels + the rootfs)"
python3 "$M/repack_upt.py" "$BASE13" "$W/update_13_$TAG.upt" \
        UIMAGE.BIN="$W/ktxn13_UIMAGE.BIN" SYSTEM.UBI="$W/SYSTEM.UBI"
python3 "$M/repack_upt.py" "$BASE11" "$W/update_11_$TAG.upt" \
        UIMAGE.BIN="$W/ktxn11_UIMAGE.BIN" SYSTEM.UBI="$W/SYSTEM.UBI"
md5sum "$W/update_13_$TAG.upt" "$W/update_11_$TAG.upt"
echo "== done: $W"
