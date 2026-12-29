#!/bin/sh
# Скачивает и настраивает кросс-тулчейн для этой платы.
#
#   custom/tools/get_toolchain.sh          скачать и распаковать в toolchain/ (если ещё нет)
#   custom/tools/get_toolchain.sh --check  только проверить, что уже готово
#
# Тулчейн — готовый у OpenIPC, ровно под FH8852: gcc 13.3.0 + musl, soft-float
# (префикс arm-openipc-linux-musleabi-). Почему soft-float и почему не вендорский
# uClibc-компилятор — doc/stock-firmware.md → «Тулчейны и ABI».
#
# Распакованный SDK — buildroot-овский: после распаковки обязателен relocate-sdk.sh,
# иначе внутри остаются пути сборочной машины (/home/runner/work/...).
#
# Запускать сам компилятор можно ТОЛЬКО в контейнере openipc-build:24.04: ему нужен
# GLIBC 2.38, а на хосте 2.31. Для сборки есть обёртка custom/tools/build.sh.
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
    echo "тулчейн готов: $GCC"
    [ "${1:-}" = --check ] && exit 0
    exit 0
fi
[ "${1:-}" = --check ] && { echo "тулчейна нет или он не настроен: запустите $0" >&2; exit 1; }

mkdir -p "$DIR"
if [ ! -f "$TGZ" ]; then
    echo "== качаю тулчейн (97 МБ)"
    curl -fL --progress-bar -o "$TGZ.part" "$URL"
    mv "$TGZ.part" "$TGZ"
fi
echo "$SHA  $TGZ" | sha256sum -c --quiet || { echo "$TGZ: не тот sha256" >&2; exit 1; }

if [ ! -d "$SDK" ]; then
    echo "== распаковываю (станет ~300 МБ)"
    tar -xzf "$TGZ" -C "$DIR"
fi

# Пути сборочной машины внутри SDK → наши. Без этого gcc не найдёт свой sysroot.
echo "== relocate-sdk.sh"
(cd "$SDK" && sh relocate-sdk.sh > /dev/null)

ready || { echo "тулчейн распакован, но не настроен: проверьте $SDK" >&2; exit 1; }
echo "готово: $GCC"
echo "собирать: custom/tools/build.sh"
