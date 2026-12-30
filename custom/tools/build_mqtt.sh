#!/bin/sh
# Static MQTT clients mosquitto_sub and mosquitto_pub — ROADMAP stage 3.3. The service is custom/sd/svc/mqtt.sh.
#
#   custom/tools/build_mqtt.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_mqtt.sh --inner    the same without a container (called inside it)
#
# Eclipse Mosquitto (EPL-2.0/EDL-1.0). No TLS: it needs OpenSSL, mosquitto cannot use mbedTLS.
# Patches — custom/tools/mqtt-patches: 0001 — mosquitto_sub -d flushes every debug line, mqtt.sh learns about
# connecting from them.
# Result: custom/app/out/sd/custom/bin/{mosquitto_sub,mosquitto_pub}. The broker is for tests only and does not go
# to the card: custom/app/out/build/mqtt/mosquitto.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-ipcam-build:24.04}
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
DL=${DL:-$PROJ/dl}
CROSS=arm-openipc-linux-musleabi
ARCH="-march=armv7-a -mtune=cortex-a7 -mthumb -mfloat-abi=soft"
VER=2.0.20
TAR=$DL/mosquitto-$VER.tar.gz

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    [ -f "$TAR" ] || { echo "no $TAR: run custom/tools/get_sources.sh" >&2; exit 1; }
    echo "ebd07d89d2a446a7f74100ad51272e4a8bf300b61634a7812e19f068f2759de8  $TAR" | sha256sum -c --quiet || { echo "$TAR: wrong sha256" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_mqtt.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
B=$APP/out/build/mqtt
DEST=$APP/out/sd/custom
rm -rf "$B"
mkdir -p "$B" "$DEST/bin"
tar -xzf "$TAR" -C "$B"
S=$B/mosquitto-$VER
for p in "$PROJ"/custom/tools/mqtt-patches/*.patch; do
    patch -d "$S" -p1 --no-backup-if-mismatch < "$p" > /dev/null
done

set -- CROSS_COMPILE=$CROSS- CC=gcc CFLAGS="-Os -pipe $ARCH -ffunction-sections -fdata-sections" \
    LDFLAGS="-static -Wl,--gc-sections" \
    WITH_TLS=no WITH_TLS_PSK=no WITH_SOCKS=no WITH_SRV=no WITH_CJSON=no WITH_DOCS=no WITH_SYSTEMD=no \
    WITH_BUNDLED_DEPS=yes WITH_STATIC_LIBRARIES=yes WITH_SHARED_LIBRARIES=no
{
    make -C "$S/lib" -j"$(nproc)" "$@" libmosquitto.a &&
    make -C "$S/client" -j"$(nproc)" "$@" static_pub static_sub &&
    make -C "$S/src" -j"$(nproc)" "$@" mosquitto
} > "$B/make.log" 2>&1 || { tail -n40 "$B/make.log" >&2; exit 1; }
$CROSS-strip -o "$B/mosquitto" "$S/src/mosquitto"
for f in mosquitto_sub mosquitto_pub; do
    install -m 0755 "$S/client/$f" "$DEST/bin/$f"
    $CROSS-strip "$DEST/bin/$f"
    $CROSS-readelf -l "$DEST/bin/$f" | grep -q INTERP && { echo "$f: dynamically linked (has INTERP)" >&2; exit 1; }
    echo "done: $DEST/bin/$f, $(stat -c %s "$DEST/bin/$f") bytes, static"
done
