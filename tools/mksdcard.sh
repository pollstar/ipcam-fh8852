#!/bin/sh
# Подготовить SD-карту для снятия флеша камеры (OpenIPC U-Boot, script.txt).
# ВСЁ НА КАРТЕ БУДЕТ СТЁРТО.
#
#   sudo tools/mksdcard.sh /dev/sdX
#
# Раскладка:
#   0x000000  MBR
#   1 МиБ     раздел 1, FAT32 63 МиБ, метка ST426: script.txt
#   64 МиБ    сектор-заголовок дампа (LBA 0x20000), обнуляется здесь
#   65 МиБ    образ флеша (LBA 0x20800), до 64 МиБ
# Нужна карта не меньше 256 МБ.
set -e
DEV=$1
TOOLS=$(cd "$(dirname "$0")" && pwd)

die() { echo "ОШИБКА: $*" >&2; exit 1; }

[ -n "$DEV" ] || die "укажите устройство карты, например /dev/sdb"
[ "$(id -u)" = 0 ] || die "нужен root: sudo $0 $DEV"
[ -b "$DEV" ] || die "$DEV — не блочное устройство"
[ "$(lsblk -dno TYPE "$DEV")" = disk ] || die "$DEV — не диск целиком (нужен /dev/sdX, не /dev/sdX1)"

# Не трогать системный диск: только съёмные или USB-устройства
RM=$(lsblk -dno RM "$DEV" | tr -d ' ')
TRAN=$(lsblk -dno TRAN "$DEV" | tr -d ' ')
[ "$RM" = 1 ] || [ "$TRAN" = usb ] || die "$DEV не съёмный и не USB (RM=$RM TRAN=$TRAN)"

SIZE=$(blockdev --getsize64 "$DEV")
[ "$SIZE" -ge $((256 * 1024 * 1024)) ] || die "карта меньше 256 МБ"
[ "$SIZE" -le $((128 * 1024 * 1024 * 1024)) ] || die "больше 128 ГБ — точно это карта?"

if lsblk -no MOUNTPOINT "$DEV" | grep -q .; then
	die "на $DEV есть смонтированные разделы, сначала: sudo umount ${DEV}*"
fi

lsblk -o NAME,SIZE,TYPE,TRAN,RM,MODEL,LABEL "$DEV"
printf 'Стереть %s (%s байт) и подготовить для дампа? Введите yes: ' "$DEV" "$SIZE"
read -r ans
[ "$ans" = yes ] || die "отменено"

SCRIPT=$(mktemp)
MNT=$(mktemp -d)
trap 'umount "$MNT" 2>/dev/null; rmdir "$MNT"; rm -f "$SCRIPT"' EXIT

"$TOOLS/gen-dump-script.sh" > "$SCRIPT"

# Старая таблица и заголовок прошлого дампа
wipefs -a "$DEV" >/dev/null
dd if=/dev/zero of="$DEV" bs=512 count=2048 conv=fsync status=none
dd if=/dev/zero of="$DEV" bs=512 seek=$((0x20000)) count=2048 conv=fsync status=none

# Раздел 1: с сектора 2048, 63 МиБ, тип 0x0c (FAT32 LBA)
echo 'start=2048, size=129024, type=c' | sfdisk -q "$DEV"
partprobe "$DEV" 2>/dev/null || blockdev --rereadpt "$DEV"
udevadm settle

PART=${DEV}1
[ -b "$PART" ] || PART=${DEV}p1
[ -b "$PART" ] || die "не появился раздел ${DEV}1"

mkfs.vfat -F 32 -n ST426 "$PART" >/dev/null
mount "$PART" "$MNT"
cp "$SCRIPT" "$MNT/script.txt"
sync
umount "$MNT"

echo "Готово: $PART (FAT32, script.txt, $(wc -l < "$SCRIPT") строк)."
echo "Дамп ляжет с LBA 0x20800; считать: sudo tools/sd-read-dump.sh $DEV dump/flash_full.bin"
