#!/bin/bash
# Firmware image audit (LOCAL, not a nix check): the nix flake sees only
# git-tracked files, and the firmware images are Git LFS pointers in the
# store view - so this runs where the smudged LFS content is: the devshell.
#
#   nix develop -c bash tests/firmware_audit.sh
#
# What it verifies on the built 207 pair (the pair flip), its kept 206r4
# base (the pre-refactor record) and the 205 lineage base:
#   A. ISO integrity: every UPDATE.TXT md5= line matches the actual member
#   B. the kernel pair is byte-identical to the device-proven kernels and
#      to the 206r4 pair (kernels never change at the flip)
#   C. the 207 rootfs delta vs the 206r4 base is EXACTLY the flip's 13
#      members (the armed .so hardlink pair, the §7.2/§7.4 scrobbled, the
#      NEW keymapd, S92 VER 56 + the §8.1 script set S93/S95/S89adb/
#      adbserver/hiby_player.sh + the NEW usr/lib/dpsmod.sh they source,
#      the two fixed-font scale bars), with modes/ownership intact (the
#      fakeroot trap) and dash -n clean.  The §8.1 set is BOOT-CRITICAL:
#      the shipped S92 sources /usr/lib/dpsmod.sh unguarded, and dash
#      EXITS a script whose `.` cannot open - the pair must never roll
#      without the library (a staged S92 without it aborts at boot)
#   C2. the kept 206r4 record's own delta vs the 205 lineage base is
#      exactly the 206-campaign files (unchanged by the flip)
#   D. shipped binary content: no removed scrobbler strings, the version
#      markers (S92 VER 56, the .so build-207 script header), the .so's
#      fixed FIR byte-register emit
#   E. patcher reproducibility: patch_kernel_v13.py on the stock V1.3
#      UIMAGE reproduces the shipped 13-kernel BYTE-FOR-BYTE, and refuses
#      an already-patched kernel (anchor guard)
#   E2. the C1 builder (build_c1_upt.py -> build_c1s_upt.py, now tracked in
#      dps-l2/mod/) reproduces the shipped 11-kernel byte-for-byte in
#      kernel-only mode (no ISO/rootfs inputs; every word verify-then-write)
#   F. the stock V1.3 kernel's own FIR tables match the tables embedded
#      in the .so source (fir_tables.inc + libdpsmod_trace.c: hiby_ref
#      + the vendor stage-2 image), and
#      the patched kernel's table is the NOS pulse (the kernel-NOS route)
#   H. the player profile (player_profile.h): the exact ELF
#      size + the fingerprint sentinel words + EVERY patch-table anchor
#      word in the TU, validated against the real hiby_player extracted
#      from the shipped rootfs (the wall's checks.player-profile holds
#      the source half: consumed, not re-defined, default-armed)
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

# the ledger (the 207 pair flip, 2026-12-23) - a rebuild changes these,
# and the update is a conscious edit here plus the report's §30.2 ledger
# (the retired 206r4 pins stay below as the kept-record column).
EXPECT_SO_MD5=ba3cab8e24b31be81138e9a44d7b4b3e  # libdpsmod VER 56 (the flip: the armed seams + the §34.6 fixes + the rails-down pick park, report §35.2)
EXPECT_SO_MD5_206R4=c8b81b19fbfc112c1ca9efffed3a6ffb  # the kept pre-refactor record (206r4, VER 54)
EXPECT_SCROB_MD5=f292754a17dc59f293dd3c3c4f10653e    # scrobbled 1.7 (207 §7.2/§7.4 + the probe-deadline clear, the flush_one byte accounting)
EXPECT_SCROB_MD5_206R4=b359f8d98d063b254d90b2b4b9edba3c  # the kept record (§29.13: the STALL policy accepted as-is)
EXPECT_KEYMAPD_MD5=a3730c4d693370863983d24ffeabe9d7  # keymapd 1.0 (report §33.6 + the marker-ownership guard, the refused-file dedup)
EXPECT_PNG_IIR=28914efef47f654e4b54b43a54e56849        # §9.5/§33.6: the fixed-font iir bar (msyh.ttf, no silent fallback)
EXPECT_PNG_DPLL=94f77446565411d301d50f0412819298     # §9.5/§33.6: the fixed-font dpll bar
EXPECT_UIMAGE_13=80012db241480898974524bef4d71b83     # the device-proven 1.3-clock kernel (unchanged by the flip)
EXPECT_UIMAGE_11=032fdad108d622ffe736e6cd4323324d     # the device-proven C1 1.1-clock kernel (unchanged by the flip)
EXPECT_SYSTEM_207=805b2e6cc943cdecfd57b446cc04d10d     # the 207 rootfs (the armed build + the §8.1 script set + dpsmod.sh + the VER-56 park)
EXPECT_SYSTEM_R2=a9c76cbe2f294cc456ffa7bbe60de514     # the 206r4 rootfs (the flip's base, kept tracked as the pre-refactor record)

FAILS=0
ok()   { printf '  ok   %s\n' "$*"; }
fail() { FAILS=$((FAILS + 1)); printf 'FAIL   %s\n' "$*"; }
check_eq() { if [ "$2" = "$3" ]; then ok "$1"; else fail "$1 (got '$2', want '$3')"; fi; }

need() { command -v "$1" >/dev/null 2>&1 || { echo "missing tool: $1 (run in: nix develop -c)"; exit 2; }; }
need python3; need ubireader_extract_files; need fakeroot; need md5sum; need gunzip

img13_207="$FW/custom/update_13_207.upt"     # 207 (the pair flip): the current pair
img11_207="$FW/custom/update_11_207.upt"
img13r3="$FW/custom/update_13_206r4.upt"     # 206r4 (§29.13): the kept pre-refactor
img11r3="$FW/custom/update_11_206r4.upt"     # record (the flip's base pair)
img13="$FW/custom/update_13_205.upt"     # the 206 campaign's lineage base: the
img11="$FW/custom/update_11_205.upt"     # shipped 205 pair (the superseded
                                         # 206/206r2 images were untracked,
                                         # §29.12)
imgstock="$FW/L2-V1.3/update.upt"
for f in "$img13_207" "$img11_207" "$img13r3" "$img11r3" "$img13" "$img11" "$imgstock"; do
    [ -f "$f" ] || { echo "missing image: $f"; exit 2; }
done
mkdir -p "$WORK"
cd "$WORK"

# ---- A. ISO integrity: UPDATE.TXT md5= lines vs the actual members -------
printf 'A. ISO integrity\n'
for img in "$img13_207" "$img11_207"; do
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
check_eq "both 207 images carry the same SYSTEM.UBI" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_207.upt.txt)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_11_207.upt.txt)"
check_eq "the 207 rootfs md5 (the ledger)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_207.upt.txt)" "$EXPECT_SYSTEM_207"
# the kept 206r4 record is intact (the flip's base must never drift)
python3 "$ISO" "$img13r3" > members_update_13_206r4.upt.txt
check_eq "the kept 206r4 rootfs md5 (the record)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_206r4.upt.txt)" "$EXPECT_SYSTEM_R2"

# ---- B. the kernel pair: byte-identical to the device-proven kernels ----
printf 'B. the kernel pair\n'
python3 "$ISO" "$img13_207" r3_13_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img11_207" r3_11_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img13r3"   r4_13_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img11r3"   r4_11_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img13"     f13_UIMAGE.BIN  UIMAGE.BIN
python3 "$ISO" "$img11"     f11_UIMAGE.BIN  UIMAGE.BIN
check_eq "13-kernel == the device-proven pair (md5)" "$(md5sum r3_13_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_UIMAGE_13"
check_eq "11-kernel == the device-proven pair (md5)" "$(md5sum r3_11_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_UIMAGE_11"
cmp -s r3_13_UIMAGE.BIN r4_13_UIMAGE.BIN && ok "the 13 UIMAGE is byte-identical to the 206r4 pair's (kernels never change at the flip)" \
                                            || fail "the 13 UIMAGE differs from the 206r4 pair's"
cmp -s r3_11_UIMAGE.BIN r4_11_UIMAGE.BIN && ok "the 11 UIMAGE is byte-identical to the 206r4 pair's" \
                                            || fail "the 11 UIMAGE differs from the 206r4 pair's"
cmp -s r4_13_UIMAGE.BIN f13_UIMAGE.BIN && ok "the 206r4 13 UIMAGE still matches the flashed 206 one (the record)" \
                                          || fail "the 206r4 13 UIMAGE differs from the flashed 206 one"
cmp -s r4_11_UIMAGE.BIN f11_UIMAGE.BIN && ok "the 206r4 11 UIMAGE still matches the flashed 206 one (the record)" \
                                          || fail "the 206r4 11 UIMAGE differs from the flashed 206 one"

# ---- C. the 207 rootfs delta vs the kept 206r4 base (THE FLIP GATE) ------
printf 'C. the 207 rootfs delta vs 206r4 (ubireader under fakeroot, modes kept)\n'
python3 "$ISO" "$img13_207" sys_207.UBI SYSTEM.UBI
python3 "$ISO" "$img13r3"   sys_r2.UBI SYSTEM.UBI
rm -rf rt_207 rt_r3 rt_f
fakeroot -s fk_207.state -- ubireader_extract_files -k sys_207.UBI -o rt_207 >/dev/null 2>&1
fakeroot -s fk_audit.state -- ubireader_extract_files -k sys_r2.UBI -o rt_r3 >/dev/null 2>&1
delta=$(diff -rq rt_207 rt_r3 2>/dev/null | sed 's|rt_207/||;s|rt_r3/||' | sort)
# the flip delta: the armed .so's hardlink pair (usr/lib + usr/lib32
# extracts as TWO members - usr/lib32 is a SYMLINK to lib that
# ubireader flattens into a copy), the §7.2/§7.4 scrobbled, S92 VER 56,
# the §8.1 script set (S93/S95/S89adb/adbserver.sh/hiby_player.sh), and
# the two fixed-font scale bars = ELEVEN changed files; the NEW members
# are keymapd + dpsmod.sh (which extracts TWICE, like the .so pair) =
# THREE "Only in" lines
n=$(printf '%s\n' "$delta" | grep -c '^Files ')
nnew=$(printf '%s\n' "$delta" | grep -c '^Only in ')
if [ "$n" -eq 11 ] && [ "$nnew" -eq 3 ]; then ok "the flip delta vs 206r4 is exactly the 13 members (11 changed + keymapd + dpsmod.sh x2 new)"; else fail "the delta is $n changed / $nnew new (want 11 / 3)"; printf '%s\n' "$delta"; fi
printf '%s\n' "$delta" | grep -q "usr/bin/scrobbled"    && ok "  . the §7.2/§7.4 scrobbled in the delta" || fail "scrobbled missing from the delta"
printf '%s\n' "$delta" | grep -q "usr/lib/libdpsmod.so" && ok "  . the armed libdpsmod.so in the delta"   || fail "libdpsmod.so missing from the delta"
printf '%s\n' "$delta" | grep -q "usr/lib32/libdpsmod.so" && ok "  . the lib32 hardlink member in the delta" || fail "the lib32 .so member missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S92_00_dpsmod" && ok "  . S92 (VER 56 + the daemon start) in the delta" || fail "S92 missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S93_scrobbled" && ok "  . S93 (the §7.5 lifecycle + the shared library) in the delta" || fail "S93 missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S95_dpsmark" && ok "  . S95 (the §8 mirror mount-predicate fix) in the delta" || fail "S95 missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S89adb" && ok "  . S89adb (the §8.1 wiring) in the delta" || fail "S89adb missing from the delta"
printf '%s\n' "$delta" | grep -q "sbin/adbserver.sh" && ok "  . adbserver.sh (the §8.1 wiring) in the delta" || fail "adbserver.sh missing from the delta"
printf '%s\n' "$delta" | grep -q "usr/bin/hiby_player.sh" && ok "  . hiby_player.sh (the §8.1 wiring) in the delta" || fail "hiby_player.sh missing from the delta"
printf '%s\n' "$delta" | grep -q "^Only in usr/lib: dpsmod.sh$" && ok "  . dpsmod.sh is a NEW member (§8.1, the shared shell library)" || { fail "dpsmod.sh missing from the delta"; printf '%s\n' "$delta" | grep '^Only in'; }
printf '%s\n' "$delta" | grep -q "^Only in usr/lib32: dpsmod.sh$" && ok "  . the lib32 symlink view of dpsmod.sh (the extraction's copy - same file as usr/lib)" || { fail "the lib32 dpsmod.sh view missing from the delta"; printf '%s\n' "$delta" | grep '^Only in'; }
printf '%s\n' "$delta" | grep -q "adjust/iir_scale.png"  && ok "  . the fixed-font iir bar in the delta"  || fail "the iir bar missing from the delta"
printf '%s\n' "$delta" | grep -q "adjust/dpll_scale.png" && ok "  . the fixed-font dpll bar in the delta" || fail "the dpll bar missing from the delta"
printf '%s\n' "$delta" | grep -q "^Only in usr/bin: keymapd$" && ok "  . keymapd is a NEW member (report §33.6)" || { fail "keymapd missing from the delta"; printf '%s\n' "$delta" | grep '^Only in'; }
# the boot-critical pairing: the shipped S92 sources /usr/lib/dpsmod.sh
# unguarded, and dash EXITS a script whose `.` cannot open - the library
# MUST be in the same image (the builder/audit consistency rule)
if grep -qF '. /usr/lib/dpsmod.sh' rt_207/etc/init.d/S92_00_dpsmod && [ -f rt_207/usr/lib/dpsmod.sh ]; then
    ok "S92's unguarded '. /usr/lib/dpsmod.sh' has its target in the image"
else
    fail "S92 sources /usr/lib/dpsmod.sh but the image lacks the file (S92 aborts at boot)"
fi
check_eq "the shipped .so md5 (the ledger, the armed build)" \
    "$(md5sum rt_207/usr/lib/libdpsmod.so | cut -d' ' -f1)" "$EXPECT_SO_MD5"
check_eq "the base's .so md5 (the kept 206r4 record)" \
    "$(md5sum rt_r3/usr/lib/libdpsmod.so | cut -d' ' -f1)" "$EXPECT_SO_MD5_206R4"
check_eq "the shipped scrobbled md5 (the ledger)" \
    "$(md5sum rt_207/usr/bin/scrobbled | cut -d' ' -f1)" "$EXPECT_SCROB_MD5"
check_eq "the base's scrobbled md5 (the kept record)" \
    "$(md5sum rt_r3/usr/bin/scrobbled | cut -d' ' -f1)" "$EXPECT_SCROB_MD5_206R4"
check_eq "the shipped keymapd md5 (the ledger)" \
    "$(md5sum rt_207/usr/bin/keymapd | cut -d' ' -f1)" "$EXPECT_KEYMAPD_MD5"
check_eq "the iir bar md5 (the §33.6 fixed-font regeneration)" \
    "$(md5sum rt_207/usr/resource/litegui/theme1/adjust/iir_scale.png | cut -d' ' -f1)" "$EXPECT_PNG_IIR"
check_eq "the dpll bar md5 (the §33.6 fixed-font regeneration)" \
    "$(md5sum rt_207/usr/resource/litegui/theme1/adjust/dpll_scale.png | cut -d' ' -f1)" "$EXPECT_PNG_DPLL"
i1=$(stat -c %i rt_207/usr/lib/libdpsmod.so 2>/dev/null)
i2=$(stat -c %i rt_207/usr/lib32/libdpsmod.so 2>/dev/null)
if [ "$i1" = "$i2" ] && [ -n "$i1" ]; then
    ok "usr/lib + usr/lib32 are one hardlink pair (inode $i1)"
else
    # ubireader may materialize hardlinks as content copies - content equality is the floor
    if cmp -s rt_207/usr/lib/libdpsmod.so rt_207/usr/lib32/libdpsmod.so; then
        ok "usr/lib + usr/lib32 carry identical content (hardlink pair in the image)"
    else
        fail "usr/lib and usr/lib32 differ"
    fi
fi
km=$(fakeroot -i fk_207.state -- stat -c "%a %U" rt_207/usr/bin/keymapd)
check_eq "keymapd is 755 root-owned (the daemon start line's -x depends on it)" "$km" "755 root"
m=$(fakeroot -i fk_audit.state -- stat -c %a rt_r3/etc/init.d/rcS)
m2=$(fakeroot -i fk_207.state -- stat -c %a rt_207/etc/init.d/rcS)
check_eq "rcS mode preserved through the rebuild (the fakeroot trap)" "$m2" "$m"
check_eq "rcS mode is 775" "$m2" "775"
o=$(fakeroot -i fk_207.state -- stat -c %U rt_207/bin/busybox)
check_eq "busybox owner root (under the fakeroot view)" "$o" "root"
for s in S92_00_dpsmod S93_scrobbled S95_dpsmark S89adb; do
    dash -n "rt_207/etc/init.d/$s" && ok "dash -n the shipped $s" || fail "shipped $s does not parse"
done
for s in sbin/adbserver.sh usr/bin/hiby_player.sh usr/lib/dpsmod.sh; do
    dash -n "rt_207/$s" && ok "dash -n the shipped $s" || fail "shipped $s does not parse"
done

# ---- C2. the kept 206r4 record's own delta vs the 205 lineage base ------
# unchanged by the flip: exactly the 206-campaign files + the S38 reset
printf 'C2. the kept 206r4 delta vs 205 (the campaign record)\n'
python3 "$ISO" "$img13" sys_f.UBI SYSTEM.UBI
fakeroot -s fk_audit_f.state -- ubireader_extract_files -k sys_f.UBI -o rt_f >/dev/null 2>&1
delta=$(fakeroot -i fk_audit.state -- diff -rq rt_r3 rt_f 2>/dev/null | sed 's|rt_r3/||;s|rt_f/||' | sort)
n=$(printf '%s\n' "$delta" | grep -c '^Files ')
nnew=$(printf '%s\n' "$delta" | grep -c '^Only in ')   # the sed above already stripped the rt_r3/ prefix
if [ "$n" -eq 10 ] && [ "$nnew" -eq 1 ]; then ok "the cumulative delta vs the shipped 205 is exactly the 9 campaign files (10 members: the .so hardlink pair counts twice) + the new S38"; else fail "the delta is $n changed / $nnew new (want 10 / 1)"; printf '%s\n' "$delta"; fi
printf '%s\n' "$delta" | grep -q "usr/bin/scrobbled"    && ok "  . scrobbled in the campaign delta"    || fail "scrobbled missing from the campaign delta"
printf '%s\n' "$delta" | grep -q "usr/lib/libdpsmod.so" && ok "  . libdpsmod.so in the campaign delta" || fail "libdpsmod.so missing from the campaign delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S92_00_dpsmod" && ok "  . S92 in the campaign delta"       || fail "S92 missing from the campaign delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S93_scrobbled"  && ok "  . S93 in the campaign delta"       || fail "S93 missing from the campaign delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S89adb"  && ok "  . S89adb in the campaign delta (the shellcheck round)"  || fail "S89adb missing from the campaign delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S95_dpsmark" && ok "  . S95 in the campaign delta (the shellcheck round)" || fail "S95 missing from the campaign delta"
printf '%s\n' "$delta" | grep -q "^Only in etc/init.d: S38_00_dpsmod_reset$" && ok "  . S38 is the one NEW file in the campaign delta (§29.12: the factory-reset wipe)" || { fail "S38 missing from the campaign delta"; printf '%s\n' "$delta" | grep '^Only in'; }
for f in sbin/adbserver.sh usr/bin/hiby_player.sh usr/share/dpsmod/keymap-example.txt; do
    printf '%s\n' "$delta" | grep -q "$f" && ok "  . $f in the campaign delta (the 206-campaign's tracked overlay version)" || fail "$f missing from the campaign delta"
done

# ---- D. shipped binary content -------------------------------------------
printf 'D. the shipped binaries\n'
if strings rt_207/usr/bin/scrobbled | grep -qE "settime|clock_ok|/dev/rtc|noscrobble"; then
    fail "scrobbled still carries 1.3-era clock machinery strings"
else
    ok "scrobbled: no settime/clock_ok//dev/rtc/noscrobble strings"
fi
grep -q "alive after start" rt_207/etc/init.d/S93_scrobbled \
    && ok "S93: the post-start liveness line" || fail "S93: the liveness line missing"
check_eq "S92: VER=56" "$(sed -n 's/^VER=//p' rt_207/etc/init.d/S92_00_dpsmod)" "56"
grep -q 'keymapd started (pid' rt_207/etc/init.d/S92_00_dpsmod \
    && grep -q 'nomapd' rt_207/etc/init.d/S92_00_dpsmod \
    && ok "S92: the keymapd start line + the nomapd opt-out" || fail "S92: the keymapd start block missing"
# 206r3 (§29.12): the S38 factory-reset wipe - present, executable, and
# wired to the vendor recovery_all flag
if [ -x rt_207/etc/init.d/S38_00_dpsmod_reset ] \
    && grep -q 'recovery_all' rt_207/etc/init.d/S38_00_dpsmod_reset \
    && grep -q 'rm -rf "$M"' rt_207/etc/init.d/S38_00_dpsmod_reset; then
    ok "S38: the factory-reset wipe script (flag-gated, wipes the state dir)"
else
    fail "S38: the factory-reset wipe script missing or malformed"
fi
if strings rt_207/usr/lib/libdpsmod.so | grep -q "libdpsmod build 207"; then
    ok "the .so carries the 207 script header"
else
    fail "the .so's 207 script header string missing"
fi
if strings -e l rt_207/usr/lib/libdpsmod.so | grep -qF '2.1.0'; then
    ok "the .so carries the 2.1.0 About/UI string (the UTF-16 DPSMOD_UI_TEXT)"
else
    fail "the .so's 2.1.0 About/UI string missing"
fi
# 207 (report §33.6): the daemon's content markers - the virtual device name
# and the daemon's own log line format
if strings rt_207/usr/bin/keymapd | grep -q "gpio-keys" \
    && strings rt_207/usr/bin/keymapd | grep -q "/dev/uinput"; then
    ok "keymapd: the uinput pipeline strings (the virtual gpio-keys device)"
else
    fail "keymapd: the uinput pipeline strings missing"
fi
if strings rt_207/usr/lib/libdpsmod.so | grep -q '3%d 0x%02X'; then
    fail "the .so carries the §29.10 buggy data-byte format (regs 31-34!)"
else
    ok "the .so: no 3%d byte-emit format (the §29.10 fix)"
fi
if strings rt_207/usr/lib/libdpsmod.so | grep -q '%d 0x%02X'; then
    ok "the .so: the fixed data-byte format (regs 33-36)"
else
    fail "the .so: the fixed data-byte format missing"
fi

# ---- E. patcher reproducibility ------------------------------------------
printf 'E. the kernel patcher\n'
python3 "$ISO" "$imgstock" stock_UIMAGE.BIN UIMAGE.BIN
python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" stock_UIMAGE.BIN rep_13_UIMAGE.BIN \
        --manifest "$WORK/rep_13.json" >/dev/null 2>&1
dd if=rep_13_UIMAGE.BIN bs=64 skip=1 2>/dev/null | gunzip -c > rep_13.vmlinux
dd if=r3_13_UIMAGE.BIN    bs=64 skip=1 2>/dev/null | gunzip -c > r2_13.vmlinux
cmp -s rep_13.vmlinux r2_13.vmlinux && ok "patch_kernel_v13.py(stock V1.3) reproduces the shipped 13-kernel byte-for-byte" \
                                       || fail "the 13-kernel does not reproduce from stock"
# 207 (§10.1): the descriptor manifest - the patch's provenance record
python3 - "$WORK" <<'EOF'
import hashlib, json, sys
work = sys.argv[1]
m = json.load(open(f"{work}/rep_13.json"))
def ok(m_): print(f"  ok   {m_}")
def fail(m_): print(f"FAIL   {m_}")
want = ["IIR_47K", "SETTINGS_V1", "VOL_RAMP", "DSD_FMT", "FIX1",
        "MERGE13", "IIRAPPLY", "DPLL_GET", "NOS"]
if m["groups"]["enabled"] == want and \
   m["groups"]["disabled"] == ["FIR_KTXN", "HBC2500_PROOF"]:
    ok("the manifest: the shipped group set (all on, the prototype + probe groups off)")
else:
    fail(f"the manifest groups: {m['groups']}")
h = hashlib.sha256(open(f"{work}/r2_13.vmlinux", "rb").read()).hexdigest()
if m["patched_vmlinux_sha256"] == h:
    ok("the manifest's patched-vmlinux sha256 == the shipped kernel's")
else:
    fail("the manifest hash disagrees with the shipped kernel")
if m["data"] and m["data"][0]["vaddr"] == "0x8041d5a4" and len(m["data"][0]["sha256"]) == 64:
    ok("the manifest carries the NOS stage-1 table hash")
else:
    fail("the manifest's NOS data entry is missing")
EOF
if python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" r3_13_UIMAGE.BIN /dev/null >/dev/null 2>&1; then
    fail "the patcher accepted an already-patched kernel (anchor guard broken)"
else
    ok "the patcher refuses an already-patched kernel (anchor guard)"
fi

# ---- E3. the FIR_KTXN staging prototype (Phase 3 §5 step 2) --------------
# default_off: the shipped build above never carries it; --fir-ktxn emits
# the four loader repoints + the staged STOCK tables into the §27.3 gap.
python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" stock_UIMAGE.BIN ktxn_13_UIMAGE.BIN \
        --fir-ktxn --manifest "$WORK/ktxn_13.json" >/dev/null 2>&1
dd if=ktxn_13_UIMAGE.BIN bs=64 skip=1 2>/dev/null | gunzip -c > ktxn_13.vmlinux
python3 - "$WORK" <<'EOF'
import gzip, hashlib, json, struct, sys
work = sys.argv[1]
BASE = 0x80010000
def ok(m_): print(f"  ok   {m_}")
def fail(m_): print(f"FAIL   {m_}")
def rd(k, va): return struct.unpack_from('<I', k, va - BASE)[0]
m = json.load(open(f"{work}/ktxn_13.json"))
full = open(f"{work}/rep_13.vmlinux", "rb").read()
ktxn = open(f"{work}/ktxn_13.vmlinux", "rb").read()
raw = open(f"{work}/stock_UIMAGE.BIN", "rb").read()
size = struct.unpack('>I', raw[12:16])[0]
stock = gzip.decompress(raw[64:64 + size])
if m["fir_ktxn"]["abi"] == 1 and m["fir_ktxn"]["staging_vaddr"] == "0x80410274":
    ok("E3: the manifest carries FIR ABI 1 + the staging home")
else:
    fail("E3: the manifest FIR record is wrong")
if "FIR_KTXN" in m["groups"]["enabled"] and "NOS" in m["groups"]["enabled"]:
    ok("E3: --fir-ktxn composes onto the full shipped group set")
else:
    fail(f"E3: the group set: {m['groups']}")
s1s, s2s = 0x80410274, 0x80410474
if ktxn[s1s - BASE:s1s - BASE + 512] == stock[0x8041d5a4 - BASE:0x8041d5a4 - BASE + 512]:
    ok("E3: the staged stage-1 == the pristine stock table")
else:
    fail("E3: the staged stage-1 != the pristine stock table")
if ktxn[s2s - BASE:s2s - BASE + 64] == stock[0x8041d7b8 - BASE:0x8041d7b8 - BASE + 64]:
    ok("E3: the staged stage-2 == the pristine stock table")
else:
    fail("E3: the staged stage-2 != the pristine stock table")
def comp(lui_a, add_a):
    lo = rd(ktxn, add_a) & 0xFFFF
    return ((rd(ktxn, lui_a) & 0xFFFF) << 16) + (lo - 0x10000 if lo >= 0x8000 else lo)
if comp(0x8034bfe8, 0x8034bff4) == s1s and comp(0x8034c13c, 0x8034c148) == s2s:
    ok("E3: both loaders compose their staging homes")
else:
    fail("E3: a loader does not compose its staging home")
diff = {BASE + i for i in range(0, len(full), 4) if full[i:i + 4] != ktxn[i:i + 4]}
want = {0x8034bfe8, 0x8034bff4, 0x8034c13c, 0x8034c148}
for a in range(s1s, s1s + 512, 4):
    if rd(stock, 0x8041d5a4 + (a - s1s)) != 0:
        want.add(a)
for a in range(s2s, s2s + 64, 4):
    if rd(stock, 0x8041d7b8 + (a - s2s)) != 0:
        want.add(a)
# step 3 (§5): the six fence words + every emitted word in the three
# §27.3 gap spans (the stock image is zero there, so the emitted words
# ARE the diff)
s3 = m.get("step3", {})
spans = [(0x803e0430, 0x803e082c), (0x803e0dc8, 0x803e1130),
         (0x803ff934, 0x803ffd30)]
for lo, hi in spans:
    for a in range(lo, hi, 4):
        if rd(ktxn, a) != 0:
            want.add(a)
for v in s3.get("fences", {}).values():
    for a in ([v] if isinstance(v, str) else v):
        want.add(int(a, 16))
if diff == want:
    ok(f"E3: the diff = 4 repoints + {len(want) - 4 - len(s3.get('fences', {}).get('gate_calls', []))} step-3 words (all accounted)")
else:
    fail(f"E3: unexpected diff ({len(diff)} words vs {len(want)} expected)")
if m["fir_ktxn"]["stage1_sha256"] == hashlib.sha256(ktxn[s1s - BASE:s1s - BASE + 512]).hexdigest():
    ok("E3: the manifest stage-1 hash == the staged bytes")
else:
    fail("E3: the manifest stage-1 hash mismatch")
# the step-3 proofs against the REAL kernel: the fence words jump exactly
# where the manifest declares, the attr structs carry the handlers, the
# state block holds the pristine stock copies, the mutex image is valid
if s3:
    def jt(a):
        w = rd(ktxn, a)
        if (w >> 26) not in (2, 3):
            return None
        return ((a + 4) & 0xF0000000) | ((w & 0x3FFFFFF) << 2)
    f_ok = (jt(0x8034b51c) is not None and
            int(s3["code_aux_vaddr"], 16) <= jt(0x8034b51c) <
            int(s3["code_aux_vaddr"], 16) + 872 and
            jt(0x8034b78c) is not None and
            int(s3["code_aux_vaddr"], 16) <= jt(0x8034b78c) <
            int(s3["code_aux_vaddr"], 16) + 872 and
            jt(0x8034b784) == jt(0x8034b828) and
            int(s3["state_vaddr"], 16) <= jt(0x8034b784) <
            int(s3["state_vaddr"], 16) + 1020 and
            jt(0x8034b4d4) is not None and
            int(s3["code_aux_vaddr"], 16) <= jt(0x8034b4d4) <
            int(s3["code_aux_vaddr"], 16) + 872 and
            jt(0x8034bf8c) is not None and
            int(s3["code_aux_vaddr"], 16) <= jt(0x8034bf8c) <
            int(s3["code_aux_vaddr"], 16) + 872 and
            len({jt(int(a, 16)) for a in s3["fences"]["gate_calls"]}) == 1 and
            jt(0x8035531c) != jt(0x8034b784))
    ok("E3: the six fence words retarget into the declared gaps") if f_ok \
        else fail("E3: a fence word does not retarget as declared")
    st_ = int(s3["state_vaddr"], 16)
    if (rd(ktxn, st_ + 0x64) & 0xFFFF) == 0x80 and \
       rd(ktxn, st_ + 0x6c) == int(s3["fir_store_vaddr"], 16) and \
       (rd(ktxn, st_ + 0x74) & 0xFFFF) == 0x124 and \
       rd(ktxn, st_ + 0x78) == int(s3["fir_show_vaddr"], 16):
        ok("E3: the attr structs carry the handlers (the 16-B stock layout)")
    else:
        fail("E3: an attr struct is wrong")
    if ktxn[rd(ktxn, st_ + 0x60) - BASE:rd(ktxn, st_ + 0x60) - BASE + 10] == b'fir_apply\x00' and \
       ktxn[rd(ktxn, st_ + 0x70) - BASE:rd(ktxn, st_ + 0x70) - BASE + 11] == b'fir_status\x00':
        ok("E3: the sysfs names land in the state block")
    else:
        fail("E3: the attr names are wrong")
    if ktxn[st_ + 0x110 - BASE:st_ + 0x110 - BASE + 512] == stock[0x8041d5a4 - BASE:0x8041d5a4 - BASE + 512] and \
       ktxn[st_ + 0x310 - BASE:st_ + 0x310 - BASE + 64] == stock[0x8041d7b8 - BASE:0x8041d7b8 - BASE + 64]:
        ok("E3: the kernel's REVERT source == the pristine stock tables")
    else:
        fail("E3: the state-block stock copies are wrong")
    if rd(ktxn, st_) == 0 and rd(ktxn, st_ + 4) == 0 and \
       rd(ktxn, st_ + 8) == st_ + 8 and rd(ktxn, st_ + 12) == st_ + 8:
        ok("E3: the mutex image is a valid unlocked mutex")
    else:
        fail("E3: the mutex image is wrong")
else:
    fail("E3: the step-3 manifest record is missing")
EOF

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
# 207 (§10.2): the six stage-1 tables live in the GENERATED fir_tables.inc
# next to the TU (emit -> include); the TU keeps fir_stage2.  Parse both.
src = open(f"{root}/dps-l2/mod/libdpsmod/libdpsmod_trace.c").read()
src += open(f"{root}/dps-l2/mod/libdpsmod/fir_tables.inc").read()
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

# ---- H. the player profile vs the SHIPPED player binary -------------------
printf 'H. the player profile vs the shipped rootfs player\n'
# 207 Phase 6: the versioned profile (player_profile.h) and EVERY patch-table
# anchor word in the TU, validated against the real hiby_player extracted
# from the shipped 207 rootfs (section C's rt_207 - the flip never touches
# the player).  This is the fixture half of the profile contract; the source
# half (the header is consumed, no re-definitions, the fingerprint gate is
# default-armed since the flip) runs in the WALL (checks.player-profile) -
# together they prove the profile matches both the source that consumes it
# and the binary it pins.
if [ -f rt_207/usr/bin/hiby_player ]; then
    python3 "$HERE/player_profile_check.py" \
        --player rt_207/usr/bin/hiby_player \
        "$ROOT/dps-l2/mod/libdpsmod/libdpsmod_trace.c" \
        "$ROOT/dps-l2/mod/libdpsmod/player_profile.h"
    [ $? -eq 0 ] || FAILS=$((FAILS + 1))
else
    fail "H skipped: rt_207/usr/bin/hiby_player missing (section C extraction failed?)"
fi

# ---- G. from-source rebuild (--rebuild only) ------------------------------
if [ "$REBUILD" -eq 1 ]; then
printf 'G. from-source rebuild (zig + mkfs.ubifs: nix develop .#fwbuild)\n'
if ! command -v zig >/dev/null 2>&1 || ! command -v mkfs.ubifs >/dev/null 2>&1; then
    fail "G skipped: zig/mkfs.ubifs missing - run under 'nix develop .#fwbuild'"
else
    # G1-G3. the promoted tracked builder (dps-l2/mod/build_207.sh - the
    #     207 pair flip's from-source flow, report §34) is the SINGLE
    #     from-source flow: binaries with the production zig commands, the
    #     206r4-base extraction + the flip's 7-member delta + the fixed-font
    #     scale-bar regeneration, mkfs under fakeroot.  The audit consumes
    #     its outputs - there is one flow, gated here.
    if bash "$ROOT/dps-l2/mod/build_207.sh" "$WORK/built" >"$WORK/built.log" 2>&1; then
        ok "the tracked builder ran clean (dps-l2/mod/build_207.sh)"
    else
        fail "the tracked builder failed:"; sed -n '1,25p' "$WORK/built.log"
    fi
    check_eq "libdpsmod.so rebuilt by the tracked builder == the ledger" \
        "$(md5sum "$WORK/built/libdpsmod.so" 2>/dev/null | cut -d' ' -f1)" "$EXPECT_SO_MD5"
    check_eq "scrobbled rebuilt by the tracked builder == the ledger" \
        "$(md5sum "$WORK/built/scrobbled" 2>/dev/null | cut -d' ' -f1)" "$EXPECT_SCROB_MD5"
    check_eq "keymapd rebuilt by the tracked builder == the ledger" \
        "$(md5sum "$WORK/built/keymapd" 2>/dev/null | cut -d' ' -f1)" "$EXPECT_KEYMAPD_MD5"
    if [ -s "$WORK/built/SYSTEM.UBI" ]; then
        ok "the rootfs rebuilt from source ($(stat -c %s "$WORK/built/SYSTEM.UBI") B)"
    else
        fail "the rootfs rebuild produced no image"
    fi
    # G4. tree compare: the builder's SYSTEM.UBI vs the shipped 207 extraction.
    #     NOTE: bytes are NOT compared - mkfs.ubifs embeds a build-time-derived
    #     superblock sequence number (SB/LPT drift between identical-input
    #     builds); the tree is the gate.
    rm -rf rt_rbx
    fakeroot -s fk_rbx.state -- ubireader_extract_files -k "$WORK/built/SYSTEM.UBI" -o rt_rbx >/dev/null 2>&1
    if diff -rq --no-dereference rt_rbx rt_207 >"$WORK/rb_tree.diff" 2>&1; then
        ok "the rebuilt rootfs tree == the shipped 207 tree (content)"
    else
        fail "the rebuilt tree differs from the shipped one:"; head -5 "$WORK/rb_tree.diff"
    fi
    fakeroot -i fk_rbx.state -- find rt_rbx -printf '%p %m %U %G\n' | sed 's|^rt_rbx||' | sort > "$WORK/rb.listing"
    fakeroot -i fk_207.state -- find rt_207  -printf '%p %m %U %G\n' | sed 's|^rt_207||'  | sort > "$WORK/r2.listing"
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
