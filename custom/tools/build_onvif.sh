#!/bin/sh
# Static ONVIF server — ROADMAP stage 3.3. The service is custom/sd/svc/onvif.sh.
#
#   custom/tools/build_onvif.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_onvif.sh --inner    the same without a container (called inside it)
#
# onvif_simple_server (github.com/roleoroleo/onvif_simple_server, GPLv3), a pinned commit of master: it has media2,
# picks the interface by the client address (eth0 and wlan0 at once) and fixes crashes of the last release.
# SHA-1 and base64 for the WS-Security password are from mbedTLS: run custom/tools/build_webrtc.sh first.
# Patches — custom/tools/onvif-patches:
#   0001 no json-c (key=value settings only) and no zlib, paths of this camera;
#   0002 onvif_notify_server starts without ifs= in the settings (a daemon has no client address).
# busybox httpd must run /onvif/* as CGI: custom/tools/busybox-patches, built by build_static.sh.
# Result: custom/app/out/sd/custom/bin/{onvif_simple_server,wsd_simple_server,onvif_notify_server} and the
# response templates custom/app/out/sd/custom/onvif/*_files/.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-ipcam-build:24.04}
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
DL=${DL:-$PROJ/dl}
CROSS=arm-openipc-linux-musleabi
ARCH="-march=armv7-a -mtune=cortex-a7 -mthumb -mfloat-abi=soft"
VER=7a2e335cac788e32bb42a1fab7e4ac6147680019
TAR=$DL/onvif_simple_server-7a2e335.tar.gz
MBED=$APP/out/webrtc

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    [ -f "$MBED/lib/libmbedcrypto.a" ] || { echo "no $MBED/lib/libmbedcrypto.a: run custom/tools/build_webrtc.sh" >&2; exit 1; }
    [ -f "$TAR" ] || { echo "no $TAR: run custom/tools/get_sources.sh" >&2; exit 1; }
    echo "37b3fade6b8d8b7ecd13ee133c979ad69cb6fe3e0bf0340e75484db038f76799  $TAR" | sha256sum -c --quiet || { echo "$TAR: wrong sha256" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_onvif.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
B=$APP/out/build/onvif
DEST=$APP/out/sd/custom
rm -rf "$B" "$DEST/onvif"
mkdir -p "$B" "$DEST/bin" "$DEST/onvif"
tar -xzf "$TAR" -C "$B"
S=$B/onvif_simple_server-$VER
for p in "$PROJ"/custom/tools/onvif-patches/*.patch; do
    patch -d "$S" -p1 --no-backup-if-mismatch < "$p" > /dev/null
done

# The upstream Makefile takes compiler flags in INCLUDE and libraries in LIBS_*.
L="-static -Wl,--gc-sections -L$MBED/lib -lmbedcrypto -lpthread -lrt"
make -C "$S" -j"$(nproc)" CC="$CROSS-gcc -Os -pipe $ARCH" STRIP=$CROSS-strip \
    INCLUDE="-DHAVE_MBEDTLS -I$MBED/include -DMBEDTLS_USER_CONFIG_FILE='<mbedtls/mbedtls_user_config.h>' -ffunction-sections -fdata-sections" \
    LIBS_O="$L" LIBS_N="$L" LIBS_W="-static -Wl,--gc-sections" > "$B/make.log" 2>&1 || { tail -n40 "$B/make.log" >&2; exit 1; }
for f in onvif_simple_server wsd_simple_server onvif_notify_server; do
    install -m 0755 "$S/$f" "$DEST/bin/$f"
    $CROSS-readelf -l "$DEST/bin/$f" | grep -q INTERP && { echo "$f: dynamically linked (has INTERP)" >&2; exit 1; }
    echo "done: $DEST/bin/$f, $(stat -c %s "$DEST/bin/$f") bytes, static"
done

# Templates without XML comments: less to read from the card, and a WS-Discovery answer must fit into a datagram.
for d in "$S"/*_files; do
    n=$(basename "$d")
    mkdir -p "$DEST/onvif/$n"
    for f in "$d"/*; do sed -e 's/<!--[^>]*-->//g' "$f" > "$DEST/onvif/$n/$(basename "$f")"; done
done
echo "done: $DEST/onvif, $(ls "$DEST/onvif" | wc -l) template directories"
