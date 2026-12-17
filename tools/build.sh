#!/bin/sh
# Сборка OpenIPC в контейнере Ubuntu 24.04.
# Готовый тулчейн OpenIPC требует glibc >= 2.34, на хосте Ubuntu 20.04 (2.31).
#
# Использование: tools/build.sh [BOARD] [цели make...]
#   tools/build.sh                         -> make BOARD=hi3516cv6xx_lite
#   tools/build.sh hi3516cv6xx_lite clean
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
FW=$ROOT/firmware
IMAGE=openipc-build:24.04
BOARD=${1:-hi3516cv6xx_lite}
[ $# -gt 0 ] && shift

docker image inspect "$IMAGE" >/dev/null 2>&1 || \
	docker build --network host -t "$IMAGE" "$ROOT/docker"

# -t только при терминале: сборка в фоне идёт без него
TTY=; [ -t 0 ] && TTY=-it

# --network host: в docker bridge на этом хосте не работает DNS.
# -e PWD: верхний Makefile OpenIPC берёт пути из $PWD.
exec docker run --rm $TTY --network host \
	--user "$(id -u):$(id -g)" -e HOME="$HOME" -e PWD="$FW" \
	-v "$HOME:$HOME" -w "$FW" \
	"$IMAGE" make BOARD="$BOARD" "$@"
