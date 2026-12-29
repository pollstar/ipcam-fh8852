#!/bin/sh
# jsonfilter for this camera — ROADMAP stage 3.1. Wrapper over the common
# ipcam-core/tools/build_jsonfilter.sh: sets the toolchain, archive directory and output.
#
#   custom/tools/build_jsonfilter.sh            build in the openipc-build:24.04 container
#   custom/tools/build_jsonfilter.sh --inner    the same without a container (called inside it)
#
# Why: without jsonfilter `cgi-bin/api` answers 500, that is, the whole control page
# (stage 4.7) does not work. What this utility is, what patches it has and why — in the header of
# the common script and in ipcam-core/doc/runtime.md.
#
# The toolchain is hard-float musl from V851SE, the same as for build_static.sh, and for the same reason:
# json-c is linked statically, libc is taken from the toolchain, the utility is not linked with stock .so
# or SDK libraries — the application ABI (stage 4.2, soft-float) does not concern it.
#
# Sources are the archives in ../openipc_v851se/sdk/dl (not in git, already downloaded there;
# sha256 is checked by the common script itself). If the directory is missing — download links are in its header.
#
# Result: custom/app/out/sd/custom/bin/jsonfilter. The `compact-2` build mark is checked by
# custom/tools/deploy.sh during upload.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-openipc-build:24.04}
V851=${V851:-$(cd "$PROJ/../openipc_v851se" 2>/dev/null && pwd || echo "")}
CORE=${CORE:-$PROJ/core}

if [ "${1:-}" != "--inner" ]; then
    [ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }
    [ -n "$V851" ] || { echo "не найден openipc_v851se (тулчейн и архивы): задайте V851=<путь>" >&2; exit 1; }
    docker image inspect "$IMAGE" > /dev/null 2>&1 \
        || { echo "нет образа $IMAGE: соберите его через $V851/firmware/build.sh" >&2; exit 1; }
    exec docker run --rm --network host \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_jsonfilter.sh" --inner
fi

[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }
[ -n "$V851" ] || { echo "не найден openipc_v851se: задайте V851=<путь>" >&2; exit 1; }
export PATH="$V851/firmware/output/host/bin:$PATH"

# OPT is the common script's default (armv7-a + neon-vfpv4, hard-float, tune for Cortex-A7:
# FH8852V201 is precisely an A7, like V851SE) PLUS -static, which is mandatory here.
# On V851SE the same utility is built dynamic: there the rootfs is from OpenIPC, that is, musl, and
# its ld-musl-armhf.so.1 is in place. Here the rootfs is stock, on uClibc 0.9.33.2 (doc/stock-firmware.md →
# "Toolchains and ABI"), and there is no musl loader in it at all — a dynamic binary
# will not start ("not found"). So we link statically, like busybox and dropbear.
# The common script substitutes OPT both into compilation and linking — no separate switch needed.
CROSS=arm-openipc-linux-musleabihf- \
OPT="-Os -pipe -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -ffunction-sections -fdata-sections -static" \
DL=$V851/sdk/dl \
DEST=$APP/out/sd/custom/bin \
BUILD=$APP/out/build/jsonfilter \
    exec sh "$CORE/tools/build_jsonfilter.sh"
