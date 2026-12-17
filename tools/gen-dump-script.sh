#!/bin/sh
# Генерирует script.txt для OpenIPC U-Boot (hi3516cv610): снять SPI NOR
# целиком на SD-карту «сырыми» секторами, за FAT-разделом.
#
# OpenIPC U-Boot при старте выполняет script.txt из корня первого FAT-раздела
# карты (mmc 0) раньше, чем что-либо пишет во флеш (env_save идёт после).
#
# Раскладка карты (секторы по 512 байт), см. tools/mksdcard.sh:
#   HDR_LBA          заголовок: "DUMP", размер, статус, число кусков
#   DATA_LBA ...     образ флеша подряд, с адреса 0
#
# Флеш читается кусками по 1 МиБ, пока sf read не упрётся в конец чипа
# (до MAX_MB). Каждый кусок: sf read -> mmc write -> mmc read -> cmp -> crc32.
#
# Использование: tools/gen-dump-script.sh > script.txt
set -e

HDR_LBA=0x20000        # 64 МиБ
DATA_LBA=0x20800       # 65 МиБ
MAX_MB=${MAX_MB:-64}   # больше 64 МиБ NOR на камерах не бывает

BUF=0x42200000         # кусок из флеша (U-Boot грузит скрипт в 0x42080000)
VBUF=0x42400000        # он же, прочитанный с карты
HBUF=0x42600000        # заголовок
HBUF4=0x42600004
HBUF8=0x42600008
HBUFC=0x4260000c
CHUNK=0x100000         # 1 МиБ
CHUNK_BLK=0x800        # 1 МиБ в секторах

cat <<EOF
echo "=== st426 flash dump: start ==="
setenv ok 1
setenv done 0
mmc dev 0
mmc info
sf probe 0
EOF

i=0
while [ $i -lt "$MAX_MB" ]; do
	off=$(printf '0x%08x' $((i * 0x100000)))
	lba=$(printf '0x%x' $((DATA_LBA + i * 0x800)))
	next=$(printf '0x%08x' $(((i + 1) * 0x100000)))
	# ok: 1 — идём дальше, 0 — конец флеша, 2 — ошибка
	echo "if itest \${ok} == 1; then if sf read $BUF $off $CHUNK; then if mmc write $BUF $lba $CHUNK_BLK && mmc read $VBUF $lba $CHUNK_BLK && cmp.b $BUF $VBUF $CHUNK; then echo \"chunk $i flash $off sd $lba\"; crc32 $BUF $CHUNK; setenv done $next; else echo \"!!! chunk $i: SD write/verify FAILED\"; setenv ok 2; fi; else setenv ok 0; fi; fi"
	i=$((i + 1))
done

# Заголовок: +0 "DUMP", +4 размер в байтах, +8 статус (0 — успех, 2 — ошибка),
# +12 DATA_LBA. Пишется всегда, чтобы на ПК было видно, что скрипт отработал.
cat <<EOF
mw.b $HBUF 0 0x200
mw.l $HBUF 0x504d5544
mw.l $HBUF4 \${done}
if itest \${ok} == 2; then mw.l $HBUF8 2; fi
mw.l $HBUFC $DATA_LBA
mmc write $HBUF $HDR_LBA 1
if itest \${ok} == 2; then echo "=== st426 flash dump: FAILED after \${done} bytes ==="; else echo "=== st426 flash dump: DONE, \${done} bytes ==="; fi
echo "Power off the camera now. Nothing more is done."
while true; do sleep 3600; done
EOF
