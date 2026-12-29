#!/bin/sh
# Factory picture profiles of the sensor — to the SD card, for isp_iq.c (gamma, DRC).
#
#   custom/tools/get_sensor.sh
#   custom/tools/deploy.sh admin@st426 app/sensor/cv2003_mipi_attr.hex
#
# On stock they live in appfs (/usr/app/sensor), and appfs is not mounted in our boot. Taken from the unpacked
# dump (dump/appfs, stage 1) as they are, encrypted: the application decrypts them. They do not go into git: the files
# are the vendor's, the result lives in custom/app/out/.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
SRC=$PROJ/dump/appfs/sensor
DST=$PROJ/custom/app/out/sd/custom/app/sensor

[ -f "$SRC/cv2003_mipi_attr.hex" ] || { echo "no $SRC/cv2003_mipi_attr.hex: unpack appfs from the dump (ROADMAP, stage 1)" >&2; exit 1; }
mkdir -p "$DST"
cp "$SRC"/cv2003_mipi*_attr.hex "$DST/"
ls -l "$DST"
