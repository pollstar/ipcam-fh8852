#!/bin/sh
# mbedTLS and libsrtp (WebRTC inside vrec) for this camera — ROADMAP 4.7. Wrapper over the common
# ipcam-core/tools/build_webrtc.sh, arranged like build_live555.sh next to it.
#
#   custom/tools/build_webrtc.sh            build in the openipc-build:24.04 container
#   custom/tools/build_webrtc.sh --inner    the same without a container (called inside it)
#
# Once is enough: `build.sh clean` does not touch the result.
# Keep ARCH equal to ARCHFLAGS from custom/app/Makefile: the libraries are linked into vrec, the ABI must match.
# The source archives are in ../openipc_v851se/sdk/dl (DL=<directory> — take from elsewhere).
#
# Result: custom/app/out/webrtc/{lib,include,cppflags}.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
IMAGE=${IMAGE:-openipc-build:24.04}
CORE=${CORE:-$PROJ/core}
DL=${DL:-$PROJ/../openipc_v851se/sdk/dl}

[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    docker image inspect "$IMAGE" > /dev/null 2>&1 \
        || { echo "нет образа $IMAGE: соберите его через openipc_v851se/firmware/build.sh" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e CORE="$CORE" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_webrtc.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
ARCH="-march=armv7-a -mtune=cortex-a7 -mfloat-abi=soft"

CROSS=arm-openipc-linux-musleabi- \
OPT="-Os -pipe $ARCH -ffunction-sections -fdata-sections" \
DL=$DL \
DEST=$APP/out/webrtc \
    exec sh "$CORE/tools/build_webrtc.sh"
