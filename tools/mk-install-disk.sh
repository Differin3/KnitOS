#!/usr/bin/env bash
# Build a bootable KnitOS disk image (BIOS/GRUB).
#
# Layout:
#   sector 0        MBR + GRUB boot.img, partition table
#   sectors 1..2047 GRUB core.img (gap before first partition)
#   partition 1     ext2: /boot/kernel.bin, /boot/user.img, /boot/grub/*
#   partition 2     raw MOS filesystem, type 0x7F (formatted at first boot)
#
# Usage: tools/mk-install-disk.sh <kernel.bin> <user.img> <out.img> [size_MB]
set -euo pipefail

if [ "$#" -lt 3 ]; then
    echo "usage: $0 <kernel.bin> <user.img> <out.img> [size_MB]" >&2
    exit 2
fi

KERNEL_BIN="$1"
USER_IMG="$2"
OUT="$3"
SIZE_MB="${4:-64}"
GRUBDIR="${GRUB_PC_DIR:-/usr/lib/grub/i386-pc}"
BOOT_START=2048       # 1 MiB gap for GRUB core.img
BOOT_SECTORS=32768    # 16 MiB ext2 boot partition
TOTAL_SECTORS=$((SIZE_MB * 2048))

for tool in grub-mkimage mke2fs python3 stat; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "mk-install-disk: missing $tool" >&2
        exit 1
    }
done
for f in "$KERNEL_BIN" "$USER_IMG" "$GRUBDIR/boot.img"; do
    [ -s "$f" ] || { echo "mk-install-disk: missing $f" >&2; exit 1; }
done
[ -d "$GRUBDIR" ] || { echo "mk-install-disk: missing $GRUBDIR" >&2; exit 1; }
if [ "$TOTAL_SECTORS" -lt $((BOOT_START + BOOT_SECTORS + 8192)) ]; then
    echo "mk-install-disk: size ${SIZE_MB}MB is too small (need >= 20MB)" >&2
    exit 1
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

ROOT="$TMP/root"
mkdir -p "$ROOT/boot/grub/i386-pc"
cp "$KERNEL_BIN" "$ROOT/boot/kernel.bin"
cp "$USER_IMG" "$ROOT/boot/user.img"
cat > "$ROOT/boot/grub/grub.cfg" <<'EOF'
set timeout=0
set default=0
multiboot2 /boot/kernel.bin
module2 /boot/user.img
boot
EOF
# Modules are kept next to grub.cfg so `normal` can load optional modules.
cp "$GRUBDIR"/* "$ROOT/boot/grub/i386-pc/"

grub-mkimage -O i386-pc -o "$TMP/core.img" \
    -p '(hd0,msdos1)/boot/grub' -d "$GRUBDIR" \
    biosdisk part_msdos ext2 normal configfile multiboot2 boot \
    search search_fs_file

CORE_SIZE=$(stat -c%s "$TMP/core.img")
CORE_LIMIT=$(( (BOOT_START - 1) * 512 ))
if [ "$CORE_SIZE" -gt "$CORE_LIMIT" ]; then
    echo "mk-install-disk: core.img ($CORE_SIZE) doesn't fit in the 1MiB gap" >&2
    exit 1
fi

truncate -s 16M "$TMP/boot.ext2"
mke2fs -q -t ext2 -F -d "$ROOT" "$TMP/boot.ext2"

mkdir -p "$(dirname "$OUT")"
python3 - "$OUT" "$TMP/core.img" "$TMP/boot.ext2" "$GRUBDIR/boot.img" \
    "$TOTAL_SECTORS" "$BOOT_START" "$BOOT_SECTORS" <<'PY'
import os
import struct
import sys

out, core_path, ext2_path, bootimg_path, total_s, boot_start, boot_sectors = sys.argv[1:8]
total = int(total_s)
boot_start = int(boot_start)
boot_sectors = int(boot_sectors)
mos_start = boot_start + boot_sectors
mos_sectors = total - mos_start
if mos_sectors < 64:
    raise SystemExit("installed disk: MOS partition is too small")

bootcode = open(bootimg_path, "rb").read(446)
mbr = bytearray(512)
mbr[0:446] = bootcode

def entry(offset, ptype, start, count, bootable=False):
    e = bytearray(16)
    e[0] = 0x80 if bootable else 0x00
    e[1:4] = b"\xfe\xff\xff"
    e[4] = ptype
    e[5:8] = b"\xfe\xff\xff"
    struct.pack_into("<II", e, 8, start, count)
    mbr[offset:offset + 16] = e

entry(446, 0x83, boot_start, boot_sectors, bootable=True)
entry(462, 0x7F, mos_start, mos_sectors)
mbr[510] = 0x55
mbr[511] = 0xAA

with open(out, "wb") as f:
    f.write(mbr)
    f.seek(512)
    f.write(open(core_path, "rb").read())
    f.seek(boot_start * 512)
    f.write(open(ext2_path, "rb").read())
    f.truncate(total * 512)
print("installed disk: %d bytes, boot partition %d..%d, MOS partition %d..%d" %
      (total * 512, boot_start, boot_start + boot_sectors - 1,
       mos_start, mos_start + mos_sectors - 1))
PY

echo "install disk OK: $OUT ($(stat -c%s "$OUT") bytes)"
