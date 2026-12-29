#!/bin/sh
# Building the autoboot images "SD card -> own" for ST426.
# Makes boot.scr and uRamdisk_prod, which go to the ROOT of the SD card (mmc 0:1).
#
#   custom/boot/build.sh <stock-rootfs-directory> [output-directory]
#
# <stock-rootfs-directory> is the unpacked stock initramfs, obtained from a flash dump:
#   python3 custom/boot/get_rootfs.py dump/full.bin rootfs
# Needed: mkimage (u-boot-tools), xz, cpio.
#
# The mechanism and why exactly so — doc/stock-firmware.md, "The bootcmd branch". In short:
#  - the kernel is the stock one from NOR (boot.scr: sf read 0x40000), NOT rebuilt;
#  - our userspace rides as an external initramfs from the SD card (uRamdisk_prod);
#  - initramfs format: xz WITH A 1MiB DICTIONARY (the kernel cannot do gzip, a large xz dictionary -> OOM).
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOTFS=${1:?specify the stock rootfs directory}
OUT=${2:-$HERE/out}
mkdir -p "$OUT"

command -v mkimage >/dev/null || { echo "mkimage not found: sudo apt install u-boot-tools"; exit 1; }

# 1. boot.scr from boot.cmd (WITHOUT comments — U-Boot does not understand '#')
mkimage -A arm -O linux -T script -C none -a 0 -e 0 -n "ST426 boot" \
    -d "$HERE/boot.cmd" "$OUT/boot.scr"

# 2. initramfs: stock rootfs + our rcS instead of /etc/init.d/rcS
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cp -a "$ROOTFS/." "$WORK/"
cp "$HERE/rcS" "$WORK/etc/init.d/rcS"
chmod +x "$WORK/etc/init.d/rcS"
# /init is left stock (symlink to sbin/init -> busybox, inittab with login on ttyS0)

( cd "$WORK" && find . | cpio -o -H newc -R 0:0 2>/dev/null ) > "$OUT/initramfs.cpio"
xz -f --check=crc32 --lzma2=preset=9e,dict=1MiB -c "$OUT/initramfs.cpio" > "$OUT/initramfs.cpio.xz"
mkimage -A arm -O linux -T ramdisk -C none -a 0 -e 0 -n "ST426 own rootfs" \
    -d "$OUT/initramfs.cpio.xz" "$OUT/uRamdisk_prod"

echo "done:"
ls -la "$OUT/boot.scr" "$OUT/uRamdisk_prod"
echo ""
echo "put into the ROOT of the card (mmc 0:1): boot.scr, uRamdisk_prod"
echo "bootcmd in env must load boot.scr (see BUILD.md, Autoboot)"
