#!/bin/sh
# Building the application in a container with the toolchain.
#
#   custom/tools/build.sh [make target...]    default is all
#   custom/tools/build.sh core-info           what this board enables
#   custom/tools/build.sh clean
#
# Why a container: the OpenIPC toolchain needs GLIBC 2.38, the host has 2.31 — running directly
# fails with "version GLIBC_2.34 not found". The openipc-build:24.04 image is the same as for
# openipc_v851se (built by its firmware/build.sh).
#
# The toolchain is installed by custom/tools/get_toolchain.sh. CORE is the common part (ipcam-core).
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
IMAGE=${IMAGE:-openipc-build:24.04}
CORE=${CORE:-$PROJ/core}

sh "$PROJ/custom/tools/get_toolchain.sh" --check
[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }
docker image inspect "$IMAGE" > /dev/null 2>&1 \
    || { echo "нет образа $IMAGE: соберите его через openipc_v851se/firmware/build.sh" >&2; exit 1; }

# $HOME is mounted at the same path and as the same user — as in build_static.sh of v851se:
# the paths in the Makefile are absolute, otherwise gcc and make would disagree on directory names.
exec docker run --rm --network host \
    --user "$(id -u):$(id -g)" -e HOME="$HOME" \
    -v "$HOME:$HOME" -w "$APP" \
    "$IMAGE" sh -c 'export PATH='"$SDK"'/bin:$PATH; exec make CORE='"$CORE"' "$@"' sh "$@"
