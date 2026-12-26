#!/bin/sh
# Сборка образов автозагрузки "карта -> свое" для ST426.
# Делает boot.scr и uRamdisk_prod, которые кладутся в КОРЕНЬ карты (mmc 0:1).
#
#   custom/boot/build.sh <каталог-стокового-rootfs> [выходной-каталог]
#
# <каталог-стокового-rootfs> — распакованный стоковый initramfs (снят с камеры:
#   ssh st426 'cd / && tar cf - bin etc lib root sbin usr' | tar xf - -C rootfs/).
# Нужны: mkimage (u-boot-tools), xz, cpio.
#
# Механизм и почему именно так — README.md раздел "Развилка bootcmd" и память
# st426-external-initramfs-works. Коротко:
#  - ядро берётся стоковое из NOR (boot.scr: sf read 0x40000), НЕ пересобирается;
#  - наш userspace едет внешним initramfs с карты (uRamdisk_prod);
#  - формат initramfs: xz СО СЛОВАРЁМ 1MiB (gzip ядро не умеет, большой словарь xz -> OOM).
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOTFS=${1:?укажите каталог стокового rootfs}
OUT=${2:-$HERE/out}
mkdir -p "$OUT"

command -v mkimage >/dev/null || { echo "нет mkimage: sudo apt install u-boot-tools"; exit 1; }

# 1. boot.scr из boot.cmd (БЕЗ комментариев — U-Boot не понимает '#')
mkimage -A arm -O linux -T script -C none -a 0 -e 0 -n "ST426 boot" \
    -d "$HERE/boot.cmd" "$OUT/boot.scr"

# 2. initramfs: стоковый rootfs + наш rcS вместо /etc/init.d/rcS
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cp -a "$ROOTFS/." "$WORK/"
cp "$HERE/rcS" "$WORK/etc/init.d/rcS"
chmod +x "$WORK/etc/init.d/rcS"
# /init оставляем стоковым (symlink на sbin/init -> busybox, inittab с login на ttyS0)

( cd "$WORK" && find . | cpio -o -H newc -R 0:0 2>/dev/null ) > "$OUT/initramfs.cpio"
xz -f --check=crc32 --lzma2=preset=9e,dict=1MiB -c "$OUT/initramfs.cpio" > "$OUT/initramfs.cpio.xz"
mkimage -A arm -O linux -T ramdisk -C none -a 0 -e 0 -n "ST426 own rootfs" \
    -d "$OUT/initramfs.cpio.xz" "$OUT/uRamdisk_prod"

echo "готово:"
ls -la "$OUT/boot.scr" "$OUT/uRamdisk_prod"
echo ""
echo "положить в КОРЕНЬ карты (mmc 0:1): boot.scr, uRamdisk_prod"
echo "bootcmd в env должен грузить boot.scr (см. README 'Запись env во флеш')"
