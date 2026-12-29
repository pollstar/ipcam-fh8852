#!/bin/sh
# live555 (the RTSP server inside vrec) for this camera — ROADMAP 4.7. Wrapper over the common
# ipcam-core/tools/build_live555.sh: sets the toolchain, archive directory, flags and output.
#
#   custom/tools/build_live555.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_live555.sh --inner    the same without a container (called inside it)
#
# Once is enough: `build.sh clean` does not touch the result. What the patches and definitions are — in the header of
# the common script.
#
# The toolchain is the same as for the application (build.sh):
# the library is linked into vrec, and the ABI must match. Keep ARCH equal to ARCHFLAGS from custom/app/Makefile.
#
# The source archive is in dl/, custom/tools/get_sources.sh puts it there (DL=<directory> — take from elsewhere).
#
# Result: custom/app/out/live555/{lib,include,cppflags}.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
IMAGE=${IMAGE:-ipcam-build:24.04}
CORE=${CORE:-$PROJ/core}
DL=${DL:-$PROJ/dl}

[ -f "$CORE/mk/common.mk" ] || { echo "ipcam-core not found in $CORE: run git submodule update --init core or set CORE=<path>" >&2; exit 1; }

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e CORE="$CORE" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_live555.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
ARCH="-march=armv7-a -mtune=cortex-a7 -mfloat-abi=soft"

CROSS=arm-openipc-linux-musleabi- \
OPT="-Os -pipe $ARCH -ffunction-sections -fdata-sections" \
DL=$DL \
DEST=$APP/out/live555 \
    exec sh "$CORE/tools/build_live555.sh"
