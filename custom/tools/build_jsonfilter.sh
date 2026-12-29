#!/bin/sh
# jsonfilter для этой камеры — ROADMAP этап 3.1. Обёртка над общим
# ipcam-core/tools/build_jsonfilter.sh: задаёт тулчейн, каталог архивов и вывод.
#
#   custom/tools/build_jsonfilter.sh            сборка в контейнере openipc-build:24.04
#   custom/tools/build_jsonfilter.sh --inner    то же без контейнера (вызывается внутри него)
#
# Зачем: без jsonfilter `cgi-bin/api` отвечает 500, то есть вся страница управления
# (этап 4.7) не работает. Что это за утилита, какие на неё правки и почему — в шапке
# общего скрипта и в ipcam-core/doc/runtime.md.
#
# Тулчейн — hard-float musl от V851SE, тот же, что у build_static.sh, и по той же причине:
# json-c линкуется статически, libc берётся из тулчейна, со стоковыми .so и библиотеками
# SDK утилита не линкуется — ABI приложения (этап 4.2, soft-float) её не касается.
#
# Исходники — архивы в ../openipc_v851se/sdk/dl (в git не идут, уже скачаны там;
# sha256 проверяет сам общий скрипт). Если каталога нет — ссылки на загрузку в его шапке.
#
# Результат: custom/app/out/sd/custom/bin/jsonfilter. Метку сборки `compact-2` проверяет
# custom/tools/deploy.sh при заливке.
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

# OPT — умолчание общего скрипта (armv7-a + neon-vfpv4, hard-float, tune под Cortex-A7:
# FH8852V201 — именно A7, как и V851SE) ПЛЮС -static, и это здесь обязательно.
# У V851SE та же утилита собирается динамической: там rootfs от OpenIPC, то есть musl, и
# её ld-musl-armhf.so.1 на месте. Здесь rootfs стоковый, на uClibc 0.9.33.2 (doc/stock-firmware.md →
# «Тулчейны и ABI»), и musl-загрузчика в нём нет вообще — динамический бинарник
# не запустится ("not found"). Поэтому линкуем статически, как busybox и dropbear.
# OPT общий скрипт подставляет и в компиляцию, и в линковку — отдельного ключа не нужно.
CROSS=arm-openipc-linux-musleabihf- \
OPT="-Os -pipe -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -ffunction-sections -fdata-sections -static" \
DL=$V851/sdk/dl \
DEST=$APP/out/sd/custom/bin \
BUILD=$APP/out/build/jsonfilter \
    exec sh "$CORE/tools/build_jsonfilter.sh"
