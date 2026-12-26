#!/bin/bash
# Firmware image audit (LOCAL, not a nix check): the nix flake sees only
# git-tracked files, and the firmware images are Git LFS pointers in the
# store view - so this runs where the smudged LFS content is: the devshell.
#
#   nix develop -c bash tests/firmware_audit.sh
#
# What it verifies on the built 208 pair (the FIR_KTXN roll, report §36),
# its kept 207 record (the validated rollback for the 208 session) and the
# kept 206r4/205 lineage bases:
#   A. ISO integrity: every UPDATE.TXT md5= line matches the actual member
#   B. the kernel pair: the 208 ktxn kernels match the ledger md5s, DIFFER
#      from the kept 206r4/207 records BY DESIGN (the roll surrenders the
#      byte-identical-kernel guarantee of the 205/206/207 pairs, §33.4),
#      and fit their base members' sector allocations; the kept 207 record
#      is still byte-identical to the 206r4 pair (kernels never moved
#      before the roll)
#   C. the 208 rootfs delta vs the 206r4 base is EXACTLY the flip's 13
#      members (the armed .so hardlink pair, the §7.2/§7.4 scrobbled, the
#      NEW keymapd, S92 VER 57 + the §8.1 script set S93/S95/S89adb/
#      adbserver/hiby_player.sh + the NEW usr/lib/dpsmod.sh they source,
#      the two fixed-font scale bars), with modes/ownership intact (the
#      fakeroot trap) and dash -n clean - AND the 208-vs-207 delta is S92
#      ALONE (the roll's one rootfs member: the VER bump is the on-device
#      marker + the one-time state reset).  The §8.1 set is BOOT-CRITICAL:
#      the shipped S92 sources /usr/lib/dpsmod.sh unguarded, and dash
#      EXITS a script whose `.` cannot open - the pair must never roll
#      without the library (a staged S92 without it aborts at boot)
#   C2. the kept 206r4 record's own delta vs the 205 lineage base is
#      exactly the 206-campaign files (unchanged by the flip and the roll)
#   D. shipped binary content: no removed scrobbler strings, the version
#      markers (S92 VER 57, the .so build-207 script header - the .so is
#      byte-identical to the 207 pair's), the .so's
#      fixed FIR byte-register emit
#   E. patcher reproducibility: patch_kernel_v13.py on the stock V1.3
#      UIMAGE reproduces the KEPT 207 record's 13-kernel BYTE-FOR-BYTE,
#      and refuses an already-patched kernel (anchor guard)
#   E3. --fir-ktxn (the 208 roll's 13-kernel): the staged tables, the
#      loader repoints, the step-3 sysfs ABI cave decoded against the
#      manifest, and the rebuilt DECOMPRESSED payload == the shipped
#      208 ktxn 13-kernel's (the uImage header ts is per-build - the
#      payload, not the file md5, is the reproducibility gate)
#   E2. the C1 builder (build_c1_upt.py -> build_c1s_upt.py, now tracked in
#      dps-l2/mod/) reproduces the pinned C1S 11-kernel byte-for-byte in
#      kernel-only mode (no ISO/rootfs inputs; every word verify-then-write)
#   E4. --fir-ktxn-c1 (the 208 roll's 11-kernel, report §36.2): the
#      md5-pinned C1S base + ONLY the FIR_KTXN group on a FRESH patch set
#      (the C1 lineage patched words the main flow's stock sanity anchors
#      pin - the main patcher refuses that kernel BY DESIGN); the rebuilt
#      payload == the shipped one, the staged tables == the C1 kernel's
#      OWN tables, the composition footprint is the anchored words + the
#      declared gaps and NOTHING else, and a non-pinned base is refused
#   F. the stock V1.3 kernel's own FIR tables match the tables embedded
#      in the .so source (fir_tables.inc + libdpsmod_trace.c: hiby_ref
#      + the vendor stage-2 image), and
#      the patched kernel's table is the NOS pulse (the kernel-NOS route),
#      with the shipped 208 ktxn kernel's live + staged tables the same
#   H. the player profile (player_profile.h): the exact ELF
#      size + the fingerprint sentinel words + EVERY patch-table anchor
#      word in the TU, validated against the real hiby_player extracted
#      from the shipped rootfs (the wall's checks.player-profile holds
#      the source half: consumed, not re-defined, default-armed)
#   G. (--rebuild only, needs zig + mkfs.ubifs: run under
#      `nix develop .#fwbuild -c bash tests/firmware_audit.sh --rebuild`)
#      from-source reproducibility: the .so and scrobbled rebuilt with the
#      production zig commands must equal the md5 ledger BYTE-FOR-BYTE,
#      the ktxn kernel payloads must equal the shipped ones, and the full
#      rootfs rebuilt from the kept 206r4 extraction + the rebuilt
#      binaries must be TREE-IDENTICAL to the shipped 208 rootfs
#      (content, modes, owners).  SYSTEM.UBI bytes are NOT
#      compared: mkfs.ubifs embeds a build-time-derived superblock
#      sequence number (~7.7 KB of SB/LPT drift between two builds from
#      identical trees) - the tree comparison is the reproducibility
#      gate for the rootfs, the md5 ledger for the binaries, the
#      decompressed payloads for the kernels.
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

# the ledger (the 208 FIR_KTXN roll, 2026-12-26 - report §36) - a rebuild
# changes these, and the update is a conscious edit here plus the report's
# §30.2 ledger (the 207 and 206r4 pins stay below as the kept-record
# columns: the 207 pair is the validated rollback for the 208 session).
EXPECT_SO_MD5=ba3cab8e24b31be81138e9a44d7b4b3e  # libdpsmod VER 56 (BYTE-IDENTICAL to the 207 pair's - the roll changes no userspace byte; the armed flip build, report §35.2)
EXPECT_SO_MD5_206R4=c8b81b19fbfc112c1ca9efffed3a6ffb  # the kept pre-refactor record (206r4, VER 54)
EXPECT_SCROB_MD5=f292754a17dc59f293dd3c3c4f10653e    # scrobbled 1.7 (207 §7.2/§7.4 + the probe-deadline clear, the flush_one byte accounting)
EXPECT_SCROB_MD5_206R4=b359f8d98d063b254d90b2b4b9edba3c  # the kept record (§29.13: the STALL policy accepted as-is)
EXPECT_KEYMAPD_MD5=a3730c4d693370863983d24ffeabe9d7  # keymapd 1.0 (report §33.6 + the marker-ownership guard, the refused-file dedup)
EXPECT_PNG_IIR=28914efef47f654e4b54b43a54e56849        # §9.5/§33.6: the fixed-font iir bar (msyh.ttf, no silent fallback)
EXPECT_PNG_DPLL=94f77446565411d301d50f0412819298     # §9.5/§33.6: the fixed-font dpll bar
EXPECT_UIMAGE_13=80012db241480898974524bef4d71b83     # the kept 207 record's 13-kernel (the device-proven pair, unchanged since the flip)
EXPECT_UIMAGE_11=032fdad108d622ffe736e6cd4323324d     # the kept 207 record's 11-kernel (the device-proven C1 kernel; the --fir-ktxn-c1 pin, section E4)
EXPECT_KTXN_UIMAGE_13=1006a5ab140f6d63ba657d4cd37ab5d0  # the 208 ktxn 13-kernel (all shipped groups + FIR_KTXN on stock V1.3; the round-3 composition fix: every absolute cave address now composes through _fir_addr and the emit-time + decoded pair audits gate the class, report §36.5; the round-2 mutex/spill fixes ride along; the uImage header ts is per-build - the DECOMPRESSED payload is the reproducibility gate, sections E3/G)
EXPECT_KTXN_UIMAGE_11=4ceadd363ebd60f55fbb873342d347f9  # the 208 ktxn 11-kernel (the md5-pinned C1S base + ONLY the FIR_KTXN group, report §36.2; the same round-2 + round-3 fixes; payload gate in E4/G)
EXPECT_SYSTEM_207=805b2e6cc943cdecfd57b446cc04d10d     # the kept 207 rootfs record (the armed build + the §8.1 script set + dpsmod.sh + the VER-56 park)
EXPECT_SYSTEM_208=5b6fc7ef98ce5658e97ef425309d0148     # the 208 rootfs (the 207 record + S92 VER 57 ONLY - the roll's one rootfs member, report §36; unchanged TREE since the round-1 pair - the round-3 rebuild re-ran mkfs.ubifs so the bytes carry a new build-time superblock seq; the round-1 642c486b… and round-2 88a9f3f8… are the retired records)
EXPECT_SYSTEM_R2=a9c76cbe2f294cc456ffa7bbe60de514     # the 206r4 rootfs (the flip's base, kept tracked as the pre-refactor record)

FAILS=0
ok()   { printf '  ok   %s\n' "$*"; }
fail() { FAILS=$((FAILS + 1)); printf 'FAIL   %s\n' "$*"; }
check_eq() { if [ "$2" = "$3" ]; then ok "$1"; else fail "$1 (got '$2', want '$3')"; fi; }

need() { command -v "$1" >/dev/null 2>&1 || { echo "missing tool: $1 (run in: nix develop -c)"; exit 2; }; }
need python3; need ubireader_extract_files; need fakeroot; need md5sum; need gunzip

img13_208="$FW/custom/update_13_208.upt"     # 208 (the FIR_KTXN roll): the CURRENT pair
img11_208="$FW/custom/update_11_208.upt"
img13_207="$FW/custom/update_13_207.upt"     # 207 (the pair flip): the kept VALIDATED
img11_207="$FW/custom/update_11_207.upt"     # record - the 208 session's rollback
img13r3="$FW/custom/update_13_206r4.upt"     # 206r4 (§29.13): the kept pre-refactor
img11r3="$FW/custom/update_11_206r4.upt"     # record (the flip's base pair)
img13="$FW/custom/update_13_205.upt"     # the 206 campaign's lineage base: the
img11="$FW/custom/update_11_205.upt"     # shipped 205 pair (the superseded
                                         # 206/206r2 images were untracked,
                                         # §29.12)
imgstock="$FW/L2-V1.3/update.upt"
for f in "$img13_208" "$img11_208" "$img13_207" "$img11_207" "$img13r3" "$img11r3" "$img13" "$img11" "$imgstock"; do
    [ -f "$f" ] || { echo "missing image: $f"; exit 2; }
done
mkdir -p "$WORK"
cd "$WORK"

# ---- A. ISO integrity: UPDATE.TXT md5= lines vs the actual members -------
printf 'A. ISO integrity\n'
for img in "$img13_208" "$img11_208" "$img13_207" "$img11_207"; do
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
check_eq "both 208 images carry the same SYSTEM.UBI" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_208.upt.txt)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_11_208.upt.txt)"
check_eq "the 208 rootfs md5 (the ledger)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_208.upt.txt)" "$EXPECT_SYSTEM_208"
check_eq "both 207 images carry the same SYSTEM.UBI (the kept record)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_207.upt.txt)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_11_207.upt.txt)"
check_eq "the kept 207 rootfs md5 (the rollback record)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_207.upt.txt)" "$EXPECT_SYSTEM_207"
# the kept 206r4 record is intact (the flip's base must never drift)
python3 "$ISO" "$img13r3" > members_update_13_206r4.upt.txt
check_eq "the kept 206r4 rootfs md5 (the record)" \
    "$(awk '$3=="SYSTEM.UBI"{print $1}' members_update_13_206r4.upt.txt)" "$EXPECT_SYSTEM_R2"

# ---- B. the kernel pair ----------------------------------------------------
# the 208 pair's kernels CARRY FIR_KTXN (the roll's delta - the byte-
# identical-kernel guarantee of the 205/206/207 pairs is surrendered BY
# DESIGN, report §33.4/§36); the kept 207/206r4/205 records must still
# hold their proven bytes.
printf 'B. the kernel pair\n'
python3 "$ISO" "$img13_208" k_13_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img11_208" k_11_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img13_207" r3_13_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img11_207" r3_11_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img13r3"   r4_13_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img11r3"   r4_11_UIMAGE.BIN UIMAGE.BIN
python3 "$ISO" "$img13"     f13_UIMAGE.BIN  UIMAGE.BIN
python3 "$ISO" "$img11"     f11_UIMAGE.BIN  UIMAGE.BIN
check_eq "the 208 ktxn 13-kernel md5 (the ledger)" "$(md5sum k_13_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_KTXN_UIMAGE_13"
check_eq "the 208 ktxn 11-kernel md5 (the ledger)" "$(md5sum k_11_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_KTXN_UIMAGE_11"
# the roll's defining INVERSE gate: the 208 kernels differ from the kept
# 206r4 record's (if they do not, the FIR_KTXN application did not ship)
cmp -s k_13_UIMAGE.BIN r4_13_UIMAGE.BIN && fail "the 208 13-kernel is byte-identical to the 206r4 record's (the FIR_KTXN roll did not land)" \
                                              || ok "the 208 13-kernel differs from the 206r4 record's (the FIR_KTXN roll - the design delta, report §36)"
cmp -s k_11_UIMAGE.BIN r4_11_UIMAGE.BIN && fail "the 208 11-kernel is byte-identical to the 206r4 record's (the FIR_KTXN roll did not land)" \
                                              || ok "the 208 11-kernel differs from the 206r4 record's (the FIR_KTXN roll - the design delta, report §36)"
# the repack-in-place constraint: each ktxn kernel must fit the sector
# allocation its 206r4 base member occupies (repack refuses overflow at
# build time; this pins the tight 13-kernel fit as an audit gate)
for pr in "k_13 r4_13" "k_11 r4_11"; do
    set -- $pr
    cap=$(( ($(stat -c %s "$2"_UIMAGE.BIN) + 2047) / 2048 * 2048 ))
    if [ "$(stat -c %s "$1"_UIMAGE.BIN)" -le "$cap" ]; then
        ok "the $1 kernel fits the base member's sector allocation ($cap B)"
    else
        fail "the $1 kernel overflows the base member's allocation ($cap B)"
    fi
done
check_eq "the kept 207 record's 13-kernel == the device-proven pair (md5)" "$(md5sum r3_13_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_UIMAGE_13"
check_eq "the kept 207 record's 11-kernel == the device-proven pair (md5)" "$(md5sum r3_11_UIMAGE.BIN | cut -d' ' -f1)" "$EXPECT_UIMAGE_11"
cmp -s r3_13_UIMAGE.BIN r4_13_UIMAGE.BIN && ok "the kept 207 13 UIMAGE is byte-identical to the 206r4 pair's (the flip never touched the kernels)" \
                                            || fail "the kept 207 13 UIMAGE differs from the 206r4 pair's"
cmp -s r3_11_UIMAGE.BIN r4_11_UIMAGE.BIN && ok "the kept 207 11 UIMAGE is byte-identical to the 206r4 pair's" \
                                            || fail "the kept 207 11 UIMAGE differs from the 206r4 pair's"
cmp -s r4_13_UIMAGE.BIN f13_UIMAGE.BIN && ok "the 206r4 13 UIMAGE still matches the flashed 206 one (the record)" \
                                          || fail "the 206r4 13 UIMAGE differs from the flashed 206 one"
cmp -s r4_11_UIMAGE.BIN f11_UIMAGE.BIN && ok "the 206r4 11 UIMAGE still matches the flashed 206 one (the record)" \
                                          || fail "the 206r4 11 UIMAGE differs from the flashed 206 one"

# ---- C. the 208 rootfs delta vs the kept 206r4 base (THE ROLL GATE) --------
# the 208 rootfs is the 207 flip's tree + S92 VER 57 ONLY (report §36): the
# delta vs 206r4 is still exactly the flip's 13 members, and the delta vs
# the kept 207 record is S92 alone.
printf 'C. the 208 rootfs delta vs 206r4 (ubireader under fakeroot, modes kept)\n'
python3 "$ISO" "$img13_208" sys_208.UBI SYSTEM.UBI
python3 "$ISO" "$img13_207" sys_207.UBI SYSTEM.UBI
python3 "$ISO" "$img13r3"   sys_r2.UBI SYSTEM.UBI
rm -rf rt_208 rt_207 rt_r3 rt_f
fakeroot -s fk_208.state -- ubireader_extract_files -k sys_208.UBI -o rt_208 >/dev/null 2>&1
fakeroot -s fk_207.state -- ubireader_extract_files -k sys_207.UBI -o rt_207 >/dev/null 2>&1
fakeroot -s fk_audit.state -- ubireader_extract_files -k sys_r2.UBI -o rt_r3 >/dev/null 2>&1
# the roll's second rootfs gate FIRST: the 208 rootfs vs the kept 207
# record is EXACTLY one member - S92 (the VER bump: the on-device marker
# of the kernel-changing pair + the one-time state reset, report §36).
# Nothing else may move between the two shipped pairs.
delta7=$(diff -rq rt_208 rt_207 2>/dev/null | sed 's|rt_208/||;s|rt_207/||' | sort)
n7=$(printf '%s\n' "$delta7" | grep -c '^Files ')
nn7=$(printf '%s\n' "$delta7" | grep -c '^Only in ')
if [ "$n7" -eq 1 ] && [ "$nn7" -eq 0 ]; then ok "the 208-vs-207 rootfs delta is exactly one member (the roll's S92 VER bump)"; else fail "the 208-vs-207 delta is $n7 changed / $nn7 new (want 1 / 0)"; printf '%s\n' "$delta7"; fi
printf '%s\n' "$delta7" | grep -q "etc/init.d/S92_00_dpsmod" && ok "  . the one changed member is S92" || fail "S92 missing from the 208-vs-207 delta"
check_eq "the 208 S92 carries VER=57 (the marker + the one-time state reset)" "$(sed -n 's/^VER=//p' rt_208/etc/init.d/S92_00_dpsmod)" "57"
check_eq "the kept 207 record's S92 still carries VER=56" "$(sed -n 's/^VER=//p' rt_207/etc/init.d/S92_00_dpsmod)" "56"
delta=$(diff -rq rt_208 rt_r3 2>/dev/null | sed 's|rt_208/||;s|rt_r3/||' | sort)
# the flip delta (unchanged by the roll): the armed .so's hardlink pair
# (usr/lib + usr/lib32 extracts as TWO members - usr/lib32 is a SYMLINK to
# lib that ubireader flattens into a copy), the §7.2/§7.4 scrobbled, S92
# (VER 57 in the 208 pair), the §8.1 script set
# (S93/S95/S89adb/adbserver.sh/hiby_player.sh), and the two fixed-font
# scale bars = ELEVEN changed files; the NEW members are keymapd +
# dpsmod.sh (which extracts TWICE, like the .so pair) = THREE "Only in"
# lines
n=$(printf '%s\n' "$delta" | grep -c '^Files ')
nnew=$(printf '%s\n' "$delta" | grep -c '^Only in ')
if [ "$n" -eq 11 ] && [ "$nnew" -eq 3 ]; then ok "the flip delta vs 206r4 is exactly the 13 members (11 changed + keymapd + dpsmod.sh x2 new) - the roll adds none"; else fail "the delta is $n changed / $nnew new (want 11 / 3)"; printf '%s\n' "$delta"; fi
printf '%s\n' "$delta" | grep -q "usr/bin/scrobbled"    && ok "  . the §7.2/§7.4 scrobbled in the delta" || fail "scrobbled missing from the delta"
printf '%s\n' "$delta" | grep -q "usr/lib/libdpsmod.so" && ok "  . the armed libdpsmod.so in the delta"   || fail "libdpsmod.so missing from the delta"
printf '%s\n' "$delta" | grep -q "usr/lib32/libdpsmod.so" && ok "  . the lib32 hardlink member in the delta" || fail "the lib32 .so member missing from the delta"
printf '%s\n' "$delta" | grep -q "etc/init.d/S92_00_dpsmod" && ok "  . S92 (VER 57 + the daemon start) in the delta" || fail "S92 missing from the delta"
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
if grep -qF '. /usr/lib/dpsmod.sh' rt_208/etc/init.d/S92_00_dpsmod && [ -f rt_208/usr/lib/dpsmod.sh ]; then
    ok "S92's unguarded '. /usr/lib/dpsmod.sh' has its target in the image"
else
    fail "S92 sources /usr/lib/dpsmod.sh but the image lacks the file (S92 aborts at boot)"
fi
check_eq "the shipped .so md5 (the ledger, the armed build)" \
    "$(md5sum rt_208/usr/lib/libdpsmod.so | cut -d' ' -f1)" "$EXPECT_SO_MD5"
check_eq "the base's .so md5 (the kept 206r4 record)" \
    "$(md5sum rt_r3/usr/lib/libdpsmod.so | cut -d' ' -f1)" "$EXPECT_SO_MD5_206R4"
check_eq "the shipped scrobbled md5 (the ledger)" \
    "$(md5sum rt_208/usr/bin/scrobbled | cut -d' ' -f1)" "$EXPECT_SCROB_MD5"
check_eq "the base's scrobbled md5 (the kept record)" \
    "$(md5sum rt_r3/usr/bin/scrobbled | cut -d' ' -f1)" "$EXPECT_SCROB_MD5_206R4"
check_eq "the shipped keymapd md5 (the ledger)" \
    "$(md5sum rt_208/usr/bin/keymapd | cut -d' ' -f1)" "$EXPECT_KEYMAPD_MD5"
check_eq "the iir bar md5 (the §33.6 fixed-font regeneration)" \
    "$(md5sum rt_208/usr/resource/litegui/theme1/adjust/iir_scale.png | cut -d' ' -f1)" "$EXPECT_PNG_IIR"
check_eq "the dpll bar md5 (the §33.6 fixed-font regeneration)" \
    "$(md5sum rt_208/usr/resource/litegui/theme1/adjust/dpll_scale.png | cut -d' ' -f1)" "$EXPECT_PNG_DPLL"
i1=$(stat -c %i rt_208/usr/lib/libdpsmod.so 2>/dev/null)
i2=$(stat -c %i rt_208/usr/lib32/libdpsmod.so 2>/dev/null)
if [ "$i1" = "$i2" ] && [ -n "$i1" ]; then
    ok "usr/lib + usr/lib32 are one hardlink pair (inode $i1)"
else
    # ubireader may materialize hardlinks as content copies - content equality is the floor
    if cmp -s rt_208/usr/lib/libdpsmod.so rt_208/usr/lib32/libdpsmod.so; then
        ok "usr/lib + usr/lib32 carry identical content (hardlink pair in the image)"
    else
        fail "usr/lib and usr/lib32 differ"
    fi
fi
km=$(fakeroot -i fk_208.state -- stat -c "%a %U" rt_208/usr/bin/keymapd)
check_eq "keymapd is 755 root-owned (the daemon start line's -x depends on it)" "$km" "755 root"
m=$(fakeroot -i fk_audit.state -- stat -c %a rt_r3/etc/init.d/rcS)
m2=$(fakeroot -i fk_208.state -- stat -c %a rt_208/etc/init.d/rcS)
check_eq "rcS mode preserved through the rebuild (the fakeroot trap)" "$m2" "$m"
check_eq "rcS mode is 775" "$m2" "775"
o=$(fakeroot -i fk_208.state -- stat -c %U rt_208/bin/busybox)
check_eq "busybox owner root (under the fakeroot view)" "$o" "root"
for s in S92_00_dpsmod S93_scrobbled S95_dpsmark S89adb; do
    dash -n "rt_208/etc/init.d/$s" && ok "dash -n the shipped $s" || fail "shipped $s does not parse"
done
for s in sbin/adbserver.sh usr/bin/hiby_player.sh usr/lib/dpsmod.sh; do
    dash -n "rt_208/$s" && ok "dash -n the shipped $s" || fail "shipped $s does not parse"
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
if strings rt_208/usr/bin/scrobbled | grep -qE "settime|clock_ok|/dev/rtc|noscrobble"; then
    fail "scrobbled still carries 1.3-era clock machinery strings"
else
    ok "scrobbled: no settime/clock_ok//dev/rtc/noscrobble strings"
fi
grep -q "alive after start" rt_208/etc/init.d/S93_scrobbled \
    && ok "S93: the post-start liveness line" || fail "S93: the liveness line missing"
check_eq "S92: VER=57 (the roll's marker; tests/init_scripts.sh pins it to the script)" "$(sed -n 's/^VER=//p' rt_208/etc/init.d/S92_00_dpsmod)" "57"
grep -q 'keymapd started (pid' rt_208/etc/init.d/S92_00_dpsmod \
    && grep -q 'nomapd' rt_208/etc/init.d/S92_00_dpsmod \
    && ok "S92: the keymapd start line + the nomapd opt-out" || fail "S92: the keymapd start block missing"
# 206r3 (§29.12): the S38 factory-reset wipe - present, executable, and
# wired to the vendor recovery_all flag
if [ -x rt_208/etc/init.d/S38_00_dpsmod_reset ] \
    && grep -q 'recovery_all' rt_208/etc/init.d/S38_00_dpsmod_reset \
    && grep -q 'rm -rf "$M"' rt_208/etc/init.d/S38_00_dpsmod_reset; then
    ok "S38: the factory-reset wipe script (flag-gated, wipes the state dir)"
else
    fail "S38: the factory-reset wipe script missing or malformed"
fi
if strings rt_208/usr/lib/libdpsmod.so | grep -q "libdpsmod build 207"; then
    ok "the .so carries the 207 script header (the .so is byte-identical to the 207 pair's - the roll changes no userspace byte, so the header stays 207)"
else
    fail "the .so's 207 script header string missing"
fi
if strings -e l rt_208/usr/lib/libdpsmod.so | grep -qF '2.1.0'; then
    ok "the .so carries the 2.1.0 About/UI string (the UTF-16 DPSMOD_UI_TEXT)"
else
    fail "the .so's 2.1.0 About/UI string missing"
fi
# 207 (report §33.6): the daemon's content markers - the virtual device name
# and the daemon's own log line format
if strings rt_208/usr/bin/keymapd | grep -q "gpio-keys" \
    && strings rt_208/usr/bin/keymapd | grep -q "/dev/uinput"; then
    ok "keymapd: the uinput pipeline strings (the virtual gpio-keys device)"
else
    fail "keymapd: the uinput pipeline strings missing"
fi
if strings rt_208/usr/lib/libdpsmod.so | grep -q '3%d 0x%02X'; then
    fail "the .so carries the §29.10 buggy data-byte format (regs 31-34!)"
else
    ok "the .so: no 3%d byte-emit format (the §29.10 fix)"
fi
if strings rt_208/usr/lib/libdpsmod.so | grep -q '%d 0x%02X'; then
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
cmp -s rep_13.vmlinux r2_13.vmlinux && ok "patch_kernel_v13.py(stock V1.3) reproduces the KEPT 207 record's 13-kernel byte-for-byte (the default group set, no FIR_KTXN)" \
                                       || fail "the kept 207 13-kernel does not reproduce from stock"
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

# ---- E3. the FIR_KTXN application (the 208 roll's 13-kernel) --------------
# the group SHIPS in the 208 pair (report §36): --fir-ktxn emits the four
# loader repoints + the staged STOCK tables into the §27.3 gap + the
# step-3 sysfs ABI cave.  The rebuilt DECOMPRESSED payload must equal the
# shipped 208 13-kernel's byte-for-byte (the uImage header ts is per-build
# - the file md5 cannot reproduce; the payload does).
python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" stock_UIMAGE.BIN ktxn_13_UIMAGE.BIN \
        --fir-ktxn --manifest "$WORK/ktxn_13.json" >/dev/null 2>&1
dd if=ktxn_13_UIMAGE.BIN bs=64 skip=1 2>/dev/null | gunzip -c > ktxn_13.vmlinux
dd if=k_13_UIMAGE.BIN    bs=64 skip=1 2>/dev/null | gunzip -c > ship_ktxn13.vmlinux
cmp -s ktxn_13.vmlinux ship_ktxn13.vmlinux && ok "E3: --fir-ktxn reproduces the shipped 208 ktxn 13-kernel payload byte-for-byte" \
                                               || fail "E3: the rebuilt ktxn 13-kernel payload != the shipped one"
python3 - "$WORK" "$ROOT" <<'EOF'
import gzip, hashlib, json, struct, sys
work, root = sys.argv[1], sys.argv[2]
sys.path.insert(0, f"{root}/dps-l2/mod")
from kernel_patch import ins as _ins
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
    # the mutex image: count 1 - the shipped kernel is 3.10.14, where the
    # lock fastpath is an atomic DECREMENT acquiring only when the old value
    # is >= 1 (mutex_lock @ 0x803cf4ec) and __mutex_init writes 1.  A zero
    # count is LOCKED there: the first boot-time codec write would sleep
    # forever on the pre-locked mutex (the 208 round-1 boot loop).
    if rd(ktxn, st_) == 1 and rd(ktxn, st_ + 4) == 0 and \
       rd(ktxn, st_ + 8) == st_ + 8 and rd(ktxn, st_ + 12) == st_ + 8:
        ok("E3: the mutex image is a valid unlocked mutex (count=1, the 3.10.14 decrement fastpath)")
    else:
        fail("E3: the mutex image is wrong (count must be 1 on 3.10.14)")
    # the entry wraps spill their live args around the lock call (the
    # slowpath clobbers everything caller-saved).  Right-sized per the
    # stock bodies: i2c_write consumes a0 only; the test store handler
    # keeps all four args live.
    iw_save = b''.join(struct.pack('<I', _ins(0, 'sw', r, off, 'sp'))
                       for r, off in (('ra', 4), ('a0', 0)))
    iw_rest = b''.join(struct.pack('<I', _ins(0, 'lw', r, off, 'sp'))
                       for r, off in (('a0', 0), ('ra', 4)))
    te_save = b''.join(struct.pack('<I', _ins(0, 'sw', r, off, 'sp'))
                       for r, off in (('ra', 0x14), ('a0', 0x10),
                                      ('a1', 0xc), ('a2', 0x8),
                                      ('a3', 0x4)))
    te_rest = b''.join(struct.pack('<I', _ins(0, 'lw', r, off, 'sp'))
                       for r, off in (('a3', 0x4), ('a2', 0x8),
                                      ('a1', 0xc), ('a0', 0x10),
                                      ('ra', 0x14)))
    jal_lock = struct.pack('<I', _ins(0, 'jal', 0x803CF4EC))
    codeB = ktxn[0x803e0dc8 - BASE:0x803e0dc8 - BASE + 872]
    def spans_lock(save, rest):
        i, j = codeB.find(save), codeB.find(rest)
        return (i >= 0 and j >= 0 and i < j and
                codeB.find(jal_lock, i, j) >= 0 and
                codeB.count(save) == 1 and codeB.count(rest) == 1)
    if spans_lock(iw_save, iw_rest):
        ok("E3: wrap_i2cw spills + reloads a0 (its only live arg) across the lock call")
    else:
        fail("E3: wrap_i2cw lost its a0 spill/reload around the lock call")
    if spans_lock(te_save, te_rest):
        ok("E3: wrap_test spills + reloads all four args across the lock call")
    else:
        fail("E3: wrap_test lost its arg spill/reload around the lock call")
    # the composed-address audit (the 208 round-3 boot-killer class,
    # dps_l2_report.md §36.5): the round-2 hook's attr pointers composed
    # 0x803E0060 - zeroed kernel memory - and sysfs_create_file
    # dereferenced it at codec-probe time.  Every instruction decoded
    # exactly as written; only composing the PAIRS exposes the class.
    # This gate decodes the SHIPPED-equivalent payload's cave code.
    import patch_kernel_v13 as _v13
    from kernel_patch import compose_pairs as _cpair
    known = {_v13.FIR_KTXN_STAGING, _v13.FIR_K_CACHE, _v13.FIR_K_GATE,
             _v13.FIR_K_CODEC, 0x44464952, 0x00010001, 0x00020001,
             0xEDB88320}
    pairs = _cpair(ktxn,
                   ((_v13.FIR_K_CODE_A, _v13.FIR_K_CODE_A_LEN),
                    (_v13.FIR_K_CODE_B, _v13.FIR_K_CODE_B_LEN),
                    (st_ + _v13.FIR_K_OFF_TAILCODE,
                     _v13.FIR_K_STATE_LEN - _v13.FIR_K_OFF_TAILCODE)),
                   BASE)
    caddrs = [a for _v, a in pairs]
    if len(pairs) == 36 and all((st_ <= a < st_ + _v13.FIR_K_OFF_TAILCODE)
                                or a in known for _v, a in pairs):
        ok("E3: every composed cave address is known-good (the round-3 pair-composition gate)")
    else:
        fail(f"E3: a composed cave address is wrong ({len(pairs)} pairs)")
    if st_ + 0x60 in caddrs and st_ + 0x70 in caddrs:
        ok("E3: the probe hook composes the REAL attr addresses (the round-2 boot killer, fixed)")
    else:
        fail("E3: the probe hook's attr composition is wrong")
    if caddrs.count(_v13.FIR_K_CACHE) == 2:
        ok("E3: both register-cache compositions point at 0x804ee430 (not one 0x10000 low)")
    else:
        fail("E3: a register-cache composition is wrong")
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
    check_eq "build_c1s_upt.py --kernel-only(stock 204/V1.1/V1.3) reproduces the pinned C1S 11-kernel (the kept 207 record's member == the --fir-ktxn-c1 base)" \
        "$(md5sum "$WORK/rep_11_UIMAGE.BIN" | cut -d' ' -f1)" "$EXPECT_UIMAGE_11"
else
    fail "the C1 kernel-only build failed (see $WORK/e2_c1s.log)"
fi

# ---- E4. the C1 FIR_KTXN port reproduces the shipped 208 11-kernel ---------
# --fir-ktxn-c1 (report §36.2): the md5-pinned C1S base + a FRESH patch set
# (the C1 lineage patched words the main flow's stock sanity anchors pin,
# so the main patcher refuses that kernel BY DESIGN) + ONLY the FIR_KTXN
# group.  The DECOMPRESSED payload + the decoded composition are the gates
# (the uImage header ts is per-build).
printf 'E4. the C1 (11-kernel) FIR_KTXN port\n'
if python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" --fir-ktxn-c1 "$WORK/rep_11_UIMAGE.BIN" \
        "$WORK/ktxn_11_UIMAGE.BIN" --manifest "$WORK/ktxn_11.json" >"$WORK/e4.log" 2>&1; then
    dd if="$WORK/ktxn_11_UIMAGE.BIN" bs=64 skip=1 2>/dev/null | gunzip -c > ktxn_11.vmlinux
    dd if=k_11_UIMAGE.BIN           bs=64 skip=1 2>/dev/null | gunzip -c > ship_ktxn11.vmlinux
    dd if="$WORK/rep_11_UIMAGE.BIN" bs=64 skip=1 2>/dev/null | gunzip -c > c1s.vmlinux
    cmp -s ktxn_11.vmlinux ship_ktxn11.vmlinux && ok "E4: --fir-ktxn-c1 reproduces the shipped 208 ktxn 11-kernel payload byte-for-byte" \
                                                   || fail "E4: the rebuilt ktxn 11-kernel payload != the shipped one"
    python3 - "$WORK" "$ROOT" <<'EOF'
import json, struct, sys
work, root = sys.argv[1], sys.argv[2]
sys.path.insert(0, f"{root}/dps-l2/mod")
from kernel_patch import ins as _ins
BASE = 0x80010000
def ok(m_): print(f"  ok   {m_}")
def fail(m_): print(f"FAIL   {m_}")
def rd(k, va): return struct.unpack_from('<I', k, va - BASE)[0]
c1s = open(f"{work}/c1s.vmlinux", "rb").read()
ktxn = open(f"{work}/ktxn_11.vmlinux", "rb").read()
m = json.load(open(f"{work}/ktxn_11.json"))
if m["groups"]["enabled"] == ["FIR_KTXN"] and m["groups"]["disabled"] == []:
    ok("E4: the manifest: ONLY the FIR_KTXN group applied (a fresh patch set - no stock sanity anchors)")
else:
    fail(f"E4: the group set: {m['groups']}")
s1s, s2s = 0x80410274, 0x80410474
if ktxn[s1s - BASE:s1s - BASE + 512] == c1s[0x8041d5a4 - BASE:0x8041d5a4 - BASE + 512]:
    ok("E4: the staged stage-1 == the C1 kernel's OWN table (not the stock one)")
else:
    fail("E4: the staged stage-1 != the C1 kernel's own table")
if ktxn[s2s - BASE:s2s - BASE + 64] == c1s[0x8041d7b8 - BASE:0x8041d7b8 - BASE + 64]:
    ok("E4: the staged stage-2 == the C1 kernel's own table")
else:
    fail("E4: the staged stage-2 != the C1 kernel's own table")
def comp(lui_a, add_a):
    lo = rd(ktxn, add_a) & 0xFFFF
    return ((rd(ktxn, lui_a) & 0xFFFF) << 16) + (lo - 0x10000 if lo >= 0x8000 else lo)
if comp(0x8034bfe8, 0x8034bff4) == s1s and comp(0x8034c13c, 0x8034c148) == s2s:
    ok("E4: both loaders compose their staging homes")
else:
    fail("E4: a loader does not compose its staging home")
st = 0x803e0430
if rd(ktxn, st) == 1:
    ok("E4: the mutex count is 1 (the 3.10.14 unlocked value - the 208 round-1 boot-loop fix)")
else:
    fail("E4: the mutex count is wrong (must be 1 on 3.10.14)")
save_blk = b''.join(struct.pack('<I', _ins(0, 'sw', r, off, 'sp'))
                    for r, off in (('ra', 4), ('a0', 0)))
rest_blk = b''.join(struct.pack('<I', _ins(0, 'lw', r, off, 'sp'))
                    for r, off in (('a0', 0), ('ra', 4)))
te_save = b''.join(struct.pack('<I', _ins(0, 'sw', r, off, 'sp'))
                   for r, off in (('ra', 0x14), ('a0', 0x10),
                                  ('a1', 0xc), ('a2', 0x8), ('a3', 0x4)))
te_rest = b''.join(struct.pack('<I', _ins(0, 'lw', r, off, 'sp'))
                   for r, off in (('a3', 0x4), ('a2', 0x8),
                                  ('a1', 0xc), ('a0', 0x10), ('ra', 0x14)))
jal_lock = struct.pack('<I', _ins(0, 'jal', 0x803CF4EC))
codeB = ktxn[0x803e0dc8 - BASE:0x803e0dc8 - BASE + 872]
def spans_lock(save, rest):
    i, j = codeB.find(save), codeB.find(rest)
    return (i >= 0 and j >= 0 and i < j and
            codeB.find(jal_lock, i, j) >= 0 and
            codeB.count(save) == 1 and codeB.count(rest) == 1)
if spans_lock(save_blk, rest_blk) and spans_lock(te_save, te_rest):
    ok("E4: the entry wraps spill + reload their live args around the lock call")
else:
    fail("E4: an entry wrap lost its arg spill/reload around the lock call")
# the composed-address audit (the round-3 class, §36.5) on the 11-kernel:
# the C1 port shares the step-3 cave code, so its pairs get the same gate
import patch_kernel_v13 as _v13
from kernel_patch import compose_pairs as _cpair
known = {_v13.FIR_KTXN_STAGING, _v13.FIR_K_CACHE, _v13.FIR_K_GATE,
         _v13.FIR_K_CODEC, 0x44464952, 0x00010001, 0x00020001,
         0xEDB88320}
pairs = _cpair(ktxn,
               ((_v13.FIR_K_CODE_A, _v13.FIR_K_CODE_A_LEN),
                (_v13.FIR_K_CODE_B, _v13.FIR_K_CODE_B_LEN),
                (st + _v13.FIR_K_OFF_TAILCODE,
                 _v13.FIR_K_STATE_LEN - _v13.FIR_K_OFF_TAILCODE)),
               BASE)
caddrs = [a for _v, a in pairs]
if len(pairs) == 36 and all((st <= a < st + _v13.FIR_K_OFF_TAILCODE)
                            or a in known for _v, a in pairs):
    ok("E4: every composed cave address is known-good (the round-3 pair-composition gate)")
else:
    fail(f"E4: a composed cave address is wrong ({len(pairs)} pairs)")
if st + 0x60 in caddrs and st + 0x70 in caddrs and caddrs.count(_v13.FIR_K_CACHE) == 2:
    ok("E4: the hook's attr + both cache compositions are the real state/cache addresses")
else:
    fail("E4: an attr or cache composition is wrong")
if rd(ktxn, st + 0x20) == 1:
    ok("E4: the state block advertises FIR ABI 1")
else:
    fail("E4: the ABI word is wrong")
# the composition footprint: the anchored words + the declared gap spans,
# and NOTHING else (the C1 lineage's own words are untouched)
patch_words = {0x8034bfe8, 0x8034bff4, 0x8034c13c, 0x8034c148,
               0x8034b51c, 0x8034b784, 0x8034b78c, 0x8034b828,
               0x8034b4d4, 0x8034bf8c, 0x8035531c, 0x80355b4c,
               0x80355c48, 0x80355ebc}
spans = [(s1s, s1s + 664), (st, st + 1020), (0x803e0dc8, 0x803e0dc8 + 872),
         (0x803ff934, 0x803ff934 + 1020)]
stray = [hex(BASE + i) for i in range(0, len(ktxn), 4)
         if ktxn[i:i + 4] != c1s[i:i + 4]
         and (BASE + i) not in patch_words
         and not any(a <= BASE + i < b for a, b in spans)]
if not stray:
    ok("E4: zero stray word diffs outside the anchored words + the declared gaps")
else:
    fail(f"E4: stray diffs: {stray[:8]}")
# the anchored sites: all 14 rewrite sites moved (the two lui words too -
# the repoint is lui 0x8042 -> 0x8041 + addiu, the whole home moves)
moved = [a for a in sorted(patch_words)
         if ktxn[a - BASE:a - BASE + 4] != c1s[a - BASE:a - BASE + 4]]
if set(moved) == patch_words:
    ok("E4: every anchored site was rewritten (the hooks landed)")
else:
    fail(f"E4: the moved-site set is wrong: {[hex(a) for a in moved]}")
EOF
    [ $? -eq 0 ] || FAILS=$((FAILS + 1))
    # the md5 pin: any other base dies before a word moves
    if python3 "$ROOT/dps-l2/mod/patch_kernel_v13.py" --fir-ktxn-c1 k_11_UIMAGE.BIN "$WORK/e4_refuse.bin" >/dev/null 2>&1; then
        fail "E4: --fir-ktxn-c1 accepted a non-pinned base (the C1S md5 gate is broken)"
    else
        ok "E4: --fir-ktxn-c1 refuses a non-pinned base (the C1S md5 gate)"
    fi
else
    fail "the --fir-ktxn-c1 application failed (see $WORK/e4.log)"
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
    ok("the kept 207 kernel's stage-2 == the vendor image (unpatched, as designed)")
else:
    fail("the kept 207 kernel's stage-2 mismatch")
# the SHIPPED 208 ktxn 13-kernel (section E3's ship_ktxn13.vmlinux): the
# group set keeps NOS on, so the live rodata stage-1 is the NOS pulse and
# the staging copy in the §27.3 gap carries the SAME table (the staging is
# a copy - the kernel route's apply/revert source, report §36)
k24 = words(f"{work}/ship_ktxn13.vmlinux", TAB1, 128)
if k24 == c_arr("fir_nos_pulse"):
    ok("the shipped 208 ktxn 13-kernel's stage-1 == fir_nos_pulse (NOS rides along, rodata unchanged by FIR_KTXN)")
else:
    fail("the shipped ktxn 13-kernel's stage-1 is not the NOS pulse")
stg = words(f"{work}/ship_ktxn13.vmlinux", 0x80410274 - 0x80010000, 128)
if stg == words(f"{work}/stock.vmlinux", TAB1, 128):
    ok("the ktxn staged stage-1 == the pristine STOCK table (the revert source - NOT the live NOS pulse, by design)")
else:
    fail("the ktxn staged stage-1 != the pristine stock table")
s2k = words(f"{work}/ship_ktxn13.vmlinux", TAB2, 16)
if s2k == c_arr("fir_stage2"):
    ok("the shipped 208 ktxn 13-kernel's stage-2 == the vendor image")
else:
    fail("the ktxn stage-2 mismatch")
if words(f"{work}/ship_ktxn13.vmlinux", 0x80410474 - 0x80010000, 16) == s2k:
    ok("the ktxn staged stage-2 == the live stage-2 table")
else:
    fail("the ktxn staged stage-2 != the live table")
sys.exit(1 if fails else 0)
EOF
[ $? -eq 0 ] || FAILS=$((FAILS + 1))

# ---- H. the player profile vs the SHIPPED player binary -------------------
printf 'H. the player profile vs the shipped rootfs player\n'
# 207 Phase 6: the versioned profile (player_profile.h) and EVERY patch-table
# anchor word in the TU, validated against the real hiby_player extracted
# from the shipped 208 rootfs (section C's rt_208 - neither the flip nor the
# roll touches the player).  This is the fixture half of the profile contract; the source
# half (the header is consumed, no re-definitions, the fingerprint gate is
# default-armed since the flip) runs in the WALL (checks.player-profile) -
# together they prove the profile matches both the source that consumes it
# and the binary it pins.
if [ -f rt_208/usr/bin/hiby_player ]; then
    python3 "$HERE/player_profile_check.py" \
        --player rt_208/usr/bin/hiby_player \
        "$ROOT/dps-l2/mod/libdpsmod/libdpsmod_trace.c" \
        "$ROOT/dps-l2/mod/libdpsmod/player_profile.h"
    [ $? -eq 0 ] || FAILS=$((FAILS + 1))
else
    fail "H skipped: rt_208/usr/bin/hiby_player missing (section C extraction failed?)"
fi

# ---- G. from-source rebuild (--rebuild only) ------------------------------
if [ "$REBUILD" -eq 1 ]; then
printf 'G. from-source rebuild (zig + mkfs.ubifs: nix develop .#fwbuild)\n'
if ! command -v zig >/dev/null 2>&1 || ! command -v mkfs.ubifs >/dev/null 2>&1; then
    fail "G skipped: zig/mkfs.ubifs missing - run under 'nix develop .#fwbuild'"
else
    # G1-G3. the promoted tracked builder (dps-l2/mod/build_208.sh - the
    #     FIR_KTXN roll's from-source flow, report §36) is the SINGLE
    #     from-source flow: the ktxn kernels (the stock-V1.3 patcher run +
    #     the pinned C1S base + --fir-ktxn-c1), the binaries with the
    #     production zig commands (byte-identical to the 207 pair's), the
    #     206r4-base extraction + the flip's 13-member delta + S92 VER 57
    #     + the fixed-font scale-bar regeneration, mkfs under fakeroot,
    #     the pair repacked with BOTH members replaced.  The audit consumes
    #     its outputs - there is one flow, gated here.
    if bash "$ROOT/dps-l2/mod/build_208.sh" "$WORK/built" >"$WORK/built.log" 2>&1; then
        ok "the tracked builder ran clean (dps-l2/mod/build_208.sh)"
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
    # the ktxn kernels: the DECOMPRESSED payloads are the gates (the uImage
    # header ts is per-build - the file md5s cannot reproduce)
    dd if="$WORK/built/ktxn13_UIMAGE.BIN" bs=64 skip=1 2>/dev/null | gunzip -c > rb_ktxn13.vmlinux
    cmp -s rb_ktxn13.vmlinux ship_ktxn13.vmlinux && ok "the rebuilt ktxn 13-kernel payload == the shipped 208 one" \
                                                    || fail "the rebuilt ktxn 13-kernel payload differs from the shipped one"
    dd if="$WORK/built/ktxn11_UIMAGE.BIN" bs=64 skip=1 2>/dev/null | gunzip -c > rb_ktxn11.vmlinux
    cmp -s rb_ktxn11.vmlinux ship_ktxn11.vmlinux && ok "the rebuilt ktxn 11-kernel payload == the shipped 208 one" \
                                                    || fail "the rebuilt ktxn 11-kernel payload differs from the shipped one"
    # G4. tree compare: the builder's SYSTEM.UBI vs the shipped 208 extraction.
    #     NOTE: bytes are NOT compared - mkfs.ubifs embeds a build-time-derived
    #     superblock sequence number (SB/LPT drift between identical-input
    #     builds); the tree is the gate.
    rm -rf rt_rbx
    fakeroot -s fk_rbx.state -- ubireader_extract_files -k "$WORK/built/SYSTEM.UBI" -o rt_rbx >/dev/null 2>&1
    if diff -rq --no-dereference rt_rbx rt_208 >"$WORK/rb_tree.diff" 2>&1; then
        ok "the rebuilt rootfs tree == the shipped 208 tree (content)"
    else
        fail "the rebuilt tree differs from the shipped one:"; head -5 "$WORK/rb_tree.diff"
    fi
    fakeroot -i fk_rbx.state -- find rt_rbx -printf '%p %m %U %G\n' | sed 's|^rt_rbx||' | sort > "$WORK/rb.listing"
    fakeroot -i fk_208.state -- find rt_208  -printf '%p %m %U %G\n' | sed 's|^rt_208||'  | sort > "$WORK/r2.listing"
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
