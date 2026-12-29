#!/bin/sh
# Writing the U-Boot env (bootcmd) to flash FROM LINUX on the camera (NOT saveenv — here it silently does not write).
# The protection in this U-Boot is in software (the sf command), there is no hardware WP#, so mtd0
# is written from Linux normally. See doc/stock-firmware.md → "Writing env to flash".
#
#   on the HOST build mtd0 with the new env (write_env.py), upload to the camera, then on the CAMERA:
#   flashcp -v /tmp/mtd0_newenv.bin /dev/mtd0
#
# This script is a reminder wrapper; the real steps are below. Run deliberately: mtd0 = the
# U-Boot partition, a failure during the write = revival with a programmer (using a full dump of the camera).
echo "ЗАПИСЬ ENV ВО ФЛЕШ (mtd0). Шаги:"
echo "1. снять mtd0:   ssh st426 '/tmp/bin/base64 /dev/mtd0' | base64 -d > mtd0.bin"
echo "2. на хосте:     python3 custom/boot/write_env.py mtd0.bin '<новый bootcmd>' mtd0_new.bin"
echo "3. залить:       base64 mtd0_new.bin | ssh st426 'base64 -d > /tmp/mtd0_new.bin'"
echo "4. записать:     ssh st426 'flashcp -v /tmp/mtd0_new.bin /dev/mtd0'"
echo "откат:           flashcp стоковый dump/mtd_uboot.bin обратно"
