#!/bin/sh
# Static lighttpd for HTTPS — ROADMAP stage 3.3. The service is custom/sd/svc/https.sh.
#
#   custom/tools/build_https.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_https.sh --inner    the same without a container (called inside it)
#
# lighttpd (mod_mbedtls + mod_proxy) takes TLS and passes everything to busybox httpd: CGI, Basic auth and WebRTC
# signalling stay as they are. Needed because a browser gives the microphone only to an HTTPS page.
# mbedTLS is the same version as in build_webrtc.sh, but a separate copy: the record buffers here are 16 KB
# (custom/tools/https/mbedtls_user_config.h).
# Older lighttpd does not work with mbedTLS 3.6 and an EC certificate: fixed in 1.4.82 and 1.4.83.
# lighttpd is built with CMake; an image made before CMake was added to the Dockerfile is rebuilt.
# Patches — custom/tools/https/patches: 0001 — several IP addresses in one certificate (all became the last one).
# Result: custom/app/out/sd/custom/bin/{lighttpd,gen_key,cert_write}; the last two are mbedTLS programs that
# make the key and the self-signed certificate on the camera.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-ipcam-build:24.04}
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
DL=${DL:-$PROJ/dl}
CROSS=arm-openipc-linux-musleabi
ARCH="-march=armv7-a -mtune=cortex-a7 -mthumb -mfloat-abi=soft"
MTAR=$DL/mbedtls-3.6.4.tar.bz2
LTAR=$DL/lighttpd-1.4.85.tar.xz

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    docker run --rm "$IMAGE" sh -c 'command -v cmake' > /dev/null ||
        IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh" --rebuild
    [ -f "$MTAR" ] || { echo "no $MTAR: run custom/tools/get_sources.sh" >&2; exit 1; }
    echo "ec35b18a6c593cf98c3e30db8b98ff93e8940a8c4e690e66b41dfc011d678110  $MTAR" | sha256sum -c --quiet || { echo "$MTAR: wrong sha256" >&2; exit 1; }
    [ -f "$LTAR" ] || { echo "no $LTAR: run custom/tools/get_sources.sh" >&2; exit 1; }
    echo "18de51b393bac4a6827879e1a7ff377c169e414bae92cd245091d80fc2601d13  $LTAR" | sha256sum -c --quiet || { echo "$LTAR: wrong sha256" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_https.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
B=$APP/out/build/https
DEST=$APP/out/sd/custom
OPT="-Os -pipe $ARCH -ffunction-sections -fdata-sections"
UCONF="-DMBEDTLS_USER_CONFIG_FILE='<mbedtls/mbedtls_user_config.h>'"
rm -rf "$B"
mkdir -p "$B" "$DEST/bin"

echo "=== mbedtls"
tar -xjf "$MTAR" -C "$B"
M=$B/mbedtls-3.6.4
for p in "$PROJ"/custom/tools/https/patches/*.patch; do
    patch -d "$M" -p1 --no-backup-if-mismatch < "$p" > /dev/null
done
cp "$PROJ/custom/tools/https/mbedtls_user_config.h" "$M/include/mbedtls/"
touch "$M/library"/psa_crypto_driver_wrappers*      # do not regenerate, as in ipcam-core/tools/build_webrtc.sh
make -C "$M/library" -j"$(nproc)" GEN_FILES= CC=$CROSS-gcc AR=$CROSS-ar CFLAGS="$OPT $UCONF" \
    libmbedcrypto.a libmbedx509.a libmbedtls.a > /dev/null
for p in pkey/gen_key x509/cert_write; do
    # cert_write takes mbedtls_test_unhexify from helpers.c of the test framework
    # shellcheck disable=SC2086
    $CROSS-gcc $OPT "-DMBEDTLS_USER_CONFIG_FILE=<mbedtls/mbedtls_user_config.h>" -I"$M/include" \
        -I"$M/framework/tests/include" -I"$M/library" -static -Wl,--gc-sections \
        "$M/programs/$p.c" "$M/framework/tests/src/helpers.c" -o "$DEST/bin/${p#*/}" \
        -L"$M/library" -lmbedtls -lmbedx509 -lmbedcrypto
done
mkdir -p "$B/mbed/lib"
cp "$M/library"/libmbed*.a "$B/mbed/lib/"
cp -a "$M/include" "$B/mbed/"

echo "=== lighttpd"
tar -xJf "$LTAR" -C "$B"
L=$B/lighttpd-1.4.85
cp "$PROJ/custom/tools/https/plugin-static.h" "$L/src/"
cat > "$B/toolchain.cmake" <<EOT
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_C_COMPILER $CROSS-gcc)
set(CMAKE_FIND_ROOT_PATH $B/mbed)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
EOT
# config.h.cmake of 1.4.85 does not pass HAVE_LIBMBEDCRYPTO on, while sys-crypto.h checks it: without these
# defines lighttpd believes it has no TLS ("ssl support is missing"). HAVE_LIBMBEDX509 is given to CMake by hand:
# its link check does not add libmbedcrypto, which the static libmbedx509 needs.
MDEF="-DHAVE_LIBMBEDCRYPTO -DHAVE_LIBMBEDTLS -DHAVE_LIBMBEDX509 -DHAVE_MBEDTLS_SSL_H"
mkdir -p "$L/build"
(cd "$L/build" && cmake .. -DCMAKE_TOOLCHAIN_FILE="$B/toolchain.cmake" -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DCMAKE_C_FLAGS="$OPT -I$B/mbed/include $UCONF $MDEF" \
    -DCMAKE_EXE_LINKER_FLAGS="-static -L$B/mbed/lib -Wl,--gc-sections" \
    -DHAVE_LIBMBEDX509=1 \
    -DBUILD_STATIC=ON -DWITH_MBEDTLS=ON -DWITH_PCRE2=OFF -DWITH_PCRE=OFF -DWITH_ZLIB=OFF \
    -DWITH_ZSTD=OFF -DWITH_BZIP=OFF -DWITH_BROTLI=OFF -DWITH_LIBDEFLATE=OFF -DWITH_XXHASH=OFF \
    > "$B/cmake.log" 2>&1) || { tail -n40 "$B/cmake.log" >&2; exit 1; }
make -C "$L/build" -j"$(nproc)" lighttpd > "$B/make.log" 2>&1 || { tail -n40 "$B/make.log" >&2; exit 1; }
install -m 0755 "$L/build/build/lighttpd" "$DEST/bin/lighttpd"

for f in lighttpd gen_key cert_write; do
    $CROSS-strip "$DEST/bin/$f"
    $CROSS-readelf -l "$DEST/bin/$f" | grep -q INTERP && { echo "$f: dynamically linked (has INTERP)" >&2; exit 1; }
    echo "done: $DEST/bin/$f, $(stat -c %s "$DEST/bin/$f") bytes, static"
done
