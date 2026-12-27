#!/bin/sh
# Статический mdnsd (mDNS: http://st426.local) — ROADMAP этап 3.3. Служба — custom/sd/svc/mdns.sh.
#
#   custom/tools/build_mdnsd.sh            сборка в контейнере openipc-build:24.04
#   custom/tools/build_mdnsd.sh --inner    то же без контейнера (вызывается внутри него)
#
# Тулчейн и контейнер — как у build_static.sh (почему hard-float musl от V851SE — там же в шапке).
# Исходник — релиз troglobit/mdnsd, сверяется по sha256; берётся из dl-кэша V851SE, нет там — скачивается.
# Правки — из V851SE, app/tools/mdnsd-patches (описаны в app/tools/build_static.sh того проекта):
#   0001 прыжок часов из 1970 останавливал ответы; 0002 вопросы с битом QU отбрасывались; 0003 ключ -U.
# Результат: custom/app/out/sd/custom/bin/mdnsd.
set -eu

VER=1.2
SHA=8f65b60c4e050f251db069bdde63c2eebcad7303f7a4638ef1a7cb423b8fb4c8
URL=https://github.com/troglobit/mdnsd/releases/download/v$VER/mdnsd-$VER.tar.gz

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-openipc-build:24.04}
V851=${V851:-$(cd "$PROJ/../openipc_v851se" 2>/dev/null && pwd || echo "")}
[ -n "$V851" ] || { echo "не найден openipc_v851se (тулчейн и правки): задайте V851=<путь>" >&2; exit 1; }
PATCHES=$V851/app/tools/mdnsd-patches
CROSS=arm-openipc-linux-musleabihf
DL=$(ls -d "$V851"/firmware/output/buildroot-*/dl | head -n1)
TAR=$DL/mdnsd/mdnsd-$VER.tar.gz

if [ "${1:-}" != "--inner" ]; then
    if [ ! -f "$TAR" ]; then
        mkdir -p "$DL/mdnsd"
        curl -fsSL -o "$TAR.part" "$URL" && mv "$TAR.part" "$TAR"
    fi
    echo "$SHA  $TAR" | sha256sum -c --quiet || { echo "$TAR: не тот sha256" >&2; exit 1; }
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
# libtool выкидывает -static из LDFLAGS, полностью статическую линковку даёт только -all-static
make -j"$(nproc)" LDFLAGS=-all-static > /dev/null
install -m 0755 src/mdnsd "$DEST/mdnsd"
$CROSS-strip "$DEST/mdnsd"
$CROSS-readelf -l "$DEST/mdnsd" | grep -q INTERP && { echo "mdnsd: динамический (есть INTERP)" >&2; exit 1; }
echo "готово: $DEST/mdnsd, $(stat -c %s "$DEST/mdnsd") байт, static"
