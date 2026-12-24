#!/bin/bash
# dps-l2/mod/build_206r4.sh — the tracked 206r4-pair builder (build 207, Phase 2
# starter: the promotion of the de-facto /tmp/opencode builder that produced the
# shipped pair; the standing finding "the reproducible build flow lives
# in /tmp").
#
# 207 - A RECORD, NOT A REBUILD PATH: this script
# stages the CURRENT tracked overlay/scripts, which now carry the 207 §8.1
# changes - run against today's tree it does NOT reproduce the kept 206r4
# pair.  The kept pair's guarantee is the md5 pin (tests/firmware_audit.sh's
# ledger + report §30.2), NOT this builder.  The 207 release builder is
# build_207.sh; this file stays as the pre-refactor record of HOW the 206r4
# pair was produced (its own commit's tree).
#
# Reproduces the shipped 206r4 rootfs + image pair FROM TRACKED SOURCES ONLY:
#   1. build libdpsmod.so (VER 54) + scrobbled 1.7 with the production zig commands
#   2. extract the 205 rootfs (the campaign lineage base) under fakeroot
#   3. apply the full 206-campaign delta — every file from the tracked overlay/sources
#   4. mkfs.ubifs under the same fakeroot state (modes/ownership survive: the trap)
#   5. repack the pair from the 205 pair (kernels byte-identical — never touched)
#
# The tests/firmware_audit.sh --rebuild section consumes THIS script's outputs
# (one build flow; the audit is the pass/fail authority and carries the md5
# ledger — a rebuild that changes shipped bytes updates the ledger + report §30.2).
#
# usage (in the build env):   nix develop --accept-flake-config .#fwbuild \
#                               -c bash dps-l2/mod/build_206r4.sh [OUTDIR]
#   OUTDIR  default: dps-l2/mod/out/206r4/ (gitignored)
#   TAG     env, default 206r4 — the pair's version tag (update_13_$TAG.upt)
#
# outputs in OUTDIR: libdpsmod.so, scrobbled, SYSTEM.UBI, rootfs/ (the built tree),
#                    update_13_$TAG.upt, update_11_$TAG.upt
set -e

M="$(cd "$(dirname "$0")" && pwd)"           # dps-l2/mod
ROOT="$(cd "$M/../.." && pwd)"               # the repo
FW="$ROOT/dps-l2/firmware"
ISO="$ROOT/tests/upt_iso.py"
OUT="${1:-$M/out/206r4}"
TAG="${TAG:-206r4}"
BASE13="$FW/custom/update_13_205.upt"        # the lineage base pair (kernels reused)
BASE11="$FW/custom/update_11_205.upt"

for f in "$BASE13" "$BASE11" "$ISO" "$M/build_ubifs.sh" "$M/repack_upt.py"; do
    [ -f "$f" ] || { echo "missing input: $f" >&2; exit 2; }
done
for t in zig mkfs.ubifs fakeroot ubireader_extract_files python3 dash md5sum; do
    command -v "$t" >/dev/null || { echo "missing tool: $t (run under: nix develop .#fwbuild)" >&2; exit 2; }
done

mkdir -p "$OUT"
W="$OUT"

echo "== 1/5 the binaries (production zig commands)"
export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d) ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
# 207: regenerate the version headers from the ONE truth file
# before compiling - the artifacts #include them (checks.version gates drift).
python3 "$M/gen_version.py" --quiet
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -shared -fPIC -s \
    "$M/libdpsmod/libdpsmod_trace.c" -o "$W/libdpsmod.so"
( cd "$M/scrobbler" && zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s \
    scrobbled.c minisql.c tags.c -o "$W/scrobbled" )
md5sum "$W/libdpsmod.so" "$W/scrobbled"    # compare vs the audit ledger (tests/firmware_audit.sh)

echo "== 2/5 the 205 rootfs base (the lineage base; fakeroot state keeps modes/owners)"
cd "$W"
python3 "$ISO" "$BASE13" sys_205.UBI SYSTEM.UBI
rm -rf base_205 rootfs
fakeroot -s fk_base.state -- ubireader_extract_files -k sys_205.UBI -o base_205 >/dev/null 2>&1

echo "== 3/5 the full 206-campaign delta (every file from tracked overlay/sources)"
# exactly the audit G3 list — the shipped delta vs 205 is these 10 members + the
# new S38; nothing else may differ (the audit's tree compare enforces it)
cp -a base_205 rootfs
fakeroot -i fk_base.state -s fk_rootfs.state -- bash -e -c "
    cat '$W/libdpsmod.so' > '$W/rootfs/usr/lib/libdpsmod.so'
    cat '$W/libdpsmod.so' > '$W/rootfs/usr/lib32/libdpsmod.so'    # the image's hardlink pair
    install -m 0755 -o root -g root '$W/scrobbled' '$W/rootfs/usr/bin/scrobbled'
    tr -d '\r' < '$M/overlay/etc/init.d/S92_00_dpsmod'        > '$W/rootfs/etc/init.d/S92_00_dpsmod'
    tr -d '\r' < '$M/overlay/etc/init.d/S93_scrobbled'       > '$W/rootfs/etc/init.d/S93_scrobbled'
    tr -d '\r' < '$M/overlay/etc/init.d/S89adb'              > '$W/rootfs/etc/init.d/S89adb'
    tr -d '\r' < '$M/overlay/etc/init.d/S95_dpsmark'         > '$W/rootfs/etc/init.d/S95_dpsmark'
    tr -d '\r' < '$M/overlay/etc/init.d/S38_00_dpsmod_reset' > '$W/rootfs/etc/init.d/S38_00_dpsmod_reset'
    tr -d '\r' < '$M/overlay/sbin/adbserver.sh'              > '$W/rootfs/sbin/adbserver.sh'
    tr -d '\r' < '$M/overlay/usr/bin/hiby_player.sh'         > '$W/rootfs/usr/bin/hiby_player.sh'
    tr -d '\r' < '$M/overlay/usr/lib/dpsmod.sh'              > '$W/rootfs/usr/lib/dpsmod.sh'
    cp '$M/overlay/usr/share/dpsmod/keymap-example.txt' '$W/rootfs/usr/share/dpsmod/keymap-example.txt'
    chmod 0755 '$W/rootfs/etc/init.d/S92_00_dpsmod' '$W/rootfs/etc/init.d/S93_scrobbled' \
               '$W/rootfs/etc/init.d/S89adb' '$W/rootfs/etc/init.d/S95_dpsmark' \
               '$W/rootfs/etc/init.d/S38_00_dpsmod_reset' '$W/rootfs/sbin/adbserver.sh' \
               '$W/rootfs/usr/bin/hiby_player.sh'
    chmod 0644 '$W/rootfs/usr/lib/dpsmod.sh'
    echo 'fakeroot session ok'
"
echo "== syntax checks"
for s in S92_00_dpsmod S38_00_dpsmod_reset S93_scrobbled S89adb S95_dpsmark; do
    dash -n "$W/rootfs/etc/init.d/$s" && echo "$s dash -n ok"
done
dash -n "$W/rootfs/usr/lib/dpsmod.sh" && echo "usr/lib/dpsmod.sh dash -n ok"
dash -n "$W/rootfs/sbin/adbserver.sh" && echo "sbin/adbserver.sh dash -n ok"
grep -q "^VER=55$" "$W/rootfs/etc/init.d/S92_00_dpsmod" && echo "S92 VER=55 ok"

echo "== 4/5 SYSTEM.UBI (mkfs.ubifs under the same fakeroot state)"
MAXLEB=1024 fakeroot -i fk_rootfs.state -- bash "$M/build_ubifs.sh" "$W/rootfs" "$W/SYSTEM.UBI"
md5sum "$W/SYSTEM.UBI"    # bytes are NOT reproducible (build-time superblock seq
                          # number) — the audit's TREE compare is the gate

echo "== 5/5 the pair (kernels byte-identical to the 205 pair)"
python3 "$M/repack_upt.py" "$BASE13" "$W/update_13_$TAG.upt" SYSTEM.UBI="$W/SYSTEM.UBI"
python3 "$M/repack_upt.py" "$BASE11" "$W/update_11_$TAG.upt" SYSTEM.UBI="$W/SYSTEM.UBI"
md5sum "$W/update_13_$TAG.upt" "$W/update_11_$TAG.upt"
echo "== done: $W"
