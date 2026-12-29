#!/bin/sh
# jsonfilter for this camera — ROADMAP stage 3.1. Wrapper over the common
# ipcam-core/tools/build_jsonfilter.sh: sets the toolchain, archive directory and output.
#
#   custom/tools/build_jsonfilter.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_jsonfilter.sh --inner    the same without a container (called inside it)
#
# Why: without jsonfilter `cgi-bin/api` answers 500, that is, the whole control page
# (stage 4.7) does not work. What this utility is, what patches it has and why — in the header of
# the common script and in ipcam-core/doc/runtime.md.
#
# The toolchain is the same as for the application. The utility is linked statically (libc and json-c inside).
#
# The source archives are in dl/, custom/tools/get_sources.sh puts them there (DL=<directory> — take from elsewhere);
# the common script checks their sha256.
#
# Result: custom/app/out/sd/custom/bin/jsonfilter. The `compact-2` build mark is checked by
# custom/tools/deploy.sh during upload.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-ipcam-build:24.04}
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
DL=${DL:-$PROJ/dl}
CORE=${CORE:-$PROJ/core}

if [ "${1:-}" != "--inner" ]; then
    [ -f "$CORE/mk/common.mk" ] || { echo "ipcam-core not found in $CORE: run git submodule update --init core or set CORE=<path>" >&2; exit 1; }
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    exec docker run --rm --network host \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e CORE="$CORE" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_jsonfilter.sh" --inner
fi

[ -f "$CORE/mk/common.mk" ] || { echo "ipcam-core not found in $CORE: run git submodule update --init core or set CORE=<path>" >&2; exit 1; }
export PATH="$SDK/bin:$PATH"

# OPT: the flags of the application (ARCHFLAGS in custom/app/Makefile) plus -mthumb (smaller) and -static, which is mandatory here.
# The rootfs is stock, on uClibc 0.9.33.2 (doc/stock-firmware.md →
# "Toolchains and ABI"), and there is no musl loader in it at all — a dynamic binary
# will not start ("not found"). So we link statically, like busybox and dropbear.
# The common script substitutes OPT both into compilation and linking — no separate switch needed.
CROSS=arm-openipc-linux-musleabi- \
OPT="-Os -pipe -march=armv7-a -mtune=cortex-a7 -mthumb -mfloat-abi=soft -ffunction-sections -fdata-sections -static" \
DL=$DL \
DEST=$APP/out/sd/custom/bin \
BUILD=$APP/out/build/jsonfilter \
    exec sh "$CORE/tools/build_jsonfilter.sh"
