#!/bin/sh
# Сборка приложения в контейнере с тулчейном.
#
#   custom/tools/build.sh [цель make...]      по умолчанию — all
#   custom/tools/build.sh core-info           что включено этой платой
#   custom/tools/build.sh clean
#
# Почему контейнер: тулчейну OpenIPC нужен GLIBC 2.38, на хосте 2.31 — прямой запуск
# падает с "version GLIBC_2.34 not found". Образ openipc-build:24.04 тот же, что у
# openipc_v851se (собирается его firmware/build.sh).
#
# Тулчейн ставит custom/tools/get_toolchain.sh. CORE — общая часть (ipcam-core).
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
IMAGE=${IMAGE:-openipc-build:24.04}
CORE=${CORE:-$PROJ/core}

sh "$PROJ/custom/tools/get_toolchain.sh" --check
[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }
docker image inspect "$IMAGE" > /dev/null 2>&1 \
    || { echo "нет образа $IMAGE: соберите его через openipc_v851se/firmware/build.sh" >&2; exit 1; }

# $HOME монтируется по тому же пути и от того же пользователя — как в build_static.sh v851se:
# пути в Makefile абсолютные, иначе gcc и make разойдутся в именах каталогов.
exec docker run --rm --network host \
    --user "$(id -u):$(id -g)" -e HOME="$HOME" \
    -v "$HOME:$HOME" -w "$APP" \
    "$IMAGE" sh -c 'export PATH='"$SDK"'/bin:$PATH; exec make CORE='"$CORE"' "$@"' sh "$@"
