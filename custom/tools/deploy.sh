#!/bin/sh
# Uploading custom/ to the SD card of this camera — ROADMAP stage 3.1. Wrapper over the common
# ipcam-core/tools/deploy.sh: sets the source directories and the paths on the camera.
#
#   custom/tools/deploy.sh [-r] <host> [file ...]
#
# Files are given relative to the root of custom/ on the card: start.sh etc/net.conf app/run.sh ...
# Without a file list everything is uploaded, but etc/net.conf and etc/authorized_keys that are already on the
# camera are not touched: the MAC and login key are specific to each camera (st426, st515). To replace them,
# name the file explicitly. This does not apply to --local: there the card gets files from the repository.
# -r — restart the application after the upload.
# What gets added to what by itself (lib/json.sh, bin/jsonfilter, api.d to api) and why the upload
# goes as a tar stream into a single ssh — in the header of the common script and in ipcam-core/doc/runtime.md.
#
# ATTENTION: while there is no SSH on the camera (dropbear is built in 3.1, installed in 3.2, the vendor
# telnetd is replaced in 4.4), this script will not work — upload only by removing the card.
# Lay out the same tree onto a card mounted on a PC:
#   custom/tools/deploy.sh --local /media/<user>/<card>/custom
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
CORE=${CORE:-$PROJ/core}
[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }

# Source directories are merged in the order listed (later ones on top). The common part goes
# first, the board's own on top: this way board settings override the samples, not the other way round.
# In ipcam-core www/, api.d/ and lib/ are in the repository root, but on the card they must end up
# in app/www, app/api.d and lib — so a tree of the needed shape is assembled here, in a temporary
# directory, and added as one more source.
stage_core=$(mktemp -d)
trap 'rm -rf "$stage_core"' EXIT
mkdir -p "$stage_core/app" "$stage_core/lib"
cp -a "$CORE/www"    "$stage_core/app/www"
cp -a "$CORE/api.d"  "$stage_core/app/api.d"
cp -a "$CORE/lib/."  "$stage_core/lib/"
# runtime: start.sh to the root of custom/, run.sh into app/.
cp -a "$CORE/runtime/start.sh" "$stage_core/start.sh"
cp -a "$CORE/runtime/app/run.sh" "$stage_core/app/run.sh"

# --local: lay out the same tree onto a card mounted on a PC (while there is no SSH).
if [ "${1:-}" = --local ]; then
    [ $# -ge 2 ] || { echo "укажите каталог custom на карте: $0 --local /media/<...>/custom" >&2; exit 2; }
    dest=$2
    [ -d "$(dirname "$dest")" ] || { echo "нет $(dirname "$dest"): карта не смонтирована?" >&2; exit 1; }
    mkdir -p "$dest"
    for d in "$stage_core" "$PROJ/custom/sd" "$APP/out/sd/custom"; do
        [ -d "$d" ] && cp -a "$d/." "$dest/"
    done
    sync
    echo "разложено в $dest:"
    (cd "$dest" && find . -type f | sed 's|^\./|  |')
    exit 0
fi

# SD_SRC — sources; SD_DEST — where on the camera; SD_MOUNT — the card mount point,
# the common script checks its presence before uploading (BUILD.md → "SD card").
# out/sd/custom — the result of build_static.sh and build_jsonfilter.sh (bin/) and of the application
# build (app/vrec): for the Makefile and the build scripts the card root is out/sd/custom.
SD_SRC="$stage_core $PROJ/custom/sd $APP/out/sd/custom" \
SD_DEST=/mnt/sdcard/custom \
SD_MOUNT=/mnt/sdcard \
SD_USER=root \
SD_KEEP="etc/net.conf etc/authorized_keys" \
    exec sh "$CORE/tools/deploy.sh" "$@"
