#!/bin/sh
# Downloads and sets up the cross toolchain for this board.
#
#   custom/tools/get_toolchain.sh          download and unpack into toolchain/ (if not there yet)
#   custom/tools/get_toolchain.sh --check  only check what is already prepared
#
# The toolchain is a ready one from OpenIPC, exactly for FH8852: gcc 13.3.0 + musl, soft-float
# (prefix arm-openipc-linux-musleabi-). Why soft-float and why not the vendor
# uClibc compiler — doc/stock-firmware.md → "Toolchains and ABI".
#
# The unpacked SDK is a buildroot one: relocate-sdk.sh is mandatory after unpacking,
# otherwise build machine paths (/home/runner/work/...) remain inside.
#
# The compiler itself can be run ONLY in the openipc-build:24.04 container: it needs
# GLIBC 2.38, and the host has 2.31. For building there is the custom/tools/build.sh wrapper.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
DIR=$PROJ/toolchain
SDK=$DIR/arm-openipc-linux-musleabi_sdk-buildroot
TGZ=$DIR/toolchain.fullhan-fh8852v200.tgz
URL=https://github.com/openipc/firmware/releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz
SHA=660c33bd16285a343ed625152af7fe3c4a6bf0ed01725b937faddc4753b8807b
GCC=$SDK/bin/arm-openipc-linux-musleabi-gcc

ready() { [ -x "$GCC" ] && [ "$(cat "$SDK/share/buildroot/sdk-location" 2>/dev/null)" = "$SDK" ]; }

if ready; then
    echo "toolchain ready: $GCC"
    [ "${1:-}" = --check ] && exit 0
    exit 0
fi
[ "${1:-}" = --check ] && { echo "toolchain is missing or not set up: run $0" >&2; exit 1; }

mkdir -p "$DIR"
if [ ! -f "$TGZ" ]; then
    echo "== downloading the toolchain (97 MB)"
    curl -fL --progress-bar -o "$TGZ.part" "$URL"
    mv "$TGZ.part" "$TGZ"
fi
echo "$SHA  $TGZ" | sha256sum -c --quiet || { echo "$TGZ: wrong sha256" >&2; exit 1; }

if [ ! -d "$SDK" ]; then
    echo "== unpacking (will take ~300 MB)"
    tar -xzf "$TGZ" -C "$DIR"
fi

# Build machine paths inside the SDK → ours. Without this gcc will not find its sysroot.
echo "== relocate-sdk.sh"
(cd "$SDK" && sh relocate-sdk.sh > /dev/null)

ready || { echo "toolchain is unpacked but not set up: check $SDK" >&2; exit 1; }
echo "done: $GCC"
echo "to build: custom/tools/build.sh"
