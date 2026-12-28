#!/bin/sh
# Стоковая модель детекции людей — на карту, для npu.c (hal_npu.c, /dev/nna).
#
#   custom/tools/get_model.sh
#   custom/tools/deploy.sh admin@st426 app/models/persondet.nbg
#
# В стоке она лежит в appfs (/usr/app/model), а appfs в нашей загрузке не монтируется. Берётся из распакованного
# дампа (dump/appfs, этап 1). В git не идёт: файл вендорский, результат лежит в custom/app/out/.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
SRC=$PROJ/dump/appfs/model/persondet.nbg
DST=$PROJ/custom/app/out/sd/custom/app/models

[ -f "$SRC" ] || { echo "нет $SRC: распакуйте appfs из дампа (ROADMAP, этап 1)" >&2; exit 1; }
mkdir -p "$DST"
cp "$SRC" "$DST/"
ls -l "$DST"
