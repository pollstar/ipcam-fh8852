#!/bin/sh
# Static mdnsd (mDNS: http://st426.local) — ROADMAP stage 3.3. The service is custom/sd/svc/mdns.sh.
#
#   custom/tools/build_mdnsd.sh            build in the openipc-build:24.04 container
#   custom/tools/build_mdnsd.sh --inner    the same without a container (called inside it)
#
# Toolchain and container are as for build_static.sh (why hard-float musl from V851SE — in its header).
# The source is a troglobit/mdnsd release, checked by sha256; taken from the V851SE dl cache, if not there — downloaded.
# Patches — custom/tools/mdnsd-patches:
#   0001 a clock jump from 1970 stopped the answers; 0002 questions with the QU bit were dropped; 0003 the -U switch.
# Result: custom/app/out/sd/custom/bin/mdnsd.
set -eu

VER=1.2
SHA=8f65b60c4e050f251db069bdde63c2eebcad7303f7a4638ef1a7cb423b8fb4c8
URL=https://github.com/troglobit/mdnsd/releases/download/v$VER/mdnsd-$VER.tar.gz

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-openipc-build:24.04}
V851=${V851:-$(cd "$PROJ/../openipc_v851se" 2>/dev/null && pwd || echo "")}
[ -n "$V851" ] || { echo "openipc_v851se not found (toolchain): set V851=<path>" >&2; exit 1; }
PATCHES=$PROJ/custom/tools/mdnsd-patches
CROSS=arm-openipc-linux-musleabihf
DL=$(ls -d "$V851"/firmware/output/buildroot-*/dl | head -n1)
TAR=$DL/mdnsd/mdnsd-$VER.tar.gz

if [ "${1:-}" != "--inner" ]; then
    if [ ! -f "$TAR" ]; then
        mkdir -p "$DL/mdnsd"
        curl -fsSL -o "$TAR.part" "$URL" && mv "$TAR.part" "$TAR"
    fi
    echo "$SHA  $TAR" | sha256sum -c --quiet || { echo "$TAR: wrong sha256" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e V851="$V851" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_mdnsd.sh" --inner
fi

export PATH="$V851/firmware/output/host/bin:$PATH"
BUILD=$APP/out/build/mdnsd
DEST=$APP/out/sd/custom/bin
rm -rf "$BUILD"
mkdir -p "$BUILD" "$DEST"
tar -xzf "$TAR" -C "$BUILD"
cd "$BUILD/mdnsd-$VER"
for p in "$PATCHES"/*.patch; do
    patch -p1 --no-backup-if-mismatch < "$p" > /dev/null
done
./configure --host=$CROSS CC=$CROSS-gcc \
    --disable-shared --enable-static --without-mquery --without-systemd > /dev/null
# libtool throws -static out of LDFLAGS, only -all-static gives fully static linking
make -j"$(nproc)" LDFLAGS=-all-static > /dev/null
install -m 0755 src/mdnsd "$DEST/mdnsd"
$CROSS-strip "$DEST/mdnsd"
$CROSS-readelf -l "$DEST/mdnsd" | grep -q INTERP && { echo "mdnsd: dynamically linked (has INTERP)" >&2; exit 1; }
echo "done: $DEST/mdnsd, $(stat -c %s "$DEST/mdnsd") bytes, static"
