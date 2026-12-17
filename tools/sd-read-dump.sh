#!/bin/sh
# Считать с SD-карты дамп флеша, записанный script.txt (tools/gen-dump-script.sh).
#
#   sudo tools/sd-read-dump.sh /dev/sdX dump/flash_full.bin
#   tools/sd-read-dump.sh card.img dump/flash_full.bin   (образ карты из файла)
#
# Печатает crc32 каждого МиБ: их можно сверить со строками crc32 из лога UART.
set -e
DEV=$1
OUT=$2
HDR_LBA=$((0x20000))

die() { echo "ОШИБКА: $*" >&2; exit 1; }
{ [ -b "$DEV" ] || [ -f "$DEV" ]; } && [ -n "$OUT" ] || die "использование: $0 /dev/sdX файл.bin"

HDR=$(mktemp)
trap 'rm -f "$HDR"' EXIT
dd if="$DEV" of="$HDR" bs=512 skip=$HDR_LBA count=1 status=none

# Заголовок: "DUMP", размер, статус, LBA данных — little endian
eval "$(python3 -I - "$HDR" <<'EOF'
import struct, sys
d = open(sys.argv[1], 'rb').read(16)
magic, size, status, lba = struct.unpack('<4sIII', d)
print(f"MAGIC={magic.hex()} SIZE={size} STATUS={status} LBA={lba}")
EOF
)"

[ "$MAGIC" = 44554d50 ] || die "на карте нет заголовка дампа (скрипт не отработал?)"
echo "Заголовок: размер $SIZE байт ($((SIZE / 1048576)) МиБ), статус $STATUS, LBA данных $(printf 0x%x "$LBA")"
[ "$STATUS" = 0 ] || echo "ВНИМАНИЕ: камера сообщила об ошибке, дамп неполный — сохраняю, что есть"
[ "$SIZE" -gt 0 ] || die "размер 0"

dd if="$DEV" of="$OUT" bs=512 skip="$LBA" count=$((SIZE / 512)) status=progress
[ -n "$SUDO_UID" ] && chown "$SUDO_UID:$SUDO_GID" "$OUT"

python3 -I - "$OUT" <<'EOF'
import sys, zlib
d = open(sys.argv[1], 'rb').read()
for i in range(0, len(d), 1 << 20):
    print(f"chunk {i >> 20:2d}  0x{i:08x}  crc32 {zlib.crc32(d[i:i + (1 << 20)]):08x}")
print(f"весь образ: {len(d)} байт, crc32 {zlib.crc32(d):08x}")
EOF
sha256sum "$OUT"
