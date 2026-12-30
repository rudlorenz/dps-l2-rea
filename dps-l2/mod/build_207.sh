#!/bin/bash
# dps-l2/mod/build_207.sh — the tracked 207-pair builder (THE PAIR FLIP, report §34).
#
# Reproduces the shipped 207 rootfs + image pair FROM TRACKED SOURCES ONLY,
# deriving from the KEPT-TRACKED 206r4 pair (the pre-refactor record):
#   1. build libdpsmod.so (VER 55, the armed DPSMOD_RECONCILER/DPSMOD_UI_V2
#      build — the seams are DEFAULT-ON since the flip) + scrobbled 1.7
#      (the 207 §7.2/§7.4 sanitizer build — the phase-2 scrobbler changes
#      ship with this pair) + keymapd 1.0 (the NEW uinput daemon,
#      report §33.6) with the production zig commands
#   2. extract the 206r4 rootfs under fakeroot (the lineage base)
#   3. apply the 207 delta — EXACTLY the flip's 13 members:
#        usr/lib/libdpsmod.so + usr/lib32/libdpsmod.so   (the hardlink pair)
#        usr/bin/scrobbled                                (§7.2/§7.4)
#        usr/bin/keymapd                                  (NEW)
#        etc/init.d/S92_00_dpsmod                         (VER 56 + the daemon start)
#        etc/init.d/S93_scrobbled                         (§7.5 lifecycle + the shared library)
#        etc/init.d/S95_dpsmark                           (§8: the SD-mirror mount predicate fix)
#        etc/init.d/S89adb                                (§8.1 wiring)
#        sbin/adbserver.sh                                (§8.1 wiring)
#        usr/bin/hiby_player.sh                           (§8.1 wiring)
#        usr/lib/dpsmod.sh                                (NEW, §8.1 - the shared shell library;
#             BOOT-CRITICAL: S92 sources it unguarded at line ~50, and dash
#             EXITS a script whose `.` cannot open - a 207 image without this
#             file would abort S92 before the reset/migration/keymapd blocks)
#        usr/resource/litegui/theme1/adjust/iir_scale.png (the fixed-font bars, §9.5)
#        usr/resource/litegui/theme1/adjust/dpll_scale.png
#   4. regenerate the two scale bars with gen_scale_pngs.py against the
#      EXTRACTED rootfs's own resources (dsd_scale.png + usr/resource/fonts/
#      msyh.ttf) — the §33.6 wrong-font fix ships with this pair
#   5. mkfs.ubifs under the same fakeroot state, repack the pair from the
#      206r4 pair (kernels byte-identical — never touched)
#
# The tests/firmware_audit.sh --rebuild section consumes THIS script's outputs
# (one build flow; the audit is the pass/fail authority and carries the md5
# ledger — the retired 206r4 pin c8b81b19… stays in the report's §30.2 ledger
# as the pre-refactor record, the 207 ledger pins the armed build).
#
# usage (in the build env):   nix develop --accept-flake-config .#fwbuild \
#                               -c bash dps-l2/mod/build_207.sh [OUTDIR]
#   OUTDIR  default: dps-l2/mod/out/207/ (gitignored)
#   TAG     env, default 207 — the pair's version tag (update_13_$TAG.upt)
#
# outputs in OUTDIR: libdpsmod.so, scrobbled, keymapd, SYSTEM.UBI,
#                    rootfs/ (the built tree), update_13_$TAG.upt,
#                    update_11_$TAG.upt
set -e

M="$(cd "$(dirname "$0")" && pwd)"           # dps-l2/mod
ROOT="$(cd "$M/../.." && pwd)"               # the repo
FW="$ROOT/dps-l2/firmware"
ISO="$ROOT/tests/upt_iso.py"
OUT="${1:-$M/out/207}"
TAG="${TAG:-207}"
BASE13="$FW/custom/update_13_206r4.upt"      # the pre-refactor pair (kept tracked)
BASE11="$FW/custom/update_11_206r4.upt"

for f in "$BASE13" "$BASE11" "$ISO" "$M/build_ubifs.sh" "$M/repack_upt.py" \
         "$M/gen_scale_pngs.py"; do
    [ -f "$f" ] || { echo "missing input: $f" >&2; exit 2; }
done
for t in zig mkfs.ubifs fakeroot ubireader_extract_files python3 dash md5sum; do
    command -v "$t" >/dev/null || { echo "missing tool: $t (run under: nix develop .#fwbuild)" >&2; exit 2; }
done

mkdir -p "$OUT"
W="$OUT"

echo "== 1/6 the binaries (production zig commands)"
export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d) ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
# 207: regenerate the version headers from the ONE truth file
# before compiling - the artifacts #include them (checks.version gates drift).
python3 "$M/gen_version.py" --quiet
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -shared -fPIC -s \
    -I "$M/keymapd" \
    "$M/libdpsmod/libdpsmod_trace.c" -o "$W/libdpsmod.so"
( cd "$M/scrobbler" && zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s \
    scrobbled.c minisql.c tags.c -o "$W/scrobbled" )
# 207 (report §33.6): the uinput keymap daemon - the same production target as
# scrobbled (dynamic against the device libc); warn-clean holds the strict
# compile and checks.keymapd-* the battery
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s \
    "$M/keymapd/keymapd.c" -o "$W/keymapd"
md5sum "$W/libdpsmod.so" "$W/scrobbled" "$W/keymapd"    # compare vs the audit ledger (tests/firmware_audit.sh)

echo "== 2/6 the 206r4 rootfs base (the pre-refactor record; fakeroot state keeps modes/owners)"
cd "$W"
python3 "$ISO" "$BASE13" sys_206r4.UBI SYSTEM.UBI
rm -rf base_206r4 rootfs
fakeroot -s fk_base.state -- ubireader_extract_files -k sys_206r4.UBI -o base_206r4 >/dev/null 2>&1
[ -f "base_206r4/usr/bin/hiby_player" ] || { echo "206r4 extraction failed (no hiby_player)" >&2; exit 2; }

echo "== 3/6 the 207 delta (the flip's 13 members; the audit's C gate enforces the list)"
cp -a base_206r4 rootfs
fakeroot -i fk_base.state -s fk_rootfs.state -- bash -e -c "
    cat '$W/libdpsmod.so' > '$W/rootfs/usr/lib/libdpsmod.so'
    cat '$W/libdpsmod.so' > '$W/rootfs/usr/lib32/libdpsmod.so'    # the image's hardlink pair
    install -m 0755 -o root -g root '$W/scrobbled' '$W/rootfs/usr/bin/scrobbled'
    install -m 0755 -o root -g root '$W/keymapd' '$W/rootfs/usr/bin/keymapd'
    tr -d '\r' < '$M/overlay/etc/init.d/S92_00_dpsmod' \
        | sed 's/^VER=[0-9][0-9]*$/VER=56/' > '$W/rootfs/etc/init.d/S92_00_dpsmod'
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

echo "== 4/6 the scale bars (the §33.6 fixed-font regeneration, §9.5)"
# regenerate against the EXTRACTED rootfs's own resources: dsd_scale.png is
# the stock source bar and usr/resource/fonts/msyh.ttf the real label font
# (the shipped 206 bars fell back to Pillow's bitmap font - the silent
# fallback is gone; a missing font is a loud error here too)
# NOTE (208 round 4, the 208_review §2.6 finding): the SHARED overlay's
# S92 moved on (VER 57 as of the 208 roll), so this kept-record builder
# pins its own staging back to the 207 pair's true VER at build time -
# the builder reproduces its record, the shared overlay stays current.
python3 "$M/gen_scale_pngs.py" "$W/rootfs/usr/resource/litegui/theme1" || {
    echo "gen_scale_pngs failed - the extracted rootfs lacks the font?" >&2; exit 2; }
md5sum "$W/rootfs/usr/resource/litegui/theme1/adjust/iir_scale.png" \
       "$W/rootfs/usr/resource/litegui/theme1/adjust/dpll_scale.png"

echo "== 4b/6 syntax checks"
dash -n "$W/rootfs/etc/init.d/S92_00_dpsmod" && echo "S92_00_dpsmod dash -n ok"
grep -q "^VER=56$" "$W/rootfs/etc/init.d/S92_00_dpsmod" && echo "S92 VER=56 ok"

echo "== 5/6 SYSTEM.UBI (mkfs.ubifs under the same fakeroot state)"
MAXLEB=1024 fakeroot -i fk_rootfs.state -- bash "$M/build_ubifs.sh" "$W/rootfs" "$W/SYSTEM.UBI"
md5sum "$W/SYSTEM.UBI"    # bytes are NOT reproducible (build-time superblock seq
                          # number) — the audit's TREE compare is the gate

echo "== 6/6 the pair (kernels byte-identical to the 206r4 pair)"
python3 "$M/repack_upt.py" "$BASE13" "$W/update_13_$TAG.upt" SYSTEM.UBI="$W/SYSTEM.UBI"
python3 "$M/repack_upt.py" "$BASE11" "$W/update_11_$TAG.upt" SYSTEM.UBI="$W/SYSTEM.UBI"
md5sum "$W/update_13_$TAG.upt" "$W/update_11_$TAG.upt"
echo "== done: $W"
