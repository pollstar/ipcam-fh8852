#!/bin/sh
# Заводские профили картинки сенсора — на карту, для isp_iq.c (гамма, DRC).
#
#   custom/tools/get_sensor.sh
#   custom/tools/deploy.sh admin@st426 app/sensor/cv2003_mipi_attr.hex
#
# В стоке они лежат в appfs (/usr/app/sensor), а appfs в нашей загрузке не монтируется. Берутся из распакованного
# дампа (dump/appfs, этап 1) как есть, зашифрованными: расшифровывает их приложение. В git не идут: файлы
# вендорские, результат лежит в custom/app/out/.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
SRC=$PROJ/dump/appfs/sensor
DST=$PROJ/custom/app/out/sd/custom/app/sensor

[ -f "$SRC/cv2003_mipi_attr.hex" ] || { echo "нет $SRC/cv2003_mipi_attr.hex: распакуйте appfs из дампа (ROADMAP, этап 1)" >&2; exit 1; }
mkdir -p "$DST"
cp "$SRC"/cv2003_mipi*_attr.hex "$DST/"
ls -l "$DST"
