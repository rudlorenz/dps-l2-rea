#!/bin/bash
# DPS-L2 V1.3 mod build (run as root in WSL):  bash mod/build_v13.sh
#
# **DEPRECATED (build 207, Phase 2):** the tracked, reproducible builder is
# `dps-l2/mod/build_206r4.sh` (run under `nix develop .#fwbuild`; it builds
# from git-tracked sources only and is gated by `tests/firmware_audit.sh
# --rebuild`). This script predates the 206 campaign: it builds the OLD v9
# `.so` from a WSL-era layout and its outputs are NOT the shipped pair.
# Kept for history until the Phase-2 descriptor engine replaces it; do not
# use it to produce images.
#   base    : stock V1.3 (L2-V1.3/update.upt, extracted to /root/dpsl2_13)
#   kernel  : IIR 47.44k + ES9038 fixes 1-4 (from the V1.1 mod) + NOS    patch_kernel_v13.py
#   player  : libdpsmod v9 (7 filters + NOS, labels, 60-frame reels, button remap) LD_PRELOAD
#   scrobbler (internal memory -> SD) + clock setting (settime.txt)      scrobbled
#   UI      : litegui theme (../litegui) + V1.1 English strings + SST font
#   output  : mod/out/v13_mod/update.upt
set -e
P="$(cd "$(dirname "$0")/.." && pwd)"
M="$P/mod"; W13=/root/dpsl2_13; W11=/root/dpsl2
O="$M/out/v13_mod"
[ -d $W13/rootfs ] && [ -f $W13/iso/UIMAGE.BIN ] || { echo "extract L2-V1.3/update.upt to $W13/{iso,rootfs} first"; exit 1; }
[ -d $W11/rootfs/usr/resource/str/english ] || { echo "need the V1.1 rootfs in $W11/rootfs (English strings)"; exit 1; }
mkdir -p "$O"

echo "== kernel"
python3 "$M/patch_kernel_v13.py" $W13/iso/UIMAGE.BIN "$O/UIMAGE.BIN"

echo "== binaries"
bash "$M/scrobbler/build.sh" >/dev/null
zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -Os -shared -fPIC -s \
    "$M/libdpsmod/libdpsmod.c" -ldl -o "$M/libdpsmod/libdpsmod.so"
file "$M/libdpsmod/libdpsmod.so" "$M/scrobbler/out/scrobbled" | sed 's/, BuildID.*//'

echo "== rootfs"
R=$W13/rootfs_mod
rm -rf $R && cp -a $W13/rootfs $R

# theme: overwrite the stock files in place (keeps stock owner/mode; same file set)
# icons padded back to the stock canvas sizes (player uses fixed coordinates), see fit_theme.py
T=$W13/theme_fit
python3 "$M/fit_theme.py" $W13/rootfs/usr/resource/litegui "$P/litegui" $T | tail -1
for d in boot_animation shutdown_animation test theme1; do
    (cd "$T/$d" && find . -type f) | while read -r f; do
        dst="$R/usr/resource/litegui/$d/${f#./}"
        [ -f "$dst" ] || { echo "theme file without stock counterpart: $d/$f"; exit 1; }
        cat "$T/$d/$f" > "$dst"
    done
done
# V1.1 English UI strings (same keys as V1.3, corrected wording)
for f in $W11/rootfs/usr/resource/str/english/*.ini; do
    dst="$R/usr/resource/str/english/$(basename "$f")"
    [ -f "$dst" ] || { echo "no V1.3 counterpart for $f"; exit 1; }
    cat "$f" > "$dst"
done

# theme fixes (Now Playing: one solid background colour = top bar), see theme_tweaks.py
python3 "$M/theme_tweaks.py" $R/usr/resource/litegui
# UI font: Sony SST for Latin/Cyrillic/Greek merged into msyh.ttf (YaHei keeps CJK), see merge_font.py
# needs fontTools: python3 -m venv /root/ftvenv && /root/ftvenv/bin/pip install fonttools
FTPY=${FTPY:-/root/ftvenv/bin/python}; [ -x "$FTPY" ] || FTPY=python3
F=$R/usr/resource/fonts/msyh.ttf
"$FTPY" "$M/merge_font.py" $W13/rootfs/usr/resource/fonts/msyh.ttf "$M/fonts/SSTRg.TTF" /tmp/msyh_sst.ttf
cat /tmp/msyh_sst.ttf > $F && rm /tmp/msyh_sst.ttf                # keeps stock owner/mode
# text baked into theme images (time digits, G=H/G=L, BAL, S/P, ...) redrawn in the SST family
# (mod/fonts/sst: Medium / Medium Condensed per element), see theme_font.py
"$FTPY" "$M/theme_font.py" $R/usr/resource/litegui "$M/fonts/sst"
# time counters: retro cassette-deck 7-segment digits, even 3 px spacing (replaces the SST digits), see seg7.py
"$FTPY" "$M/seg7.py" $R/usr/resource/litegui 28
# 60-frame reel animation for libdpsmod (6 deg steps from the installed 16 frames)
TT=$R/usr/resource/litegui/theme1/playing/turntable
python3 "$M/gen_turntable_hd.py" $TT
chown -R --reference=$TT/1.png $TT/hd; chmod 0755 $TT/hd; chmod --reference=$TT/1.png $TT/hd/*.png

install -m 0755 -o root -g root "$M/scrobbler/out/scrobbled"    $R/usr/bin/scrobbled
install -m 0755 -o root -g root "$M/libdpsmod/libdpsmod.so"     $R/usr/lib/libdpsmod.so
tr -d '\r' < "$M/overlay/usr/bin/hiby_player.sh" > $R/usr/bin/hiby_player.sh    # keeps stock owner
for s in S92_00_dpsmod S93_scrobbled S95_dpsmark; do
    tr -d '\r' < "$M/overlay/etc/init.d/$s" > $R/etc/init.d/$s
    chmod 0755 $R/etc/init.d/$s
done
chmod 0755 $R/usr/bin/hiby_player.sh
install -d -m 0755 -o root -g root $R/usr/share/dpsmod
sed 's/\r$//; s/$/\r/' "$M/overlay/usr/share/dpsmod/keymap-example.txt" > $R/usr/share/dpsmod/keymap-example.txt   # CRLF: opens fine in Notepad
chown root:root $R/usr/share/dpsmod/keymap-example.txt; chmod 0644 $R/usr/share/dpsmod/keymap-example.txt
for s in $R/usr/bin/hiby_player.sh $R/etc/init.d/S92_00_dpsmod $R/etc/init.d/S93_scrobbled $R/etc/init.d/S95_dpsmark; do dash -n "$s"; done

echo "== changes vs stock V1.3 rootfs"
diff -rq $W13/rootfs $R | grep -c litegui | sed 's/^/  litegui files changed: /'
diff -rq $W13/rootfs $R | grep -v litegui | sed "s|$W13/||g"

echo "== SYSTEM.UBI"
MAXLEB=1024 bash "$M/build_ubifs.sh" $R "$O/SYSTEM.UBI"

echo "== update.upt"
python3 "$M/repack_upt.py" "$P/L2-V1.3/update.upt" "$O/update.upt" \
    UIMAGE.BIN="$O/UIMAGE.BIN" SYSTEM.UBI="$O/SYSTEM.UBI"
ls -l "$O/update.upt"
echo "done: $O/update.upt"
