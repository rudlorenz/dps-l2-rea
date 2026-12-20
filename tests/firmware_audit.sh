#!/bin/bash
# Firmware image audit (LOCAL, not a nix check): the nix flake sees only
# git-tracked files, and the firmware images are Git LFS pointers in the
# store view - so this runs where the smudged LFS content is: the devshell.
#
#   nix develop -c bash tests/firmware_audit.sh
#
# What it verifies on the built 206r4 pair (and its 205 base):
#   A. ISO integrity: every UPDATE.TXT md5= line matches the actual member
#   B. the kernel pair is byte-identical to the device-proven 206 pair
#   C. the rootfs delta vs flashed 206 is EXACTLY the four delta files,
#      with modes/ownership intact (the fakeroot trap) and dash -n clean
#   D. shipped binary content: no removed scrobbler strings, the version
#      markers, the .so's fixed FIR byte-register emit
#   E. patcher reproducibility: patch_kernel_v13.py on the stock V1.3
#      UIMAGE reproduces the shipped 13-kernel BYTE-FOR-BYTE, and refuses
#      an already-patched kernel (anchor guard)
#   E2. the C1 builder (build_c1_upt.py -> build_c1s_upt.py, now tracked in
#      dps-l2/mod/) reproduces the shipped 11-kernel byte-for-byte in
#      kernel-only mode (no ISO/rootfs inputs; every word verify-then-write)
#   F. the stock V1.3 kernel's own FIR tables match the tables embedded
#      in libdpsmod_trace.c (hiby_ref + the vendor stage-2 image), and
#      the patched kernel's table is the NOS pulse (the kernel-NOS route)
#   G. (--rebuild only, needs zig + mkfs.ubifs: run under
#      `nix develop .#fwbuild -c bash tests/firmware_audit.sh --rebuild`)
#      from-source reproducibility: the .so and scrobbled rebuilt with the
#      production zig commands must equal the md5 ledger BYTE-FOR-BYTE,
#      and the full rootfs rebuilt from the flashed-206 extraction + the
#      rebuilt binaries must be TREE-IDENTICAL to the shipped 206r4
#      rootfs (content, modes, owners).  SYSTEM.UBI bytes are NOT
#      compared: mkfs.ubifs embeds a build-time-derived superblock
#      sequence number (~7.7 KB of SB/LPT drift between two builds from
#      identical trees) - the tree comparison is the reproducibility
#      gate for the rootfs, the md5 ledger for the binaries.
#
# The expected md5s below are the ledger - a rebuild changes them, and the
# update is a conscious edit here plus the report's §30.2 ledger.
set -u
REBUILD=0; [ "${1:-}" = "--rebuild" ] && REBUILD=1    # capture before 'set --' in section A
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${REPO_ROOT:-$(cd "$HERE/.." && pwd)}"
FW="$ROOT/dps-l2/firmware"
ISO="$HERE/upt_iso.py"
WORK="${AUDIT_DIR:-$(mktemp -d)}"

# the ledger
EXPECT_SO_MD5=c8b81b19fbfc112c1ca9efffed3a6ffb        # libdpsmod VER 54 (§29.13 round 3: the state-aware failed-pick reconcile, the per-edge tick reconcile, the persistent two-cause kernel-table gate, the give-up/F8/worker coherence fixes)
EXPECT_SCROB_MD5=b359f8d98d063b254d90b2b4b9edba3c    # scrobbled 1.7 (§29.13 round 2: the near-threshold storm + probe refresh + stalled idle cadence; round 3: the STALL issue ACCEPTED AS-IS, unchanged)
EXPECT_UIMAGE_13=80012db241480898974524bef4d71b83     # the device-proven 1.3-clock kernel
EXPECT_UIMAGE_11=032fdad108d622ffe736e6cd4323324d     # the device-proven C1 1.1-clock kernel
EXPECT_SYSTEM_R2=a9c76cbe2f294cc456ffa7bbe60de514     # the 206r4 rootfs (§29.13 round 3: kernel-table route + all three review rounds)

FAILS=0
ok()   { printf '  ok   %s\n' "$*"; }
fail() { FAILS=$((FAILS + 1)); printf 'FAIL   %s\n' "$*"; }
check_eq() { if [ "$2" = "$3" ]; then ok "$1"; else fail "$1 (got '$2', want '$3')"; fi; }

need() { command -v "$1" >/dev/null 2>&1 || { echo "missing tool: $1 (run in: nix develop -c)"; exit 2; }; }
need python3; need ubireader_extract_files; need fakeroot; need md5sum; need gunzip

img13r3="$FW/custom/update_13_206r4.upt"     # 206r4 (§29.13): the current pair
img11r3="$FW/custom/update_11_206r4.upt"
img13="$FW/custom/update_13_205.upt"     # the 206 campaign's lineage base: the
img11="$FW/custom/update_11_205.upt"     # shipped 205 pair (the superseded
                                         # 206/206r2 images were untracked,
                                         # §29.12)
imgstock="$FW/L2-V1.3/update.upt"
for f in "$img13r3" "$img11r3" "$img13" "$img11" "$imgstock"; do
    [ -f "$f" ] || { echo "missing image: $f"; exit 2; }
done
mkdir -p "$WORK"
cd "$WORK"

# ---- A. ISO integrity: UPDATE.TXT md5= lines vs the actual members -------
printf 'A. ISO integrity\n'
for img in "$img13r3" "$img11r3"; do
    python3 "$ISO" "$img" upd_$(basename "$img").txt UPDATE.TXT >/dev/null
    python3 "$ISO" "$img" > members_$(basename "$img").txt
    u="$(basename "$img")"
    for pair in "kernel UIMAGE.BIN" "rootfs SYSTEM.UBI"; do
        set -- $pair
        want="$(grep -A5 "^$1={" "upd_$u.txt" | grep 'md5=' | head -1 | cut -d= -f2)"
        got="$(grep "  $2" "members_$u.txt" | awk '{print $1}')"
        check_eq "$u: UPDATE.TXT $1 md5 matches the $2 member" "$got" "$want"
    done
done
check_eq "both 206r4 images carry the same SYSTEM.UBI" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_206r4.upt.txt)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_11_206r4.upt.txt)"
check_eq "the 206r4 rootfs md5 (the ledger)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_206r4.upt.txt)" "$EXPECT_SYSTEM_R2"

# ---- B. the kernel pair: byte-identical to the flashed 206 pair ----------
printf 'B. the kernel pair\n'
python3 "$ISO" "$img13r3" r3_13_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img11r3" r3_11_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img13"   f13_UIMAGE.BIN  UIMAGE.BIN
python3 "$ISO" "$img11"   f11_UIMAGE.BIN  UIMAGE.BIN
check_eq "13-kernel == the device-proven pair (md5)" "$(md5sum r3_13_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_UIMAGE_13"
check_eq "11-kernel == the device-proven pair (md5)" "$(md5sum r3_11_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_UIMAGE_11"
cmp -s r3_13_UIMAGE.BIN f13_UIMAGE.BIN && ok "the 13 UIMAGE is byte-identical to the flashed 206 one" \
                                            || fail "the 13 UIMAGE differs from the flashed 206 one"
cmp -s r3_11_UIMAGE.BIN f11_UIMAGE.BIN && ok "the 11 UIMAGE is byte-identical to the flashed 206 one" \
                                            || fail "the 11 UIMAGE differs from the flashed 206 one"

# ---- C. the rootfs delta vs flashed 206 ----------------------------------
printf 'C. the rootfs delta (ubireader under fakeroot, modes kept)\n'
python3 "$ISO" "$img13r3" sys_r2.UBI SYSTEM.UBI
python3 "$ISO" "$img13"   sys_f.UBI  SYSTEM.UBI
rm -rf rt_r3 rt_f
fakeroot -s fk_audit.state -- ubireader_extract_files -k sys_r2.UBI -o rt_r3 >/dev/null 2>&1
fakeroot -s fk_audit_f.state -- ubireader_extract_files -k sys_f.UBI -o rt_f >/dev/null 2>&1
delta=$(fakeroot -i fk_audit.state -- diff -rq rt_r3 rt_f 2>/dev/null | sed 's|rt_r3/||;s|rt_f/||' | sort)
# the .so's hardlink pair (usr/lib + usr/lib32) extracts as TWO members, so
# the CHANGED content delta is 7 lines for the 6 logical changed files, and
# 206r3's §29.12 adds exactly ONE new file (S38_00_dpsmod_reset, reported by
# diff as an "Only in rt_r3" line, not a "Files" line)
n=$(printf '%s\n' "$delta" | grep -c '^Files ')
nnew=$(printf '%s\n' "$delta" | grep -c '^Only in ')   # the sed above already stripped the rt_r3/ prefix
if [ "$n" -eq 10 ] && [ "$nnew" -eq 1 ]; then ok "the cumulative delta vs the shipped 205 is exactly the 9 campaign files (10 members: the .so hardlink pair counts twice) + the new S38"; else fail "the delta is $n changed / $nnew new (want 10 / 1)"; printf '%s\n' "$delta"; fi
printf '%s\n' "$delta" | grep -q "usr/bin/scrobbled"    && ok "  . scrobbled in the delta"    || fail "scrobbled missing from the delta"
printf '%s\n' "$delta" | grep -q "usr/lib/libdpsmod.so" && ok "  . libdpsmod.so in the delta" || fail "libdpsmod.so missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S92_00_dpsmod" && ok "  . S92 in the delta"       || fail "S92 missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S93_scrobbled"  && ok "  . S93 in the delta"       || fail "S93 missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S89adb"  && ok "  . S89adb in the delta (the shellcheck round)"  || fail "S89adb missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S95_dpsmark" && ok "  . S95 in the delta (the shellcheck round)" || fail "S95 missing from the delta"
printf '%s\n' "$delta" | grep -q "^Only in etc/init.d: S38_00_dpsmod_reset$" && ok "  . S38 is the one NEW file in the delta (§29.12: the factory-reset wipe)" || { fail "S38 missing from the delta"; printf '%s\n' "$delta" | grep '^Only in'; }
for f in sbin/adbserver.sh usr/bin/hiby_player.sh usr/share/dpsmod/keymap-example.txt; do
    printf '%s\n' "$delta" | grep -q "$f" && ok "  . $f in the delta (the 206-campaign's tracked overlay version)" || fail "$f missing from the delta"
done
check_eq "the shipped .so md5 (the ledger)" \
    "$(md5sum rt_r3/usr/lib/libdpsmod.so | cut -d' ' -f1)" "$EXPECT_SO_MD5"
check_eq "the shipped scrobbled md5 (the ledger)" \
    "$(md5sum rt_r3/usr/bin/scrobbled | cut -d' ' -f1)" "$EXPECT_SCROB_MD5"
i1=$(stat -c %i rt_r3/usr/lib/libdpsmod.so 2>/dev/null)
i2=$(stat -c %i rt_r3/usr/lib32/libdpsmod.so 2>/dev/null)
if [ "$i1" = "$i2" ] && [ -n "$i1" ]; then
    ok "usr/lib + usr/lib32 are one hardlink pair (inode $i1)"
else
    # ubireader may materialize hardlinks as content copies - content equality is the floor
    if cmp -s rt_r3/usr/lib/libdpsmod.so rt_r3/usr/lib32/libdpsmod.so; then
        ok "usr/lib + usr/lib32 carry identical content (hardlink pair in the image)"
    else
        fail "usr/lib and usr/lib32 differ"
    fi
fi
m=$(fakeroot -i fk_audit.state -- stat -c %a rt_f/etc/init.d/rcS)
m2=$(fakeroot -i fk_audit.state -- stat -c %a rt_r3/etc/init.d/rcS)
check_eq "rcS mode preserved through the rebuild (the fakeroot trap)" "$m2" "$m"
check_eq "rcS mode is 775" "$m2" "775"
o=$(fakeroot -i fk_audit.state -- stat -c %U rt_r3/bin/busybox)
check_eq "busybox owner root (under the fakeroot view)" "$o" "root"
for s in S92_00_dpsmod S93_scrobbled; do
    dash -n "rt_r3/etc/init.d/$s" && ok "dash -n the shipped $s" || fail "shipped $s does not parse"
done

# ---- D. shipped binary content -------------------------------------------
printf 'D. the shipped binaries\n'
if strings rt_r3/usr/bin/scrobbled | grep -qE "settime|clock_ok|/dev/rtc|noscrobble"; then
    fail "scrobbled still carries 1.3-era clock machinery strings"
else
    ok "scrobbled: no settime/clock_ok//dev/rtc/noscrobble strings"
fi
grep -q "alive after start" rt_r3/etc/init.d/S93_scrobbled \
    && ok "S93: the post-start liveness line" || fail "S93: the liveness line missing"
check_eq "S92: VER=55" "$(sed -n 's/^VER=//p' rt_r3/etc/init.d/S92_00_dpsmod)" "55"
# 206r3 (§29.12): the S38 factory-reset wipe - present, executable, and
# wired to the vendor recovery_all flag
if [ -x rt_r3/etc/init.d/S38_00_dpsmod_reset ] \
    && grep -q 'recovery_all' rt_r3/etc/init.d/S38_00_dpsmod_reset \
    && grep -q 'rm -rf "$M"' rt_r3/etc/init.d/S38_00_dpsmod_reset; then
    ok "S38: the factory-reset wipe script (flag-gated, wipes the state dir)"
else
    fail "S38: the factory-reset wipe script missing or malformed"
fi
if strings rt_r3/usr/lib/libdpsmod.so | grep -q "libdpsmod build 206r4"; then
    ok "the .so carries the 206r4 script header"
else
    fail "the .so's 206r4 script header string missing"
fi
if strings rt_r3/usr/lib/libdpsmod.so | grep -q '3%d 0x%02X'; then
    fail "the .so carries the §29.10 buggy data-byte format (regs 31-34!)"
else
    ok "the .so: no 3%d byte-emit format (the §29.10 fix)"
fi
if strings rt_r3/usr/lib/libdpsmod.so | grep -q '%d 0x%02X'; then
    ok "the .so: the fixed data-byte format (regs 33-36)"
else
    fail "the .so: the fixed data-byte format missing"
fi

# ---- E. patcher reproducibility ------------------------------------------
printf 'E. the kernel patcher\n'
python3 "$ISO" "$imgstock" stock_UIMAGE.BIN UIMAGE.BIN
python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" stock_UIMAGE.BIN rep_13_UIMAGE.BIN >/dev/null 2>&1
dd if=rep_13_UIMAGE.BIN bs=64 skip=1 2>/dev/null | gunzip -c > rep_13.vmlinux
dd if=r3_13_UIMAGE.BIN    bs=64 skip=1 2>/dev/null | gunzip -c > r2_13.vmlinux
cmp -s rep_13.vmlinux r2_13.vmlinux && ok "patch_kernel_v13.py(stock V1.3) reproduces the shipped 13-kernel byte-for-byte" \
                                       || fail "the 13-kernel does not reproduce from stock"
if python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" r3_13_UIMAGE.BIN /dev/null >/dev/null 2>&1; then
    fail "the patcher accepted an already-patched kernel (anchor guard broken)"
else
    ok "the patcher refuses an already-patched kernel (anchor guard)"
fi

# ---- E2. the C1 builder reproduces the shipped 11-kernel -----------------
# build_c1_upt.py -> build_c1s_upt.py (moved to the tracked build tree):
# the V1.1 clock-architecture transplant + the 45-word settings table,
# kernel-only (no ISO writes, no rootfs input).  Every word is
# verify-then-write and the builder self-audits 0 stray byte diffs
# outside its declared spans, so the md5 compare below is the byte gate.
printf 'E2. the C1 (11-kernel) builder\n'
if python3 "$ROOT/dps-l2/mod/build_c1s_upt.py" --kernel-only "$WORK/rep_11_UIMAGE.BIN" > "$WORK/e2_c1s.log" 2>&1; then
    check_eq "build_c1s_upt.py --kernel-only(stock 204/V1.1/V1.3) reproduces the shipped 11-kernel (md5)" \
        "$(md5sum "$WORK/rep_11_UIMAGE.BIN" | cut -d' ' -f1)" "$EXPECT_UIMAGE_11"
else
    fail "the C1 kernel-only build failed (see $WORK/e2_c1s.log)"
fi

# ---- F. the kernel FIR tables vs the embedded tables ----------------------
printf 'F. the FIR tables (stock + patched kernels vs the .so source)\n'
dd if=stock_UIMAGE.BIN bs=64 skip=1 2>/dev/null | gunzip -c > stock.vmlinux
python3 - "$ROOT" "$WORK" <<'EOF'
import re, struct, sys
root, work = sys.argv[1], sys.argv[2]
src = open(f"{root}/dps-l2/mod/libdpsmod/libdpsmod_trace.c").read()
def c_arr(name):
    m = re.search(rf"static const unsigned int {name}\[(?:128|16)\] = \{{(.*?)\}};", src, re.S)
    return [int(w, 16) for w in re.findall(r"0x([0-9A-Fa-f]{8})", m.group(1))]
def words(path, off, n):
    b = open(path, "rb").read()
    return [struct.unpack_from("<I", b, off + 4 * i)[0] for i in range(n)]
fails = 0
def ok(m): print(f"  ok   {m}")
def fail(m):
    global fails; fails += 1; print(f"FAIL   {m}")
TAB1 = 0x8041d5a4 - 0x80010000
TAB2 = 0x8041d7b8 - 0x80010000
# the stock kernel's stage-1 idx 24..31 == the hiby_ref words (the .so embeds
# the stock V1.3 pulse); the stock stage-2 == the vendor image
stock24 = words(f"{work}/stock.vmlinux", TAB1 + 24 * 4, 8)
ref = c_arr("fir_hiby_ref")[24:32]
if stock24 == ref:
    ok("stock V1.3 stage-1[24..31] == the .so's fir_hiby_ref words")
else:
    fail(f"stock stage-1 mismatch: {[hex(w) for w in stock24]}")
s2 = words(f"{work}/stock.vmlinux", TAB2, 16)
if s2 == c_arr("fir_stage2"):
    ok("stock V1.3 stage-2 == the .so's fir_stage2 image (0x77CA8D00 at 12/13)")
else:
    fail("stock stage-2 mismatch")
# the PATCHED kernel's stage-1 == the NOS pulse (the kernel-NOS route)
p24 = words(f"{work}/r2_13.vmlinux", TAB1, 128)
if p24 == c_arr("fir_nos_pulse"):
    ok("the patched kernel's stage-1 table == fir_nos_pulse (the kernel-NOS route)")
else:
    fail("the patched kernel's stage-1 table is not the NOS pulse")
s2p = words(f"{work}/r2_13.vmlinux", TAB2, 16)
if s2p == c_arr("fir_stage2"):
    ok("the patched kernel's stage-2 == the vendor image (unpatched, as designed)")
else:
    fail("the patched kernel's stage-2 mismatch")
sys.exit(1 if fails else 0)
EOF
[ $? -eq 0 ] || FAILS=$((FAILS + 1))

# ---- G. from-source rebuild (--rebuild only) ------------------------------
if [ "$REBUILD" -eq 1 ]; then
printf 'G. from-source rebuild (zig + mkfs.ubifs: nix develop .#fwbuild)\n'
if ! command -v zig >/dev/null 2>&1 || ! command -v mkfs.ubifs >/dev/null 2>&1; then
    fail "G skipped: zig/mkfs.ubifs missing - run under 'nix develop .#fwbuild'"
else
    # G1. the .so from tracked source, the production command (report 2245)
    zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -shared -fPIC -s \
        "$ROOT/dps-l2/mod/libdpsmod/libdpsmod_trace.c" -o "$WORK/rb_libdpsmod.so" 2>/dev/null
    check_eq "libdpsmod.so rebuilt from source == the ledger" \
        "$(md5sum "$WORK/rb_libdpsmod.so" 2>/dev/null | cut -d' ' -f1)" "$EXPECT_SO_MD5"
    # G2. scrobbled from tracked source (scrobbler/build.sh's command)
    ( cd "$ROOT/dps-l2/mod/scrobbler" && \
      zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -s \
          scrobbled.c minisql.c tags.c -o "$WORK/rb_scrobbled" ) 2>/dev/null
    check_eq "scrobbled rebuilt from source == the ledger" \
        "$(md5sum "$WORK/rb_scrobbled" 2>/dev/null | cut -d' ' -f1)" "$EXPECT_SCROB_MD5"
    # G3. the rootfs: clone this audit's own 205 extraction (rt_f = the
    #     campaign lineage base), apply the FULL 206-campaign delta - every
    #     file from tracked overlay/build sources - and mkfs under the same
    #     fakeroot state.  (The superseded 206/206r2 images were untracked at
    #     the owner's call, §29.12; the 205 pair is the delta base.)
    rm -rf rt_rb
    cp -a rt_f rt_rb
    fakeroot -i fk_audit_f.state -s fk_rb.state -- bash -e -c "
        cat '$WORK/rb_libdpsmod.so' > rt_rb/usr/lib/libdpsmod.so
        cat '$WORK/rb_libdpsmod.so' > rt_rb/usr/lib32/libdpsmod.so
        install -m 0755 -o root -g root '$WORK/rb_scrobbled' rt_rb/usr/bin/scrobbled
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/etc/init.d/S92_00_dpsmod' > rt_rb/etc/init.d/S92_00_dpsmod
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/etc/init.d/S93_scrobbled' > rt_rb/etc/init.d/S93_scrobbled
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/etc/init.d/S89adb' > rt_rb/etc/init.d/S89adb
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/etc/init.d/S95_dpsmark' > rt_rb/etc/init.d/S95_dpsmark
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/etc/init.d/S38_00_dpsmod_reset' > rt_rb/etc/init.d/S38_00_dpsmod_reset
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/sbin/adbserver.sh' > rt_rb/sbin/adbserver.sh
        tr -d '\r' < '$ROOT/dps-l2/mod/overlay/usr/bin/hiby_player.sh' > rt_rb/usr/bin/hiby_player.sh
        cp '$ROOT/dps-l2/mod/overlay/usr/share/dpsmod/keymap-example.txt' rt_rb/usr/share/dpsmod/keymap-example.txt   # CRLF in the repo - copied raw (the shipped copy keeps CRs for Windows SD editing)
        chmod 0755 rt_rb/etc/init.d/S92_00_dpsmod rt_rb/etc/init.d/S93_scrobbled rt_rb/etc/init.d/S89adb rt_rb/etc/init.d/S95_dpsmark rt_rb/etc/init.d/S38_00_dpsmod_reset rt_rb/sbin/adbserver.sh rt_rb/usr/bin/hiby_player.sh
    " 2>/dev/null
    MAXLEB=1024 fakeroot -i fk_rb.state -- bash "$ROOT/dps-l2/mod/build_ubifs.sh" rt_rb "$WORK/rb_SYSTEM.UBI" >/dev/null 2>&1
    if [ -s "$WORK/rb_SYSTEM.UBI" ]; then
        ok "the rootfs rebuilt from source ($(stat -c %s "$WORK/rb_SYSTEM.UBI") B)"
    else
        fail "the rootfs rebuild produced no image"
    fi
    # G4. tree compare: the rebuilt rootfs vs the shipped 206r4 extraction.
    #     NOTE: bytes are NOT compared - mkfs.ubifs embeds a build-time-derived
    #     superblock sequence number (SB/LPT drift between identical-input
    #     builds); the tree is the gate.
    rm -rf rt_rbx
    fakeroot -s fk_rbx.state -- ubireader_extract_files -k "$WORK/rb_SYSTEM.UBI" -o rt_rbx >/dev/null 2>&1
    if diff -rq --no-dereference rt_rbx rt_r3 >"$WORK/rb_tree.diff" 2>&1; then
        ok "the rebuilt rootfs tree == the shipped 206r4 tree (content)"
    else
        fail "the rebuilt tree differs from the shipped one:"; head -5 "$WORK/rb_tree.diff"
    fi
    fakeroot -i fk_rbx.state -- find rt_rbx -printf '%p %m %U %G\n' | sed 's|^rt_rbx||' | sort > "$WORK/rb.listing"
    fakeroot -i fk_audit.state -- find rt_r3  -printf '%p %m %U %G\n' | sed 's|^rt_r3||'  | sort > "$WORK/r2.listing"
    if diff -q "$WORK/rb.listing" "$WORK/r2.listing" >/dev/null; then
        ok "modes and owners preserved through the rebuild (the fakeroot trap)"
    else
        fail "mode/owner listing differs:"; diff "$WORK/rb.listing" "$WORK/r2.listing" | head -5
    fi
fi
fi

# ---- the verdict ----------------------------------------------------------
if [ "$FAILS" -eq 0 ]; then
    echo "ALL FIRMWARE AUDIT CHECKS PASSED"
    exit 0
fi
echo "== $FAILS FIRMWARE AUDIT CHECK(S) FAILED =="
exit 1
