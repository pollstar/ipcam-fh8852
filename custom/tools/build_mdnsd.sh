#!/bin/sh
# Static mdnsd (mDNS: http://st426.local) — ROADMAP stage 3.3. The service is custom/sd/svc/mdns.sh.
#
#   custom/tools/build_mdnsd.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_mdnsd.sh --inner    the same without a container (called inside it)
#
# Toolchain and container are as for build_static.sh.
# The source is a troglobit/mdnsd release, custom/tools/get_sources.sh puts it into dl/ (DL=<directory> — take from elsewhere).
# Patches — custom/tools/mdnsd-patches:
#   0001 a clock jump from 1970 stopped the answers; 0002 questions with the QU bit were dropped; 0003 the -U switch.
# Result: custom/app/out/sd/custom/bin/mdnsd.
set -eu

VER=1.2
SHA=8f65b60c4e050f251db069bdde63c2eebcad7303f7a4638ef1a7cb423b8fb4c8

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-ipcam-build:24.04}
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
DL=${DL:-$PROJ/dl}
PATCHES=$PROJ/custom/tools/mdnsd-patches
CROSS=arm-openipc-linux-musleabi
ARCH="-march=armv7-a -mtune=cortex-a7 -mthumb -mfloat-abi=soft"
TAR=$DL/mdnsd-$VER.tar.gz

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    [ -f "$TAR" ] || { echo "no $TAR: run custom/tools/get_sources.sh" >&2; exit 1; }
    echo "$SHA  $TAR" | sha256sum -c --quiet || { echo "$TAR: wrong sha256" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_mdnsd.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
BUILD=$APP/out/build/mdnsd
DEST=$APP/out/sd/custom/bin
rm -rf "$BUILD"
mkdir -p "$BUILD" "$DEST"
tar -xzf "$TAR" -C "$BUILD"
cd "$BUILD/mdnsd-$VER"
for p in "$PATCHES"/*.patch; do
    patch -p1 --no-backup-if-mismatch < "$p" > /dev/null
done
./configure --host=$CROSS CC="$CROSS-gcc $ARCH" \
    --disable-shared --enable-static --without-mquery --without-systemd > /dev/null
# libtool throws -static out of LDFLAGS, only -all-static gives fully static linking
make -j"$(nproc)" LDFLAGS=-all-static > /dev/null
install -m 0755 src/mdnsd "$DEST/mdnsd"
$CROSS-strip "$DEST/mdnsd"
$CROSS-readelf -l "$DEST/mdnsd" | grep -q INTERP && { echo "mdnsd: dynamically linked (has INTERP)" >&2; exit 1; }
echo "done: $DEST/mdnsd, $(stat -c %s "$DEST/mdnsd") bytes, static"
