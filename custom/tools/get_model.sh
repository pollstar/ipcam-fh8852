#!/bin/sh
# The stock person detection model — to the SD card, for npu.c (hal_npu.c, /dev/nna).
#
#   custom/tools/get_model.sh
#   custom/tools/deploy.sh admin@st426 app/models/persondet.nbg
#
# On stock it lives in appfs (/usr/app/model), and appfs is not mounted in our boot. Taken from the unpacked
# dump (dump/appfs, stage 1). Does not go into git: the file is the vendor's, the result lives in custom/app/out/.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
SRC=$PROJ/dump/appfs/model/persondet.nbg
DST=$PROJ/custom/app/out/sd/custom/app/models

[ -f "$SRC" ] || { echo "no $SRC: unpack appfs from the dump (ROADMAP, stage 1)" >&2; exit 1; }
mkdir -p "$DST"
cp "$SRC" "$DST/"
ls -l "$DST"
