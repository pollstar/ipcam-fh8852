#!/bin/sh
# live555 (RTSP-сервер внутри vrec) для этой камеры — ROADMAP 4.7. Обёртка над общим
# ipcam-core/tools/build_live555.sh: задаёт тулчейн, каталог архивов, флаги и вывод.
#
#   custom/tools/build_live555.sh            сборка в контейнере openipc-build:24.04
#   custom/tools/build_live555.sh --inner    то же без контейнера (вызывается внутри него)
#
# Достаточно одного раза: `build.sh clean` результат не трогает. Что за правки и определения — в шапке
# общего скрипта.
#
# Тулчейн — soft-float, тот же, что у приложения (build.sh), а не hard-float от V851SE, как у jsonfilter:
# библиотека линкуется в vrec, и ABI обязан совпасть. ARCH держать равным ARCHFLAGS из custom/app/Makefile.
#
# Исходники — архив в ../openipc_v851se/sdk/dl (уже скачан там; DL=<каталог> — взять из другого места).
#
# Результат: custom/app/out/live555/{lib,include,cppflags}.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
IMAGE=${IMAGE:-openipc-build:24.04}
CORE=${CORE:-$PROJ/core}
DL=${DL:-$PROJ/../openipc_v851se/sdk/dl}

[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    docker image inspect "$IMAGE" > /dev/null 2>&1 \
        || { echo "нет образа $IMAGE: соберите его через openipc_v851se/firmware/build.sh" >&2; exit 1; }
    exec docker run --rm --network none \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e CORE="$CORE" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_live555.sh" --inner
fi

export PATH="$SDK/bin:$PATH"
ARCH="-march=armv7-a -mtune=cortex-a7 -mfloat-abi=soft"

CROSS=arm-openipc-linux-musleabi- \
OPT="-Os -pipe $ARCH -ffunction-sections -fdata-sections" \
DL=$DL \
DEST=$APP/out/live555 \
    exec sh "$CORE/tools/build_live555.sh"
