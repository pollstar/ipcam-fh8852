#!/bin/sh
# Uploads a video pipeline probe to the camera and runs it.
#
#   custom/tools/probe_run.sh [probe] [host] [-- arguments to the probe...]
#
# Probe     — firstframe (encoder) or viprobe (capture); default firstframe.
# Host      — a name from ~/.ssh/config, default st426.
#
#   custom/tools/probe_run.sh                       encoder, on st426
#   custom/tools/probe_run.sh viprobe               capture
#   custom/tools/probe_run.sh viprobe st426 -- --upscale   capture + upscale channel
#
# The probe links with the MPP libraries and musl from the toolchain, and the camera has neither: the stock
# rootfs is uClibc, and there is no /lib/ld-musl-arm.so.1 loader there either. So we put both the libraries
# and the loader on the SD card, and run the binary by calling the loader explicitly:
#   ./lib/libc.so --library-path <directory> ./<probe>
# (in musl the loader and libc are one and the same file). The stock rootfs is not touched:
# we put nothing into /lib, everything lives on the card in /mnt/sdcard/probe.
#
# Which .so files to bring depends on the probe: there is no point dragging all 19 onto a tight card, but
# guessing is not allowed either, so the list is taken from the binary itself (DT_NEEDED).
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)

PROBE=firstframe
HOST=st426
# The first two positional arguments, if they do not start with "--".
case "${1:-}" in ""|--) ;; *) PROBE=$1; shift ;; esac
case "${1:-}" in ""|--) ;; *) HOST=$1; shift ;; esac
[ "${1:-}" = "--" ] && shift || true
ARGS="$*"

DIR=/mnt/sdcard/probe
BIN=$PROJ/custom/app/out/build/$PROBE
LIB=$PROJ/custom/app/sdk/lib
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
SYSROOT=$SDK/arm-openipc-linux-musleabi/sysroot
READELF=$SDK/bin/arm-openipc-linux-musleabi-readelf

[ -f "$BIN" ] || { echo "no $BIN: build with custom/tools/build.sh $PROBE" >&2; exit 1; }
[ -f "$LIB/libdsp.so" ] || { echo "no SDK libraries: run custom/tools/get_sdk_libs.sh" >&2; exit 1; }

# What exactly this binary requires. The toolchain readelf does not run on the host
# (GLIBC 2.38 is needed), so we call it in the same container as the build.
IMAGE=${IMAGE:-openipc-build:24.04}
NEEDED=$(docker run --rm --user "$(id -u):$(id -g)" -e HOME="$HOME" \
            -v "$HOME:$HOME" -w "$PROJ" "$IMAGE" \
            "$READELF" -dW "$BIN" \
         | sed -n 's/.*NEEDED.*\[\(lib[^]]*\.so\)\].*/\1/p')

echo "== probe $PROBE, libraries: $(echo "$NEEDED" | tr '\n' ' ')"

echo "== uploading to $HOST:$DIR"
ssh "$HOST" "mkdir -p $DIR/lib"

# libc.so is our own (musl from the toolchain), the rest is from sdk/lib.
for so in $NEEDED; do
    if [ "$so" = "libc.so" ]; then
        scp -q "$SYSROOT/lib/libc.so" "$HOST:$DIR/lib/"
    elif [ -f "$LIB/$so" ]; then
        scp -q "$LIB/$so" "$HOST:$DIR/lib/"
    else
        echo "$so found neither in $LIB nor in the sysroot" >&2
        exit 1
    fi
done
scp -q "$BIN" "$HOST:$DIR/"

echo "== running"
# Environment variables for the probe: ssh runs the command directly and does not pass on its own
# environment. We explicitly forward those needed for debugging (ISP_SHIM_VERBOSE etc.).
ENVS=
for v in ISP_SHIM_VERBOSE ISP_SHIM_MMAP ISP_SHIM_ALL ISP_SHIM_DUMP_VMM ISP_SHIM_FIX_VMM ISP_SHIM_NO_REGMAP ISP_SHIM_TRACE_INIT ISP_SHIM_TRACE_TBL ISP_SHIM_ALLOC ISP_SHIM_MODE3 ISP_NO_REGS VPSS_TRACE; do
    eval "val=\${$v-}"
    [ -n "$val" ] && ENVS="$ENVS $v=$val"
done

ssh "$HOST" "cd $DIR &&$ENVS ./lib/libc.so --library-path $DIR/lib ./$PROBE $ARGS"
