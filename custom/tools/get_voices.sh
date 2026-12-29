#!/bin/sh
# The vendor's stock voice prompts — to the SD card, so that the speaker (speaker.c) plays them and the page shows them.
#
#   custom/tools/get_voices.sh [language]      en (default) | zh | tone
#   custom/tools/deploy.sh admin@st426 voice   upload to the camera
#
# On stock they live in appfs (/usr/app/voice/<language>/<name>), and appfs is not mounted in our boot.
# The format is raw A-law 8 kHz mono without a header; speaker.c and cgi-bin/api expect the name <name>.g711a,
# so the files are only renamed. Taken from the unpacked dump (dump/appfs, stage 1).
# They do not go into git: the files are the vendor's, the result lives in custom/app/out/.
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
