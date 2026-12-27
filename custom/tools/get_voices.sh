#!/bin/sh
# Стоковые голосовые подсказки вендора — на карту, чтобы их играл динамик (speaker.c) и показывала страница.
#
#   custom/tools/get_voices.sh [язык]          en (по умолчанию) | zh | tone
#   custom/tools/deploy.sh admin@st426 voice   залить на камеру
#
# В стоке они лежат в appfs (/usr/app/voice/<язык>/<имя>), а appfs в нашей загрузке не монтируется.
# Формат — сырой A-law 8 кГц моно без заголовка; speaker.c и cgi-bin/api ждут имя <имя>.g711a,
# поэтому файлы только переименовываются. Берутся из распакованного дампа (dump/appfs, этап 1).
# В git они не идут: файлы вендорские, результат лежит в custom/app/out/.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
LANG_DIR=${1:-en}
SRC=$PROJ/dump/appfs/voice/$LANG_DIR
DST=$PROJ/custom/app/out/sd/custom/voice

[ -d "$SRC" ] || { echo "нет $SRC: распакуйте appfs из дампа (ROADMAP, этап 1)" >&2; exit 1; }
rm -rf "$DST"
mkdir -p "$DST"
for f in "$SRC"/*; do
    [ -f "$f" ] || continue
    cp "$f" "$DST/$(basename "$f").g711a"
done
ls -l "$DST"
echo "готово: $DST ($LANG_DIR)"
