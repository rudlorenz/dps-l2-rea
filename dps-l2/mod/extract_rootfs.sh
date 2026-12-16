#!/bin/bash
# Extract stock customupdate.upt -> ~/dpsl2/rootfs (WSL native fs, keeps perms/symlinks)
set -e
SRC="/mnt/c/Users/coolr/source/repos/Oriolus DPS-L2/customupdate.upt"
W=~/dpsl2
mkdir -p "$W" && cd "$W"
rm -rf iso rootfs && mkdir iso
bsdtar -xf "$SRC" -C iso 2>/dev/null || 7z x -y -oiso "$SRC" >/dev/null
ls -la iso
ubireader_extract_files -k -o rootfs iso/SYSTEM.UBI 2>&1 | tail -3
R=$(dirname "$(find rootfs -maxdepth 4 -type d -name bin | head -1)")
echo "ROOT=$R"
ls "$R"
file -L "$R/bin/busybox" || true
ls "$R/lib" | head -40
find "$R" -name hiby_player -exec file {} \;
