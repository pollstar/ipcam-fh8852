#!/bin/sh
# Запись U-Boot env (bootcmd) во флеш ИЗ LINUX на камере (НЕ saveenv — он тут молча не пишет).
# Защита в этом U-Boot — программная (команда sf), аппаратного WP# нет, поэтому mtd0
# пишется из Linux штатно. См. doc/stock-firmware.md → "Запись env во флеш".
#
#   на ХОСТЕ собрать mtd0 с новым env (write_env.py), залить на камеру, затем на КАМЕРЕ:
#   flashcp -v /tmp/mtd0_newenv.bin /dev/mtd0
#
# Этот скрипт — памятка-обёртка; реальные шаги ниже. Запускать осознанно: mtd0 = раздел
# U-Boot, сбой при записи = оживление программатором (полным дампом камеры).
echo "ЗАПИСЬ ENV ВО ФЛЕШ (mtd0). Шаги:"
echo "1. снять mtd0:   ssh st426 '/tmp/bin/base64 /dev/mtd0' | base64 -d > mtd0.bin"
echo "2. на хосте:     python3 custom/boot/write_env.py mtd0.bin '<новый bootcmd>' mtd0_new.bin"
echo "3. залить:       base64 mtd0_new.bin | ssh st426 'base64 -d > /tmp/mtd0_new.bin'"
echo "4. записать:     ssh st426 'flashcp -v /tmp/mtd0_new.bin /dev/mtd0'"
echo "откат:           flashcp стоковый dump/mtd_uboot.bin обратно"
